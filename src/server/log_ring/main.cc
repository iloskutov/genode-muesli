/*
 * \brief  LOG server that keeps the recent log for readers (adb logcat)
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Serves LOG sessions: every line goes, prefixed with the time since boot
 * and the client's label, into a ring of the recent log. Serves read-only
 * Terminal sessions: a reader gets the ring from its oldest byte on, then
 * new lines as they come (read_avail signals). Has no dependencies but
 * core's services, so every component can route its LOG here.
 *
 *   config | uart: no | size: 256K | timestamps: yes | forward: no
 *
 *   uart        also write lines to the component's own LOG: "yes" every line,
 *               "errors" only the lines of 'Genode::error'. The client then waits
 *               for the UART, so "yes" is for a system that may hang or reset.
 *   size        size of the ring, at least 4K. It comes from the component's RAM quota.
 *   timestamps  start each line with the seconds since boot, e.g.
 *               "[   12.345678] ", from the CPU's counter (arm64 only)
 *   forward     also write every line to a Terminal session, e.g. the file
 *               of Sculpt's log (log_terminal)
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_ram_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/session_object.h>
#include <log_ring/ring.h>
#include <log_session/log_session.h>
#include <root/component.h>
#include <terminal_session/connection.h>
#include <util/formatted_output.h>

namespace Log_ring {

	using namespace Genode;

	struct Terminal_component;
	struct Main;

	using History = Ring;
}


struct Log_ring::Terminal_component
:
	Rpc_object<Terminal::Session, Terminal_component>
{
	History const &_history;
	History::Cursor _cursor;

	Attached_ram_dataspace _io_buffer;

	Signal_context_capability _read_avail { };

	Terminal_component(Env &env, History const &history)
	:
		_history(history), _cursor(history.oldest()),
		_io_buffer(env.ram(), env.rm(), 4096)
	{ }

	void new_data()
	{
		if (_read_avail.valid())
			Signal_transmitter(_read_avail).submit();
	}

	Size size() override { return Size(0, 0); }

	bool avail() override { return _history.avail(_cursor) > 0; }

	size_t _read(size_t n)
	{
		return _history.read(_cursor, _io_buffer.local_addr<char>(),
		                     min(n, _io_buffer.size()));
	}

	size_t _write(size_t n) { return n; }  /* read-only */

	Dataspace_capability _dataspace() { return _io_buffer.cap(); }

	void read_avail_sigh(Signal_context_capability sigh) override
	{
		_read_avail = sigh;
		if (avail()) new_data();
	}

	void size_changed_sigh(Signal_context_capability) override { }

	void connected_sigh(Signal_context_capability sigh) override {
		Signal_transmitter(sigh).submit(); }

	size_t read(void *, size_t) override { return 0; }
	size_t write(void const *, size_t) override { return 0; }
};


struct Log_ring::Main
{
	Env &_env;

	Main(Main const &) = delete;
	Main &operator = (Main const &) = delete;

	Attached_rom_dataspace _config { _env, "config" };

	enum class Uart { NO, ERRORS, YES };

	Uart const _uart = [&] {
		using Value = String<8>;
		Value const v = _config.node().attribute_value("uart", Value("no"));
		if (v == "yes")    return Uart::YES;
		if (v == "errors") return Uart::ERRORS;
		return Uart::NO; } ();

	/* as 'Genode::error' starts a line, after the color code */
	static bool _error(char const *text, size_t len)
	{
		char const *prefix = "Error: ";
		size_t const prefix_len = strlen(prefix);
		for (size_t i = 0; i + prefix_len <= len && i < 8; i++)
			if (!strcmp(text + i, prefix, prefix_len))
				return true;
		return false;
	}

	bool const _timestamps = _config.node().attribute_value("timestamps", true);

	/* seconds since boot, from the counter of the CPU, as "[   12.345678] " */
	static String<24> _timestamp()
	{
#if defined(__aarch64__)
		uint64_t ticks, hz;
		asm volatile ("isb; mrs %0, cntvct_el0" : "=r"(ticks));
		asm volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
		if (hz) {
			uint64_t const s  = ticks / hz;
			uint64_t const us = (ticks % hz) * 1000000 / hz;

			char digits[7] { };
			for (int i = 5, v = int(us); i >= 0; i--, v /= 10)
				digits[i] = char('0' + v % 10);

			return String<24>("[", Right_aligned(5, s), ".", Cstring(digits), "] ");
		}
#endif
		return String<24>();
	}

