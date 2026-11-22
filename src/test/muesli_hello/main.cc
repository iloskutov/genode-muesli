/*
 * \brief  Test program of the MüesliOS test depot
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Writes a line to /data/hello.txt, logs that it did, and keeps running so
 * that it stays a running child of the deploy. It uses Genode's VFS, no
 * libc: the test depot then lists only archives whose sources are as
 * released (pixel7 changes the libc).
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <os/vfs.h>

namespace Muesli_hello {

	using namespace Genode;

	struct Main;
}


struct Muesli_hello::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Root_directory _root = _config.node().with_sub_node("vfs",
		[&] (Node const &vfs) -> Root_directory { return { _env, _heap, vfs }; },
		[&] () -> Root_directory { return { _env, _heap, Node() }; });

	bool _write()
	{
		static char const text[] = "hello from muesli_hello\n";
		try {
			New_file file { _root, "/data/hello.txt", { } };
			return file.append(text, sizeof(text) - 1) == New_file::Append_result::OK;
		}
		catch (...) { return false; }
	}

	Main(Env &env) : _env(env)
	{
		if (!_write()) {
			error("muesli_hello: could not write /data/hello.txt");
			_env.parent().exit(1);
			return;
		}
		log("muesli_hello: wrote /data/hello.txt");
	}
};


void Component::construct(Genode::Env &env) { static Muesli_hello::Main main(env); }
