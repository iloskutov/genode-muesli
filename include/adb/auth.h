/*
 * \brief  adb authentication: the host's RSA keys and signatures
 * \author Ivan Loskutov
 * \date   2026-11-12
 *
 * The device answers the host's CNXN with AUTH(TOKEN) and 20 random bytes.
 * The host signs them with its private key, AUTH(SIGNATURE), which the
 * device checks against the public keys it trusts. If none fits, the host
 * offers its public key, AUTH(RSAPUBLICKEY): the text "<base64> user@host",
 * which the user may allow.
 *
 * The public key is adb's binary format (AOSP 'android_pubkey.c'), 524
 * bytes, little endian: words of the modulus (64), n0inv = -1/n[0] mod 2^32,
 * the modulus, R^2 mod n (R = 2^2048), the exponent. A signature is RSA
 * PKCS#1 v1.5 of the token as the digest of SHA-1: s^e mod n computed by
 * HACL*, whose code is formally verified (library 'hacl'); here only the
 * check of the padding. Only public data is involved.
 *
 * The fingerprint is the MD5 of the binary key, as Android shows it, also
 * by HACL*.
 *
 * No Genode dependencies (host tests link HACL* themselves).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _ADB__AUTH_H_
#define _ADB__AUTH_H_

#include <hacl/hacl.h>

namespace Adb::Auth {

	static_assert(sizeof(unsigned) == 4);

	using u8  = unsigned char;
	using u32 = unsigned;

	enum Type : u32 { TOKEN = 1, SIGNATURE = 2, RSAPUBLICKEY = 3 };

	enum : u32 { TOKEN_SIZE = 20, WORDS = 64, BYTES = 256,
	             KEY_SIZE = 4 + 4 + BYTES + BYTES + 4,
	             FINGERPRINT_LEN = 16*3 };

	/*
	 * Base64 of the 'in_len' characters at 'in', standard alphabet, padded
	 * to a multiple of four; returns the number of bytes, or -1 for any
	 * other character, missing or extra padding, data after the padding,
	 * leftover bits that are not zero, or more than 'out_cap' bytes
	 */
	static inline int base64_decode(char const *in, u32 in_len, u8 *out, u32 out_cap)
	{
		auto value = [] (char c) -> int {
			if (c >= 'A' && c <= 'Z') return c - 'A';
			if (c >= 'a' && c <= 'z') return c - 'a' + 26;
			if (c >= '0' && c <= '9') return c - '0' + 52;
			if (c == '+') return 62;
			if (c == '/') return 63;
			return -1;
		};

		u32 bits = 0, nbits = 0, n = 0, i = 0;
		for (; i < in_len && value(in[i]) >= 0; i++) {
			bits = (bits << 6) | u32(value(in[i]));
			nbits += 6;
			if (nbits >= 8) {
				nbits -= 8;
				if (n == out_cap) return -1;
				out[n++] = u8(bits >> nbits);
			}
		}
		/* padding: at most two '=', the bits left over are zero */
		u32 pad = 0;
		for (; i < in_len && in[i] == '=' && pad < 2; i++, pad++);
		if (i != in_len || (i % 4) != 0 || (bits & ((1u << nbits) - 1)) != 0)
			return -1;
		return int(n);
	}

	static inline u32 le32(u8 const *p)
	{
		return u32(p[0]) | u32(p[1]) << 8 | u32(p[2]) << 16 | u32(p[3]) << 24;
	}

	class Public_key
	{
		private:

			u32 _n[WORDS] { }, _exponent = 0;
			u8  _raw[KEY_SIZE] { };
			bool _valid = false;

		public:

			/**
			 * Parse "<base64> [comment]" as a host sends it or adb_keys holds it
			 */
			Public_key(char const *text, u32 len)
			{
				u32 n = 0;
				while (n < len && text[n] && text[n] != ' ' && text[n] != '\n'
				       && text[n] != '\r')
					n++;

				if (base64_decode(text, n, _raw, KEY_SIZE) != int(KEY_SIZE))
					return;
				if (le32(_raw) != WORDS)
					return;

				u32 const n0inv = le32(_raw + 4);
				for (u32 i = 0; i < WORDS; i++)
					_n[i] = le32(_raw + 8 + 4*i);
				_exponent = le32(_raw + 8 + 2*BYTES);

				/* n odd, n0inv fits it (a check of the format), the exponent one adb uses */
				_valid = (_n[0] & 1) && u32(_n[0]*n0inv) == 0xffffffffu
				      && (_exponent == 65537 || _exponent == 3);
			}

			Public_key() { }

			bool valid() const { return _valid; }

			/**
			 * Whether 'sig' (big endian) is the key's signature of 'token'
			 */
			bool verify(u8 const *token, u32 token_len, u8 const *sig, u32 sig_len) const
			{
				if (!_valid || token_len != TOKEN_SIZE || sig_len != BYTES)
					return false;

				u32 s[WORDS], x[WORDS], n[WORDS], e = _exponent;
				for (u32 i = 0; i < WORDS; i++) {
					u8 const *p = sig + BYTES - 4 - 4*i;
					s[i] = u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
					n[i] = _n[i];
				}

				/* x = s^e mod n, false unless s < n */
				if (!Hacl_Bignum32_mod_exp_vartime(WORDS, n, s, 32, &e, x))
					return false;

				/* PKCS#1 v1.5: 00 01 ff.. 00, DigestInfo of SHA-1, the token */
				static u8 const digest_info[15] = {
					0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e,
					0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14 };

				u8 em[BYTES];
				for (u32 i = 0; i < WORDS; i++) {
					u8 *p = em + BYTES - 4 - 4*i;
					p[0] = u8(x[i] >> 24); p[1] = u8(x[i] >> 16);
					p[2] = u8(x[i] >> 8);  p[3] = u8(x[i]);
				}

				u32 const ps_end = BYTES - TOKEN_SIZE - sizeof(digest_info) - 1;
				bool ok = em[0] == 0 && em[1] == 1 && em[ps_end] == 0;
				for (u32 i = 2; i < ps_end; i++)
					ok &= (em[i] == 0xff);
				for (u32 i = 0; i < sizeof(digest_info); i++)
					ok &= (em[ps_end + 1 + i] == digest_info[i]);
				for (u32 i = 0; i < TOKEN_SIZE; i++)
					ok &= (em[ps_end + 1 + sizeof(digest_info) + i] == token[i]);
				return ok;
			}

			/**
			 * MD5 of the binary key as "AB:CD:..." into 'out' (48 bytes)
			 */
			void fingerprint(char *out) const
			{
				static char const hex[] = "0123456789ABCDEF";
				u8 d[16], raw[KEY_SIZE];
				for (u32 i = 0; i < KEY_SIZE; i++) raw[i] = _raw[i];
				Hacl_Hash_MD5_hash(d, raw, KEY_SIZE);
				for (u32 i = 0; i < 16; i++) {
					out[3*i]     = hex[d[i] >> 4];
					out[3*i + 1] = hex[d[i] & 15];
					out[3*i + 2] = (i < 15) ? ':' : 0;
				}
			}

			bool operator == (Public_key const &other) const
			{
				for (u32 i = 0; i < KEY_SIZE; i++)
					if (_raw[i] != other._raw[i]) return false;
				return _valid && other._valid;
			}
	};
}

#endif /* _ADB__AUTH_H_ */
