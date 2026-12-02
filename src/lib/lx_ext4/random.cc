/*
 * \brief  Random numbers of the ext4 port (lx_emul/random.h)
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * ext4 and jbd2 use random numbers for inode generations, allocation goals
 * and the hash seeds of new directories, nothing cryptographic. A splitmix64
 * sequence suffices; it is seeded from the address of a heap object, which
 * differs between runs. lx_emul's jitterentropy reads the cycle counter,
 * which a process on Linux must not.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/fixed_stdint.h>
#include <util/string.h>
#include <lx_emul/random.h>

using namespace Genode;

static uint64_t _state;

static uint64_t _next()
{
	if (!_state) {
		static int anchor;
		_state = (uint64_t)(addr_t)&anchor ^ 0x9e3779b97f4a7c15ULL;
	}
	uint64_t z = (_state += 0x9e3779b97f4a7c15ULL);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}


void lx_emul_random_gen_bytes(void *dst, unsigned long nr_of_bytes)
{
	char *d = (char *)dst;
	while (nr_of_bytes) {
		uint64_t const v = _next();
		unsigned long const n = nr_of_bytes < sizeof(v) ? nr_of_bytes : sizeof(v);
		memcpy(d, &v, n);
		d += n;
		nr_of_bytes -= n;
	}
}


genode_uint32_t lx_emul_random_gen_u32() { return (genode_uint32_t)_next(); }
genode_uint64_t lx_emul_random_gen_u64() { return _next(); }
