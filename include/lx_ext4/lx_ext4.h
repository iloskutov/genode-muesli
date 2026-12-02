/*
 * \brief  C interface of the ext4 port (Linux's ext4 as library)
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * Every function runs the kernel until its operation is done and returns
 * the result: >= 0, or a negative errno value of Linux. Paths are relative
 * to the volume's top ("/" is its root directory).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__LX_EXT4__LX_EXT4_H_
#define _INCLUDE__LX_EXT4__LX_EXT4_H_

#ifdef __cplusplus
extern "C" {
#endif

struct lx_ext4_stat
{
	unsigned long long size;
	unsigned long long inode;
	unsigned long long blocks;    /* 512-byte units */
	long long          mtime;     /* seconds */
	unsigned           mode;      /* S_IF* and permission bits */
	unsigned           nlink;
};

struct lx_ext4_dirent
{
	unsigned long long inode;
	unsigned           type;      /* DT_* of Linux */
	char               name[256];
};

struct lx_ext4_statfs
{
	unsigned long long block_size;
	unsigned long long blocks;
	unsigned long long blocks_free;
	unsigned long long blocks_avail;
};

/* open flags (the values of Linux) */
enum {
	LX_EXT4_O_RDONLY = 00, LX_EXT4_O_WRONLY = 01, LX_EXT4_O_RDWR = 02,
	LX_EXT4_O_CREAT = 0100, LX_EXT4_O_EXCL = 0200, LX_EXT4_O_TRUNC = 01000,
	LX_EXT4_O_DIRECTORY = 040000,
};

/*
 * Start the kernel on the component's Block session
 *
 * \param genode_env   the component's Genode::Env
 * \param block_label  label of the Block session
 */
int  lx_ext4_init(void *genode_env, char const *block_label);

int  lx_ext4_mount(int writeable);
int  lx_ext4_unmount(void);

int  lx_ext4_stat(char const *path, struct lx_ext4_stat *stat);
int  lx_ext4_statfs(struct lx_ext4_statfs *statfs);

/* an open file or directory: 'file' is valid if the result is 0 */
int  lx_ext4_open(char const *path, int flags, unsigned mode, void **file);
int  lx_ext4_close(void *file);

long lx_ext4_read (void *file, void *buf, unsigned long len, unsigned long long offset);
long lx_ext4_write(void *file, void const *buf, unsigned long len, unsigned long long offset);
int  lx_ext4_truncate(void *file, unsigned long long size);
int  lx_ext4_fsync(void *file);
int  lx_ext4_fstat(void *file, struct lx_ext4_stat *stat);

/* entry 'index' of an open directory without "." and "..", 0 if none left (1 if found) */
int  lx_ext4_readdir(void *dir, unsigned long long index, struct lx_ext4_dirent *dirent);

int  lx_ext4_mkdir(char const *path, unsigned mode);
int  lx_ext4_unlink(char const *path);
int  lx_ext4_rmdir(char const *path);
int  lx_ext4_rename(char const *from, char const *to);
int  lx_ext4_symlink(char const *target, char const *path);
long lx_ext4_readlink(char const *path, char *buf, unsigned long len);

/* write back everything, commit the journal, flush the device */
int  lx_ext4_sync(void);

#ifdef __cplusplus
}
#endif

#endif /* _INCLUDE__LX_EXT4__LX_EXT4_H_ */
