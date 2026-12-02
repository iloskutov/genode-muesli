/*
 * \brief  Linux side of the ext4 port: VFS start-up and the request task
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * lx_emul's start of the kernel does the minimum of start_kernel(); the
 * file system needs the VFS's caches, the page cache, buffer heads and a
 * mount namespace with a root, set up here in 'skb_init', the hook lx_emul
 * calls early in the init task (the network stack's in lxip).
 *
 * The root is a ramfs ("rootfs" as in Linux). The task 'lx_ext4' registers
 * the Block session's disk, makes its node /dev/disk, and mounts ext4 from
 * there on /mnt when asked. It executes the requests of the VFS plug-in
 * one by one with the kernel's own helpers on paths below /mnt, as a kernel
 * thread with all capabilities.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/buffer_head.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/fs.h>
#include <linux/fs_struct.h>
#include <linux/init_task.h>
#include <linux/file.h>
#include <linux/init_syscalls.h>
#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/mount.h>
#include <linux/vmstat.h>
#include <linux/namei.h>
#include <linux/nsproxy.h>
#include <linux/pagemap.h>
#include <linux/ramfs.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/slab.h>
#include <linux/statfs.h>
#include <linux/time64.h>
#include <linux/timekeeping.h>
#include <linux/uio.h>
#include <linux/user_namespace.h>
#include <linux/writeback.h>
#include <uapi/linux/mount.h>
#include <lx_emul/task.h>

#include "lx_ext4_internal.h"

/* fs/internal.h */
extern int do_renameat2(int olddfd, struct filename *oldname, int newdfd,
                        struct filename *newname, unsigned int flags);

#define MOUNT_POINT "/mnt"
#define DISK_NODE   "/dev/disk"


/*
 * Start-up of the VFS (start_kernel() of init/main.c and vfs_caches_init)
 */

extern void vfs_caches_init_early(void);
extern void vfs_caches_init(void);
extern void pagecache_init(void);
extern void buffer_init(void);

struct nsproxy init_nsproxy = {
	.count  = REFCOUNT_INIT(1),
	.mnt_ns = NULL,   /* set by init_mount_tree */
};

static void setup_credentials(void);

void skb_init(void)
{
	setup_credentials();

	vfs_caches_init_early();
	vfs_caches_init();
	pagecache_init();
	buffer_init();
}


/* the root, a ramfs (init/do_mounts.c) */

struct file_system_type rootfs_fs_type = {
	.name            = "rootfs",
	.init_fs_context = ramfs_init_fs_context,
	.kill_sb         = kill_litter_super,
};

void __init init_rootfs(void) { }


/*
 * The request task
 */

static struct task_struct     *request_task;
static struct lx_ext4_request *pending;
static int                     ready;
static struct super_block     *volume;

/*
 * Root with all capabilities for the init task (VFS start-up) and the
 * request task, never freed (__put_cred of dummies.c does nothing)
 */
static struct cred root_cred;

static void setup_credentials(void)
{
	struct task_struct *task = current;

	if (!root_cred.user_ns) {
		root_cred = *task->cred;
		atomic_long_set(&root_cred.usage, 1 << 20);
		root_cred.user_ns       = &init_user_ns;
		root_cred.cap_effective = CAP_FULL_SET;
		root_cred.cap_permitted = CAP_FULL_SET;
		root_cred.cap_bset      = CAP_FULL_SET;
	}

	task->cred      = &root_cred;
	task->real_cred = &root_cred;

	/* lx_emul's tasks start with all resource limits at 0 (RLIMIT_FSIZE) */
	if (task->signal) {
		unsigned i;
		for (i = 0; i < RLIM_NLIMITS; i++)
			task->signal->rlim[i] = (struct rlimit) { RLIM_INFINITY, RLIM_INFINITY };
	}

	task->fs      = &init_fs;
	task->nsproxy = &init_nsproxy;
	init_fs.users++;
}


/* the volume's path of a request: MOUNT_POINT + path */
static char *full_path(char const *path)
{
	return kasprintf(GFP_KERNEL, "%s%s%s", MOUNT_POINT,
	                 (path && path[0] == '/') ? "" : "/", path ? path : "");
}


