/*
 * \brief  'lf input': input like the user's, by screen_dev
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 *   lf input tap <x> <y>                           a touch of 80 ms
 *   lf input swipe <x> <y> <to_x> <to_y> [<ms>]    a touch moved in <ms>
 *                                                  (default 300)
 *   lf input key <name>                            press and release, e.g.
 *                                                  KEY_POWER, KEY_ENTER
 *   lf input text <text>                           the characters as typed
 *
 * Coordinates are pixels of the screen, as in 'lf screen shot'. Only in the
 * dev image (SCULPT=mueslios_dev).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INPUT_H_
#define _INPUT_H_

/* local includes */
#include <dev.h>

namespace Loeffeli::Input {

	static constexpr char const *synopsis =
		"lf input tap <x> <y>|swipe <x> <y> <to_x> <to_y> [<ms>]|key <name>|text <text>";

	int command(Args &);

	static inline bool number(char const *s, int &v)
	{
		if (!s || !*s) return false;
		char *end = nullptr;
		long const l = strtol(s, &end, 10);
		if (*end || l < -100000 || l > 100000) return false;
		v = int(l);
		return true;
	}
}


inline int Loeffeli::Input::command(Args &args)
{
	using Value = Genode::String<256>;

	char const * const what = args.take();
	if (!what)
		return usage(synopsis);

	auto done = [&] (Node const &) { };

	if (strcmp(what, "tap") == 0) {
		int x = 0, y = 0;
		if (!number(args.take(), x) || !number(args.take(), y) || !args.empty())
			return usage(synopsis);
		return Dev::request(100, [&] (Genode::Generator &g) {
			g.node("tap", [&] { g.attribute("x", x); g.attribute("y", y); }); }, done);
	}

	if (strcmp(what, "swipe") == 0) {
		int x = 0, y = 0, to_x = 0, to_y = 0, ms = 300;
		if (!number(args.take(), x) || !number(args.take(), y)
		 || !number(args.take(), to_x) || !number(args.take(), to_y))
			return usage(synopsis);
		if (char const *m = args.take())
			if (!number(m, ms) || ms < 1 || ms > 10000)
				return usage(synopsis);
		if (!args.empty())
			return usage(synopsis);
		return Dev::request(unsigned(ms), [&] (Genode::Generator &g) {
			g.node("swipe", [&] {
				g.attribute("x", x); g.attribute("y", y);
				g.attribute("to_x", to_x); g.attribute("to_y", to_y);
				g.attribute("ms", ms); }); }, done);
	}

	if (strcmp(what, "key") == 0) {
		char const * const name = args.take();
		if (!name || !args.empty())
			return usage(synopsis);
		return Dev::request(100, [&] (Genode::Generator &g) {
			g.node("key", [&] { g.attribute("name", name); }); }, done);
	}

	if (strcmp(what, "text") == 0) {
		Value text { };
		while (char const *arg = args.take())
			text = text.length() > 1 ? Value(text, " ", arg) : Value(arg);
		if (text.length() <= 1)
			return usage(synopsis);
		return Dev::request(unsigned(text.length())*25, [&] (Genode::Generator &g) {
			g.node("text", [&] { g.attribute("value", text); }); }, done);
	}

	return usage(synopsis);
}

#endif /* _INPUT_H_ */
