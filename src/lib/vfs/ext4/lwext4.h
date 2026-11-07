/*
 * \brief  Genode back end of lwext4: block device and C-library heap
 * \author Ivan Loskutov
 * \date   2026-05-30
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _LWEXT4_H_
#define _LWEXT4_H_

/* Genode includes */
#include <base/env.h>
#include <base/allocator.h>

struct ext4_blockdev;

namespace Lwext4 {

	using namespace Genode;

	/**
	 * Allocator behind lwext4's malloc and free
	 */
	void libc_alloc(Allocator &);

	/**
	 * Open the Block session and return the lwext4 device reading from it
	 *
	 * There is one device per component. Returns nullptr if the session
	 * cannot be opened or a device exists already.
	 */
	ext4_blockdev *block_device(Env &, Allocator &, char const *label);
}

#endif /* _LWEXT4_H_ */
