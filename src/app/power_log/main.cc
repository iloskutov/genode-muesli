/*
 * \brief  Log of the power draw, one FXT file per boot
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * Appends each update of the ROMs "power" and "battery" as counters to
 * /power/<boot>/power.fxt of its VFS, for Perfetto. At the start, it
 * removes the oldest boot directories so that 'boots' remain with the new
 * one.
 *
 * "power" holds the average power of each rail over the last 'ms' (report
 * of gs201_platform: 'rail' nodes with 'name', 'subsys', 'uw'). Its
 * counters are those of the process "power", "<subsys> <name>" and
 * "total" in mW, at the start of that period, so that a value holds for
 * the time it was measured over. "battery" (max77759_battery: 'percent',
 * 'voltage_mv', 'current_ma', 'temp_c') gives the counters of the process
 * "battery", among them "draw" in mW: the power the phone takes from the
 * battery, negative while it charges.
 *
 * The time of the records is the system counter (cntvct), as in the traces
 * of fxt_trace.
 *
 *   config | boots: 10
 *     + vfs | + fs
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <os/vfs.h>
#include <fxt/record.h>
#include <mueslios/boot_dirs.h>

namespace Power_log {
	using namespace Genode;
	struct Main;
}


struct Power_log::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Root_directory _root = _config.node().with_sub_node("vfs",
		[&] (Node const &vfs) -> Root_directory { return { _env, _heap, vfs }; },
		[&] ()                -> Root_directory { return { _env, _heap }; });

	Mueslios::Boot_dirs _dirs { _root, "/power",
	                            _config.node().attribute_value("boots", 10u) };

	using Path = Directory::Path;

	Path const _file { _dirs.path(_dirs.current), "/power.fxt" };

	Vfs::Timestamp const _ts { 0 };

	enum : uint64_t { POWER_KOID = 1, BATTERY_KOID = 2 };

	enum { BUF = 8192, MAX_RECORD = 256 };
	char _buf[BUF];

	Fxt::Writer _writer { _buf };

	void _flush()
	{
		if (!_writer.pos)
			return;
		try {
			Append_file file { _root, _file, _ts };
			if (file.append(_buf, _writer.pos) != Append_file::Append_result::OK)
				warning("write to ", _file, " failed");
		}
		catch (...) { warning("cannot open ", _file); }
		_writer.pos = 0;
	}

	void _counter(uint64_t koid, char const *name, char const *arg,
	              double value, uint64_t time)
	{
		if (_writer.pos + MAX_RECORD > BUF)
			_flush();

		uint64_t bits = 0;
		memcpy(&bits, &value, sizeof(bits));

		Fxt::Writer::Arg const a { arg, Fxt::ARG_DOUBLE, bits };
		_writer.event(Fxt::EVENT_COUNTER, time, koid, koid,
		              name, Fxt::length(name, 64), &a, 0);
	}

	void _process(uint64_t koid, char const *name) {
		_writer.kernel_object(koid, name, Fxt::length(name, 32), false, 0); }

	uint64_t const _ticks_per_ms = Fxt::ticks_per_second() / 1000;

	Attached_rom_dataspace _power   { _env, "power" };
	Attached_rom_dataspace _battery { _env, "battery" };

	void _handle_power()
	{
		_power.update();
		Node const &node = _power.node();
		if (!node.has_type("power"))
			return;

		uint64_t const ms   = node.attribute_value("ms", 0ull);
		uint64_t const now  = Fxt::ticks();
		uint64_t const time = now - min(now, ms*_ticks_per_ms);

		double total_mw = 0;
		node.for_each_sub_node("rail", [&] (Node const &rail) {
			using Name = String<64>;
			double const mw = double(rail.attribute_value("uw", 0ull)) / 1000;
			Name const name(rail.attribute_value("subsys", Name()), " ",
			                rail.attribute_value("name",   Name()));
			_counter(POWER_KOID, name.string(), "mW", mw, time);
			total_mw += mw;
		});
		_counter(POWER_KOID, "total", "mW", total_mw, time);
		_flush();
	}

	void _handle_battery()
	{
		_battery.update();
		Node const &node = _battery.node();
		if (!node.has_type("battery") || node.attribute_value("stale", false))
			return;

		uint64_t const now = Fxt::ticks();
		auto value = [&] (char const *attr) {
			return double(node.attribute_value(attr, 0l)); };

		double const mv = value("voltage_mv"), ma = value("current_ma");

		_counter(BATTERY_KOID, "draw",    "mW", -mv*ma/1000, now);
		_counter(BATTERY_KOID, "voltage", "mV", mv,  now);
		_counter(BATTERY_KOID, "current", "mA", ma,  now);
		_counter(BATTERY_KOID, "charge",  "%",  value("percent"), now);
		_counter(BATTERY_KOID, "temp",    "C",  value("temp_c"),  now);
		_flush();
	}

	Signal_handler<Main> _power_handler   { _env.ep(), *this, &Main::_handle_power };
	Signal_handler<Main> _battery_handler { _env.ep(), *this, &Main::_handle_battery };

	Main(Env &env) : _env(env)
	{
		_writer.magic();
		_writer.init(Fxt::ticks_per_second());
		_process(POWER_KOID,   "power");
		_process(BATTERY_KOID, "battery");
		_flush();

		log("power log of this boot in ", _file);

		_power.sigh(_power_handler);
		_battery.sigh(_battery_handler);
		_handle_power();
		_handle_battery();
	}
};


void Component::construct(Genode::Env &env) { static Power_log::Main main(env); }
