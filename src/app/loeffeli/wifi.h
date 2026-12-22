/*
 * \brief  'lf wifi': the WiFi driver, its access points and connection
 * \author Ivan Loskutov
 * \date   2026-10-25
 *
 * WiFi is the child 'wifi' of the option of its own /model/option/wifi
 * ('enabled: no' in the image). 'on', 'off', 'connect', 'disconnect' and
 * 'forget' are requests to Chacheli ('wifi_on', ..., chacheli/wifi.h),
 * which edits the model: 'off' blocks the radio and leaves the driver
 * running, 'on' unblocks it and the first time starts the driver. 'on' needs the firmware, which is not in the
 * image ('lf proprietary import' brings it).
 *
 * 'connect' takes the passphrase as an argument only, lf never reads
 * stdin; a saved network (/model/wifi_networks, every network connected
 * to) needs none. It waits up to CONNECT_TIMEOUT_S for the driver's
 * /report/wifi/state to say 'connected', or ends early on an
 * authentication failure. 'forget' removes a saved network. Both files
 * survive a reboot by 'lf configs save'.
 *
 * 'scan' lets the driver scan ('wifi_scan_on', it does not by itself), waits
 * up to SCAN_TIMEOUT_S for its report /report/wifi/accesspoints to change,
 * ends the scans and prints the report (ssid, protection, quality, 'saved'),
 * best quality first. 'connect' to a new network needs it in this list.
 * 'status' (also without a subcommand) prints
 * whether the driver is on, its state report and the IPv4 address of the
 * router's domain 'wifi' (/report/network/state, the driver's uplink
 * session is in that domain).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _WIFI_H_
#define _WIFI_H_

/* local includes */
#include <request.h>

namespace Loeffeli::Wifi {

	static constexpr char const *synopsis =
		"lf wifi [on|off|scan|status|disconnect | connect <ssid> [<passphrase>]\n"
		"        | forget <ssid>]";

	static constexpr char const *board_path   = "/model/option/wifi";
	static constexpr char const *config_path  = "/model/child/wifi";
	static constexpr char const *saved_path   = "/model/wifi_networks";
	static constexpr char const *aps_path     = "/report/wifi/accesspoints";
	static constexpr char const *state_path   = "/report/wifi/state";
	static constexpr char const *network_path = "/report/network/state";
	static constexpr char const *firmware_path =
		"/data/proprietary/vendor/firmware/fw_bcmdhd.bin";

	static constexpr unsigned CONNECT_TIMEOUT_S = 30;
	static constexpr unsigned REQUEST_TIMEOUT_S = 10;
	static constexpr unsigned SCAN_TIMEOUT_S    = 10;

	using Ssid  = Genode::String<128>;
	using Value = Genode::String<32>;

	enum class Driver { MISSING, ON, OFF };

	int command(Args &);

	/**
	 * Whether the board option has a child 'wifi' and whether it is enabled
	 */
	static inline Driver driver()
	{
		Driver result = Driver::MISSING;

		Buffer buffer { };
		if (!read_file(board_path, buffer))
			return result;

		Node(buffer.span()).for_each_sub_node("child", [&] (Node const &child) {
			if (child.attribute_value("name", Value()) == "wifi")
				result = child.attribute_value("enabled", true) ? Driver::ON
				                                                : Driver::OFF; });
		return result;
	}

	/**
	 * Protection of an access point as Sculpt writes it: WPA2, WPA3 or NONE
	 */
	static inline Value protection(Node const &ap)
	{
		Value const p = ap.attribute_value("protection", Value());
		if (p == "WPA" || p == "WPA2") return "WPA2";
		if (p == "WPA3")               return "WPA3";
		return "NONE";
	}

	/* 'rfkill: yes' in /model/child/wifi: the radio is blocked */
	static inline bool rfkilled()
	{
		Buffer buffer { };
		return read_file(config_path, buffer)
		    && Node(buffer.span()).attribute_value("rfkill", false);
	}

	/* the driver runs and its radio is not blocked */
	static inline bool on() { return driver() == Driver::ON && !rfkilled(); }

	int switch_driver(bool on);
	int scan();
	int status();
	int connect(char const *ssid, char const *passphrase);
	int disconnect();
	int forget(char const *ssid);

