/*
 * \brief  The WiFi driver, its connection and the saved networks
 * \author Ivan Loskutov
 * \date   2026-12-03
 *
 * WiFi is the child 'wifi' of its own option /model/option/wifi
 * ('enabled: no' in the image, not in the board option, whose saved copy
 * would hide the image's next board option). The requests of lf and of
 * the Settings app ('settings.h') edit the model as Sculpt's manager does:
 *
 *   wifi_on          unblocks the radio, and the first time sets the
 *                    child's 'enabled' (Sculpt's 'nic_target' edit), so
 *                    that depot_deploy starts the driver
 *   wifi_off         blocks the radio ('rfkill: yes' in the driver's
 *                    config /model/child/wifi, which disconnects) and
 *                    leaves the driver running: on the Pixel a second
 *                    start of the driver in the same boot hangs the PCIe
 *                    link of the chip (the vendor's driver resets it only
 *                    in its power-off, which a killed driver never
 *                    reaches)
 *   wifi_connect     'ssid', 'passphrase' unless the network is saved or
 *                    open: the driver's config gets this network, as
 *                    Sculpt's 'Network::wifi_connect'
 *                    (sculpt_manager/network.h), the protection from the
 *                    access point in the scan /report/wifi/accesspoints
 *   wifi_disconnect  the driver's config without a network
 *   wifi_forget      'ssid': the saved network is removed, and the
 *                    connection to it ended
 *
 * They are done at once: the driver's state report /report/wifi/state
 * tells whether a connection came up ('lf wifi connect' waits for it, the
 * Settings app shows it). The driver's config is edited only while it
 * says 'managed: yes' (or is empty), else it is the user's file.
 *
 * Saved networks (a MüesliOS extension, Sculpt keeps one network): every
 * 'network' node of the driver's config is an intent to join, so it holds
 * only the chosen one; the networks connected to are kept in
 * /model/wifi_networks, the last one first:
 *
 *   wifi_networks
 *   + network | ssid: Home | protection: WPA2 | passphrase: ...
 *
 * The network of the driver's config counts as saved, also if the list
 * lacks it (a config written by hand). There is no switch between them by
 * itself: after a reboot the driver joins the network of its config. As every model file, both survive a
 * reboot only by 'lf configs save'. The passphrases are plain text in the
 * model, as in Sculpt.
 *
 *   wifi_scan_on     the driver scans at once and then every 10 s, also
 *                    while connected, for the list of access points: sent
 *                    by the Settings app while its Wi-Fi page is shown, by
 *                    'lf wifi scan' until it has a list
 *   wifi_scan_off    no scans any more, as after the screen went off
 *                    ("display" of /report/lock/display)
 *
 * Without 'wifi_scan_on' nothing scans while connected ('scan_interval: 0',
 * no 'bgscan', roaming is up to the chip). While not connected, the
 * supplicant lets the chip look for the chosen network at growing intervals.
 * A scan takes 4 s: every 10 s kept the radio busy half of the time.
 *
 * 'gen_status' generates what the Settings app shows: the driver, the
 * connection, the IPv4 address of the router's domain 'wifi'
 * (/report/network/state, the driver's uplink session is in that domain),
 * the access points (one per ssid, the best quality) and the saved
 * networks, without their passphrases:
 *
 *   wifi | driver: on | state: connected | ssid: Home | quality: 70
 *        | ipv4: 192.168.1.23/24
 *   + accesspoint | ssid: Home | protection: WPA2 | quality: 70 | saved: yes
 *   + saved       | ssid: Home | protection: WPA2
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _WIFI_H_
#define _WIFI_H_

/* sculpt_manager includes */
#include <vfs.h>

/* local includes */
#include <request.h>

namespace Chacheli { class Wifi; }


class Chacheli::Wifi : Noncopyable
{
	public:

		using Ssid   = Request::Ssid;
		using Secret = Request::Secret;
		using Value  = String<32>;
		using Answer = Request::Answer;
		using State  = Request::State;

		struct Observer : Interface { virtual void wifi_changed() = 0; };

		static constexpr char const *option_path   = "/model/option/wifi";
		static constexpr char const *config_path   = "/model/child/wifi";
		static constexpr char const *networks_path = "/model/wifi_networks";
		static constexpr char const *aps_path      = "/report/wifi/accesspoints";
		static constexpr char const *state_path    = "/report/wifi/state";
		static constexpr char const *network_path  = "/report/network/state";
		static constexpr char const *display_path  = "/report/lock/display";

