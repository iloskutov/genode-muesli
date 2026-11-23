/*
 * \brief  CRC-32 and CRC-32C, for checksums of on-disk metadata and tests
 * \author Ivan Loskutov
 * \date   2026-11-23
 *
 * Header-only and free of Genode and libc includes, so the same code runs
 * in components, VFS plug-ins and host tests. The tables are computed at
 * compile time: no static constructor runs (the VFS server runs none).
 *
 * Both are the reflected forms with a table per byte. 'update' is the bare
 * register without the inversions, for formats that use their own seed
 * (f2fs: the seed F2FS_SUPER_MAGIC, no final inversion).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__CRC_H_
#define _INCLUDE__MUESLIOS__CRC_H_

namespace Mueslios::Crc {

	using u8  = unsigned char;
	using u32 = unsigned int;

	struct Table
	{
		u32 v[256] { };

		constexpr Table(u32 const poly)
		{
			for (u32 i = 0; i < 256; i++) {
				u32 c = i;
				for (unsigned k = 0; k < 8; k++)
					c = (c >> 1) ^ (poly & (0u - (c & 1)));
				v[i] = c;
			}
		}
	};

	inline constexpr Table CRC32  { 0xedb88320u };   /* IEEE 802.3 */
	inline constexpr Table CRC32C { 0x82f63b78u };   /* Castagnoli */

	/**
	 * Feed 'len' bytes to the register 'reg', without the inversions
	 */
	inline u32 update(Table const &table, u32 reg, void const *data,
	                  unsigned long len)
	{
		u8 const *p = (u8 const *)data;
		for (unsigned long i = 0; i < len; i++)
			reg = (reg >> 8) ^ table.v[(reg ^ p[i]) & 0xff];
		return reg;
	}

	/**
	 * CRC-32 as zlib's crc32(): crc32("123456789") = 0xcbf43926
	 *
	 * \param crc  the result of the data before, to continue it
	 */
	inline u32 crc32(void const *data, unsigned long len, u32 crc = 0)
	{
		return ~update(CRC32, ~crc, data, len);
	}

	/**
	 * CRC-32C as Linux's crc32c() with the usual pre- and post-inversion:
	 * crc32c("123456789") = 0xe3069283
	 *
	 * \param crc  the result of the data before, to continue it
	 */
	inline u32 crc32c(void const *data, unsigned long len, u32 crc = 0)
	{
		return ~update(CRC32C, ~crc, data, len);
	}
}

#endif /* _INCLUDE__MUESLIOS__CRC_H_ */
