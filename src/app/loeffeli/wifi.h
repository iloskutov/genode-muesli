/*
 * \brief  'lf wifi': the WiFi driver, its access points and connection
 * \author Ivan Loskutov
 * \date   2026-10-25
 *
 * WiFi is the child 'wifi' of the option of its own /model/option/wifi
 * ('enabled: no' in the image; not in the board option, whose saved copy
 * would hide the image's next board option). The first 'on' sets its 'enabled' attribute
 * with the edit of Sculpt's 'nic_target' (gems/src/app/sculpt_manager/
 * main.cc), depot_deploy then starts the driver; no other child is
 * restarted. 'off' blocks the radio ('rfkill: yes' in the driver's config
 * /model/child/wifi, which disconnects) and leaves the driver running,
 * 'on' unblocks it again: on the Pixel a second start of the driver in the
 * same boot hangs the PCIe link of the chip (the vendor's driver resets
 * it only in its power-off, which a driver that is killed never reaches). 'scan' prints the driver's report /report/wifi/accesspoints
 * (ssid, protection, quality), best quality first; the driver scans by
 * itself ('scan_interval').
 *
 * 'connect' and 'disconnect' write the driver's config /model/child/wifi
 * as Sculpt's 'Network::wifi_connect' and 'wifi_disconnect' do
 * (sculpt_manager/network.h), but only while the file says 'managed: yes'
 * (or is empty), else it is the user's file and lf leaves it alone. The
 * protection comes from the access point in the scan, as in Sculpt. The
 * passphrase is an argument only, lf never reads stdin; it is stored in
 * plain text in /model/child/wifi, as in Sculpt. 'connect' waits up to
 * CONNECT_TIMEOUT_S for the driver's /report/wifi/state to say
 * 'connected', or ends early on an authentication failure.
 *
 * 'status' (also without a subcommand) prints whether the driver is on, its state report and the
 * IPv4 address of the router's uplink domain (/report/network/state, the
 * driver's uplink session is in that domain).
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
		"lf wifi [on|off|scan|status|disconnect | connect <ssid> [<passphrase>]]";

	static constexpr char const *board_path   = "/model/option/wifi";
	static constexpr char const *config_path  = "/model/child/wifi";
	static constexpr char const *aps_path     = "/report/wifi/accesspoints";
	static constexpr char const *state_path   = "/report/wifi/state";
	static constexpr char const *network_path = "/report/network/state";
	static constexpr char const *firmware_path =
		"/data/proprietary/vendor/firmware/fw_bcmdhd.bin";

	static constexpr unsigned CONNECT_TIMEOUT_S = 30;

	using Ssid  = Genode::String<64>;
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

	/**
	 * Return true if HID can hold 'text' as an attribute value
	 *
	 * The HID generator drops a value with a control character or '|'.
	 */
	static inline bool hid_value(char const *text)
	{
		for (char const *c = text; *c; c++)
			if (!(*c & 0xe0) || *c == 0x7f || *c == '|')
				return false;
		return true;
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
}


inline int Loeffeli::Wifi::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub)
		return status();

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


namespace Loeffeli::Wifi {

	/**
	 * Return true if /model/child/wifi is managed by lf ('managed: yes')
	 *
	 * A missing or empty file counts as managed, as in Sculpt's
	 * 'Managed_config'.
	 */
	static inline bool managed()
	{
		Buffer buffer { };
		if (!read_file(config_path, buffer))
			return true;
		Node const config { buffer.span() };
		return config.has_type("empty") || config.attribute_value("managed", false);
	}

	/**
	 * Write /model/child/wifi as Sculpt's 'Network' does
	 *
	 * \param network_fn  generates the 'network' node, none if empty
	 * \param changed     false if the file had this content already
	 */
	static inline bool write_config(auto const &network_fn, bool &changed)
	{
		bool const rfkill = rfkilled();

		Buffer old { };
		bool const had_file = read_file(config_path, old);

		char buf[1024];
		Genode::Generator::Result const result =
			Genode::Generator::generate({ buf, sizeof(buf) }, "wifi",
				[&] (Genode::Generator &g) {
					g.attribute("managed", "yes");
					if (rfkill)
						g.attribute("rfkill", true);
					g.attribute("scan_interval", 10U);
					g.attribute("update_quality_interval", 30U);
					g.attribute("verbose", false);
					g.attribute("log_level", "error");
					network_fn(g); });

		size_t const len = result.convert<size_t>(
			[&] (size_t n)             { return n; },
			[&] (Genode::Buffer_error) { return size_t(0); });

		changed = !had_file || old.size() != len || memcmp(old.start(), buf, len) != 0;

		return len && write_file(config_path, { buf, len });
	}
}


