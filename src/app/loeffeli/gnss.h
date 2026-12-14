/*
 * \brief  'lf gnss': GNSS (location) on and off, its fix and satellites
 * \date   2026-12-14
 *
 * 'on' and 'off' are requests to Chacheli ('gnss_on', 'gnss_off',
 * chacheli/gnss.h), which set 'enabled' of the children of the option
 * /model/option/gnss. 'lf configs save' keeps the choice.
 *
 * 'status' (also without a subcommand) prints whether GNSS is on and the
 * fix of the daemons' channel /report/channel/gnss_state, 'satellites' the
 * satellites in view: system, id, band, C/N0, elevation, azimuth, and
 * whether the fix uses it.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _GNSS_H_
#define _GNSS_H_

/* local includes */
#include <request.h>

namespace Loeffeli::Gnss {

	static constexpr char const *synopsis = "lf gnss [on|off|status|satellites]";

	static constexpr char const *option_path = "/model/option/gnss";
	static constexpr char const *state_path  = "/report/channel/gnss_state";

	static constexpr unsigned REQUEST_TIMEOUT_S = 10;

	using Value = Genode::String<64>;

	int command(Args &);
	int switch_gnss(bool on);
	int status();
	int satellites();
}


inline int Loeffeli::Gnss::command(Args &args)
{
	char const * const sub = args.take();
	if (!args.empty())
		return usage(synopsis);

	if (!sub || strcmp(sub, "status") == 0) return status();
	if (strcmp(sub, "on")  == 0)             return switch_gnss(true);
	if (strcmp(sub, "off") == 0)             return switch_gnss(false);
	if (strcmp(sub, "satellites") == 0)      return satellites();

	return usage(synopsis);
}


inline int Loeffeli::Gnss::switch_gnss(bool on)
{
	Text message { };
	if (lf_request(on ? "gnss_on" : "gnss_off", { }, REQUEST_TIMEOUT_S, message) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	return OK;
}


inline int Loeffeli::Gnss::status()
{
	unsigned all = 0, enabled = 0;
	{
		Buffer buffer { };
		if (!read_file(option_path, buffer))
			return failed("no GNSS in this image, no ", option_path);

		Node const option { buffer.span() };
		option.for_each_sub_node("child", [&] (Node const &child) {
			all++;
			if (child.attribute_value("enabled", true)) enabled++; });
	}
	printf("gnss: %s\n", !enabled ? "off" : enabled < all ? "partly on" : "on");
	if (!enabled)
		return OK;

	Buffer buffer { };
	if (!read_file(state_path, buffer)) {
		printf("state: no report yet (%s)\n", state_path);
		return OK;
	}
	Node const state { buffer.span() };

	auto print = [&] (char const *name, char const *fallback) {
		Value const v = state.attribute_value(name, Value());
		printf("%s: %s\n", name, v.valid() ? v.string() : fallback); };

	print("fix",       "none");
	print("utc",       "unknown");
	print("latitude",  "-");
	print("longitude", "-");
	print("altitude_m", "-");
	print("speed_mps", "-");
	print("hdop",      "-");
	printf("satellites: %u used, %u tracked, %u visible\n",
	       state.attribute_value("used",    0u),
	       state.attribute_value("tracked", 0u),
	       state.attribute_value("visible", 0u));
	return OK;
}


inline int Loeffeli::Gnss::satellites()
{
	Buffer buffer { };
	if (!read_file(state_path, buffer))
		return failed("no GNSS state, no ", state_path);

	Node const state { buffer.span() };

	printf("%-8s %4s %-4s %4s %4s %4s %s\n", "system", "id", "band", "cn0", "elev", "azim", "used");
	unsigned count = 0;
	state.for_each_sub_node("satellite", [&] (Node const &sat) {
		count++;
		auto num = [&] (char const *name) {
			Value const v = sat.attribute_value(name, Value("-"));
			return v; };
		printf("%-8s %4s %-4s %4s %4s %4s %s\n",
		       num("system").string(), num("id").string(),
		       sat.attribute_value("band", Value("")).string(),
		       num("cn0").string(), num("elevation").string(), num("azimuth").string(),
		       sat.attribute_value("used", false) ? "yes" : "");
	});
	if (!count)
		printf("no satellites in view\n");
	return OK;
}

#endif /* _GNSS_H_ */