static void fill_stat(struct kstat const *ks, struct lx_ext4_stat *st)
{
	st->size   = ks->size;
	st->inode  = ks->ino;
	st->blocks = ks->blocks;
	st->mtime  = ks->mtime.tv_sec;
	st->mode   = ks->mode;
	st->nlink  = ks->nlink;
}


static long op_mount(struct lx_ext4_request *r)
{
	unsigned long const flags = r->flags ? 0 : MS_RDONLY;
	struct path path;
	int err;

	/*
	 * Read-only: the journal is not replayed ("noload"), nothing is
	 * written to the volume, also when the last session did not end
	 * cleanly (Android's partitions); files changed last may be stale.
	 * The options are a page: path_mount terminates it at its end.
	 */
	static char noload[PAGE_SIZE] = "noload";

	err = init_mount(DISK_NODE, MOUNT_POINT, "ext4", flags,
	                 r->flags ? NULL : noload);
	if (err)
		return err;

	err = kern_path(MOUNT_POINT, LOOKUP_FOLLOW, &path);
	if (err)
		return err;

	volume = path.mnt->mnt_sb;

	/*
	 * The kernel's wall clock starts at 1970 (no RTC): from the volume's
	 * newest time stamp of its root on, so that new time stamps do not go
	 * back. A deletion time of a few seconds would look like an orphan
	 * list's link to e2fsck.
	 */
	{
		struct inode *root = d_inode(path.dentry);
		struct timespec64 t = inode_get_mtime(root);
		struct timespec64 const c = inode_get_ctime(root);
		struct timespec64 now;

		if (timespec64_compare(&c, &t) > 0)
			t = c;
		ktime_get_real_ts64(&now);
		if (timespec64_compare(&t, &now) > 0)
			do_settimeofday64(&t);
	}

	path_put(&path);
	return 0;
}


static long op_stat(struct lx_ext4_request *r)
{
	char *p = full_path(r->path);
	struct kstat ks;
	struct path path;
	int err;

	if (!p) return -ENOMEM;

	err = kern_path(p, 0, &path);
	kfree(p);
	if (err)
		return err;

	err = vfs_getattr(&path, &ks, STATX_BASIC_STATS, AT_STATX_SYNC_AS_STAT);
	path_put(&path);
	if (!err)
		fill_stat(&ks, r->stat);
	return err;
}


static long op_fstat(struct lx_ext4_request *r)
{
	struct file *file = r->file;
	struct kstat ks;
	int err = vfs_getattr(&file->f_path, &ks, STATX_BASIC_STATS,
	                      AT_STATX_SYNC_AS_STAT);
	if (!err)
		fill_stat(&ks, r->stat);
	return err;
}


static long op_open(struct lx_ext4_request *r)
{
	char *p = full_path(r->path);
	struct file *file;

	if (!p) return -ENOMEM;

	file = filp_open(p, r->flags | O_LARGEFILE, r->mode);
	kfree(p);
	if (IS_ERR(file))
		return PTR_ERR(file);

	*(struct file **)r->buf = file;
	return 0;
}


static long op_close(struct lx_ext4_request *r)
{
	struct file *file = r->file;

	/* a kernel thread closes synchronously, the inode is released now */
	get_file(file);
	filp_close(file, NULL);
	__fput_sync(file);
	return 0;
}


static long op_read(struct lx_ext4_request *r)
{
	loff_t pos = r->offset;
	return kernel_read(r->file, r->buf, r->len, &pos);
}


static long op_write(struct lx_ext4_request *r)
{
	loff_t pos = r->offset;
	return kernel_write(r->file, r->buf, r->len, &pos);
}


static long op_truncate(struct lx_ext4_request *r)
{
	struct file *file = r->file;
	return do_truncate(file_mnt_idmap(file), file->f_path.dentry,
	                   r->offset, ATTR_MTIME | ATTR_CTIME, file);
}


static long op_fsync(struct lx_ext4_request *r)
{
	return vfs_fsync(r->file, 0);
}


/* readdir: the entry at 'index', without "." and ".." */

