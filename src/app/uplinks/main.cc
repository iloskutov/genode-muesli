/*
 * \brief  Uplinks: the NIC router's uplink, WiFi first, else mobile data
 * \author Ivan Loskutov
 * \date   2026-12-04
 *
 * The NIC router has a domain per uplink: 'wifi' (the WiFi driver's
 * session, on Qemu the second network card), with an address by DHCP, and
 * 'mobile' (the modem driver's session), a point-to-point link without ARP
 * with the address of the mobile-data context. Uplinks generates the
 * router's config from the template ROM "network", in which the domain
 * name 'uplink' (a rule's or a NAT's 'domain', a DHCP server's
 * 'dns_config_from') means the active uplink:
 *
 *   wifi    while its domain has an IPv4 address (the router's state
 *           report, ROM "router_state") and the WiFi driver is connected
 *           (its state report, ROM "wifi_state", if there is one: the
 *           router keeps the address of a disconnected WiFi for a while;
 *           on Qemu a network card stands for the WiFi, without report)
 *   mobile  else, while the data context of the modem is active (ROM
 *           "modem_state": its 'ifname' and the address and DNS servers of
 *           its 'ipv4')
 *   wifi    else
 *
 * Other domains name an uplink by its own name, e.g. a domain of the apps
 * that may use WiFi only. While 'mobile' is not active, its domain is left
 * out; while it is, the domain gets the context's address, a gateway (any
 * address: the link is point to point) and 'use_arp: no', and a DHCP
 * server with 'dns_config_from: uplink' names the context's DNS servers
 * instead.
 *
 * With a node 'modem' in the config, uplinks also generates the modem
 * driver's config: the content of that node, and '+ uplink | interface:
 * <ifname>' while the data context is active, so that the driver opens the
 * Uplink session of the context's interface.
 *
 * Reports: "router_config" and "modem_config", anew only when their
 * content changes (the router reports its state every few seconds).
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/log.h>
#include <os/reporter.h>

namespace Uplinks {

	using namespace Genode;

	struct Mobile;
	struct Report;
	struct Main;
}


/**
 * The active data context of the modem
 */
struct Uplinks::Mobile
{
	using Value = String<64>;

	static constexpr unsigned MAX_DNS = 4;

	bool     active = false;
	Value    ifname { }, address { };
	Value    dns[MAX_DNS] { };
	unsigned dns_count = 0;

	/*
	 *   modem | ...
	 *   + data
	 *     + context | state: active | ifname: rmnet1 | ...
	 *       + ipv4 | address: 100.64.12.34/32 | dns: 1.1.1.1,8.8.8.8
	 */
	static Mobile from_state(Node const &modem)
	{
		Mobile m { };
		modem.with_optional_sub_node("data", [&] (Node const &data) {
			data.for_each_sub_node("context", [&] (Node const &context) {
				if (m.active || context.attribute_value("state", Value()) != "active")
					return;
				context.with_optional_sub_node("ipv4", [&] (Node const &ipv4) {
					m.ifname  = context.attribute_value("ifname", Value());
					m.address = ipv4.attribute_value("address", Value());

					/* the DNS servers, separated by commas */
					String<256> const list = ipv4.attribute_value("dns", String<256>());
					char const *s = list.string();
					while (*s && m.dns_count < MAX_DNS) {
						size_t n = 0;
						while (s[n] && s[n] != ',') n++;
						if (n)
							m.dns[m.dns_count++] = Value(Cstring(s, n));
						s += n + (s[n] == ',');
					}
				});
				m.active = m.ifname.valid() && m.address.valid();
			});
		});
		return m;
	}
};


/**
 * A report generated anew only when its content changes
 */
struct Uplinks::Report : Noncopyable
{
	Expanding_reporter _reporter;

	char   _buf [16*1024] { };
	char   _last[sizeof(_buf)] { };
	size_t _last_size = 0;

	Report(Env &env, char const *label) : _reporter(env, "config", label) { }

	void generate(auto const &fn)
	{
		Generator::Result const result =
			Generator::generate({ _buf, sizeof(_buf) }, "config",
			                    [&] (Generator &g) { fn(g); });

		result.with_result(
			[&] (size_t num_bytes) {
				if (num_bytes == _last_size && !memcmp(_buf, _last, num_bytes))
					return;
				memcpy(_last, _buf, num_bytes);
				_last_size = num_bytes;

				Node const node { Span(_last, _last_size) };
				_reporter.generate([&] (Generator &g) {
					g.node_attributes(node);
					g.append_node_content(node); }); },
			[&] (Buffer_error) { warning("config exceeds the buffer of its report"); });
	}
};


struct Uplinks::Main
{
	using Name  = String<32>;
	using Value = Mobile::Value;

	Env &_env;

