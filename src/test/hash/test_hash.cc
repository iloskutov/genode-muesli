/*
 * \brief  Host test of the hash functions of include/hash
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * The values of FNV-1a are those of the FNV reference (draft-eastlake-fnv)
 * and of a Python implementation, independent of the code under test.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <cstdio>
#include <cstring>
#include <hash/fnv.h>

static unsigned checks, failures;

static void check(bool ok, char const *what)
{
	checks++;
	if (!ok) { failures++; printf("FAILED: %s\n", what); }
}

int main()
{
	auto fnv = [] (char const *s) { return Hash::fnv1a_32(s, strlen(s)); };

	check(fnv("")          == 0x811c9dc5u, "fnv1a_32 of the empty string");
	check(fnv("a")         == 0xe40c292cu, "fnv1a_32 of \"a\"");
	check(fnv("foobar")    == 0xbf9cf968u, "fnv1a_32 of \"foobar\"");
	check(fnv("Rpc_alloc") == 0x79ad81d2u, "fnv1a_32 of \"Rpc_alloc\"");

	/* bytes above 127 count as unsigned */
	unsigned char all[12];
	for (unsigned i = 0; i < 12; i++) all[i] = (unsigned char)i;
	check(Hash::fnv1a_32(all, 12) == 0x4a509959u, "fnv1a_32 of bytes 0..11");

	char high[] = { (char)0xff, 0 };
	check(Hash::fnv1a_32(high, 1) == 0x7a0b824eu,
	      "fnv1a_32 of byte 0xff");

	printf("test_hash.cc: %u checks, %u failures\n", checks, failures);
	return failures ? 1 : 0;
}
