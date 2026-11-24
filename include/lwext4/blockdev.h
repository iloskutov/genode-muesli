/*
 * \brief  lwext4 (port lwext4) in a Genode component: memory, block device
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * The library keeps one block device per component. What it reads and
 * writes is decided by the component: it hands in a 'Device', and nothing
 * reaches the storage that the device's 'write' does not send.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__LWEXT4__BLOCKDEV_H_
#define _INCLUDE__LWEXT4__BLOCKDEV_H_

#include <base/allocator.h>
#include <util/interface.h>

/* the lwext4 C type */
struct ext4_blockdev;

namespace Lwext4 {

	using namespace Genode;

	struct Device;

	/**
	 * Allocator behind lwext4's allocations, to be set before any other
	 * call into the library
	 */
	void heap(Allocator &);

	/**
	 * The block device of lwext4, backed by 'device'
	 *
	 * The device must outlive every use of the returned object. A second
	 * call replaces the device (the file system must be unmounted).
	 */
	ext4_blockdev &blockdev(Device &device);

	/**
	 * Name of an lwext4 result code, for log messages
	 */
	char const *result_name(int);
}


struct Lwext4::Device : Interface
{
	virtual size_t   block_size()  const = 0;
	virtual uint64_t block_count() const = 0;

	/**
	 * \return false if the blocks could not be read
	 */
	virtual bool read(uint64_t nr, size_t count, char *dst) = 0;

	/**
	 * \return false if the blocks were not written (also: writing is not
	 *         permitted)
	 */
	virtual bool write(uint64_t nr, size_t count, char const *src) = 0;
};

#endif /* _INCLUDE__LWEXT4__BLOCKDEV_H_ */