inline int Loeffeli::Wifi::switch_driver(bool on)
{
	Driver const d = driver();
	if (d == Driver::MISSING)
		return failed("no child wifi in ", board_path);

	/* the radio: 'rfkill' in the driver's config, kept by write_config */
	if (rfkilled() == on) {
		if (!managed())
			return failed("not managed by lf (no 'managed: yes'): ", config_path);

		/* no config yet: one without a network to edit */
		Buffer buffer { };
		bool changed = false;
		if ((!read_file(config_path, buffer) || Node(buffer.span()).has_type("empty"))
		 && !write_config([] (Genode::Generator &) { }, changed))
			return failed("cannot write ", config_path);

		if (!edit_hid(config_path, [&] (Hid_edit &edit) {
			edit.adjust({ "wifi | : rfkill" }, Value(),
				[&] (Value const &) { return on ? "no" : "yes"; }); }))
			return FAILED;
	}

	if (!on || d == Driver::ON)
		return OK;

	/* the firmware is not in the image: 'lf proprietary import' brings it */
	if (access(firmware_path, F_OK) != 0)
		return failed("wifi firmware missing: run 'lf proprietary import'");

	if (!edit_hid(board_path, [&] (Hid_edit &edit) {
		edit.adjust({ "option | + child wifi | : enabled" }, Value(),
			[&] (Value const &) { return "yes"; }); }))
		return FAILED;

	return OK;
}


inline int Loeffeli::Wifi::scan()
{
	if (!on())
		return failed("wifi is off (lf wifi on)");

	Buffer buffer { };
	if (!read_file(aps_path, buffer))
		return failed("no scan yet: ", aps_path);

	Node const aps { buffer.span() };

	/* collect, then sort by quality (insertion sort, best first) */
	struct Entry { Ssid ssid { }; Value prot { }; unsigned quality = 0; };

	enum { MAX = 64 };
	static Entry entry[MAX];
	unsigned count = 0;
	int      width = 0;

	aps.for_each_sub_node("accesspoint", [&] (Node const &ap) {
		if (count == MAX)
			return;

		Entry const e { ap.attribute_value("ssid", Ssid()), protection(ap),
		                ap.attribute_value("quality", 0u) };

		unsigned i = count++;
		for (; i > 0 && entry[i - 1].quality < e.quality; i--)
			entry[i] = entry[i - 1];
		entry[i] = e;

		width = Genode::max(width, int(e.ssid.length()) - 1);
	});

	for (unsigned i = 0; i < count; i++)
		printf("%-*s  %-4s  %3u\n", width, entry[i].ssid.string(),
		       entry[i].prot.string(), entry[i].quality);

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
			if (domain.attribute_value("name", Value()) == "uplink")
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

	if (!managed())
		return failed("not managed by lf (no 'managed: yes'): ", config_path);

	if (!hid_value(ssid))
		return failed("the ssid has '|' or a control character");

	/* the access point of the scan with this ssid */
	Value prot { };
	{
		Buffer buffer { };
		if (!read_file(aps_path, buffer))
			return failed("no scan yet: ", aps_path);

		Node(buffer.span()).for_each_sub_node("accesspoint", [&] (Node const &ap) {
			if (ap.attribute_value("ssid", Ssid()) == ssid)
				prot = protection(ap); });
	}

	if (prot.length() <= 1)
		return failed("no such access point in the scan (lf wifi scan): ", ssid);

	bool const protect = (prot != "NONE");

	if (protect && !passphrase)
		return failed("the access point is protected, give the passphrase: ", ssid);

	if (!protect && passphrase)
		return failed("the access point is not protected, give no passphrase: ", ssid);

	if (protect) {
		size_t const len = strlen(passphrase);
		if (len < 8 || len > 63)
			return failed("a WPA passphrase has 8 to 63 characters");
		if (!hid_value(passphrase))
			return failed("the passphrase has '|' or a control character");
	}

	/* the state report before the write, to tell a new one from it */
	Buffer before { };
	read_file(state_path, before);

	bool changed = false;
	if (!write_config([&] (Genode::Generator &g) {
		g.node("network", [&] {
			g.attribute("ssid", ssid);
			if (!protect)
				return;
			g.attribute("protection", prot);
			g.attribute("passphrase", passphrase); }); }, changed))
		return failed("cannot write ", config_path);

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


inline int Loeffeli::Wifi::disconnect()
{
	if (!managed())
		return failed("not managed by lf (no 'managed: yes'): ", config_path);

	bool changed = false;
	if (!write_config([&] (Genode::Generator &) { }, changed))
		return failed("cannot write ", config_path);

	return OK;
}

#endif /* _WIFI_H_ */
