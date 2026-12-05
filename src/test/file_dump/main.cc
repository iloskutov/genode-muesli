/*
 * \brief  Log a file in base64 once it stops growing
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * For tests on Qemu, which have no file system of the host: a run script
 * decodes the lines and checks the file on the host.
 *
 *   config | file: /trace/1.fxt | poll_ms: 500 | stable: 3
 *     + vfs | ...
 *
 * Every 'poll_ms' it looks at the size of 'file'. Once the file exists and
 * kept its size for 'stable' polls, it logs "begin <size>", the content in
 * lines of base64 ("b64 <text>"), and "end".
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <os/vfs.h>
#include <timer_session/connection.h>

namespace File_dump {
	using namespace Genode;
	struct Main;
}


struct File_dump::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Node const _node = _config.node();

	Directory::Path const _file   = _node.attribute_value("file", Directory::Path());
	unsigned        const _stable = _node.attribute_value("stable", 3u);

	Root_directory _root = _node.with_sub_node("vfs",
		[&] (Node const &vfs) -> Root_directory { return { _env, _heap, vfs }; },
		[&] ()                -> Root_directory { return { _env, _heap }; });

	Timer::Connection _timer { _env };

	Vfs::file_size _size  = 0;
	unsigned       _polls = 0;

	void _dump()
	{
		static char const alphabet[] =
			"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

		log("begin ", _size);

		Readonly_file const file { _root, _file };

		enum { CHUNK = 57 /* bytes of one line of 76 characters */ };
		char in[CHUNK];
		for (Vfs::file_size at = 0; at < _size; ) {
			size_t const n = file.read(Readonly_file::At { at },
			                           Byte_range_ptr(in, sizeof(in)));
			if (!n)
				break;

			char line[80] { };
			size_t pos = 0;
			for (size_t i = 0; i < n; i += 3) {
				unsigned const b0 = (unsigned char)in[i];
				unsigned const b1 = i + 1 < n ? (unsigned char)in[i + 1] : 0;
				unsigned const b2 = i + 2 < n ? (unsigned char)in[i + 2] : 0;
				line[pos++] = alphabet[b0 >> 2];
				line[pos++] = alphabet[((b0 & 3) << 4) | (b1 >> 4)];
				line[pos++] = i + 1 < n ? alphabet[((b1 & 15) << 2) | (b2 >> 6)] : '=';
				line[pos++] = i + 2 < n ? alphabet[b2 & 63] : '=';
			}
			log("b64 ", Cstring(line));
			at += n;
		}
		log("end");
	}

	void _handle_poll()
	{
		Vfs::file_size const size = _root.file_exists(_file) ? _root.file_size(_file) : 0;

		_polls = (size && size == _size) ? _polls + 1 : 0;
		_size  = size;

		if (_polls < _stable)
			return;

		_timer.trigger_periodic(0);
		_dump();
	}

	Signal_handler<Main> _poll_handler { _env.ep(), *this, &Main::_handle_poll };

	Main(Env &env) : _env(env)
	{
		_timer.sigh(_poll_handler);
		_timer.trigger_periodic(1000*_node.attribute_value("poll_ms", 500u));
	}
};


void Component::construct(Genode::Env &env) { static File_dump::Main main(env); }
