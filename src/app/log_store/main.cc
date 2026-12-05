/*
 * \brief  Keep the system log in files, one directory per boot
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * Reads the log from the Terminal session "current" (log_ring) and appends
 * it every 'period_ms' to /log/<boot>/log.txt of its VFS, where <boot> is
 * the number after the highest of the directories there. At the start, it
 * removes the oldest directories so that 'boots' remain with the new one,
 * and writes what the Terminal session "previous" holds (the ring of the
 * previous boot, which outlived the reset) to /log/<previous boot>/ram.log:
 * the end of that boot's log, also the lines that did not reach its
 * log.txt before a hang or reset.
 *
 *   config | boots: 10 | period_ms: 1000 | rate: 64K | burst: 4M
 *     + vfs | + fs
 *
 * At most 'rate' bytes per second reach the files, with a budget of up to
 * 'burst' bytes (full at the start, for the log of the boot). Lines beyond
 * the budget are dropped and counted in a line "[log_store] dropped ...".
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <os/vfs.h>
#include <terminal_session/connection.h>
#include <timer_session/connection.h>

namespace Log_store {
	using namespace Genode;
	struct Main;
}


struct Log_store::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	unsigned const _boots     = max(_config.node().attribute_value("boots", 10u), 1u);
	unsigned const _period_ms = max(_config.node().attribute_value("period_ms", 1000u), 100u);

	size_t const _rate  = _config.node().attribute_value("rate",  Number_of_bytes(64*1024));
	size_t const _burst = _config.node().attribute_value("burst", Number_of_bytes(4*1024*1024));

	Root_directory _root = _config.node().with_sub_node("vfs",
		[&] (Node const &vfs) -> Root_directory { return { _env, _heap, vfs }; },
		[&] ()                -> Root_directory { return { _env, _heap }; });

	Vfs::Timestamp const _ts { 0 };

	using Path = Directory::Path;

	static Path _boot_dir(unsigned boot) {
		return Path("/log/", Right_aligned_number(boot)); }

	/* boot numbers with four digits at least, so that they sort by name */
	struct Right_aligned_number
	{
		unsigned value;

		void print(Output &out) const
		{
			for (unsigned d = 1000; d > 1 && value < d; d /= 10)
				Genode::print(out, "0");
			Genode::print(out, value);
		}
	};

	/* numbers of the boot directories, ascending */
	enum { MAX_BOOTS = 256 };
	unsigned _numbers[MAX_BOOTS] { };
	unsigned _count = 0;

	void _scan()
	{
		_count = 0;
		Directory log_dir { _root, "/log" };
		log_dir.for_each_entry([&] (Directory::Entry const &e) {
			if (!e.dir() || _count == MAX_BOOTS) return;
			unsigned n = 0;
			if (ascii_to(e.name().string(), n) != e.name().length() - 1) return;
			_numbers[_count++] = n;
		});

		/* insertion sort, there are few */
		for (unsigned i = 1; i < _count; i++)
			for (unsigned j = i; j > 0 && _numbers[j - 1] > _numbers[j]; j--) {
				unsigned const t = _numbers[j]; _numbers[j] = _numbers[j - 1]; _numbers[j - 1] = t; }
	}

	void _remove(unsigned boot)
	{
		Path const path = _boot_dir(boot);
		{
			Directory dir { _root, path };
			Path files[16] { };
			for (;;) {
				unsigned n = 0;
				dir.for_each_entry([&] (Directory::Entry const &e) {
					if (n < 16) files[n++] = Path(e.name()); });
				for (unsigned i = 0; i < n; i++)
					dir.unlink(files[i]);
				if (n < 16) break;
			}
		}
		_root.unlink(path);
		log("removed ", path);
	}

	unsigned const _boot = [&] {
		_root.create_sub_directory("/log", _ts);
		_scan();
		while (_count >= _boots) {
			_remove(_numbers[0]);
			for (unsigned i = 1; i < _count; i++) _numbers[i - 1] = _numbers[i];
			_count--;
		}
		unsigned const boot = _count ? _numbers[_count - 1] + 1 : 1;
		_root.create_sub_directory(_boot_dir(boot), _ts);
		log("log of this boot in ", _boot_dir(boot), "/log.txt");
		return boot; } ();

	Path const _file { _boot_dir(_boot), "/log.txt" };

	enum { CHUNK = 4096 };
	char _chunk[CHUNK];

	/*
	 * The ring of the previous boot, to the directory of the previous boot
	 */
	void _store_previous()
	{
		Terminal::Connection previous { _env, "previous" };

		if (!previous.avail())
			return;

		Path const path = (_count ? Path(_boot_dir(_numbers[_count - 1]), "/ram.log")
		                          : Path(_boot_dir(_boot), "/previous.log"));
		size_t total = 0;
		try {
			New_file file { _root, path, _ts };
			while (previous.avail()) {
				size_t const n = previous.read(_chunk, CHUNK);
				if (!n) break;
				if (file.append(_chunk, n) != New_file::Append_result::OK) break;
				total += n;
			}
		}
		catch (...) { warning("cannot write ", path); return; }

		log("log of the previous boot from RAM: ", path, " (", total, " bytes)");
	}

	Terminal::Connection _current { _env, "current" };

	Timer::Connection _timer { _env };

	/* read from the Terminal, written at the next period */
	enum { PENDING = 256*1024 };
	char   _pending[PENDING];
	size_t _pending_len = 0;
	size_t _budget      = _burst;
	size_t _dropped     = 0;

	void _append(char const *text, size_t len)
	{
		try {
			Append_file file { _root, _file, _ts };
			if (file.append(text, len) != Append_file::Append_result::OK)
				warning("write to ", _file, " failed");
		}
		catch (...) { warning("cannot open ", _file); }
	}

	void _flush()
	{
		if (_dropped) {
			String<64> const line("[log_store] dropped ", _dropped, " bytes\n");
			_append(line.string(), line.length() - 1);
			_dropped = 0;
		}
		if (_pending_len)
			_append(_pending, _pending_len);
		_pending_len = 0;
	}

	void _read()
	{
		while (_current.avail()) {
			size_t const n = _current.read(_chunk, CHUNK);
			if (!n) break;

			if (n > _budget) {
				_dropped += n;
				continue;
			}
			_budget -= n;

			if (_pending_len + n > PENDING)
				_flush();
			memcpy(_pending + _pending_len, _chunk, n);
			_pending_len += n;
		}
	}

	Signal_handler<Main> _read_handler { _env.ep(), *this, &Main::_read };

	void _handle_period()
	{
		_read();
		_flush();
		_budget = min(_burst, _budget + _rate * _period_ms / 1000);
	}

	Signal_handler<Main> _period_handler { _env.ep(), *this, &Main::_handle_period };

	Main(Env &env) : _env(env)
	{
		_store_previous();

		_current.read_avail_sigh(_read_handler);
		_timer.sigh(_period_handler);
		_timer.trigger_periodic(_period_ms*1000);

		_read();
	}
};


void Component::construct(Genode::Env &env) { static Log_store::Main main(env); }
