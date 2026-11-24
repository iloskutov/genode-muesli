/*
 * \brief  lwext4 block device on a file of the VFS ('Mueslios::Sync_file')
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * The file is typically the one of the VFS plug-in 'block' for a Block
 * session. What makes the device fit a journalling file system:
 *
 * - Nothing is written unless 'writeable(true)' was called: a read-only
 *   mount cannot write even if the file would let it.
 *
 * - The file is synced (Block SYNC: FLUSH on VirtIO, SYNCHRONIZE CACHE on
 *   UFS) where the order of lwext4's writes matters: before and after each
 *   commit block and journal superblock ('write_order.h'), and by
 *   'flush_pending' at the end of an operation. The power-cut test
 *   src/lib/lwext4/test shows that this keeps the volume consistent and
 *   every finished operation, while writing without flushes does not.
 *
 * lwext4 sees blocks of 512 bytes, which divide every ext4 block size; the
 * VFS plug-in 'block' maps them to the blocks of its session.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__LWEXT4__FILE_DEVICE_H_
#define _INCLUDE__LWEXT4__FILE_DEVICE_H_

#include <lwext4/blockdev.h>
#include <lwext4/write_order.h>
#include <mueslios/sync_file.h>

namespace Lwext4 { class File_device; }


class Lwext4::File_device : public Device
{
	public:

		enum { BLOCK_SIZE = 512 };

	private:

		Mueslios::Sync_file &_file;

		uint64_t const _size;
		bool     const _file_writeable;

		bool _writeable = false;

		Write_order _order { };

	public:

		/**
		 * \param size       size of the file in bytes
		 * \param writeable  whether the file was opened writeable
		 */
		File_device(Mueslios::Sync_file &file, uint64_t size, bool writeable)
		:
			_file(file), _size(size), _file_writeable(writeable)
		{ }

		/**
		 * Permit writes (only if the file is writeable)
		 */
		void writeable(bool on) { _writeable = on && _file_writeable; }

		bool writeable() const { return _writeable; }

		/**
		 * Make everything written so far durable
		 */
		bool sync()
		{
			if (!_writeable) return true;
			_file.sync();
			_order.flushed();
			return true;
		}

		/**
		 * Flush what was written since the last flush (end of an operation)
		 */
		bool flush_pending()
		{
			return _order.flush_pending([&] { return sync(); });
		}


		/**********************
		 ** Device interface **
		 **********************/

		size_t   block_size()  const override { return BLOCK_SIZE; }
		uint64_t block_count() const override { return _size / BLOCK_SIZE; }

		bool read(uint64_t nr, size_t count, char *dst) override
		{
			return _file.read(nr*BLOCK_SIZE, { dst, count*BLOCK_SIZE });
		}

		bool write(uint64_t nr, size_t count, char const *src) override
		{
			if (!_writeable) return false;

			return _order.write(nr, count, src, BLOCK_SIZE,
				[&] (uint64_t n, size_t c, char const *s) {
					return _file.write(n*BLOCK_SIZE, { s, c*BLOCK_SIZE }); },
				[&] { return sync(); });
		}
};

#endif /* _INCLUDE__LWEXT4__FILE_DEVICE_H_ */
