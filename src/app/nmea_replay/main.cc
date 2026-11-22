/*
 * \brief  Replay of an NMEA track into a Terminal session
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * The GNSS feed of the VMM's guests for tests without a receiver: the track,
 * a ROM of NMEA lines, is written to the Terminal session one epoch per
 * period, an epoch being the lines up to and including the next RMC sentence.
 * At its end the track starts over.
 *
 *   + config | rom: track.nmea | period_ms: 1000
 *
 * The session usually goes to terminal_crosslink, whose other end is a
 * virtio console of the VMM.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <terminal_session/connection.h>
#include <timer_session/connection.h>

namespace Nmea_replay {
	using namespace Genode;
	struct Main;
}


struct Nmea_replay::Main
{
	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	using Name = String<64>;

	Attached_rom_dataspace _track {
		_env, _config.node().attribute_value("rom", Name("track.nmea")).string() };

	Terminal::Connection _terminal { _env };
	Timer::Connection    _timer    { _env };

	Signal_handler<Main> _period_handler { _env.ep(), *this, &Main::_period };

	size_t _pos { 0 };

	char const *_data() const { return _track.local_addr<char const>(); }
	size_t      _size() const { return strlen(_data()) < _track.size()
	                                   ? strlen(_data()) : _track.size(); }

	/* end of the line at 'pos', after its '\n' */
	size_t _line_end(size_t pos) const
	{
		while (pos < _size() && _data()[pos] != '\n') pos++;
		return pos < _size() ? pos + 1 : pos;
	}

	static bool _rmc(char const *line, size_t len)
	{
		return len > 6 && line[0] == '$' && line[3] == 'R' && line[4] == 'M' && line[5] == 'C';
	}

	void _period()
	{
		if (!_size()) return;

		/* the lines up to and including the next RMC, at most 64 */
		for (unsigned n = 0; n < 64; n++) {
			if (_pos >= _size()) _pos = 0;
			size_t const end = _line_end(_pos);
			bool   const rmc = _rmc(_data() + _pos, end - _pos);
			_terminal.write(_data() + _pos, end - _pos);
			_pos = end;
			if (rmc) break;
		}
	}

	Main(Env &env) : _env(env)
	{
		unsigned const period_ms = _config.node().attribute_value("period_ms", 1000u);
		log("nmea_replay: ", _size(), " bytes, an epoch every ", period_ms, " ms");
		_timer.sigh(_period_handler);
		_timer.trigger_periodic(period_ms * 1000);
	}
};


void Component::construct(Genode::Env &env) { static Nmea_replay::Main main(env); }