	size_t const _size = max(size_t(_config.node().attribute_value("size",
	                                Number_of_bytes(256*1024))), size_t(4096));

	Sliced_heap _sliced_heap { _env.ram(), _env.rm() };

	Attached_ram_dataspace _ring { _env.ram(), _env.rm(), _size };

	History _history { _ring.local_addr<char>(), _size };

	Constructible<Terminal::Connection> _forward { };

	void _write_forward(char const *text, size_t len)
	{
		if (!_forward.constructed())
			return;

		while (len) {
			size_t const n = _forward->write(text, len);
			if (!n) break;
			text += n; len -= n;
		}
	}

	enum { MAX_READERS = 8 };

	Terminal_component *_readers[MAX_READERS] { };

	void _put(Session_label const &label, char const *text)
	{
		size_t len = strlen(text);
		if (!len) return;

		/* as core prints it, one line per write */
		bool const newline = text[len - 1] == '\n';
		if (newline) len--;

		String<24>  const time   = _timestamps ? _timestamp() : String<24>();
		String<184> const prefix(time, "[", label, "] ");
		_history.put(prefix.string(), prefix.length() - 1);
		_history.put(text, len);
		_history.put("\n", 1);

		if (_forward.constructed()) {
			_write_forward(prefix.string(), prefix.length() - 1);
			_write_forward(text, len);
			_write_forward("\n", 1);
		}

		if (_uart == Uart::YES || (_uart == Uart::ERRORS && _error(text, len)))
			log(prefix, Cstring(text, len));

		for (Terminal_component *r : _readers)
			if (r) r->new_data();
	}

	struct Log_session_component : Session_object<Log_session>
	{
		Main &_main;

		Log_session_component(Entrypoint &ep, Resources const &resources,
		                      Label const &label, Main &main)
		:
			Session_object(ep, resources, label), _main(main)
		{ }

		void write(String const &string) override
		{
			if (string.valid_string())
				_main._put(label(), string.string());
		}
	};

	struct Log_root : Root_component<Log_session_component>
	{
		Env  &_env;
		Main &_main;

		Create_result _create_session(char const *args) override
		{
			return *new (md_alloc())
				Log_session_component(_env.ep(), session_resources_from_args(args),
				                      session_label_from_args(args), _main);
		}

		Log_root(Env &env, Allocator &md_alloc, Main &main)
		:
			Root_component<Log_session_component>(env.ep(), md_alloc),
			_env(env), _main(main)
		{ }
	};

	struct Terminal_root : Root_component<Terminal_component>
	{
		Env  &_env;
		Main &_main;

		Create_result _create_session(char const *) override
		{
			for (Terminal_component *&slot : _main._readers) {
				if (slot) continue;
				slot = new (md_alloc()) Terminal_component(_env, _main._history);
				return *slot;
			}
			error("too many readers");
			throw Service_denied();
		}

		void _destroy_session(Terminal_component &t) override
		{
			for (Terminal_component *&slot : _main._readers)
				if (slot == &t) slot = nullptr;
			Genode::destroy(md_alloc(), &t);
		}

		Terminal_root(Env &env, Allocator &md_alloc, Main &main)
		:
			Root_component<Terminal_component>(env.ep(), md_alloc),
			_env(env), _main(main)
		{ }
	};

	Log_root      _log_root      { _env, _sliced_heap, *this };
	Terminal_root _terminal_root { _env, _sliced_heap, *this };

	Main(Env &env) : _env(env)
	{
		env.parent().announce(env.ep().manage(_log_root));
		env.parent().announce(env.ep().manage(_terminal_root));

		if (_config.node().attribute_value("forward", false))
			_forward.construct(_env);
	}
};


void Component::construct(Genode::Env &env) { static Log_ring::Main main(env); }
