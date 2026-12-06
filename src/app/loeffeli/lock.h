/*
 * \brief  'lf lock': the PIN of the lock screen
 * \author Ivan Loskutov
 * \date   2026-11-20
 *
 *   lf lock               whether the PIN is the image's or one set here
 *                         (never the PIN itself)
 *   lf lock pin           asks for the new PIN twice (on a terminal, each
 *                         digit shown as '*'; without one two lines of
 *                         stdin) and sets it only if both match and it has
 *                         4 to 8 digits: written to /model/child/lock
 *                         ('lock | pin: <digits>', beside the 'idle_s' of
 *                         'lf screen'), which the lock screen
 *                         reads as ROM 'pin' (option muesli_gui,
 *                         'pin_rom: yes') and takes at once
 *   lf lock unlock        dev image only (SCULPT=mueslios_dev): reads the
 *                         PIN as 'lf lock pin' does (once) and enters it
 *                         on the PIN pad by screen_dev (the panel on, C,
 *                         the digits, OK); 'unlocked', 'not locked', or
 *                         an error if the lock screen stays locked
 *
 * The PIN is never an argument: a command line ends up in logs.
 *
 * As every change to /model, the new PIN stays in memory until 'lf configs
 * save'; the PIN is stored in plain text there, as in the image.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _LOCK_H_
#define _LOCK_H_

/* local includes */
#include <request.h>
#include <prompt.h>
#include <dev.h>

namespace Loeffeli::Lock {

	static constexpr char const *synopsis = "lf lock [pin|unlock]";

	static constexpr char const *pin_path   = "/model/child/lock";
	static constexpr char const *state_path = "/report/lock/state";

	enum { MIN_DIGITS = 4, MAX_DIGITS = 8 };

	int command(Args &);
	int show();
	int set_pin();
	int unlock();

	using Pin = Genode::String<MAX_DIGITS + 2>;

	/**
	 * What /model/child/lock sets: the PIN of 'lf lock pin', the idle
	 * timeout of 'lf screen'; each write keeps the other
	 */
	struct Model
	{
		Pin      pin;
		bool     has_idle;
		unsigned idle_s;

		static Model read()
		{
			Model m { };
			Buffer buffer { };
			if (read_file(pin_path, buffer) && buffer.size()) {
				Node const node { buffer.span() };
				m.pin      = node.attribute_value("pin", Pin());
				m.has_idle = node.has_attribute("idle_s");
				m.idle_s   = node.attribute_value("idle_s", 0u);
			}
			return m;
		}

		bool write() const
		{
			char buf[128];
			Genode::Generator::Result const result =
				Genode::Generator::generate({ buf, sizeof(buf) }, "lock",
					[&] (Genode::Generator &g) {
						if (pin.length() > 1) g.attribute("pin", pin);
						if (has_idle)         g.attribute("idle_s", idle_s); });

			size_t const n = result.convert<size_t>(
				[&] (size_t n)             { return n; },
				[&] (Genode::Buffer_error) { return size_t(0); });

			return n && write_file(pin_path, { buf, n });
		}
	};

	/**
	 * Read one PIN: after 'prompt' on a terminal with '*' per character,
	 * else a line of stdin
	 *
	 * 
eturn  false at the end of the input, or if the line is too long
	 */
	static inline bool read_pin(bool tty, char const *prompt, Pin &pin)
	{
		if (tty) {
			printf("%s", prompt);
			fflush(stdout);
		}
		char   buf[MAX_DIGITS + 2] { };
		size_t len = 0;
		bool   too_long = false, got = false;
		for (char c = 0; read(0, &c, 1) == 1; ) {
			got = true;
			if (c == '\n' || c == '\r')
				break;
			if (tty && (c == 0x7f || c == 0x08)) {   /* backspace */
				if (len) { len--; printf("\b \b"); fflush(stdout); }
				continue;
			}
			if (len + 1 < sizeof(buf)) {
				buf[len++] = c;
				if (tty) { printf("*"); fflush(stdout); }
			} else
				too_long = true;
		}
		if (tty)
			printf("\n");
		buf[len] = 0;
		pin = Pin(Genode::Cstring(buf));
		return got && !too_long;
	}

	static inline bool valid(Pin const &pin)
	{
		size_t const n = pin.length() - 1;
		if (n < MIN_DIGITS || n > MAX_DIGITS)
			return false;
		for (char const *c = pin.string(); *c; c++)
			if (*c < '0' || *c > '9')
				return false;
		return true;
	}
}


inline int Loeffeli::Lock::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub)
		return show();

	if (strcmp(sub, "pin") == 0) {
		if (!args.empty())
			return usage(synopsis);
		return set_pin();
	}
	if (strcmp(sub, "unlock") == 0) {
		if (!args.empty())
			return usage(synopsis);
		return unlock();
	}
	return usage(synopsis);
}


inline int Loeffeli::Lock::unlock()
{
	auto locked = [] {
		Buffer buffer { };
		return read_file(state_path, buffer) && buffer.size()
		    && Node(buffer.span()).attribute_value("locked", false); };

	Pin pin { };
	if (!read_pin(terminal(), "PIN: ", pin) || !valid(pin))
		return failed("the PIN is 4 to 8 digits");

	if (!locked()) {
		printf("not locked\n");
		return OK;
	}

	/* the panel on (2 s at most), C, the digits and OK of 120 ms each */
	int const result = Dev::request(2000 + unsigned(pin.length() + 1)*120,
		[&] (Genode::Generator &g) {
			g.node("unlock", [&] { g.attribute("pin", pin); }); },
		[&] (Node const &) { });
	if (result != OK)
		return result;

	for (unsigned i = 0; i < 20 && locked(); i++)
		usleep(100*1000);
	if (locked())
		return failed("still locked: a wrong PIN, or the pad is blocked");

	printf("unlocked\n");
	return OK;
}


inline int Loeffeli::Lock::show()
{
	Buffer buffer { };
	bool const own = read_file(pin_path, buffer) && buffer.size()
	              && Node(buffer.span()).has_attribute("pin");
	printf("pin: %s\n", own ? "set by 'lf lock pin'" : "the image's");
	return OK;
}


inline int Loeffeli::Lock::set_pin()
{
	bool const tty = terminal();

	Pin first { }, second { };
	bool const read_first = read_pin(tty, "New PIN: ", first);
	if (read_first && !valid(first))
		return failed("the PIN is 4 to 8 digits, PIN not changed");
	if (!read_first || !read_pin(tty, "New PIN again: ", second))
		return failed("no PIN given, PIN not changed");
	if (first != second)
		return failed("the PINs do not match, PIN not changed");

	Model model = Model::read();
	model.pin = first;
	if (!model.write())
		return failed("cannot write ", pin_path);

	printf("PIN set; 'lf configs save' keeps it after a reboot\n");
	return OK;
}

#endif /* _LOCK_H_ */
