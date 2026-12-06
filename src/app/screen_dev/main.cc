/*
 * \brief  Screenshots and injected input for testing on the device
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * A developer's tool of the dev image only (SCULPT=mueslios_dev, the
 * deploy option 'screen_dev'): it sees the screen (the PIN pad as well)
 * and touches and types like the user. Each request is logged, a PIN
 * never.
 *
 * The ROM "request" (/model/child/screen_dev, written by lf) holds the
 * actions, done in order when its 'seq' changes:
 *
 *   screen_dev | seq: 7
 *   + tap   | x: 270 | y: 362
 *   + swipe | x: 270 | y: 900 | to_x: 270 | to_y: 300 | ms: 300
 *   + key   | name: KEY_POWER
 *   + text  | value: hello
 *   + sleep | ms: 500
 *   + shot
 *   + unlock | pin: 1234
 *
 * Coordinates are pixels of the screen, as in the shot. Touches go to the
 * GUI server as the touchscreen's driver sends them (touch, BTN_TOUCH), the
 * text as characters of key presses. 'shot' writes the screen as PNG to
 * /screen_dev/shot.png of its file system (the store's /data for lf).
 * While the panel is off, the GUI server gives black: the report tells it.
 * 'unlock' turns the panel on (KEY_POWER) if it is off and taps C, the
 * digits and OK on the PIN pad of the lock screen; whether that unlocked
 * says the lock's report (lf lock unlock waits for it).
 *
 * The report "state" answers with the same 'seq':
 *
 *   state | seq: 7 | display: on | width: 1080 | height: 2400 | shot: ...
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/attached_rom_dataspace.h>
#include <base/heap.h>
#include <capture_session/connection.h>
#include <event_session/connection.h>
#include <input/keycodes.h>
#include <libc/component.h>
#include <os/reporter.h>
#include <timer_session/connection.h>
#include <util/utf8.h>

/* libc and zlib */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <zlib.h>

namespace Screen_dev {
	using namespace Genode;
	struct Main;
}


