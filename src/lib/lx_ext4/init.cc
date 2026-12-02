/*
 * \brief  Genode side of the ext4 port: kernel start and the C interface
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * The kernel runs on the entrypoint of the component that uses the library
 * (lx_kit's cooperative scheduler). A call of the C interface hands its
 * request to the Linux task 'lx_ext4' and executes the kernel until the
 * request is done; meanwhile the entrypoint dispatches I/O signals, the
 * Block session's completions among them.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <lx_kit/env.h>
#include <util/reconstructible.h>
#include <lx_emul/init.h>

#include "lx_ext4_internal.h"

using namespace Genode;

void lx_ext4_block_construct(Genode::Env &, char const *label);
bool lx_ext4_block_poll();

/* dummies.c: the RAM the page cache may fill, for the limits of writeback */
extern "C" void lx_ext4_memory(unsigned long bytes);

namespace {

	struct Main
	{
		Env &env;

		Io_signal_handler<Main> schedule_handler { env.ep(), *this, &Main::handle_schedule };

		void handle_schedule() { Lx_kit::env().scheduler.execute(); }

		Main(Env &env) : env(env) { }
	};

	/*
	 * Execute the kernel until the request is done. Before waiting for a
	 * signal, completions that are already there are processed: the Block
	 * session's signal for one may have been merged with an earlier one.
	 */
	long run(lx_ext4_request &request)
	{
		request.done = 0;
		lx_ext4_task_request(&request);
		unsigned polls = 0;
		for (;;) {
			Lx_kit::env().scheduler.execute();
			if (request.done)
				break;
			if (polls < 2 && lx_ext4_block_poll()) {
				polls++;
				continue;
			}
			polls = 0;
			Lx_kit::env().env.ep().wait_and_dispatch_one_io_signal();
		}
		return request.result;
	}

	lx_ext4_request request(lx_ext4_op op)
	{
		lx_ext4_request r { };
		r.op = op;
		return r;
	}
}


extern "C" int lx_ext4_init(void *genode_env, char const *block_label)
{
	Env &env = *static_cast<Env *>(genode_env);
	static Main main { env };

	lx_ext4_memory(env.pd().stats().ram.avail().value);

	Lx_kit::initialize(env, main.schedule_handler);
	lx_ext4_block_construct(env, block_label);

	lx_emul_start_kernel(nullptr);
	lx_emul_execute_kernel_until([] (void *) {
		return lx_ext4_task_ready() != 0 ? 1 : 0; }, nullptr);

	return lx_ext4_task_ready() > 0 ? 0 : -1;
}


extern "C" int lx_ext4_mount(int writeable)
{
	lx_ext4_request r = request(LX_EXT4_OP_MOUNT);
	r.flags = writeable;
	return (int)run(r);
}


extern "C" int lx_ext4_unmount(void)
{
	lx_ext4_request r = request(LX_EXT4_OP_UNMOUNT);
	return (int)run(r);
}


extern "C" int lx_ext4_stat(char const *path, struct lx_ext4_stat *stat)
{
	lx_ext4_request r = request(LX_EXT4_OP_STAT);
	r.path = path;
	r.stat = stat;
	return (int)run(r);
}


extern "C" int lx_ext4_fstat(void *file, struct lx_ext4_stat *stat)
{
	lx_ext4_request r = request(LX_EXT4_OP_STAT);
	r.file = file;
	r.stat = stat;
	return (int)run(r);
}


extern "C" int lx_ext4_statfs(struct lx_ext4_statfs *statfs)
{
	lx_ext4_request r = request(LX_EXT4_OP_STATFS);
	r.statfs = statfs;
	return (int)run(r);
}


extern "C" int lx_ext4_open(char const *path, int flags, unsigned mode, void **file)
{
	lx_ext4_request r = request(LX_EXT4_OP_OPEN);
	r.path  = path;
	r.flags = flags;
	r.mode  = mode;
	r.buf   = file;
	return (int)run(r);
}


extern "C" int lx_ext4_close(void *file)
{
	lx_ext4_request r = request(LX_EXT4_OP_CLOSE);
	r.file = file;
	return (int)run(r);
}


extern "C" long lx_ext4_read(void *file, void *buf, unsigned long len, unsigned long long offset)
{
	lx_ext4_request r = request(LX_EXT4_OP_READ);
	r.file   = file;
	r.buf    = buf;
	r.len    = len;
	r.offset = offset;
	return run(r);
}


extern "C" long lx_ext4_write(void *file, void const *buf, unsigned long len, unsigned long long offset)
{
	lx_ext4_request r = request(LX_EXT4_OP_WRITE);
	r.file   = file;
	r.buf    = const_cast<void *>(buf);
	r.len    = len;
	r.offset = offset;
	return run(r);
}


extern "C" int lx_ext4_truncate(void *file, unsigned long long size)
{
	lx_ext4_request r = request(LX_EXT4_OP_TRUNCATE);
	r.file   = file;
	r.offset = size;
	return (int)run(r);
}


extern "C" int lx_ext4_fsync(void *file)
{
	lx_ext4_request r = request(LX_EXT4_OP_FSYNC);
	r.file = file;
	return (int)run(r);
}


extern "C" int lx_ext4_readdir(void *dir, unsigned long long index, struct lx_ext4_dirent *dirent)
{
	lx_ext4_request r = request(LX_EXT4_OP_READDIR);
	r.file   = dir;
	r.offset = index;
	r.dirent = dirent;
	return (int)run(r);
}


static int path_op(lx_ext4_op op, char const *path, char const *path2, unsigned mode)
{
	lx_ext4_request r = request(op);
	r.path  = path;
	r.path2 = path2;
	r.mode  = mode;
	return (int)run(r);
}


extern "C" int lx_ext4_mkdir(char const *path, unsigned mode) {
	return path_op(LX_EXT4_OP_MKDIR, path, nullptr, mode); }

extern "C" int lx_ext4_unlink(char const *path) {
	return path_op(LX_EXT4_OP_UNLINK, path, nullptr, 0); }

extern "C" int lx_ext4_rmdir(char const *path) {
	return path_op(LX_EXT4_OP_RMDIR, path, nullptr, 0); }

extern "C" int lx_ext4_rename(char const *from, char const *to) {
	return path_op(LX_EXT4_OP_RENAME, from, to, 0); }

extern "C" int lx_ext4_symlink(char const *target, char const *path) {
	return path_op(LX_EXT4_OP_SYMLINK, path, target, 0); }


extern "C" long lx_ext4_readlink(char const *path, char *buf, unsigned long len)
{
	lx_ext4_request r = request(LX_EXT4_OP_READLINK);
	r.path = path;
	r.buf  = buf;
	r.len  = len;
	return run(r);
}


extern "C" int lx_ext4_sync(void)
{
	lx_ext4_request r = request(LX_EXT4_OP_SYNC);
	return (int)run(r);
}