	/* whether /model/wifi_networks has 'ssid' */
	static inline bool saved(Ssid const &ssid)
	{
		bool result = false;
		Buffer buffer { };
		if (read_file(saved_path, buffer))
			Node(buffer.span()).for_each_sub_node("network", [&] (Node const &n) {
				if (n.attribute_value("ssid", Ssid()) == ssid)
					result = true; });
		return result;
	}

	/* a request to Chacheli without attributes, its message printed */
	static inline int request(char const *action)
	{
		Text message { };
		if (lf_request(action, { }, REQUEST_TIMEOUT_S, message) != OK)
			return failed(message.string());
		printf("%s\n", message.string());
		return OK;
	}
}


inline int Loeffeli::Wifi::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub)
		return status();

	if (strcmp(sub, "forget") == 0) {
		char const * const ssid = args.take();
		if (!ssid || !args.empty())
			return usage(synopsis);
		return forget(ssid);
	}

	if (strcmp(sub, "connect") == 0) {
		char const * const ssid       = args.take();
		char const * const passphrase = args.take();
		if (!ssid || !args.empty())
			return usage(synopsis);
		return connect(ssid, passphrase);
	}

	if (!args.empty())
		return usage(synopsis);

	if (strcmp(sub, "on")         == 0) return switch_driver(true);
	if (strcmp(sub, "off")        == 0) return switch_driver(false);
	if (strcmp(sub, "scan")       == 0) return scan();
	if (strcmp(sub, "status")     == 0) return status();
	if (strcmp(sub, "disconnect") == 0) return disconnect();

	return usage(synopsis);
}


inline int Loeffeli::Wifi::switch_driver(bool on)
{
	/* the firmware is not in the image: 'lf proprietary import' brings it */
	if (on && driver() == Driver::OFF && access(firmware_path, F_OK) != 0)
		return failed("wifi firmware missing: run 'lf proprietary import'");

	return request(on ? "wifi_on" : "wifi_off");
}


inline int Loeffeli::Wifi::scan()
{
	if (!on())
		return failed("wifi is off (lf wifi on)");

	Buffer before { };
	bool const had_list = read_file(aps_path, before);

	Text message { };
	if (lf_request("wifi_scan_on", { }, REQUEST_TIMEOUT_S, message) != OK)
		return failed(message.string());

	Buffer buffer { };
	bool   has_list = false;
	for (unsigned ms = 0; ms < SCAN_TIMEOUT_S*1000; ms += 500) {
		usleep(500*1000);
		has_list = read_file(aps_path, buffer);
		if (has_list && (!had_list || buffer.size() != before.size()
		              || memcmp(buffer.start(), before.start(), buffer.size()) != 0))
			break;
	}

	if (lf_request("wifi_scan_off", { }, REQUEST_TIMEOUT_S, message) != OK)
		return failed(message.string());

	if (!has_list)
		return failed("no scan yet: ", aps_path);

	Node const aps { buffer.span() };

	/* collect, then sort by quality (insertion sort, best first) */
	struct Entry { Ssid ssid { }; Value prot { }; unsigned quality = 0; bool saved = false; };

	enum { MAX = 64 };
	static Entry entry[MAX];
	unsigned count = 0;
	int      width = 0;

	aps.for_each_sub_node("accesspoint", [&] (Node const &ap) {
		if (count == MAX)
			return;

		Ssid  const ssid = ap.attribute_value("ssid", Ssid());
		Entry const e { ssid, protection(ap), ap.attribute_value("quality", 0u),
		                saved(ssid) };

		unsigned i = count++;
		for (; i > 0 && entry[i - 1].quality < e.quality; i--)
			entry[i] = entry[i - 1];
		entry[i] = e;

		width = Genode::max(width, int(e.ssid.length()) - 1);
	});

	for (unsigned i = 0; i < count; i++)
		printf("%-*s  %-4s  %3u%s\n", width, entry[i].ssid.string(),
		       entry[i].prot.string(), entry[i].quality,
		       entry[i].saved ? "  saved" : "");

	return OK;
}