struct Screen_dev::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Timer::Connection _timer { _env };

	Attached_rom_dataspace _request { _env, "request" };
	Attached_rom_dataspace _display { _env, "display" };

	Expanding_reporter _state { _env, "state", "state" };

	Event::Connection _event { _env };

	/*
	 * A capture client of its own: the screen in a buffer of the
	 * screen's size, kept, so that each shot takes only what changed
	 */
	Capture::Connection _capture { _env, "screen_dev" };

	Capture::Area _size { };

	Constructible<Attached_dataspace> _buffer { };

	void _with_screen(auto const &fn)
	{
		Capture::Area const size = _capture.screen_size();
		if (!size.valid())
			return;

		if (size != _size) {
			_buffer.destruct();
			_capture.buffer({ .px = size, .mm = { },
			                  .viewport = { { 0, 0 }, size } });
			_buffer.construct(_env.rm(), _capture.dataspace());
			_size = size;
		}
		_capture.capture_at({ 0, 0 });
		fn(_buffer->local_addr<uint32_t const>(), size);
	}

	using Text = String<160>;

	Text _display_state() const
	{
		return _display.valid()
		     ? _display.node().attribute_value("display", Text("on"))
		     : Text("unknown");
	}

	/*
	 * PNG of 8-bit RGB, rows unfiltered, compressed by zlib
	 */
	static void _be32(uint8_t *p, uint32_t v) {
		p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }

	static bool _write_chunk(FILE *f, char const *type, uint8_t const *data, size_t len)
	{
		uint8_t head[8];
		_be32(head, uint32_t(len));
		memcpy(head + 4, type, 4);
		uLong crc = crc32(0, head + 4, 4);
		if (len) crc = crc32(crc, data, uInt(len));
		uint8_t tail[4];
		_be32(tail, uint32_t(crc));
		return fwrite(head, 1, 8, f) == 8
		    && (!len || fwrite(data, 1, len, f) == len)
		    && fwrite(tail, 1, 4, f) == 4;
	}

	static constexpr char const *_dir      = "/screen_dev";
	static constexpr char const *_shot     = "/screen_dev/shot.png";
	static constexpr char const *_shot_tmp = "/screen_dev/shot.png.tmp";

	Text _write_png(uint32_t const *px, Capture::Area size)
	{
		size_t const row = 1 + 3*size.w;
		size_t const raw_len = row*size.h;
		uLong        bound   = compressBound(uLong(raw_len));

		uint8_t * const raw = (uint8_t *)malloc(raw_len);
		uint8_t * const out = (uint8_t *)malloc(bound);
		if (!raw || !out) {
			free(raw); free(out);
			return "out of memory";
		}

		for (unsigned y = 0; y < size.h; y++) {
			uint8_t *d = raw + y*row;
			*d++ = 0; /* filter: none */
			uint32_t const *s = px + y*size.w;
			for (unsigned x = 0; x < size.w; x++) {
				uint32_t const v = s[x];
				*d++ = uint8_t(v >> 16); *d++ = uint8_t(v >> 8); *d++ = uint8_t(v);
			}
		}

		Text error { };
		if (compress2(out, &bound, raw, uLong(raw_len), 1) != Z_OK)
			error = "compression failed";

		mkdir(_dir, 0777);
		FILE * const f = error.length() > 1 ? nullptr : fopen(_shot_tmp, "w");
		if (!f && error.length() <= 1)
			error = Text("cannot write ", _shot_tmp);

		if (f) {
			static uint8_t const signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
			uint8_t ihdr[13];
			_be32(ihdr, size.w);
			_be32(ihdr + 4, size.h);
			ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;

			bool const ok = fwrite(signature, 1, 8, f) == 8
			             && _write_chunk(f, "IHDR", ihdr, sizeof(ihdr))
			             && _write_chunk(f, "IDAT", out, bound)
			             && _write_chunk(f, "IEND", nullptr, 0);
			if (fclose(f) != 0 || !ok)
				error = Text("cannot write ", _shot_tmp);
			else if (rename(_shot_tmp, _shot) != 0)
				error = Text("cannot rename to ", _shot);
		}
		free(raw);
		free(out);
		return error;
	}

	/*
	 * Input as the touchscreen's driver sends it: the touch, then BTN_TOUCH
	 * while a finger is down
	 */
	void _touch(float x, float y, bool first)
	{
		_event.with_batch([&] (Event::Session_client::Batch &batch) {
			batch.submit(Input::Touch { { 0 }, x, y });
			if (first)
				batch.submit(Input::Press { Input::BTN_TOUCH }); });
	}

	void _lift()
	{
		_event.with_batch([&] (Event::Session_client::Batch &batch) {
			batch.submit(Input::Touch_release { { 0 } });
			batch.submit(Input::Release { Input::BTN_TOUCH }); });
	}

	void _swipe(int x, int y, int to_x, int to_y, unsigned ms)
	{
		enum { STEP_MS = 16 };
		unsigned const steps = max(1u, ms/STEP_MS);
		_touch(float(x), float(y), true);
		for (unsigned i = 1; i <= steps; i++) {
			_timer.msleep(STEP_MS);
			_touch(float(x + (to_x - x)*int(i)/int(steps)),
			       float(y + (to_y - y)*int(i)/int(steps)), false);
		}
		_timer.msleep(STEP_MS);
		_lift();
	}

	static Input::Keycode _keycode(Input::Key_name const &name)
	{
		for (unsigned k = 0; k < Input::KEY_MAX; k++)
			if (name == Input::key_name(Input::Keycode(k)))
				return Input::Keycode(k);
		return Input::KEY_UNKNOWN;
	}

	void _key(Input::Keycode key)
	{
		_event.with_batch([&] (Event::Session_client::Batch &batch) {
			batch.submit(Input::Press   { key }); });
		_timer.msleep(50);
		_event.with_batch([&] (Event::Session_client::Batch &batch) {
			batch.submit(Input::Release { key }); });
	}

	void _text(char const *s)
	{
		for (Utf8_ptr p { s }; p.complete(); p = p.next()) {
			Codepoint const c = p.codepoint();
			_event.with_batch([&] (Event::Session_client::Batch &batch) {
				batch.submit(Input::Press_char { Input::KEY_UNKNOWN, c });
				batch.submit(Input::Release    { Input::KEY_UNKNOWN }); });
			_timer.msleep(20);
		}
	}

	void _tap(int x, int y)
	{
		_touch(float(x), float(y), true);
		_timer.msleep(80);
		_lift();
	}

	/*
	 * The keys of the lock's PIN pad (src/app/lock) in per mille of the
	 * screen: the same on Qemu (540x1200) and the Pixel (1080x2400, the
	 * fonts twice as large). A change of the pad's layout shows in the
	 * check dev_screen of tool/mueslios_check.
	 */
	void _tap_pad_key(char key, Capture::Area size)
	{
		static unsigned const col[3] = { 207, 494, 785 };
		static unsigned const row[4] = { 369, 452, 534, 617 };

		unsigned c = 0, r = 0;
		switch (key) {
		case 'C': c = 0; r = 3; break;
		case '0': c = 1; r = 3; break;
		case 'K': c = 2; r = 3; break;   /* OK */
		default:
			c = unsigned(key - '1') % 3;
			r = unsigned(key - '1') / 3;
		}
		_tap(int(size.w*col[c]/1000), int(size.h*row[r]/1000));
		_timer.msleep(40);
	}

	Text _unlock(String<16> const &pin)
	{
		Capture::Area const size = _capture.screen_size();
		if (!size.valid())
			return "no screen";

		for (char const *c = pin.string(); *c; c++)
			if (*c < '0' || *c > '9')
				return "the PIN is not digits";

		if (_display_state() == "off") {
			_key(Input::KEY_POWER);
			for (unsigned i = 0; i < 40 && _display_state() == "off"; i++) {
				_timer.msleep(50);
				_display.update();
			}
			if (_display_state() == "off")
				return "the panel stays off";
			_timer.msleep(200);
		}

		_tap_pad_key('C', size);
		for (char const *c = pin.string(); *c; c++)
			_tap_pad_key(*c, size);
		_tap_pad_key('K', size);
		return { };
	}

	unsigned _seq = 0;

	void _handle_request()
	{
		_request.update();
		_display.update();
		if (!_request.valid())
			return;

		Node const request = _request.node();
		unsigned const seq = request.attribute_value("seq", 0u);
		if (seq == _seq)
			return;
		_seq = seq;

		Text error { };
		bool shot = false;

		request.for_each_sub_node([&] (Node const &action) {
			if (error.length() > 1)
				return;

			int const x    = action.attribute_value("x", 0);
			int const y    = action.attribute_value("y", 0);
			unsigned const ms = action.attribute_value("ms", 0u);

			if (action.has_type("tap")) {
				log("tap ", x, ",", y);
				_tap(x, y);
			}
			else if (action.has_type("swipe")) {
				int const to_x = action.attribute_value("to_x", x);
				int const to_y = action.attribute_value("to_y", y);
				log("swipe ", x, ",", y, " to ", to_x, ",", to_y, " in ", ms, " ms");
				_swipe(x, y, to_x, to_y, ms ? ms : 300);
			}
			else if (action.has_type("key")) {
				Input::Key_name const name = action.attribute_value("name", Input::Key_name());
				Input::Keycode const key = _keycode(name);
				if (key == Input::KEY_UNKNOWN) {
					error = Text("unknown key ", name);
					return;
				}
				log("key ", name);
				_key(key);
			}
			else if (action.has_type("text")) {
				String<256> const value = action.attribute_value("value", String<256>());
				log("text of ", value.length() - 1, " bytes");
				_text(value.string());
			}
			else if (action.has_type("unlock")) {
				String<16> const pin = action.attribute_value("pin", String<16>());
				log("unlock: a PIN of ", pin.length() - 1, " digits");
				error = _unlock(pin);
			}
			else if (action.has_type("sleep")) {
				_timer.msleep(ms);
			}
			else if (action.has_type("shot")) {
				shot = true;
				_with_screen([&] (uint32_t const *px, Capture::Area size) {
					Libc::with_libc([&] { error = _write_png(px, size); }); });
				log("shot ", _size, error.length() > 1 ? Text(": ", error) : Text());
			}
			else
				error = Text("unknown action ", action.type());
		});

		_display.update();
		_state.generate([&] (Generator &g) {
			g.attribute("seq",     seq);
			g.attribute("display", _display_state());
			g.attribute("width",   _size.w);
			g.attribute("height",  _size.h);
			if (shot && error.length() <= 1) g.attribute("shot", _shot);
			if (error.length() > 1)          g.attribute("error", error);
		});
	}

	Signal_handler<Main> _request_handler { _env.ep(), *this, &Main::_handle_request };

	Main(Env &env) : _env(env)
	{
		warning("screen_dev: screenshots and injected input are on");
		_request.sigh(_request_handler);
		_display.sigh(_request_handler);
		_handle_request();
	}
};


void Libc::Component::construct(Libc::Env &env)
{
	static Screen_dev::Main main(env);
}
