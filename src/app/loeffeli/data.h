/*
 * \brief  'lf data': mobile data
 * \author Ivan Loskutov
 * \date   2026-12-03
 *
 * 'on' and 'off' are requests to Chacheli ('data_on', 'data_off',
 * chacheli/mobile_data.h), which reports telephony's channel
 * 'data_request'. 'on' waits up to ACTIVE_TIMEOUT_S for telephony's
 * /report/channel/network_state to say 'data_state: active'; without a
 * registered network the switch stays on and data comes up later.
 *
 * 'status' (also without a subcommand) prints telephony's network state:
 * whether data is on, the state of the data context, the network.
 * Telephony switches data off at every start.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _DATA_H_
#define _DATA_H_

/* local includes */
#include <request.h>

namespace Loeffeli::Data {

	static constexpr char const *synopsis = "lf data [on|off|status]";

	static constexpr char const *state_path = "/report/channel/network_state";

	static constexpr unsigned REQUEST_TIMEOUT_S = 10;
	static constexpr unsigned ACTIVE_TIMEOUT_S  = 30;

	using Value = Genode::String<64>;

	int command(Args &);
	int switch_data(bool on);
	int status();
}


inline int Loeffeli::Data::command(Args &args)
{
	char const * const sub = args.take();
	if (!args.empty())
		return usage(synopsis);

	if (!sub || strcmp(sub, "status") == 0) return status();
	if (strcmp(sub, "on")  == 0)             return switch_data(true);
	if (strcmp(sub, "off") == 0)             return switch_data(false);

	return usage(synopsis);
}


inline int Loeffeli::Data::switch_data(bool on)
{
	Text message { };
	if (lf_request(on ? "data_on" : "data_off", { }, REQUEST_TIMEOUT_S, message) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	if (!on)
		return OK;

	Value data_state { }, status { };
	for (unsigned i = 0; i < ACTIVE_TIMEOUT_S*5; i++) {
		Buffer buffer { };
		if (read_file(state_path, buffer)) {
			Node const state { buffer.span() };
			data_state = state.attribute_value("data_state", Value());
			status     = state.attribute_value("status",     Value());
			if (data_state == "active") {
				printf("data: active\n");
				return OK;
			}
			if (data_state == "failed")
				return failed("the data context failed");
		}
		usleep(200*1000);
	}
	printf("data: not active after %u s (network: %s, data: %s)\n", ACTIVE_TIMEOUT_S,
	       status.valid() ? status.string() : "unknown",
	       data_state.valid() ? data_state.string() : "inactive");
	return OK;
}


inline int Loeffeli::Data::status()
{
	Buffer buffer { };
	if (!read_file(state_path, buffer))
		return failed("no telephony, no ", state_path);

	Node const state { buffer.span() };

	auto print = [&] (char const *name, char const *fallback) {
		Value const v = state.attribute_value(name, Value());
		printf("%s: %s\n", name, v.valid() ? v.string() : fallback); };

	print("data",       "off");
	print("data_state", "inactive");
	print("status",     "unknown");
	print("operator",   "none");
	print("technology", "none");
	return OK;
}

#endif /* _DATA_H_ */
