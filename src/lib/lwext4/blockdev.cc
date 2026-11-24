/*
 * \brief  lwext4 block device on a 'Lwext4::Device'
 * \author Ivan Loskutov
 * \date   2026-10-01
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <lwext4/blockdev.h>

extern "C" {
#include <ext4_config.h>
#include <ext4_blockdev.h>
#include <ext4_errno.h>
}

namespace {

	Lwext4::Device *_device;

	/* lwext4 reads and writes parts of a block through this buffer */
	Genode::uint8_t _block_buffer[4096];

	struct ext4_blockdev_iface _iface { };
	struct ext4_blockdev       _bdev  { };
}


extern "C" {

	static int bd_open (struct ext4_blockdev *) { return _device ? EOK : EIO; }
	static int bd_close(struct ext4_blockdev *) { return EOK; }

	static int bd_bread(struct ext4_blockdev *, void *buf, uint64_t nr, uint32_t count)
	{
		if (!_device) return EIO;
		if (!count)   return EOK;
		return _device->read(nr, count, (char *)buf) ? EOK : EIO;
	}

	static int bd_bwrite(struct ext4_blockdev *, const void *buf, uint64_t nr, uint32_t count)
	{
		if (!_device) return EIO;
		if (!count)   return EOK;
		return _device->write(nr, count, (char const *)buf) ? EOK : EIO;
	}
}


ext4_blockdev &Lwext4::blockdev(Device &device)
{
	_device = &device;

	_iface = { };
	_iface.open     = bd_open;
	_iface.bread    = bd_bread;
	_iface.bwrite   = bd_bwrite;
	_iface.close    = bd_close;
	_iface.ph_bsize = (uint32_t)device.block_size();
	_iface.ph_bcnt  = device.block_count();
	_iface.ph_bbuf  = _block_buffer;

	_bdev = { };
	_bdev.bdif        = &_iface;
	_bdev.part_offset = 0;
	_bdev.part_size   = device.block_size() * device.block_count();

	return _bdev;
}


char const *Lwext4::result_name(int r)
{
	switch (r) {
	case EOK:       return "ok";
	case EPERM:     return "EPERM";
	case ENOENT:    return "ENOENT: no such entry";
	case EIO:       return "EIO: block request failed";
	case ENXIO:     return "ENXIO: outside the device";
	case ENOMEM:    return "ENOMEM: out of memory";
	case EEXIST:    return "EEXIST";
	case ENODEV:    return "ENODEV";
	case ENOTDIR:   return "ENOTDIR";
	case EISDIR:    return "EISDIR";
	case EINVAL:    return "EINVAL";
	case EFBIG:     return "EFBIG";
	case ENOSPC:    return "ENOSPC: file system full";
	case EROFS:     return "EROFS: read-only";
	case EMLINK:    return "EMLINK";
	case ERANGE:    return "ERANGE";
	case ENOTEMPTY: return "ENOTEMPTY";
	case ENODATA:   return "ENODATA";
	case ENOTSUP:   return "ENOTSUP: no ext2/3/4 file system, or one with features lwext4 lacks";
	}
	return "error";
}
