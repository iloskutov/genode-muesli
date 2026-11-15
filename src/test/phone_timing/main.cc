/*
 * \brief  How long calls to core wait, and when reports change
 * \author Ivan Loskutov
 * \date   2026-11-15
 *
 * Every 'period_ms' the probe makes a cheap call to core (the stats of its
 * PD session) and measures it with the ARMv8 counter. A call waits while
 * core's entrypoint is busy, e.g. writing a log line to the UART. Every
 * 'report_ms' it logs count, median, 99th percentile and max of the calls:
 *
 *   core call | at 30.0 s | n 1000 | p50 9 us | p99 21 us | max 8700 us
 *
 * For each ROM of the config it logs every change with the time and the
 * first line of the content, which the probe takes when the change is
 * signalled, so a slow log does not delay the time:
 *
 *   rom modem_state | at 41.235 s | state | registered: yes ...
 *
 * Times are seconds of the counter, which runs since the phone's reset; the
 * first line names the probe's own start.
 *
 * Config:
 *
 *   config | period_ms: 10 | report_ms: 10000
 *     + rom | label: lock_state
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/log.h>
#include <timer_session/connection.h>
#include <util/reconstructible.h>

namespace Test {
	using namespace Genode;
	struct Main;

	static uint64_t counter()
	{
		uint64_t v;
		asm volatile ("isb; mrs %0, cntpct_el0" : "=r" (v));
		return v;
	}

	static uint64_t counter_hz()
	{
		uint64_t v;
		asm volatile ("mrs %0, cntfrq_el0" : "=r" (v));
		return v;
	}

	/* seconds of a counter value, with three decimals */
	struct Seconds
	{
		uint64_t ms;

		Seconds(uint64_t ticks) : ms(ticks / (counter_hz() / 1000)) { }

		void print(Output &out) const
		{
			unsigned const frac = unsigned(ms % 1000);
			Genode::print(out, ms / 1000, ".", frac < 100 ? "0" : "",
			              frac < 10 ? "0" : "", frac);
		}
	};
}


struct Test::Main
{
	Env &_env;

	Main(Main const &) = delete;
	Main &operator = (Main const &) = delete;

	Attached_rom_dataspace _config { _env, "config" };

	unsigned const _period_ms =
		max(1u, _config.node().attribute_value("period_ms", 10u));
	unsigned const _report_ms =
		max(_period_ms, _config.node().attribute_value("report_ms", 10000u));

	Timer::Connection _timer { _env };

	/*
	 * Core calls
	 */

	enum { MAX_SAMPLES = 4096 };

	unsigned _us[MAX_SAMPLES] { };
	unsigned _samples = 0;
	uint64_t _last_report = counter();

	static void _sort(unsigned *v, unsigned n)
	{
		for (unsigned i = 1; i < n; i++)
			for (unsigned j = i; j > 0 && v[j - 1] > v[j]; j--) {
				unsigned const t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
	}

	void _report(uint64_t now)
	{
		if (_samples) {
			_sort(_us, _samples);
			auto q = [&] (unsigned permille) {
				return _us[min(_samples - 1, _samples * permille / 1000)]; };
			log("core call | at ", Seconds(now), " s | n ", _samples,
			    " | p50 ", q(500), " us | p99 ", q(990), " us | max ",
			    _us[_samples - 1], " us");
		}
		_samples = 0;
		_last_report = now;
	}

	void _handle_period(Duration)
	{
		uint64_t const start = counter();
		(void)_env.pd().stats();
		uint64_t const end = counter();

		if (_samples < MAX_SAMPLES)
			_us[_samples++] = unsigned((end - start) * 1000000 / counter_hz());

		if (end - _last_report >= counter_hz() / 1000 * _report_ms)
			_report(end);
	}

	Timer::Periodic_timeout<Main> _period {
		_timer, *this, &Main::_handle_period, Microseconds(_period_ms * 1000ul) };

	/*
	 * Reports
	 */

	struct Rom
	{
		using Label = String<64>;

		Label const label;

		Attached_rom_dataspace _rom;

		Signal_handler<Rom> _handler;

		void _handle()
		{
			uint64_t const now = counter();
			_rom.update();

			if (!_rom.valid()) {
				log("rom ", label, " | at ", Seconds(now), " s | (none)");
				return;
			}

			/* the first line of the content, at most 120 characters */
			char line[121] { };
			char const *text = _rom.local_addr<char const>();
			size_t const size = _rom.size();
			size_t n = 0;
			for (; n < size && n < sizeof(line) - 1 && text[n] && text[n] != '\n'; n++)
				line[n] = text[n];
			line[n] = 0;

			log("rom ", label, " | at ", Seconds(now), " s | ", Cstring(line));
		}

		Rom(Env &env, Label const &label)
		:
			label(label), _rom(env, label.string()),
			_handler(env.ep(), *this, &Rom::_handle)
		{
			_rom.sigh(_handler);
			_handle();
		}
	};

	enum { MAX_ROMS = 8 };

	Constructible<Rom> _roms[MAX_ROMS] { };

	Main(Env &env) : _env(env)
	{
		log("phone_timing: started at ", Seconds(counter()), " s, call every ",
		    _period_ms, " ms");

		unsigned i = 0;
		_config.node().for_each_sub_node("rom", [&] (Node const &rom) {
			if (i < MAX_ROMS)
				_roms[i++].construct(_env, rom.attribute_value("label", Rom::Label()));
		});
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