		enum class Driver { MISSING, ON, OFF };

	private:

		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;
		Observer    &_observer;

		/* the saved networks, the last one connected to first */
		static constexpr unsigned MAX_SAVED = 32;

		struct Saved { Ssid ssid { }; Value protection { }; Secret passphrase { }; };

		Saved    _saved[MAX_SAVED] { };
		unsigned _num_saved = 0;

		char _buf[16*1024] { };

		static constexpr unsigned SCAN_S = 10;

		bool _scanning = false;   /* 'wifi_scan_on' */

		unsigned _scan_interval() const { return _scanning ? SCAN_S : 0U; }

		/**
		 * Call 'fn(Node const &)' with the content of 'path', an empty
		 * node if there is no such file
		 */
		void _with_file(char const *path, auto const &fn)
		{
			bool found = false;
			try {
				File_content const content { _alloc, _vfs._root, path,
				                             File_content::Limit { 64*1024 } };
				content.node([&] (Node const &node) { found = true; fn(node); });
			}
			catch (...) { }
			if (!found)
				fn(Node());
		}

		bool _write(char const *path, char const *type, auto const &fn)
		{
			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, type,
				                    [&] (Generator &g) { fn(g); });

			return result.convert<bool>(
				[&] (size_t num_bytes) {
					try {
						New_file file { _vfs._root, path, { } };
						return file.append(_buf, num_bytes) == New_file::Append_result::OK;
					}
					catch (...) { return false; } },
				[&] (Buffer_error) { return false; });
		}

		void _read_saved()
		{
			_num_saved = 0;
			_with_file(networks_path, [&] (Node const &networks) {
				networks.for_each_sub_node("network", [&] (Node const &n) {
					if (_num_saved == MAX_SAVED)
						return;
					_saved[_num_saved++] = {
						.ssid       = n.attribute_value("ssid",       Ssid()),
						.protection = n.attribute_value("protection", Value()),
						.passphrase = n.attribute_value("passphrase", Secret()) }; }); });

			/* the network of the driver's config is saved as well */
			Saved const current = _current();
			if (current.ssid.valid() && _saved_index(current.ssid) < 0
			 && _num_saved < MAX_SAVED)
				_saved[_num_saved++] = current;
		}

		bool _write_saved()
		{
			return _write(networks_path, "wifi_networks", [&] (Generator &g) {
				for (unsigned i = 0; i < _num_saved; i++)
					g.node("network", [&] {
						Saved const &s = _saved[i];
						g.attribute("ssid", s.ssid);
						g.attribute("protection", s.protection);
						if (s.passphrase.valid())
							g.attribute("passphrase", s.passphrase); }); });
		}

		int _saved_index(Ssid const &ssid) const
		{
			for (unsigned i = 0; i < _num_saved; i++)
				if (_saved[i].ssid == ssid)
					return int(i);
			return -1;
		}

		/* 'network' at the top of the saved ones */
		void _save(Saved const &network)
		{
			int const found = _saved_index(network.ssid);
			unsigned i = (found >= 0) ? unsigned(found)
			           : (_num_saved < MAX_SAVED) ? _num_saved++ : MAX_SAVED - 1;
			for (; i > 0; i--)
				_saved[i] = _saved[i - 1];
			_saved[0] = network;
		}

		/**
		 * Protection of an access point as Sculpt writes it: WPA2, WPA3 or NONE
		 */
		static Value _protection(Node const &ap)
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
		static bool _hid_value(char const *text)
		{
			for (char const *c = text; *c; c++)
				if (!(*c & 0xe0) || *c == 0x7f || *c == '|')
					return false;
			return true;
		}

		bool _rfkilled()
		{
			bool result = false;
			_with_file(config_path, [&] (Node const &config) {
				result = config.attribute_value("rfkill", false); });
			return result;
		}

		/* a missing or empty file counts as managed, as in Sculpt's 'Managed_config' */
		bool _managed()
		{
			bool result = true;
			_with_file(config_path, [&] (Node const &config) {
				if (config.has_type("wifi"))
					result = config.attribute_value("managed", false); });
			return result;
		}

		/* ssid of the network in the driver's config, empty if none */
		Ssid _chosen()
		{
			Ssid result { };
			_with_file(config_path, [&] (Node const &config) {
				config.with_optional_sub_node("network", [&] (Node const &n) {
					result = n.attribute_value("ssid", Ssid()); }); });
			return result;
		}

		/**
		 * Write the driver's config as Sculpt's 'Network' does
		 *
		 * \param network  the network to join, none if 'ssid' is empty
		 */
		bool _write_config(bool rfkill, Saved const &network)
		{
			return _write(config_path, "wifi", [&] (Generator &g) {
				g.attribute("managed", "yes");
				if (rfkill)
					g.attribute("rfkill", true);
				g.attribute("scan_interval", _scan_interval());
				g.attribute("force_periodic_scan", _scanning);
				g.attribute("bgscan", "");
				g.attribute("update_quality_interval", 30U);
				g.attribute("verbose", false);
				g.attribute("log_level", "error");
				if (!network.ssid.valid())
					return;
				g.node("network", [&] {
					g.attribute("ssid", network.ssid);
					if (network.protection == "NONE")
						return;
					g.attribute("protection", network.protection);
					g.attribute("passphrase", network.passphrase); }); });
		}

		/* the network of the driver's config, empty if none */
		Saved _current()
		{
			Saved result { };
			_with_file(config_path, [&] (Node const &config) {
				config.with_optional_sub_node("network", [&] (Node const &n) {
					result = {
						.ssid       = n.attribute_value("ssid",       Ssid()),
						.protection = n.attribute_value("protection", Value("NONE")),
						.passphrase = n.attribute_value("passphrase", Secret()) }; }); });
			return result;
		}

		void _handle(Node const &) { _observer.wifi_changed(); }

		/* adapt the scans of the driver's config, not of a file of the user */
		void _adapt_scans()
		{
			bool adapt = false;
			_with_file(config_path, [&] (Node const &wifi) {
				if (wifi.has_type("wifi") && wifi.attribute_value("managed", false))
					adapt = wifi.attribute_value("scan_interval", ~0U) != _scan_interval()
					     || wifi.attribute_value("force_periodic_scan", false) != _scanning
					     || wifi.attribute_value("bgscan", Value("default")) != ""; });

			if (adapt)
				_vfs.edit(config_path, [&] (Hid_edit &edit) {
					edit.adjust("wifi | : scan_interval", 0U,
						[&] (unsigned) { return _scan_interval(); });
					edit.adjust("wifi | : force_periodic_scan", false,
						[&] (bool) { return _scanning; });
					edit.adjust("wifi | : bgscan", Value(),
						[&] (Value const &) { return Value(""); }); });
		}

		void _handle_display(Node const &config)
		{
			if (config.attribute_value("display", Value("on")) != "off")
				return;
			_scanning = false;
			_adapt_scans();
		}

		void _handle_config(Node const &)
		{
			_adapt_scans();
			_observer.wifi_changed();
		}

		Sculpt::Vfs::Handler<Wifi> _option_handler   { _vfs, option_path,   *this, &Wifi::_handle };
		Sculpt::Vfs::Handler<Wifi> _config_handler   { _vfs, config_path,   *this, &Wifi::_handle_config };
		Sculpt::Vfs::Handler<Wifi> _state_handler    { _vfs, state_path,    *this, &Wifi::_handle };
		Sculpt::Vfs::Handler<Wifi> _aps_handler      { _vfs, aps_path,      *this, &Wifi::_handle };
		Sculpt::Vfs::Handler<Wifi> _network_handler  { _vfs, network_path,  *this, &Wifi::_handle };
		Sculpt::Vfs::Handler<Wifi> _display_handler  { _vfs, display_path,  *this, &Wifi::_handle_display };

		static Answer _failed(auto &&... args) { return { State::FAILED, { args... } }; }
		static Answer _done  (auto &&... args) { return { State::DONE,   { args... } }; }

		Answer _switch(bool on);
		Answer _connect(Ssid const &, Secret const &);
		Answer _disconnect();
		Answer _forget(Ssid const &);
		Answer _scan(bool on);

	public:

		Wifi(Allocator &alloc, Sculpt::Vfs &vfs, Observer &observer)
		: _alloc(alloc), _vfs(vfs), _observer(observer) { }

		/**
		 * Whether the option has a child 'wifi' and whether it is enabled
		 */
		Driver driver()
		{
			Driver result = Driver::MISSING;
			_with_file(option_path, [&] (Node const &option) {
				option.for_each_sub_node("child", [&] (Node const &child) {
					if (child.attribute_value("name", Value()) == "wifi")
						result = child.attribute_value("enabled", true) ? Driver::ON
						                                                : Driver::OFF; }); });
			return result;
		}

		/* the driver runs and its radio is not blocked */
		bool on() { return driver() == Driver::ON && !_rfkilled(); }

		/**
		 * Perform a request of WiFi, false if 'request' is none
		 */
		bool perform(Request const &request, Answer &answer)
		{
			Request::Action const &a = request.action;

			if      (a == "wifi_on")         answer = _switch(true);
			else if (a == "wifi_off")        answer = _switch(false);
			else if (a == "wifi_connect")    answer = _connect(request.ssid, request.passphrase);
			else if (a == "wifi_disconnect") answer = _disconnect();
			else if (a == "wifi_forget")     answer = _forget(request.ssid);
			else if (a == "wifi_scan_on")    answer = _scan(true);
			else if (a == "wifi_scan_off")   answer = _scan(false);
			else return false;

			return true;
		}

		/**
		 * IPv4 address of the router's domain 'wifi', empty without one
		 */
		Value uplink_ipv4()
		{
			Value ipv4 { };
			_with_file(network_path, [&] (Node const &state) {
				state.for_each_sub_node("domain", [&] (Node const &domain) {
					if (domain.attribute_value("name", Value()) == "wifi")
						ipv4 = domain.attribute_value("ipv4", Value()); }); });

			if (ipv4.length() <= 1 || ipv4 == "0.0.0.0/32")
				return { };
			return ipv4;
		}

		void gen_status(Generator &g);
};


