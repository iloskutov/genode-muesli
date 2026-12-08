/*
 * \brief  Event text with debug info, as arguments of an FXT event
 * \author Ivan Loskutov
 * \date   2026-12-08
 *
 * The text of a checkpoint or of 'Genode::trace' is "name, key: value,
 * key: value, ...": fields separated by ", ", the first the event's name,
 * each other one an argument named 'key'. A value of decimal digits or of
 * "0x" and hex digits is an unsigned number, any other one a string. A
 * field without ": " is a string argument "text". Free of library code,
 * so that a trace policy can use it.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__FXT__TEXT_H_
#define _INCLUDE__FXT__TEXT_H_

#include <fxt/record.h>

namespace Fxt {

	enum { MAX_TEXT = 200 };

	/* all of 's' as a decimal or "0x" hex number */
	static inline bool text_number(char const *s, size_t len, uint64_t &v)
	{
		v = 0;
		if (!len)
			return false;

		bool const hex = (len > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'));
		for (size_t i = hex ? 2 : 0; i < len; i++) {
			char const c = s[i];
			unsigned d;
			if      (c >= '0' && c <= '9')        d = unsigned(c - '0');
			else if (hex && c >= 'a' && c <= 'f') d = unsigned(c - 'a' + 10);
			else if (hex && c >= 'A' && c <= 'F') d = unsigned(c - 'A' + 10);
			else return false;
			v = v*(hex ? 16 : 10) + d;
		}
		return true;
	}

	/**
	 * Name and arguments of 'text' (of at most MAX_TEXT bytes)
	 *
	 * \return  number of arguments written to 'args', at most 'max'; they
	 *          point into 'text'
	 */
	static inline unsigned text_args(char const *text, size_t len, size_t &name_len,
	                                 Writer::Arg *args, unsigned max)
	{
		if (len > MAX_TEXT) len = MAX_TEXT;

		auto field_end = [&] (size_t from) {
			size_t i = from;
			while (i < len && !(text[i] == ',' && i + 1 < len && text[i + 1] == ' '))
				i++;
			return i; };

		name_len = field_end(0);

		unsigned n = 0;
		for (size_t pos = name_len + 2; pos < len && n < max; ) {
			size_t const end = field_end(pos);

			size_t colon = pos;
			while (colon + 1 < end && !(text[colon] == ':' && text[colon + 1] == ' '))
				colon++;
			bool const keyed = (colon + 1 < end);

			char const *key     = keyed ? text + pos : "text";
			size_t      key_len = keyed ? colon - pos : 4;
			char const *value   = keyed ? text + colon + 2 : text + pos;
			size_t      val_len = keyed ? end - colon - 2 : end - pos;

			if (key_len > 32) key_len = 32;

			Writer::Arg &a = args[n++];
			a = Writer::Arg { key, ARG_STRING, 0 };
			a.name_len = key_len ? key_len : 1;
			if (!key_len) a.name = "?";

			uint64_t v = 0;
			if (text_number(value, val_len, v)) {
				a.type  = ARG_UINT64;
				a.value = v;
			} else {
				a.str     = value;
				a.str_len = val_len;
			}
			pos = end + 2;
		}
		return n;
	}
}

#endif /* _INCLUDE__FXT__TEXT_H_ */