	Attached_rom_dataspace _config       { _env, "config" };
	Attached_rom_dataspace _network      { _env, "network" };
	Attached_rom_dataspace _router_state { _env, "router_state" };
	Attached_rom_dataspace _wifi_state   { _env, "wifi_state" };
	Attached_rom_dataspace _modem_state  { _env, "modem_state" };

	Report _router_config { _env, "router_config" };
	Report _modem_config  { _env, "modem_config" };

	Name _active { };   /* the last one logged */

	static bool _is(Node::Attribute const &attr, char const *s)
	{
		size_t const n = strlen(s);
		return attr.value.num_bytes == n && !strcmp(attr.value.start, s, n);
	}

	static bool _tag(Node::Attribute const &attr, char const *s)
	{
		size_t const n = strlen(s);
		return attr.tag.num_bytes == n && !strcmp(attr.tag.start, s, n);
	}

	bool _wifi_up()
	{
		bool up = false;
		_router_state.node().for_each_sub_node("domain", [&] (Node const &domain) {
			if (domain.attribute_value("name", Name()) != "wifi")
				return;
			Value const ipv4 = domain.attribute_value("ipv4", Value());
			up = ipv4.valid() && ipv4 != "0.0.0.0/32"; });

		/* the driver's word, if it reports */
		Node const &wifi = _wifi_state.node();
		if (wifi.has_type("state")) {
			bool connected = false;
			wifi.for_each_sub_node("accesspoint", [&] (Node const &ap) {
				if (ap.attribute_value("state", Name()) == "connected")
					connected = true; });
			up = up && connected;
		}
		return up;
	}

	/**
	 * Copy 'node' with 'uplink' resolved to 'active'
	 */
	void _copy(Generator &g, Node const &node, Name const &active, Mobile const &mobile)
	{
		bool const static_dns = node.has_type("dhcp-server") && active == "mobile"
		                     && node.attribute_value("dns_config_from", Name()) == "uplink";

		g.node(node.type().string(), [&] {
			node.for_each_attribute([&] (Node::Attribute const &attr) {
				bool const uplink = _is(attr, "uplink")
				                 && (_tag(attr, "domain") || _tag(attr, "dns_config_from"));
				if (uplink && static_dns && _tag(attr, "dns_config_from"))
					return;
				if (uplink) {
					g.attribute(String<32>(Cstring(attr.tag.start, attr.tag.num_bytes)).string(),
					            active);
					return;
				}
				g.attribute(String<32>(Cstring(attr.tag.start, attr.tag.num_bytes)).string(),
				            attr.value.start, attr.value.num_bytes); });

			/* the context's DNS servers, before the other sub nodes */
			if (static_dns)
				for (unsigned i = 0; i < mobile.dns_count; i++)
					g.node("dns-server", [&] { g.attribute("ip", mobile.dns[i]); });

			if (node.has_type("domain") && node.attribute_value("name", Name()) == "mobile") {
				g.attribute("interface", mobile.address);
				g.attribute("gateway",   "10.0.0.1");
				g.attribute("use_arp",   false);
			}

			node.for_each_sub_node([&] (Node const &sub) {
				_copy(g, sub, active, mobile); }); });
	}

	void _update()
	{
		_config      .update();
		_network     .update();
		_router_state.update();
		_wifi_state  .update();
		_modem_state .update();

		Mobile const mobile = Mobile::from_state(_modem_state.node());

		Name const active = _wifi_up()     ? "wifi"
		                  : mobile.active ? "mobile" : "wifi";

		if (active != _active) {
			if (active == "mobile")
				log("uplink: mobile (", mobile.ifname, " ", mobile.address, ")");
			else
				log("uplink: ", active);
			_active = active;
		}

		Node const &network = _network.node();
		_router_config.generate([&] (Generator &g) {
			g.node_attributes(network);
			network.for_each_sub_node([&] (Node const &node) {
				if (node.has_type("domain") && !mobile.active
				 && node.attribute_value("name", Name()) == "mobile")
					return;
				_copy(g, node, active, mobile); }); });

		_config.node().with_optional_sub_node("modem", [&] (Node const &modem) {
			_modem_config.generate([&] (Generator &g) {
				g.node_attributes(modem);
				modem.for_each_sub_node([&] (Node const &node) { g.append_node(node); });
				if (mobile.active)
					g.node("uplink", [&] { g.attribute("interface", mobile.ifname); }); }); });
	}

	Signal_handler<Main> _handler { _env.ep(), *this, &Main::_update };

	Main(Env &env) : _env(env)
	{
		_config      .sigh(_handler);
		_network     .sigh(_handler);
		_router_state.sigh(_handler);
		_wifi_state  .sigh(_handler);
		_modem_state .sigh(_handler);
		_update();
	}
};


void Component::construct(Genode::Env &env) { static Uplinks::Main main(env); }