inline Chacheli::Wifi::Answer Chacheli::Wifi::_switch(bool on)
{
	Driver const d = driver();
	if (d == Driver::MISSING)
		return _failed("no WiFi driver (no child wifi in ", option_path, ")");

	/* the radio: 'rfkill' in the driver's config */
	if (_rfkilled() == on) {
		if (!_managed())
			return _failed("not managed (no 'managed: yes'): ", config_path);
		if (!_write_config(!on, _current()))
			return _failed("cannot write ", config_path);
	}

	if (on && d == Driver::OFF)
		_vfs.edit(option_path, [&] (Hid_edit &edit) {
			edit.adjust({ "option | + child wifi | : enabled" }, Value(),
				[&] (Value const &) { return "yes"; }); });

	return _done("wifi ", on ? "on" : "off");
}


inline Chacheli::Wifi::Answer
Chacheli::Wifi::_connect(Ssid const &ssid, Secret const &passphrase)
{
	if (!on())
		return _failed("wifi is off");

	if (!_managed())
		return _failed("not managed (no 'managed: yes'): ", config_path);

	if (!ssid.valid())
		return _failed("no ssid");

	if (!_hid_value(ssid.string()))
		return _failed("the ssid has '|' or a control character");

	_read_saved();
	int const saved = _saved_index(ssid);

	/* the access point of the scan with this ssid, a saved one needs none */
	Value prot { };
	if (saved >= 0)
		prot = _saved[saved].protection;
	_with_file(aps_path, [&] (Node const &aps) {
		aps.for_each_sub_node("accesspoint", [&] (Node const &ap) {
			if (ap.attribute_value("ssid", Ssid()) == ssid)
				prot = _protection(ap); }); });

	if (!prot.valid())
		return _failed("no such access point in the scan: ", ssid);

	bool const protect = (prot != "NONE");

	Secret secret = passphrase;
	if (protect && !secret.valid() && saved >= 0)
		secret = _saved[saved].passphrase;

	if (protect && !secret.valid())
		return _failed("the access point is protected, give the passphrase: ", ssid);

	if (!protect && passphrase.valid())
		return _failed("the access point is not protected, give no passphrase: ", ssid);

	if (protect) {
		size_t const len = secret.length() - 1;
		if (len < 8 || len > 63)
			return _failed("a WPA passphrase has 8 to 63 characters");
		if (!_hid_value(secret.string()))
			return _failed("the passphrase has '|' or a control character");
	}

	Saved const network { .ssid = ssid, .protection = prot,
	                      .passphrase = protect ? secret : Secret() };

	if (!_write_config(_rfkilled(), network))
		return _failed("cannot write ", config_path);

	_save(network);
	if (!_write_saved())
		return _failed("cannot write ", networks_path);

	return _done("connecting to ", ssid);
}


