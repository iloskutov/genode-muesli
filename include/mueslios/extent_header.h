/*
 * \brief  Extent header of Müesli's reservation file in Android's userdata
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * The pinned f2fs file only reserves blocks; Müesli reaches them as raw
 * extents of 'userdata'. The file
 * describes itself: its first 2 MiB (one f2fs section, the header area)
 * hold the header, the rest is Müesli's device. Block 0 of the file,
 * little endian:
 *
 *    0  16  magic "MUESLI-EXTENTS" + 2 NUL
 *   16   4  version, 1
 *   20   4  block size, 4096
 *   24   8  generation
 *   32   8  block of this header on userdata
 *   40   4  number of extents
 *   44   4  blocks of the header area, 512
 *   48   8  blocks of the file
 *   56   4  CRC32C of the extent list
 *   60   4  CRC32C of bytes 0..59
 *   64      zero up to the end of the block
 *
 * From block 1 on the extents in file order, 16 bytes each: start block
 * on userdata, length in blocks. All in blocks of 4096 bytes.
 *
 * A header counts only if all checks pass: both checksums; the first
 * extent starts at the header's own block and covers the header area;
 * every extent is non-empty and lies inside userdata; extents do not
 * overlap; their lengths add up to the blocks of the file, which is
 * larger than the header area.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__EXTENT_HEADER_H_
#define _INCLUDE__MUESLIOS__EXTENT_HEADER_H_

#include <base/stdint.h>
#include <util/string.h>

/* MüesliOS includes */
#include <mueslios/crc.h>

namespace Mueslios::Extent_header {

	using Genode::uint8_t;
	using Genode::uint32_t;
	using Genode::uint64_t;
	using Genode::size_t;

	enum : size_t {
		BLOCK_SIZE   = 4096,
		AREA_BLOCKS  = 512,                 /* 2 MiB */
		EXTENT_SIZE  = 16,
		MAX_EXTENTS  = (AREA_BLOCKS - 1)*BLOCK_SIZE/EXTENT_SIZE,
		VERSION      = 1,
	};

	static constexpr char const MAGIC[16] = "MUESLI-EXTENTS\0";

	struct Header
	{
		uint64_t generation;
		uint64_t self;          /* block of the header on userdata */
		uint64_t file_blocks;
		uint32_t count;         /* extents */
		uint32_t list_crc;
	};

	struct Extent
	{
		uint64_t start;         /* block on userdata */
		uint64_t length;        /* blocks */
	};

	static inline uint32_t le32(uint8_t const *p)
	{
		return uint32_t(p[0]) | uint32_t(p[1]) << 8
		     | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
	}

	static inline uint64_t le64(uint8_t const *p)
	{
		return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32;
	}

	using Crc::crc32c;

	/**
	 * Header of 'block' (BLOCK_SIZE bytes), if its fixed fields and its
	 * own checksum are right
	 */
	static inline bool header_from_block(uint8_t const *block, Header &h)
	{
		if (Genode::memcmp(block, MAGIC, sizeof(MAGIC)) != 0)
			return false;

		if (crc32c(block, 60) != le32(block + 60))
			return false;

		if (le32(block + 16) != VERSION || le32(block + 20) != BLOCK_SIZE
		 || le32(block + 44) != AREA_BLOCKS)
			return false;

		h = Header { .generation  = le64(block + 24),
		             .self        = le64(block + 32),
		             .file_blocks = le64(block + 48),
		             .count       = le32(block + 40),
		             .list_crc    = le32(block + 56) };

		return h.count >= 1 && h.count <= MAX_EXTENTS;
	}

	/**
	 * Blocks of the extent list that follow the header block
	 */
	static inline size_t list_blocks(Header const &h)
	{
		return (h.count*EXTENT_SIZE + BLOCK_SIZE - 1)/BLOCK_SIZE;
	}

	static inline Extent extent_from_list(uint8_t const *list, size_t i)
	{
		return { .start  = le64(list + i*EXTENT_SIZE),
		         .length = le64(list + i*EXTENT_SIZE + 8) };
	}

	/**
	 * Reason why the extent list of 'h' is not valid, nullptr if it is
	 *
	 * \param list            the 'count' extents as read after the header
	 * \param device_blocks   size of userdata
	 * \param order           scratch of 'count' entries
	 */
	static inline char const *check_list(Header const &h, uint8_t const *list,
	                                     uint64_t device_blocks, uint32_t *order)
	{
		if (crc32c(list, h.count*EXTENT_SIZE) != h.list_crc)
			return "extent list checksum";

		Extent const first = extent_from_list(list, 0);
		if (first.start != h.self || first.length < AREA_BLOCKS)
			return "first extent is not the header area";

		uint64_t sum = 0;
		for (uint32_t i = 0; i < h.count; i++) {
			Extent const e = extent_from_list(list, i);
			if (e.length == 0)
				return "empty extent";
			if (e.start >= device_blocks || e.length > device_blocks - e.start)
				return "extent outside the device";
			sum += e.length;
			order[i] = i;
		}

		if (sum != h.file_blocks || h.file_blocks <= AREA_BLOCKS)
			return "extents do not add up to the file";

		/* shell sort of the indices by start, then neighbours must not overlap */
		auto start = [&] (uint32_t i) { return extent_from_list(list, i).start; };
		for (uint32_t gap = h.count/2; gap > 0; gap /= 2)
			for (uint32_t i = gap; i < h.count; i++) {
				uint32_t const v = order[i];
				uint32_t j = i;
				for (; j >= gap && start(order[j - gap]) > start(v); j -= gap)
					order[j] = order[j - gap];
				order[j] = v;
			}

		for (uint32_t i = 1; i < h.count; i++) {
			Extent const prev = extent_from_list(list, order[i - 1]);
			if (prev.start + prev.length > start(order[i]))
				return "extents overlap";
		}
		return nullptr;
	}
}

#endif /* _INCLUDE__MUESLIOS__EXTENT_HEADER_H_ */
