/*
 * \brief  Check the tone of the VMM's test guest 'snd_tone' behind the mixer
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * Records "left" and "right" in periods of 480 samples every 10 ms. Once a
 * sound (samples above 0.05) ended, it logs its duration, the cycles of
 * each channel (by sign changes), the frequency these give, and the peak.
 * "record_check: PASS" for 950...1050 cycles on both channels within 0.9 to
 * 1.1 s (the 1010 cycles of the guest's 1.01 s at 1 kHz) and at most 5 % of
 * the sound in uneven half cycles, else "FAIL". The limits are attributes of
 * the config: min_cycles, max_cycles, min_ms, max_ms, max_uneven.
 *
 * A half cycle is uneven if its length is off by more than 4 from the 24
 * samples at 1 kHz: parts of the sound played at different speeds can keep
 * the duration and the number of cycles.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/log.h>
#include <record_session/connection.h>
#include <timer_session/connection.h>

namespace Record_check {
	using namespace Genode;
	struct Channel;
	struct Main;
}


struct Record_check::Channel
{
	unsigned flips  { 0 };
	float    last   { 0 };
	float    peak   { 0 };
	unsigned length { 0 };  /* samples since the last flip */
	unsigned total  { 0 };  /* samples up to the last flip */
	unsigned uneven { 0 };  /* those of them in uneven half cycles */

	void add(float v)
	{
		length++;
		float const a = v < 0 ? -v : v;
		if (a > peak) peak = a;
		if (a < 0.05f) return;
		if (last != 0 && (last > 0) != (v > 0)) {
			flips++;
			total += length;
			if (length < 20 || length > 28) uneven += length;
			length = 0;
		}
		last = v;
	}

	unsigned cycles()        const { return flips / 2; }
	unsigned uneven_percent() const { return total ? uneven * 100 / total : 0; }
	unsigned hz(unsigned ms) const { return ms ? flips * 1000 / 2 / ms : 0; }
};


struct Record_check::Main
{
	enum { FRAMES = 480, SILENCE_MS = 300 };

	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	unsigned const _min_cycles = _config.node().attribute_value("min_cycles", 950u);
	unsigned const _max_cycles = _config.node().attribute_value("max_cycles", 1050u);
	unsigned const _min_ms     = _config.node().attribute_value("min_ms",     900u);
	unsigned const _max_ms     = _config.node().attribute_value("max_ms",     1100u);

	unsigned const _max_uneven = _config.node().attribute_value("max_uneven", 5u);

	Record::Connection _left  { _env, "left"  };
	Record::Connection _right { _env, "right" };

	Timer::Connection _timer { _env };

	Signal_handler<Main> _period_handler { _env.ep(), *this, &Main::_period };

	Channel  _ch[2] { };
	uint64_t _first_ms { 0 }, _last_ms { 0 };  /* of the loud periods */
	bool     _sound { false }, _done { false };
	unsigned _periods { 0 };  /* loud ones */

	static bool _loud(float const *s, unsigned n)
	{
		for (unsigned i = 0; i < n; i++)
			if (s[i] > 0.05f || s[i] < -0.05f) return true;
		return false;
	}

	void _period()
	{
		if (_done) return;

		using Samples_ptr = Record::Connection::Samples_ptr;
		Record::Num_samples const n { FRAMES };

		bool loud = false;
		_left.record(n,
			[&] (Record::Time_window const tw, Samples_ptr const &left) {
				loud = _loud(left.start, left.num_samples);
				if (loud || _sound)
					for (unsigned i = 0; i < left.num_samples; i++) _ch[0].add(left.start[i]);
				_right.record_at(tw, n, [&] (Samples_ptr const &right) {
					if (loud || _sound)
						for (unsigned i = 0; i < right.num_samples; i++) _ch[1].add(right.start[i]);
				});
			},
			[&] { });

		uint64_t const now = _timer.elapsed_ms();
		if (loud) {
			if (!_sound) { _sound = true; _first_ms = now - 10; }
			_periods++;
			_last_ms = now;
			return;
		}
		if (!_sound || now - _last_ms < SILENCE_MS) return;

		_done = true;
		unsigned const ms = (unsigned)(_last_ms - _first_ms);
		log("record_check: ", ms, " ms of sound in ", _periods, " periods, cycles left ",
		    _ch[0].cycles(), " right ", _ch[1].cycles(), " (", _ch[0].hz(ms), " Hz), uneven ",
		    _ch[0].uneven_percent(), " % ", _ch[1].uneven_percent(), " %, peak ",
		    (unsigned)(_ch[0].peak * 1000), "/1000");
		auto ok_cycles = [&] (Channel const &c) {
			return c.cycles() >= _min_cycles && c.cycles() <= _max_cycles
			    && c.uneven_percent() <= _max_uneven; };
		bool const ok = ms >= _min_ms && ms <= _max_ms && ok_cycles(_ch[0]) && ok_cycles(_ch[1]);
		log("record_check: ", ok ? "PASS" : "FAIL");
	}

	Main(Env &env) : _env(env)
	{
		_timer.sigh(_period_handler);
		_timer.trigger_periodic(10*1000);
	}
};


void Component::construct(Genode::Env &env) { static Record_check::Main main(env); }
