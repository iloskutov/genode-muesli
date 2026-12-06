/*
 * \brief  Lock screen: a full-screen PIN pad in the top layer of the GUI
 * \author Ivan Loskutov
 * \date   2026-11-12
 *
 * The trusted part of the MüesliOS UI. While locked, its opaque view covers
 * the screen in the GUI server's top domain, so no touch reaches the
 * desktop below. The right PIN unlocks: the view leaves the screen. A press of the
 * lock key (a global key of the GUI server, routed to the session "keys")
 * locks again. The state is reported as "state":
 *
 *   state | locked: yes
 *
 * Config:
 *
 *   config | pin: 1234 | width: 1080 | height: 2400 | lock_key: KEY_POWER
 *
 * The lock key also switches the panel: while unlocked it locks and turns
 * the panel off, while locked it turns the panel off or on. The panel's
 * state is reported as "display", the config of the panel's driver; while
 * it is off, the view covers the screen and taps are ignored:
 *
 *   config | display: off
 *
 * After three wrong PINs in a row the pad is blocked for 30 s, and for
 * twice as long after each further one (up to 16 minutes).
 *
 * With 'idle_s', no touch and no key for that many seconds (the GUI server's
 * reports "touch" and "keystate", as ROMs) turn the panel off and lock.
 *
 * With 'notifications: yes', what came in turns the panel on and is counted
 * below the PIN pad ("2 × notification"), without any of its content: the
 * notifications of telephony (ROM "notifications", each with the
 * 'count' of its messages or missed calls), a ringing call (ROM
 * "call_state"), and the question of adb. The user unlocks and acts on
 * them in the shell.
 *
 * Without 'pin' nothing is to unlock: the screen starts and stays unlocked.
 * 'width' and 'height' are the size of the view until the GUI server reports
 * the size of the screen, which then counts; 'lock_key' is the key that
 * locks. The PIN consists of 4 to 8 digits; another one is refused (no lock
 * for the config's, the former PIN stays for the ROM's).
 *
 * With 'pin_rom: yes' the PIN may also come from the ROM "pin" (MüesliOS:
 * /model/child/lock, written by 'lf lock pin'), read anew whenever it
 * changes; its 'pin' attribute replaces the config's, an empty ROM or one
 * without a valid 'pin' leaves the config's. Its 'idle_s' replaces the
 * config's as well (written by 'lf screen'):
 *
 *   lock | pin: 5678 | idle_s: 60
 *
 * A new PIN counts from the next entry on; the screen stays as it is.
 *
 * With 'adb: yes', a host that asks the adb engine for access ("adb_request"
 * ROM, the engine's "auth_request") is asked about while unlocked, never
 * while locked; a tap answers a question only once it was shown for a
 * second. The answer is reported as "adb_answer":
 *
 *   adb_request | id: 3 | host: user@pc | fingerprint: AB:CD:...
 *   adb_answer  | id: 3 | allow: yes | always: no
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/heap.h>
#include <util/reconstructible.h>
#include <dialog/runtime.h>
#include <dialog/sub_scopes.h>
#include <dialog/widgets.h>
#include <gui_session/connection.h>
#include <input/keycodes.h>
#include <os/reporter.h>
#include <timer_session/connection.h>

namespace Lock {

	using namespace Dialog;

	struct Pin_key;
	struct Pin_row;
	struct Main;
}


/*
 * Key of the PIN pad, labeled by its id
 */
struct Lock::Pin_key : Action_button
{
	void view(Scope<Button> &s) const
	{
		auto const &text = s.id.value;

		Action_button::view(s, [&] (Scope<Button> &s) {
			/* a key of about a quarter of the screen's width, for a finger */
			auto space = [&] (auto &s) {
				s.template sub_scope<Label>(" ", [&] (auto &s) {
					s.attribute("min_ex", 11); }); };

			s.sub_scope<Vbox>([&] (Scope<Button, Vbox> &s) {
				space(s);
				s.sub_scope<Label>(text, [&] (auto &s) {
					s.attribute("font", "title/regular"); });
				space(s);
			});
		});
	}
};


struct Lock::Pin_row : Widget<Hbox>
{
	Hosted<Hbox, Pin_key> _keys[3];

	Pin_row(char const *left, char const *middle, char const *right)
	:
		_keys { Id { left }, Id { middle }, Id { right } }
	{ }

	void view(Scope<Hbox> &s) const
	{
		for (auto const &key : _keys)
			s.widget(key);
	}

	void click(Clicked_at const &at, auto const &fn)
	{
		for (auto &key : _keys)
			key.propagate(at, [&] { fn(key.id.value); });
	}
};


