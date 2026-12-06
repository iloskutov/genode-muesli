/*
 * \brief  Test of the screen off of the GUI server: black, no sync
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * The test is a client that draws at every sync of the GUI server (a view
 * that changes its colour each time) and every 50 ms on its own (as a clock
 * does), and two capture clients as display
 * drivers: one captures every 10 ms whatever happens ("polling", as the
 * VirtIO driver), the other only after a wakeup and stops at once
 * ("stopping", as the Intel or SDL driver). It reports the screen's state as
 * "display", the GUI server's ROM "display" ('display: rom').
 *
 * Phases of 1 s each, the first 200 ms not counted:
 *
 *   on   syncs arrive, both drivers capture the view's colour
 *   off  no sync, both drivers capture black, the stopping one gets no
 *        wakeup, the polling one no changed rectangle
 *   on   as at first
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_dataspace.h>
#include <base/component.h>
#include <base/log.h>
#include <capture_session/connection.h>
#include <gui_session/connection.h>
#include <os/reporter.h>
#include <timer_session/connection.h>

namespace Test {
	using namespace Genode;
	struct Main;
}


struct Test::Main
{
	Env &_env;

	enum { SIZE = 64, PHASE_MS = 1000, SETTLE_MS = 200, POLL_MS = 10 };

	Gui::Area const _area { SIZE, SIZE };

	Timer::Connection _timer { _env };

	Expanding_reporter _display { _env, "config", "display" };

	/* the client that draws at each sync */
	Gui::Connection _gui { _env, "drawing" };

	bool _buffer_init = (_gui.buffer({ .area = _area, .alpha = false }), true);

	Attached_dataspace _fb { _env.rm(), _gui.framebuffer.dataspace() };

	Gui::Top_level_view _view { _gui, { { 0, 0 }, _area } };

	unsigned _frame = 0;

	void _paint()
	{
		/* never black: grey or white */
		uint32_t const value = (_frame++ & 1) ? 0xffffffff : 0xff808080;
		uint32_t *px = _fb.local_addr<uint32_t>();
		for (unsigned i = 0; i < SIZE*SIZE; i++)
			px[i] = value;
		_gui.framebuffer.refresh({ { 0, 0 }, _area });
	}

	struct Driver
	{
		Capture::Connection connection;

		bool const init;

		Attached_dataspace buffer;

		unsigned captures = 0, rects = 0, wakeups = 0;

		Driver(Env &env, char const *label, Gui::Area area)
		:
			connection(env, label),
			init((connection.buffer({ .px = area, .mm = { },
			                          .viewport = { { 0, 0 }, area } }), true)),
			buffer(env.rm(), connection.dataspace())
		{ }

		void capture()
		{
			captures++;
			connection.capture_at({ 0, 0 }).for_each_rect([&] (Gui::Rect r) {
				if (r.valid()) rects++; });
		}

		uint32_t pixel() const {
			return buffer.local_addr<uint32_t>()[SIZE*SIZE/2 + SIZE/2] & 0xffffff; }

		void reset() { captures = rects = wakeups = 0; }
	};

	Driver _polling  { _env, "polling",  _area };
	Driver _stopping { _env, "stopping", _area };

	unsigned _syncs = 0;

	void _handle_sync()
	{
		_syncs++;
		_paint();
	}

	void _handle_wakeup()
	{
		_stopping.wakeups++;
		_stopping.capture();
		_stopping.connection.capture_stopped();
	}

	Signal_handler<Main> _sync_handler   { _env.ep(), *this, &Main::_handle_sync };
	Signal_handler<Main> _wakeup_handler { _env.ep(), *this, &Main::_handle_wakeup };

	/*
	 * Phases
	 */
	struct Phase { char const *name; bool on; };

	static constexpr Phase _phases[] = { { "on", true }, { "off", false }, { "on again", true } };

	unsigned _phase = 0;
	unsigned _ms    = 0;   /* within the phase */
	unsigned _failed = 0;

	void _check(bool ok, auto &&... args)
	{
		if (ok) {
			log("  ok: ", args...);
		} else {
			error("  failed: ", args...);
			_failed++;
		}
	}

	void _switch(bool on)
	{
		_display.generate([&] (Generator &g) {
			g.attribute("display", on ? "on" : "off"); });
	}

	void _end_of_phase()
	{
		Phase const &p = _phases[_phase];
		log(p.name, ": ", _syncs, " syncs, polling ", _polling.captures,
		    " captures ", _polling.rects, " rects, stopping ", _stopping.wakeups,
		    " wakeups ", _stopping.rects, " rects");

		uint32_t const black = 0;
		if (p.on) {
			_check(_syncs >= 10, "syncs while on");
			_check(_polling.pixel()  != black, "polling driver shows the view");
			_check(_stopping.pixel() != black, "stopping driver shows the view");
		} else {
			_check(_syncs == 0,            "no sync while off");
			_check(_polling.pixel()  == black, "polling driver shows black");
			_check(_stopping.pixel() == black, "stopping driver shows black");
			_check(_polling.rects    == 0, "polling driver gets no change while off");
			_check(_stopping.wakeups == 0, "stopping driver gets no wakeup while off");
		}
	}

	void _handle_timer()
	{
		_polling.capture();
		_ms += POLL_MS;

		/* drawing of the client's own, damage also while off */
		if (_ms % 50 == 0)
			_paint();

		if (_ms == SETTLE_MS) {
			_syncs = 0;
			_polling.reset();
			_stopping.reset();
		}

		if (_ms < PHASE_MS)
			return;

		_end_of_phase();
		_ms = 0;
		_phase++;

		if (_phase == sizeof(_phases)/sizeof(_phases[0])) {
			_timer.trigger_periodic(0);
			if (_failed)
				error("--- screen off test failed: ", _failed, " checks ---");
			else
				log("--- screen off test succeeded ---");
			return;
		}
		_switch(_phases[_phase].on);
	}

	Signal_handler<Main> _timer_handler { _env.ep(), *this, &Main::_handle_timer };

	Main(Env &env) : _env(env)
	{
		_switch(true);
		_paint();
		_gui.framebuffer.sync_sigh(_sync_handler);
		_stopping.connection.wakeup_sigh(_wakeup_handler);
		_stopping.capture();
		_stopping.connection.capture_stopped();

		_timer.sigh(_timer_handler);
		_timer.trigger_periodic(POLL_MS*1000);
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
