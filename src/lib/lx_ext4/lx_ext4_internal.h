/*
 * \brief  Interface between the Linux side (C) and the Genode side (C++) of
 *         the ext4 port
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * The Genode side owns the Block session (block.cc) and runs the kernel for
 * the requests of the VFS plug-in (init.cc). The Linux side (lx_ext4.c,
 * lx_block.c) executes a request in its own task and serves the block
 * device ext4 mounts.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _LX_EXT4_INTERNAL_H_
#define _LX_EXT4_INTERNAL_H_

#include <lx_ext4/lx_ext4.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Block session (Genode side, block.cc)
 */

struct lx_ext4_block_info
{
	unsigned long long block_count;
	unsigned long      block_size;
	int                writeable;
};

enum lx_ext4_block_op { LX_EXT4_BLOCK_READ, LX_EXT4_BLOCK_WRITE, LX_EXT4_BLOCK_SYNC };

void lx_ext4_block_info(struct lx_ext4_block_info *info);

/* queue an operation, 'tag' comes back in the callbacks below */
void lx_ext4_block_submit(enum lx_ext4_block_op op, unsigned long long block,
                          unsigned long count, void *tag);

/* submit queued operations, process completed ones (calls back) */
void lx_ext4_block_update(void);


/*
 * Block device (Linux side, lx_block.c), called back by lx_ext4_block_update
 */

void lx_ext4_block_write_content(void *tag, unsigned long offset,
                                 char *dst, unsigned long length);
void lx_ext4_block_read_content(void *tag, unsigned long offset,
                                char const *src, unsigned long length);
void lx_ext4_block_completed(void *tag, int success);

/* the block session signalled: let the block task process it */
void lx_ext4_block_signal(void);

/* register the disk of the Block session, its device number */
int lx_ext4_block_register(unsigned int *devt);


/*
 * Requests of the VFS plug-in (Linux side, lx_ext4.c)
 */

enum lx_ext4_op {
	LX_EXT4_OP_MOUNT, LX_EXT4_OP_STAT, LX_EXT4_OP_OPEN, LX_EXT4_OP_CLOSE,
	LX_EXT4_OP_READ, LX_EXT4_OP_WRITE, LX_EXT4_OP_TRUNCATE, LX_EXT4_OP_FSYNC,
	LX_EXT4_OP_READDIR, LX_EXT4_OP_MKDIR, LX_EXT4_OP_UNLINK, LX_EXT4_OP_RMDIR,
	LX_EXT4_OP_RENAME, LX_EXT4_OP_SYMLINK, LX_EXT4_OP_READLINK,
	LX_EXT4_OP_SYNC, LX_EXT4_OP_STATFS, LX_EXT4_OP_UNMOUNT,
};

struct lx_ext4_request
{
	enum lx_ext4_op op;

	char const         *path;
	char const         *path2;     /* rename target, symlink target */
	void               *file;      /* struct file of an open file */
	void               *buf;
	unsigned long       len;
	unsigned long long  offset;    /* file offset, directory index */
	int                 flags;     /* open flags, mount: writeable */
	unsigned            mode;

	struct lx_ext4_stat   *stat;
	struct lx_ext4_dirent *dirent;
	struct lx_ext4_statfs *statfs;

	long result;                   /* >= 0, or -errno */
	int  done;
};

/* the task that executes requests, ready after the kernel's start */
int  lx_ext4_task_ready(void);

/* hand a request to the task (the caller then runs the kernel until 'done') */
void lx_ext4_task_request(struct lx_ext4_request *request);

#ifdef __cplusplus
}
#endif

#endif /* _LX_EXT4_INTERNAL_H_ */
