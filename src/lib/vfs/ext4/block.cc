/*
 * \brief  lwext4 block device reading from a Block session
 * \author Ivan Loskutov
 * \date   2026-05-30
 *
 * Reads are synchronous: the plug-in waits for each job, as the block file
 * system of the Genode tree (os/src/lib/vfs/block_file_system.h) does.
 * Writes are refused, the file system is mounted read-only.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <block_session/connection.h>
#include <base/allocator_avl.h>
#include <base/log.h>

/* lwext4 includes */
extern "C" {
#include <ext4_config.h>
#include <ext4_blockdev.h>
#include <ext4_errno.h>
}

/* local includes */
#include "lwext4.h"

using namespace Genode;


namespace {

	struct Drive : private Block::Connection<>
	{
		Entrypoint &_ep;

		Info const info = Block::Connection<>::info();

		Io_signal_handler<Drive> _sigh { _ep, *this, &Drive::_handle_io };

		void _handle_io() { }

		struct Read_job : Job
		{
			char * const dst;
			bool         ok = false;

			Read_job(Read_job const &) = delete;
			Read_job &operator = (Read_job const &) = delete;

			Read_job(Drive &drive, char *dst,
			         Block::block_number_t nr, Block::block_count_t count)
			:
				Job(drive, Block::Operation { .type         = Block::Operation::Type::READ,
				                              .block_number = nr,
				                              .count        = count }),
				dst(dst)
			{ }
		};

		void _update_jobs()
		{
			struct Policy
			{
				void produce_write_content(Job &, off_t, char *, size_t) { }

				void consume_read_result(Job &job, off_t offset,
				                         char const *src, size_t length)
				{
					memcpy(static_cast<Read_job &>(job).dst + offset, src, length);
				}

				void completed(Job &job, bool success)
				{
					static_cast<Read_job &>(job).ok = success;
				}

			} policy;

			update_jobs(policy);
		}

		bool read(Block::block_number_t nr, Block::block_count_t count, char *dst)
		{
			Read_job job { *this, dst, nr, count };

			_update_jobs();
			while (!job.completed()) {
				_ep.wait_and_dispatch_one_io_signal();
				_update_jobs();
			}
			return job.ok;
		}

		Drive(Env &env, Allocator_avl &tx_alloc, char const *label)
		:
			Block::Connection<>(env, &tx_alloc, 128*1024, label),
			_ep(env.ep())
		{
			sigh(_sigh);
		}
	};

	struct Device
	{
		Allocator_avl tx_alloc;
		Drive         drive;
		char * const  buf;

		ext4_blockdev_iface iface { };
		ext4_blockdev       bdev  { };

		Device(Device const &) = delete;
		Device &operator = (Device const &) = delete;

		Device(Env &env, Allocator &alloc, char const *label)
		:
			tx_alloc(&alloc), drive(env, tx_alloc, label),
			buf((char *)alloc.alloc(drive.info.block_size))
		{ }
	};

	/* no object with a constructor: the VFS server runs no static constructors */
	Device *_device = nullptr;
}


extern "C" {

	static int bd_open(ext4_blockdev *) { return EOK; }

	static int bd_bread(ext4_blockdev *, void *buf, uint64_t nr, uint32_t count)
	{
		/*
		 * lwext4 asks for the aligned middle of a byte range even if it is
		 * empty, e.g., for the 1-KiB superblock inside a 4-KiB block
		 */
		if (!count)
			return EOK;

		if (_device->drive.read(nr, count, (char *)buf))
			return EOK;

		error("lwext4: read of ", count, " blocks at block ", nr, " failed");
		return EIO;
	}

	static int bd_bwrite(ext4_blockdev *, void const *, uint64_t, uint32_t)
	{
		return EIO;
	}

	static int bd_close(ext4_blockdev *) { return EOK; }
}


ext4_blockdev *Lwext4::block_device(Env &env, Allocator &alloc, char const *label)
{
	if (_device) {
		error("lwext4: only one file system per component");
		return nullptr;
	}

	try { _device = new (alloc) Device(env, alloc, label); }
	catch (...) {
		error("lwext4: Block session '", label, "' not available");
		return nullptr;
	}

	Device         &d    = *_device;
	uint32_t const  size = (uint32_t)d.drive.info.block_size;

	d.iface.open     = bd_open;
	d.iface.bread    = bd_bread;
	d.iface.bwrite   = bd_bwrite;
	d.iface.close    = bd_close;
	d.iface.ph_bsize = size;
	d.iface.ph_bcnt  = d.drive.info.block_count;
	d.iface.ph_bbuf  = (uint8_t *)d.buf;

	d.bdev.bdif      = &d.iface;
	d.bdev.part_size = (uint64_t)size * d.drive.info.block_count;

	return &d.bdev;
}