struct readdir_ctx
{
	struct dir_context      ctx;
	unsigned long long      index;
	unsigned long long      count;
	struct lx_ext4_dirent  *dirent;
	int                     found;
};

static bool readdir_actor(struct dir_context *ctx, const char *name, int len,
                          loff_t offset, u64 ino, unsigned int type)
{
	struct readdir_ctx *rc = container_of(ctx, struct readdir_ctx, ctx);

	if ((len == 1 && name[0] == '.') || (len == 2 && name[0] == '.' && name[1] == '.'))
		return true;

	if (rc->count++ < rc->index)
		return true;

	len = min(len, (int)sizeof(rc->dirent->name) - 1);
	memcpy(rc->dirent->name, name, len);
	rc->dirent->name[len] = 0;
	rc->dirent->inode = ino;
	rc->dirent->type  = type;
	rc->found = 1;
	return false;   /* stop */
}

static long op_readdir(struct lx_ext4_request *r)
{
	struct file *dir = r->file;
	struct readdir_ctx rc = {
		.ctx.actor = readdir_actor,
		.index     = r->offset,
		.dirent    = r->dirent,
	};
	int err;

	/* from the start: the plug-in asks by index */
	vfs_setpos(dir, 0, LLONG_MAX);
	err = iterate_dir(dir, &rc.ctx);
	if (err)
		return err;
	return rc.found;
}


static long op_path(struct lx_ext4_request *r)
{
	char *p = full_path(r->path);
	long err;

	if (!p) return -ENOMEM;

	switch (r->op) {
	case LX_EXT4_OP_MKDIR:   err = init_mkdir(p, r->mode);      break;
	case LX_EXT4_OP_UNLINK:  err = init_unlink(p);              break;
	case LX_EXT4_OP_RMDIR:   err = init_rmdir(p);               break;
	case LX_EXT4_OP_SYMLINK: err = init_symlink(r->path2, p);   break;
	default:                 err = -ENOSYS;
	}
	kfree(p);
	return err;
}


static long op_rename(struct lx_ext4_request *r)
{
	char *from = full_path(r->path);
	char *to   = full_path(r->path2);
	long err = -ENOMEM;

	if (from && to)
		err = do_renameat2(AT_FDCWD, getname_kernel(from),
		                   AT_FDCWD, getname_kernel(to), 0);
	kfree(from);
	kfree(to);
	return err;
}


static long op_readlink(struct lx_ext4_request *r)
{
	char *p = full_path(r->path);
	struct path path;
	struct inode *inode;
	DEFINE_DELAYED_CALL(done);
	char const *link;
	long err;

	if (!p) return -ENOMEM;

	err = kern_path(p, 0, &path);
	kfree(p);
	if (err)
		return err;

	inode = d_inode(path.dentry);
	if (!S_ISLNK(inode->i_mode) || !inode->i_op->get_link) {
		path_put(&path);
		return -EINVAL;
	}

	link = inode->i_link ? inode->i_link
	                     : inode->i_op->get_link(path.dentry, inode, &done);
	if (IS_ERR(link)) {
		err = PTR_ERR(link);
	} else {
		err = min(strlen(link), (size_t)r->len);
		memcpy(r->buf, link, err);
	}
	do_delayed_call(&done);
	path_put(&path);
	return err;
}


static long op_sync(struct lx_ext4_request *r)
{
	if (!volume)
		return -ENODEV;
	return sync_filesystem(volume);
}


static long op_statfs(struct lx_ext4_request *r)
{
	struct kstatfs ks;
	struct path path;
	long err = kern_path(MOUNT_POINT, LOOKUP_FOLLOW, &path);

	if (err)
		return err;

	err = vfs_statfs(&path, &ks);
	path_put(&path);
	if (err)
		return err;

	r->statfs->block_size   = ks.f_bsize;
	r->statfs->blocks       = ks.f_blocks;
	r->statfs->blocks_free  = ks.f_bfree;
	r->statfs->blocks_avail = ks.f_bavail;
	return 0;
}


static long op_unmount(struct lx_ext4_request *r)
{
	long err;

	if (!volume)
		return 0;

	err = init_umount(MOUNT_POINT, 0);
	if (!err)
		volume = NULL;
	return err;
}


