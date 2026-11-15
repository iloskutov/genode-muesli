/*
 * \brief  Latency of the GUI path: touch injected, event received, pixels
 *         composed
 * \author Ivan Loskutov
 * \date   2026-11-15
 *
 * The probe has a small view of its own. Every 'interval_ms' it submits a
 * touch at the view's centre through an Event session of the GUI server,
 * as the touch driver's events arrive. When the touch reaches it through
 * its Gui session, it paints the view in another colour and refreshes it.
 * Through a Capture session that watches the view's rectangle, it learns
 * when the new pixels are composed (a wakeup of the GUI server).
 *
 * Per touch it measures, with the ARMv8 counter (readable at user level):
 *
 *   input   from the submission to the event at the probe
 *   pixels  from the submission to the composed pixels
 *
 * and logs min, median, 95th percentile and max of 'report_every' touches.
 *
 * Config:
 *
 *   config | x: 0 | y: 0 | size: 64 | interval_ms: 250 | taps: 200
 *          | report_every: 40
 *
 * The GUI server places a capture client's area at the 'x' and 'y' of its
 * capture policy (default 0, 0): a view elsewhere needs a policy with the
 * same position.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/log.h>
#include <capture_session/connection.h>
#include <event_session/connection.h>
#include <gui_session/connection.h>
#include <timer_session/connection.h>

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
}


struct Test::Main
{
	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	Node const _cfg = _config.node();

	int      const _x            = _cfg.attribute_value("x", 0);
	int      const _y            = _cfg.attribute_value("y", 0);
	unsigned const _size         = _cfg.attribute_value("size", 64U);
	unsigned const _interval_ms  = _cfg.attribute_value("interval_ms", 250U);
	unsigned const _taps         = _cfg.attribute_value("taps", 200U);
	unsigned const _report_every = _cfg.attribute_value("report_every", 40U);

	uint64_t const _ticks_per_us = max(counter_hz()/1000000, uint64_t(1));

	Gui::Rect const _rect { { _x, _y }, { _size, _size } };

	Timer::Connection _timer { _env };

	/* the probe's view */
	Gui::Connection _gui { _env, "probe" };

	bool _buffer_init = (_gui.buffer({ .area = _rect.area, .alpha = false }), true);

	Attached_dataspace _fb { _env.rm(), _gui.framebuffer.dataspace() };

	Gui::Top_level_view _view { _gui, _rect };

	/* the touches */
	Event::Connection _event { _env, "probe" };

	/* the composed screen, at the view's rectangle */
	Capture::Connection _capture { _env, "probe" };

	bool _capture_init = (_capture.buffer({ .px       = _rect.area,
	                                        .mm       = { },
	                                        .viewport = { { 0, 0 }, _rect.area } }), true);

	enum class State { IDLE, WAIT_INPUT, WAIT_PIXELS } _state = State::IDLE;

	uint64_t _t_submit = 0, _t_input = 0;
	unsigned _colour   = 0;
	unsigned _done     = 0;
	unsigned _lost     = 0;

	/* for diagnosing a probe that measures nothing */
	unsigned _events = 0, _touches = 0, _wakeups = 0, _hits = 0;

	enum { MAX_SAMPLES = 256 };
	unsigned _input_us [MAX_SAMPLES] { };
	unsigned _pixels_us[MAX_SAMPLES] { };
	unsigned _samples = 0;

	void _paint()
	{
		uint32_t const value = (_colour & 1) ? 0xffffffff : 0xff000000;
		uint32_t *px = _fb.local_addr<uint32_t>();
		for (unsigned i = 0; i < _size*_size; i++)
			px[i] = value;
		_gui.framebuffer.refresh({ { 0, 0 }, _rect.area });
	}

	unsigned _us(uint64_t ticks) const { return unsigned(ticks/_ticks_per_us); }

	static void _sort(unsigned *v, unsigned n)
	{
		for (unsigned i = 1; i < n; i++)
			for (unsigned j = i; j > 0 && v[j - 1] > v[j]; j--) {
				unsigned const t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
	}

	void _report()
	{
		if (!_samples)
			return;

		_sort(_input_us,  _samples);
		_sort(_pixels_us, _samples);

		auto q = [&] (unsigned const *v, unsigned permille) {
			return v[min(_samples - 1, _samples*permille/1000)]; };

		log("latency us | touches ", _samples, " | lost ", _lost,
		    " | input min ", _input_us[0], " med ", q(_input_us, 500),
		    " p95 ", q(_input_us, 950), " max ", _input_us[_samples - 1],
		    " | pixels min ", _pixels_us[0], " med ", q(_pixels_us, 500),
		    " p95 ", q(_pixels_us, 950), " max ", _pixels_us[_samples - 1]);

		_samples = 0;
		_lost    = 0;
	}

	void _handle_timer()
	{
		if (_state != State::IDLE) {
			_lost++;
			if (_lost == 3 && !_done)
				warning("no measurement yet: ", _events, " events, ", _touches,
				        " touches, ", _wakeups, " wakeups, ", _hits, " hits");
			_state = State::IDLE;
		}

		if (_done == _taps) {
			_report();
			log("--- gui latency done ---");
			_timer.trigger_periodic(0);
			return;
		}

		float const cx = float(_x + int(_size)/2), cy = float(_y + int(_size)/2);

		_state    = State::WAIT_INPUT;
		_t_submit = counter();
		/* as a touch driver: the GUI server takes the touch at BTN_TOUCH */
		_event.with_batch([&] (Event::Session_client::Batch &batch) {
			batch.submit(Input::Touch { { 0 }, cx, cy });
			batch.submit(Input::Press { Input::BTN_TOUCH });
			batch.submit(Input::Release { Input::BTN_TOUCH });
			batch.submit(Input::Touch_release { { 0 } });
		});
	}

	void _handle_input()
	{
		_gui.input.for_each_event([&] (Input::Event const &ev) {
			_events++;
			if (ev.touch()) _touches++;
			if (!ev.touch() || _state != State::WAIT_INPUT)
				return;
			_t_input = counter();
			_state   = State::WAIT_PIXELS;
			_colour++;
			_paint();
		});
	}

	void _handle_wakeup()
	{
		Capture::Session::Affected_rects const rects = _capture.capture_at(_rect.at);

		_wakeups++;

		/* the capture area is the view's: any change is the view's */
		bool hit = false;
		rects.for_each_rect([&] (Gui::Rect const r) { if (r.valid()) hit = true; });
		if (hit) _hits++;

		if (hit && _state == State::WAIT_PIXELS) {
			uint64_t const now = counter();
			_input_us [_samples] = _us(_t_input - _t_submit);
			_pixels_us[_samples] = _us(now - _t_submit);
			_samples++;
			_done++;
			_state = State::IDLE;

			if (_samples == _report_every || _samples == MAX_SAMPLES)
				_report();
		}

		_capture.capture_stopped();
	}

	Signal_handler<Main> _timer_handler  { _env.ep(), *this, &Main::_handle_timer  };
	Signal_handler<Main> _input_handler  { _env.ep(), *this, &Main::_handle_input  };
	Signal_handler<Main> _wakeup_handler { _env.ep(), *this, &Main::_handle_wakeup };

	Main(Env &env) : _env(env)
	{
		_gui.input.sigh(_input_handler);
		_capture.wakeup_sigh(_wakeup_handler);
		_paint();

		/* first capture, then wakeups on changes only */
		_capture.capture_at(_rect.at);
		_capture.capture_stopped();

		log("gui latency probe at ", _rect, ", every ", _interval_ms, " ms, ",
		    _taps, " touches");

		_timer.sigh(_timer_handler);
		_timer.trigger_periodic(1000*_interval_ms);
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