struct Lock::Main : Top_level_dialog
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Expanding_reporter _state   { _env, "state",  "state" };
	Expanding_reporter _display { _env, "config", "display" };

	bool _display_on = true;

	void _switch_display(bool on)
	{
		_display_on = on;
		_display.generate([&] (Generator &g) {
			g.attribute("display", on ? "on" : "off"); });
		log("lock: display ", on ? "on" : "off");
		_restart_idle();

		/* the dark panel is covered, whatever the lock's state */
		_place();
	}

	/*
	 * The idle timeout: restarted by every touch and key, it turns the
	 * panel off and locks
	 */
	unsigned _idle_s = 0, _config_idle_s = 0;

	Timer::Connection _timer { _env };

	Constructible<Attached_rom_dataspace> _touch    { };
	Constructible<Attached_rom_dataspace> _keystate { };

	uint64_t _idle_since_ms = 0;

	void _restart_idle()
	{
		_idle_since_ms = _timer.elapsed_ms();
		if (_idle_s && _display_on)
			_timer.trigger_once(uint64_t(_idle_s)*1000*1000);
	}

	void _handle_activity()
	{
		_touch   ->update();
		_keystate->update();
		_restart_idle();
	}

	Signal_handler<Main> _activity_handler {
		_env.ep(), *this, &Main::_handle_activity };

	/* 0: never */
	void _set_idle(unsigned s)
	{
		_idle_s = s;
		if (s && !_touch.constructed()) {
			_touch   .construct(_env, "touch");
			_keystate.construct(_env, "keystate");
			_touch   ->sigh(_activity_handler);
			_keystate->sigh(_activity_handler);
		}
		_restart_idle();
	}

	void _handle_idle()
	{
		if (!_idle_s || !_display_on)
			return;

		/* a timeout of before the last touch or key */
		uint64_t const idle_ms = _timer.elapsed_ms() - _idle_since_ms;
		if (idle_ms + 100 < uint64_t(_idle_s)*1000) {
			_timer.trigger_once((uint64_t(_idle_s)*1000 - idle_ms)*1000);
			return;
		}

		log("lock: idle for ", _idle_s, " s");
		if (_pin.length() > 1 && !_locked)
			_show(true);
		_switch_display(false);
	}

	Signal_handler<Main> _idle_handler { _env.ep(), *this, &Main::_handle_idle };

	/*
	 * What came in, counted while locked
	 */
	using Title = String<64>;

	unsigned _pending = 0;   /* messages, missed calls, a ringing call */

	Constructible<Attached_rom_dataspace> _notifications { };
	Constructible<Attached_rom_dataspace> _call_state    { };

	/* the notifications seen, by id and serial: a new serial is new */
	struct Seen { Title id; unsigned serial; };

	/* as many as 'notifications' reports at most */
	static constexpr unsigned MAX_SEEN = 32;

	Seen     _seen[MAX_SEEN] { };
	unsigned _seen_count = 0;
	bool     _ringing    = false;

	bool _known(Title const &id, unsigned serial) const
	{
		for (unsigned i = 0; i < _seen_count; i++)
			if (_seen[i].id == id)
				return _seen[i].serial == serial;
		return false;
	}

	/**
	 * Count what is pending, return true if something new came in
	 */
	bool _count_pending()
	{
		bool fresh = false;
		_pending = 0;

		_call_state->update();
		bool const ringing = _call_state->node().attribute_value("state", String<16>()) == "incoming";
		if (ringing) _pending++;
		if (ringing && !_ringing) fresh = true;
		_ringing = ringing;

		/* the table becomes what is reported now */
		Seen     now[MAX_SEEN] { };
		unsigned now_count = 0;

		_notifications->update();
		_notifications->node().for_each_sub_node("notification", [&] (Node const &n) {
			_pending += max(1u, n.attribute_value("count", 1u));
			if (now_count == MAX_SEEN)
				return;
			Seen const seen { n.attribute_value("id",     Title()),
			                  n.attribute_value("serial", 0u) };
			if (!_known(seen.id, seen.serial))
				fresh = true;
			now[now_count++] = seen; });

		for (unsigned i = 0; i < MAX_SEEN; i++)
			_seen[i] = now[i];
		_seen_count = now_count;

		return fresh;
	}

	void _handle_notifications()
	{
		bool const fresh = _count_pending();

		/* something new: the panel on, the phone stays locked */
		if (fresh && !_display_on) {
			log("lock: wake up");
			_switch_display(true);
		}
		_refresh();
	}

	Signal_handler<Main> _notifications_handler {
		_env.ep(), *this, &Main::_handle_notifications };

	using Pin = String<16>;

	Pin _pin { };       /* the right PIN, empty: no lock */
	Pin _entered { };   /* digits typed so far */
	Pin _config_pin { };

	enum { MIN_DIGITS = 4, MAX_DIGITS = 8 };

	/* 4 to 8 digits */
	static bool _valid(Pin const &pin)
	{
		size_t const n = pin.length() - 1;
		if (n < MIN_DIGITS || n > MAX_DIGITS)
			return false;
		for (char const *c = pin.string(); *c; c++)
			if (*c < '0' || *c > '9')
				return false;
		return true;
	}

	Constructible<Attached_rom_dataspace> _pin_rom { };

	void _handle_pin_rom()
	{
		_pin_rom->update();
		Pin const pin = _pin_rom->node().attribute_value("pin", Pin());
		bool const valid = _valid(pin);
		if (pin.length() > 1 && !valid)
			error("the PIN of the ROM 'pin' is not 4 to 8 digits, the former "
			      "PIN stays");
		Pin const next = valid ? pin : _config_pin;
		if (next != _pin) {
			_pin     = next;
			_entered = { };
			log("PIN changed");
			_refresh();
		}

		unsigned const idle_s = _pin_rom->node().attribute_value("idle_s", _config_idle_s);
		if (idle_s != _idle_s) {
			_set_idle(idle_s);
			log("idle timeout ", idle_s, " s");
		}
	}

	Signal_handler<Main> _pin_rom_handler {
		_env.ep(), *this, &Main::_handle_pin_rom };

	bool _locked = false;

	using Message = String<64>;
	Message _message { };

	/*
	 * Wrong PINs: after the third one in a row the pad is blocked for 30 s,
	 * after each further one for twice as long, up to 16 minutes
	 */
	static constexpr unsigned FREE_ATTEMPTS = 3;

	unsigned _wrong = 0;
	uint64_t _blocked_until_ms = 0;

	uint64_t _blocked_s()
	{
		uint64_t const now_ms = _timer.elapsed_ms();
		return now_ms < _blocked_until_ms ? (_blocked_until_ms - now_ms + 999)/1000 : 0;
	}

	unsigned _width = 0, _height = 0;

	Input::Keycode _lock_key = Input::KEY_POWER;

	Hosted<Float, Vbox, Frame, Vbox, Pin_row> _rows[4] {
		{ Id { "r1" }, "1", "2", "3" },
		{ Id { "r2" }, "4", "5", "6" },
		{ Id { "r3" }, "7", "8", "9" },
		{ Id { "r4" }, "C", "0", "OK" } };

	/*
	 * adb's question: a host offers its key ("adb_request" ROM, the
	 * engine's "auth_request" report), answered as "adb_answer"
	 */
	using Host        = String<64>;
	using Fingerprint = String<64>;

	struct Adb_request
	{
		unsigned    id = 0;   /* 0: none */
		Host        host { };
		Fingerprint fingerprint { };
	};

	Adb_request _adb { };
	unsigned    _adb_answered = 0;

	/* a question must have been readable before a tap answers it */
	static constexpr uint64_t QUESTION_MIN_MS = 1000;

	uint64_t _adb_shown_ms = 0;

	Constructible<Attached_rom_dataspace> _adb_request { };
	Constructible<Expanding_reporter>     _adb_answer  { };

	bool _question() const { return !_locked && _adb.id && _adb.id != _adb_answered; }

	Hosted<Float, Frame, Vbox, Action_button>
		_always { Id { "Always allow" } },
		_once   { Id { "Allow once"   } },
		_deny   { Id { "Deny"         } };

	Dialog::Runtime _runtime { _env, _heap };

	Dialog::Runtime::View _view { _runtime, *this };

	/* receives the lock key, a global key of the GUI server */
	Gui::Connection _keys { _env, "keys" };

	void _report()
	{
		_state.generate([&] (Generator &g) {
			g.attribute("locked", _locked ? "yes" : "no"); });
	}

	/* the view covers the screen while locked or asking, else it leaves it */
	void _place()
	{
		_view.xpos = (_locked || _question() || !_display_on) ? 0 : int(_width);
		_runtime.update_view_config();
		_refresh();
	}

	void _show(bool locked)
	{
		_locked = locked;
		_entered = { };
		_place();

		_report();
		log("lock: ", _locked ? "locked" : "unlocked");
	}

	void _answer_adb(bool allow, bool always)
	{
		_adb_answered = _adb.id;
		_adb_answer->generate([&] (Generator &g) {
			g.attribute("id",     _adb.id);
			g.attribute("allow",  allow  ? "yes" : "no");
			g.attribute("always", always ? "yes" : "no"); });
		log("lock: adb host ", _adb.host, allow ? " allowed" : " denied",
		    (allow && always) ? " (always)" : "");
		_place();
	}

	void _handle_adb_request()
	{
		_adb_request->update();
		Node const request = _adb_request->node();
		unsigned const id = request.attribute_value("id", 0u);

		if (id != _adb.id)
			_adb_shown_ms = _timer.elapsed_ms();

		/* no request: the ids of a restarted engine start anew */
		if (!id)
			_adb_answered = 0;

		_adb = { .id          = id,
		         .host        = request.attribute_value("host", Host()),
		         .fingerprint = request.attribute_value("fingerprint", Fingerprint()) };
		_place();
	}

	Signal_handler<Main> _adb_request_handler {
		_env.ep(), *this, &Main::_handle_adb_request };

	void _refresh() { _view.refresh(); }

	void _key(Id::Value const &key)
	{
		if (uint64_t const s = _blocked_s()) {
			_message = Message("Wait ", s, " s");
			_refresh();
			return;
		}

		if (key == "C") {
			size_t const len = _entered.length();
			_entered = len > 1 ? Pin(Cstring(_entered.string(), len - 2)) : Pin();
			_message = { };
		}
		else if (key == "OK") {
			if (_entered == _pin) {
				_message = { };
				_wrong   = 0;
				_show(false);
				return;
			}
			log("lock: wrong PIN");
			_message = "Wrong PIN";
			_entered = { };
			if (++_wrong >= FREE_ATTEMPTS) {
				uint64_t const s = 30ull << min(_wrong - FREE_ATTEMPTS, 5u);
				_blocked_until_ms = _timer.elapsed_ms() + s*1000;
				_message = Message("Wrong PIN, wait ", s, " s");
				log("lock: PIN pad blocked for ", s, " s");
			}
		}
		else if (_entered.length() < Pin::capacity()) {
			_entered = Pin(_entered, key);
			_message = { };
		}
		_refresh();
	}

	/* the PIN as dots */
	String<64> _dots() const
	{
		String<64> dots { };
		for (size_t i = 1; i < _entered.length(); i++)
			dots = String<64>(dots, "* ");
		return dots;
	}

	/*
	 * Top_level_dialog interface
	 */

	void _view_question(Scope<> &s) const
	{
		s.sub_scope<Float>([&] (Scope<Float> &s) {
			s.sub_scope<Frame>([&] (Scope<Float, Frame> &s) {
				s.sub_scope<Vbox>([&] (Scope<Float, Frame, Vbox> &s) {
					s.sub_scope<Label>("Allow USB debugging?", [&] (auto &s) {
						s.attribute("font", "title/regular"); });
					s.sub_scope<Label>(_adb.host);
					s.sub_scope<Label>("Key fingerprint:", [&] (auto &s) {
						s.attribute("font", "annotation/regular"); });
					s.sub_scope<Label>(_adb.fingerprint, [&] (auto &s) {
						s.attribute("font", "annotation/regular"); });
					s.widget(_always);
					s.widget(_once);
					s.widget(_deny);
				});
			});
		});
	}

	/* what came in, as a count only: "2 × notification", else empty */
	void _view_pending(Scope<Float, Vbox, Frame> &s) const
	{
		unsigned const adb   = (_adb.id && _adb.id != _adb_answered) ? 1 : 0;
		unsigned const count = _pending + adb;
		/* as high as a key: a line of space, the text, a line of space */
		s.sub_scope<Vbox>([&] (Scope<Float, Vbox, Frame, Vbox> &s) {
			s.sub_scope<Label>(" ");
			s.sub_scope<Label>(count ? String<32>(count, " × notification") : String<32>(" "),
			                   [&] (auto &s) { s.attribute("font", "title/regular"); });
			s.sub_scope<Label>(" "); });
	}

	void view(Scope<> &s) const override
	{
		/* dark and unlocked (no PIN): only the cover */
		if (!_display_on && !_locked) {
			s.sub_scope<Float>([&] (Scope<Float> &s) { s.sub_scope<Label>(" "); });
			return;
		}

		if (_question()) {
			_view_question(s);
			return;
		}
		s.sub_scope<Float>([&] (Scope<Float> &s) {
			s.sub_scope<Vbox>([&] (Scope<Float, Vbox> &s) {
				s.sub_scope<Frame>([&] (Scope<Float, Vbox, Frame> &s) {
					s.sub_scope<Vbox>([&] (Scope<Float, Vbox, Frame, Vbox> &s) {
						s.sub_scope<Label>("Locked", [&] (auto &s) {
							s.attribute("font", "title/regular"); });
						s.sub_scope<Label>(_message.length() > 1 ? Message(_message)
						                                         : Message(_dots(), " "),
						                   [&] (auto &s) {
							s.attribute("font", "title/regular"); });
						for (auto const &row : _rows)
							s.widget(row);
					});
				});

				/* a block of its own, always there, so the pad never moves */
				s.sub_scope<Frame>([&] (Scope<Float, Vbox, Frame> &s) {
					_view_pending(s); });
			});
		});
	}

	void click(Clicked_at const &at) override
	{
		/* a touch of the dark panel does nothing */
		if (!_display_on)
			return;

		if (_question()) {
			if (_timer.elapsed_ms() - _adb_shown_ms < QUESTION_MIN_MS)
				return;
			_always.propagate(at, [&] { _answer_adb(true,  true);  });
			_once  .propagate(at, [&] { _answer_adb(true,  false); });
			_deny  .propagate(at, [&] { _answer_adb(false, false); });
			return;
		}
		for (auto &row : _rows)
			row.propagate(at, [&] (Id::Value const &key) { _key(key); });
	}

	void _handle_keys()
	{
		bool lock = false;
		_keys.input.for_each_event([&] (Input::Event const &ev) {
			if (ev.key_press(_lock_key))
				lock = true; });

		if (!lock)
			return;

		/* unlocked: lock and dark, locked: dark or on */
		if (_pin.length() > 1 && !_locked) {
			_show(true);
			_switch_display(false);
		} else
			_switch_display(!_display_on);
	}

	Signal_handler<Main> _keys_handler {
		_env.ep(), *this, &Main::_handle_keys };

	/*
	 * The view is as large as the screen, whatever the config says: a
	 * smaller one would leave the desktop in reach while locked
	 */
	void _handle_screen()
	{
		_keys.panorama().with_result(
			[&] (Gui::Rect const &rect) {
				if (rect.w() == _width && rect.h() == _height)
					return;
				_width  = rect.w();
				_height = rect.h();
				_view.min_width  = _width;
				_view.min_height = _height;
				_place();
			},
			[&] (Gui::Undefined) { });
	}

	Signal_handler<Main> _screen_handler {
		_env.ep(), *this, &Main::_handle_screen };

	Main(Env &env) : Top_level_dialog("lock"), _env(env)
	{
		Node const config = _config.node();

		_pin    = config.attribute_value("pin",    Pin());
		_width  = config.attribute_value("width",  0U);
		_height = config.attribute_value("height", 0U);
		_lock_key = Input::key_code(config.attribute_value("lock_key",
		                            Input::Key_name("KEY_POWER")));

		_view.min_width  = _width;
		_view.min_height = _height;
		_view.opaque     = true;
		_view.background = Color(16, 16, 24, 255);

		_keys.input.sigh(_keys_handler);

		if (_pin.length() > 1 && !_valid(_pin)) {
			error("the PIN is not 4 to 8 digits: no lock");
			_pin = { };
		}
		_config_pin = _pin;

		_timer.sigh(_idle_handler);
		_config_idle_s = config.attribute_value("idle_s", 0u);
		_set_idle(_config_idle_s);

		if (config.attribute_value("pin_rom", false)) {
			_pin_rom.construct(_env, "pin");
			_pin_rom->sigh(_pin_rom_handler);
			_handle_pin_rom();
		}

		if (!_width || !_height)
			warning("no 'width' and 'height': the screen is covered once "
			        "the GUI server reports its size");

		_keys.info_sigh(_screen_handler);

		if (config.attribute_value("notifications", false)) {
			_notifications.construct(_env, "notifications");
			_call_state   .construct(_env, "call_state");
			_notifications->sigh(_notifications_handler);
			_call_state   ->sigh(_notifications_handler);

			/* what was there before the start is not new */
			_count_pending();
		}

		if (config.attribute_value("adb", false)) {
			_adb_request.construct(_env, "adb_request");
			_adb_answer .construct(_env, "adb_answer", "adb_answer");
			_adb_request->sigh(_adb_request_handler);
			_handle_adb_request();
		}

		/* locked at start if there is a PIN */
		_show(_pin.length() > 1);
		_switch_display(true);
		_handle_screen();
	}
};


void Component::construct(Genode::Env &env) { static Lock::Main main(env); }
