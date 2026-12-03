/*
 * \brief  'lf network': the wired network driver and the uplink
 * \author Ivan Loskutov
 * \date   2026-11-15
 *
 * The network driver is the child 'nic' of the board option
 * (/model/option/board, 'enabled: no' in the image; on Qemu the second
 * network card, the stand-in for the phone's WiFi). 'on' and 'off' set its
 * 'enabled' attribute with the edit of Sculpt's 'nic_target'
 * (gems/src/app/sculpt_manager/main.cc), depot_deploy then starts or stops
 * the driver. 'on' waits up to UPLINK_TIMEOUT_S for the router's domain
 * 'wifi', where the card stands for the phone's WiFi, to get an IPv4
 * address by DHCP (/report/network/state).
 *
 * 'status' prints whether the driver is on and that IPv4 address. The WiFi of the phone is 'lf wifi'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _NETWORK_H_
#define _NETWORK_H_

/* local includes */
#include <request.h>

namespace Loeffeli::Network {

	static constexpr char const *synopsis = "lf network on|off|status";

	static constexpr char const *board_path   = "/model/option/board";
	static constexpr char const *network_path = "/report/network/state";

	static constexpr unsigned UPLINK_TIMEOUT_S = 30;

	using Value = Genode::String<32>;

	enum class Driver { MISSING, ON, OFF };

	int command(Args &);

	/**
	 * Whether the board option has a child 'nic' and whether it is enabled
	 */
	static inline Driver driver()
	{
		Driver result = Driver::MISSING;

		Buffer buffer { };
		if (!read_file(board_path, buffer))
			return result;

		Node(buffer.span()).for_each_sub_node("child", [&] (Node const &child) {
			if (child.attribute_value("name", Value()) == "nic")
				result = child.attribute_value("enabled", true) ? Driver::ON
				                                                : Driver::OFF; });
		return result;
	}

	/**
	 * IPv4 address of the router's domain 'wifi', empty without one
	 */
	static inline Value uplink_ipv4()
	{
		Value ipv4 { };

		Buffer buffer { };
		if (read_file(network_path, buffer))
			Node(buffer.span()).for_each_sub_node("domain", [&] (Node const &domain) {
				if (domain.attribute_value("name", Value()) == "wifi")
					ipv4 = domain.attribute_value("ipv4", Value()); });

		if (ipv4.length() <= 1 || ipv4 == "0.0.0.0/32")
			return { };
		return ipv4;
	}

	int switch_driver(bool on);
	int status();
}


inline int Loeffeli::Network::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub || !args.empty())
		return usage(synopsis);

	if (strcmp(sub, "on")     == 0) return switch_driver(true);
	if (strcmp(sub, "off")    == 0) return switch_driver(false);
	if (strcmp(sub, "status") == 0) return status();

	return usage(synopsis);
}


inline int Loeffeli::Network::switch_driver(bool on)
{
	Driver const d = driver();
	if (d == Driver::MISSING)
		return failed("no child nic in ", board_path);

	if ((d == Driver::ON) != on)
		if (!edit_hid(board_path, [&] (Hid_edit &edit) {
			edit.adjust({ "option | + child nic | : enabled" }, Value(),
				[&] (Value const &) { return on ? "yes" : "no"; }); }))
			return FAILED;

	if (!on)
		return OK;

	for (unsigned i = 0; i < UPLINK_TIMEOUT_S*5; i++) {
		Value const ipv4 = uplink_ipv4();
		if (ipv4.length() > 1) {
			printf("ipv4: %s\n", ipv4.string());
			return OK;
		}
		usleep(200*1000);
	}
	fprintf(stderr, "no IPv4 address on the uplink after %u s\n", UPLINK_TIMEOUT_S);
	return FAILED;
}


inline int Loeffeli::Network::status()
{
	Driver const d = driver();
	if (d == Driver::MISSING)
		return failed("no child nic in ", board_path);

	printf("network: %s\n", d == Driver::ON ? "on" : "off");

	Value const ipv4 = uplink_ipv4();
	printf("ipv4: %s\n", ipv4.length() > 1 ? ipv4.string() : "none");
	return OK;
}

#endif /* _NETWORK_H_ */