inline Chacheli::Wifi::Answer Chacheli::Wifi::_disconnect()
{
	if (!_managed())
		return _failed("not managed (no 'managed: yes'): ", config_path);

	if (!_write_config(_rfkilled(), Saved()))
		return _failed("cannot write ", config_path);

	return _done("disconnected");
}


inline Chacheli::Wifi::Answer Chacheli::Wifi::_forget(Ssid const &ssid)
{
	_read_saved();
	int const i = _saved_index(ssid);
	if (i < 0)
		return _failed("no saved network ", ssid);

	if (_chosen() == ssid) {
		Answer const answer = _disconnect();
		if (answer.state == State::FAILED)
			return answer;
	}

	for (unsigned j = unsigned(i); j + 1 < _num_saved; j++)
		_saved[j] = _saved[j + 1];
	_saved[--_num_saved] = Saved();

	if (!_write_saved())
		return _failed("cannot write ", networks_path);

	return _done("forgot ", ssid);
}


inline Chacheli::Wifi::Answer Chacheli::Wifi::_scan(bool on)
{
	_scanning = on;
	_adapt_scans();
	return _done("scanning ", on ? "on" : "off");
}


inline void Chacheli::Wifi::gen_status(Generator &g)
{
	Driver const d = driver();

	g.node("wifi", [&] {
		g.attribute("driver", d == Driver::MISSING ? "missing"
		                    : on()                 ? "on" : "off");
		if (!on())
			return;

		bool connected = false;
		_with_file(state_path, [&] (Node const &state) {
			state.with_optional_sub_node("accesspoint", [&] (Node const &ap) {
				Value const s = ap.attribute_value("state", Value());
				connected = (s == "connected");
				if (s.valid())
					g.attribute("state", s);
				if (s.valid() && s != "disconnected")
					g.attribute("ssid", ap.attribute_value("ssid", Ssid()));
				if (ap.has_attribute("quality"))
					g.attribute("quality", ap.attribute_value("quality", 0u));
				if (ap.attribute_value("auth_failure", false))
					g.attribute("auth_failure", true);
				if (ap.attribute_value("not_found", false))
					g.attribute("not_found", true); }); });

		/* the uplink keeps its address for a while after a disconnect */
		Value const ipv4 = uplink_ipv4();
		if (connected && ipv4.valid())
			g.attribute("ipv4", ipv4);

		_read_saved();

		/* one access point per ssid, the best quality, best first */
		struct Ap { Ssid ssid { }; Value protection { }; unsigned quality = 0; };
		static constexpr unsigned MAX_APS = 32;
		Ap       aps[MAX_APS] { };
		unsigned num_aps = 0;

		_with_file(aps_path, [&] (Node const &report) {
			report.for_each_sub_node("accesspoint", [&] (Node const &node) {
				Ap const ap { .ssid       = node.attribute_value("ssid", Ssid()),
				              .protection = _protection(node),
				              .quality    = node.attribute_value("quality", 0u) };
				if (!ap.ssid.valid())
					return;

				/* the entry of the ssid, else a new one */
				unsigned i = 0;
				while (i < num_aps && aps[i].ssid != ap.ssid)
					i++;
				if (i < num_aps && aps[i].quality >= ap.quality)
					return;
				if (i == num_aps) {
					if (num_aps == MAX_APS)
						return;
					num_aps++;
				}

				/* move it up to its place */
				for (; i > 0 && aps[i - 1].quality < ap.quality; i--)
					aps[i] = aps[i - 1];
				aps[i] = ap; }); });

		for (unsigned i = 0; i < num_aps; i++)
			g.node("accesspoint", [&] {
				g.attribute("ssid",       aps[i].ssid);
				g.attribute("protection", aps[i].protection);
				g.attribute("quality",    aps[i].quality);
				if (_saved_index(aps[i].ssid) >= 0)
					g.attribute("saved", true); });

		for (unsigned i = 0; i < _num_saved; i++)
			g.node("saved", [&] {
				g.attribute("ssid", _saved[i].ssid);
				g.attribute("protection", _saved[i].protection); });
	});
}

#endif /* _WIFI_H_ */