/*
 * Reclaim of the page cache: Linux's reclaim (mm/vmscan.c) is not part of
 * the port. When the page cache exceeds half of the RAM the library may
 * use, the clean pages of all inodes are dropped (as drop_caches), before
 * the next request. Dirty pages are bounded by the writeback limits.
 */

static unsigned long reclaim_limit;   /* pages */

static void drop_pagecache_sb(struct super_block *sb, void *unused)
{
	struct inode *inode, *toput_inode = NULL;

	spin_lock(&sb->s_inode_list_lock);
	list_for_each_entry(inode, &sb->s_inodes, i_sb_list) {
		spin_lock(&inode->i_lock);
		if ((inode->i_state & (I_FREEING|I_WILL_FREE|I_NEW)) ||
		    mapping_empty(inode->i_mapping)) {
			spin_unlock(&inode->i_lock);
			continue;
		}
		__iget(inode);
		spin_unlock(&inode->i_lock);
		spin_unlock(&sb->s_inode_list_lock);

		invalidate_mapping_pages(inode->i_mapping, 0, -1);
		iput(toput_inode);
		toput_inode = inode;

		spin_lock(&sb->s_inode_list_lock);
	}
	spin_unlock(&sb->s_inode_list_lock);
	iput(toput_inode);
}

static void reclaim(void)
{
	if (!reclaim_limit)
		reclaim_limit = totalram_pages() / 2;

	if (global_node_page_state(NR_FILE_PAGES) <= reclaim_limit)
		return;

	iterate_supers(drop_pagecache_sb, NULL);
}


static long execute(struct lx_ext4_request *r)
{
	reclaim();

	switch (r->op) {
	case LX_EXT4_OP_MOUNT:    return op_mount(r);
	case LX_EXT4_OP_UNMOUNT:  return op_unmount(r);
	case LX_EXT4_OP_STAT:     return r->file ? op_fstat(r) : op_stat(r);
	case LX_EXT4_OP_STATFS:   return op_statfs(r);
	case LX_EXT4_OP_OPEN:     return op_open(r);
	case LX_EXT4_OP_CLOSE:    return op_close(r);
	case LX_EXT4_OP_READ:     return op_read(r);
	case LX_EXT4_OP_WRITE:    return op_write(r);
	case LX_EXT4_OP_TRUNCATE: return op_truncate(r);
	case LX_EXT4_OP_FSYNC:    return op_fsync(r);
	case LX_EXT4_OP_READDIR:  return op_readdir(r);
	case LX_EXT4_OP_MKDIR:
	case LX_EXT4_OP_UNLINK:
	case LX_EXT4_OP_RMDIR:
	case LX_EXT4_OP_SYMLINK:  return op_path(r);
	case LX_EXT4_OP_RENAME:   return op_rename(r);
	case LX_EXT4_OP_READLINK: return op_readlink(r);
	case LX_EXT4_OP_SYNC:     return op_sync(r);
	}
	return -ENOSYS;
}


static int request_task_function(void *arg)
{
	unsigned int devt = 0;
	int err;

	setup_credentials();

	err = lx_ext4_block_register(&devt);
	if (!err)
		err = init_mkdir("/dev", 0755);
	if (!err)
		err = init_mknod(DISK_NODE, S_IFBLK | 0600, devt);
	if (!err)
		err = init_mkdir(MOUNT_POINT, 0755);
	if (err)
		printk("lx_ext4: block device not available (%d)\n", err);

	ready = err ? -1 : 1;

	for (;;) {
		struct lx_ext4_request *r = pending;

		if (r && !r->done) {
			pending   = NULL;
			r->result = execute(r);
			r->done   = 1;
		}
		lx_emul_task_schedule(true);
	}
	return 0;
}


void lx_user_init(void)
{
	int pid = kernel_thread(request_task_function, NULL, "lx_ext4",
	                        CLONE_FS | CLONE_FILES);
	request_task = find_task_by_pid_ns(pid, NULL);
}


int lx_ext4_task_ready(void)
{
	return ready;
}


void lx_ext4_task_request(struct lx_ext4_request *request)
{
	pending = request;
	lx_emul_task_unblock(request_task);
}
