/*
 * \brief  SHA-256 of HACL* (library 'hacl'), for checksums of on-disk metadata
 * \author Ivan Loskutov
 * \date   2026-10-27
 *
 * The streaming SHA-256 of HACL*, whose code is formally verified, with its
 * state in the object: no allocation. Free of Genode and libc includes, so
 * the same code runs in components and in host tests (which link HACL*'s
 * Hacl_Hash_SHA2.c themselves).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__SHA256_H_
#define _INCLUDE__MUESLIOS__SHA256_H_

#include <hacl/hacl.h>

namespace Mueslios { struct Sha256; }


struct Mueslios::Sha256
{
	enum { DIGEST_SIZE = 32 };

	using u8 = unsigned char;

	unsigned _block_state[8] { };
	u8       _buf[64]        { };

	Hacl_Streaming_MD_state_32 _state { };

	/*
	 * The state points into the object: set anew before each use, so that
	 * a copy of the object works on its own arrays
	 */
	Hacl_Streaming_MD_state_32 &_hacl()
	{
		_state.block_state = _block_state;
		_state.buf         = _buf;
		return _state;
	}

	Sha256() { Hacl_Hash_SHA2_reset_256(&_hacl()); }

	void update(void const *data, unsigned long len)
	{
		u8 *p = (u8 *)data;   /* HACL* only reads it */
		while (len) {
			unsigned const n = len > (1u << 30) ? (1u << 30) : unsigned(len);
			Hacl_Hash_SHA2_update_256(&_hacl(), p, n);
			p += n; len -= n;
		}
	}

	void finish(u8 (&digest)[DIGEST_SIZE])
	{
		Hacl_Hash_SHA2_digest_256(&_hacl(), digest);
	}
};

#endif /* _INCLUDE__MUESLIOS__SHA256_H_ */
