/*
 * \brief  The functions of HACL* that MüesliOS uses
 * \author Ivan Loskutov
 * \date   2026-11-14
 *
 * HACL* (https://github.com/hacl-star/hacl-star) is a formally verified
 * cryptographic library: memory safety, functional correctness, and secret
 * independence of its C code are proven. The library 'hacl' builds the parts
 * declared here from the port 'hacl'. The declarations are HACL*'s, with the
 * types spelled without <stdint.h>, so that the header also serves host
 * tests; 'src/lib/hacl/check.c' checks them against HACL*'s headers.
 *
 * Bignums are arrays of 32-bit limbs, the least significant first.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _HACL__HACL_H_
#define _HACL__HACL_H_

#ifdef __cplusplus
extern "C" {
#define HACL_BOOL bool
#else
#define HACL_BOOL _Bool
#endif

/**
 * MD5 of 'input_len' bytes at 'input' into the 16 bytes at 'output'
 */
void Hacl_Hash_MD5_hash(unsigned char *output, unsigned char *input, unsigned input_len);

/**
 * SHA-256 of 'input_len' bytes at 'input' into the 32 bytes at 'output'
 */
void Hacl_Hash_SHA2_hash_256(unsigned char *output, unsigned char *input, unsigned input_len);

/*
 * The streaming SHA-256 without allocation: the caller provides the state,
 * 'block_state' pointing to 8 words and 'buf' to 64 bytes of its own (HACL*'s
 * Hacl_Hash_SHA2_malloc_256 would allocate them)
 */
#ifndef internal_Hacl_Streaming_Types_H
typedef struct Hacl_Streaming_MD_state_32_s
{
	unsigned           *block_state;
	unsigned char      *buf;
	unsigned long long  total_len;
} Hacl_Streaming_MD_state_32;
#endif

/**
 * Start a hash in 'state'
 */
void Hacl_Hash_SHA2_reset_256(Hacl_Streaming_MD_state_32 *state);

/**
 * Feed 'input_len' bytes, returns 0 or, beyond 2^61 bytes in all, an error
 */
unsigned char Hacl_Hash_SHA2_update_256(Hacl_Streaming_MD_state_32 *state,
                                        unsigned char *input, unsigned input_len);

/**
 * The digest of the bytes so far into the 32 bytes at 'output' ('state' stays
 * usable)
 */
void Hacl_Hash_SHA2_digest_256(Hacl_Streaming_MD_state_32 *state, unsigned char *output);

/**
 * res = a^b mod n, not constant-time in 'b' (for public exponents)
 *
 * 'n', 'a', and 'res' have 'len' limbs, 'b' has at most 'bBits' significant
 * bits. Returns false, with 'res' zero, unless n is odd, 1 < n, b < 2^bBits,
 * and a < n.
 */
HACL_BOOL Hacl_Bignum32_mod_exp_vartime(unsigned len, unsigned *n, unsigned *a,
                                        unsigned bBits, unsigned *b, unsigned *res);

#undef HACL_BOOL

#ifdef __cplusplus
}
#endif

#endif /* _HACL__HACL_H_ */
