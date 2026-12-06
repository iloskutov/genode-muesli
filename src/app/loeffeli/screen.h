/*
 * \brief  'lf screen': the idle timeout of the screen
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 *   lf screen                     the idle timeout, the image's, and
 *                                 whether the panel is on
 *   lf screen timeout <s>|never   no touch and no key for <s> seconds (5 to
 *                                 86400) turn the panel off and lock;
 *                                 written to /model/child/lock ('idle_s',
 *                                 beside the PIN of 'lf lock pin'), which
 *                                 the lock screen takes at once (the
 *                                 Settings app sets it there as well)
 *
 * While the panel is off, the GUI server shows black and sends no sync, so
 * apps that draw on sync stop drawing.
 *
 * As every change to /model, the timeout stays in memory until 'lf configs
 * save'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _SCREEN_H_
#define _SCREEN_H_

/* local includes */
#include <lock.h>

namespace Loeffeli::Screen {

	static constexpr char const *synopsis = "lf screen [timeout <seconds>|never]";

	static constexpr char const *option_path  = "/model/option/muesli_gui";
	static constexpr char const *display_path = "/report/lock/display";

	enum { MIN_S = 5, MAX_S = 24*3600 };

	int command(Args &);
	int show();
	int set_timeout(char const *);

	/* the 'idle_s' of the lock's config in the option, 0 if none */
	static inline unsigned image_timeout_s()
	{
		unsigned s = 0;
		Buffer buffer { };
		if (!read_file(option_path, buffer) || !buffer.size())
			return 0;
		Node(buffer.span()).for_each_sub_node("child", [&] (Node const &child) {
			if (child.attribute_value("name", Genode::String<16>()) == "lock")
				child.with_optional_sub_node("config", [&] (Node const &config) {
					s = config.attribute_value("idle_s", 0u); }); });
		return s;
	}

	static inline void print_timeout(unsigned s)
	{
		if (s) printf("%u s", s); else printf("never");
	}
}


inline int Loeffeli::Screen::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub)
		return show();

	if (strcmp(sub, "timeout") == 0) {
		char const * const value = args.take();
		if (!value || !args.empty())
			return usage(synopsis);
		return set_timeout(value);
	}
	return usage(synopsis);
}


inline int Loeffeli::Screen::show()
{
	Lock::Model const model = Lock::Model::read();

	unsigned const image_s = image_timeout_s();

	printf("timeout: ");
	print_timeout(model.has_idle ? model.idle_s : image_s);
	printf("\nimage's: ");
	print_timeout(image_s);
	printf("\n");

	Buffer buffer { };
	bool const known = read_file(display_path, buffer) && buffer.size();
	Genode::String<8> const display = known
		? Node(buffer.span()).attribute_value("display", Genode::String<8>("on"))
		: Genode::String<8>("unknown");
	printf("display: %s\n", display.string());
	return OK;
}


inline int Loeffeli::Screen::set_timeout(char const *value)
{
	unsigned s = 0;
	if (strcmp(value, "never") != 0) {
		char *end = nullptr;
		unsigned long const v = strtoul(value, &end, 10);
		if (!*value || *end || v < MIN_S || v > MAX_S)
			return failed("the timeout is 5 to 86400 seconds or 'never'");
		s = unsigned(v);
	}

	Lock::Model model = Lock::Model::read();
	model.has_idle = true;
	model.idle_s   = s;
	if (!model.write())
		return failed("cannot write ", Lock::pin_path);

	printf("timeout: ");
	print_timeout(s);
	printf("; 'lf configs save' keeps it after a reboot\n");
	return OK;
}

#endif /* _SCREEN_H_ */
