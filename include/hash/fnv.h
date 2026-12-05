/*
 * \brief  FNV-1a hash
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * The 32-bit FNV-1a of Fowler, Noll and Vo, for hash tables, nothing
 * cryptographic. Free of library code, so that a trace policy can use it.
 * Host test: src/test/hash.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__HASH__FNV_H_
#define _INCLUDE__HASH__FNV_H_

#include <base/stdint.h>

namespace Hash {

	inline Genode::uint32_t fnv1a_32(void const *data, Genode::size_t len)
	{
		unsigned char const *p = (unsigned char const *)data;

		Genode::uint32_t hash = 2166136261u;
		for (Genode::size_t i = 0; i < len; i++)
			hash = (hash ^ p[i]) * 16777619u;
		return hash;
	}
}

#endif /* _INCLUDE__HASH__FNV_H_ */