inline int Loeffeli::Wifi::status()
{
	Driver const d = driver();
	if (d == Driver::MISSING)
		return failed("no child wifi in ", board_path);

	printf("wifi: %s\n", on() ? "on" : "off");
	if (!on())
		return OK;

	bool connected = false;
	Buffer buffer { };
	if (!read_file(state_path, buffer)) {
		printf("state: unknown\n");
	} else {
		Node(buffer.span()).with_optional_sub_node("accesspoint", [&] (Node const &ap) {

			Value const state = ap.attribute_value("state", Value("unknown"));
			connected = (state == "connected");
			printf("state: %s%s%s\n", state.string(),
			       ap.attribute_value("auth_failure", false) ? " (authentication failed)" : "",
			       ap.attribute_value("not_found",    false) ? " (not found)" : "");

			if (state == "disconnected")
				return;

			printf("ssid: %s\n", ap.attribute_value("ssid", Ssid()).string());
			if (ap.has_attribute("quality"))
				printf("signal: %u\n", ap.attribute_value("quality", 0u));
		});
	}

	Value ipv4 { };
	if (read_file(network_path, buffer))
		Node(buffer.span()).for_each_sub_node("domain", [&] (Node const &domain) {
			if (domain.attribute_value("name", Value()) == "wifi")
				ipv4 = domain.attribute_value("ipv4", Value()); });

	/* the uplink keeps its address for a while after a disconnect */
	bool const ready = connected && ipv4.length() > 1 && ipv4 != "0.0.0.0/32";
	printf("ipv4: %s\n", ready ? ipv4.string() : "none");
	return OK;
}


inline int Loeffeli::Wifi::connect(char const *ssid, char const *passphrase)
{
	if (!on())
		return failed("wifi is off (lf wifi on)");

	/* the state report before the write, to tell a new one from it */
	Buffer before { };
	read_file(state_path, before);

	Buffer config_before { };
	read_file(config_path, config_before);

	Text message { };
	if (lf_request_node("wifi_connect", [&] (Genode::Generator &g) {
		g.attribute("ssid", ssid);
		if (passphrase)
			g.attribute("passphrase", passphrase); },
		REQUEST_TIMEOUT_S, message, [] (Node const &) { }) != OK)
		return failed(message.string());

	/* whether Chacheli changed the driver's config */
	bool changed = true;
	{
		Buffer config { };
		if (read_file(config_path, config))
			changed = config.size() != config_before.size()
			       || memcmp(config.start(), config_before.start(), config.size()) != 0;
	}

	using Request_detail::now_ms;
	unsigned long const end_ms = now_ms() + CONNECT_TIMEOUT_S*1000ul;

	Value state { "unknown" };
	while (now_ms() < end_ms) {

		Buffer buffer { };
		if (read_file(state_path, buffer)) {

			/* an unchanged report predates the write */
			bool const fresh = buffer.size() != before.size()
			                || memcmp(buffer.start(), before.start(), buffer.size()) != 0;

			bool connected = false, auth_failure = false, not_found = false;
			Node(buffer.span()).with_optional_sub_node("accesspoint", [&] (Node const &ap) {
				if (ap.attribute_value("ssid", Ssid()) != ssid)
					return;
				state        = ap.attribute_value("state", Value("unknown"));
				connected    = (state == "connected");
				auth_failure = ap.attribute_value("auth_failure", false);
				not_found    = ap.attribute_value("not_found",    false); });

			/* an unchanged config leaves an existing connection alone */
			if (connected && (fresh || !changed)) {
				printf("connected to %s\n", ssid);
				return OK;
			}
			if (auth_failure && fresh)
				return failed("authentication failed (wrong passphrase?): ", ssid);
			if (not_found    && fresh) return failed("access point not found: ", ssid);
		}
		usleep(200*1000);
	}

	fprintf(stderr, "not connected after %u s (state: %s): %s; a wrong "
	        "passphrase or the access point does not answer\n",
	        CONNECT_TIMEOUT_S, state.string(), ssid);
	return FAILED;
}


inline int Loeffeli::Wifi::disconnect() { return request("wifi_disconnect"); }


inline int Loeffeli::Wifi::forget(char const *ssid)
{
	Text message { };
	if (lf_request_node("wifi_forget", [&] (Genode::Generator &g) {
		g.attribute("ssid", ssid); },
		REQUEST_TIMEOUT_S, message, [] (Node const &) { }) != OK)
		return failed(message.string());
	printf("%s\n", message.string());
	return OK;
}

#endif /* _WIFI_H_ */
