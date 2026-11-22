/*
 * \brief  File-system operations through the VFS, each one checked
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * The file system is whatever the component's 'vfs' mounts at its root
 * (run/store_linux: the ext4 plug-in on the store). Every
 * operation the stores of the phone rely on is done and its result looked
 * at through the VFS again:
 *
 *   + config | dir: ops | fill: no | files: 60
 *     + vfs ...
 *
 *   dir    directory the test works in; it must not exist and is removed
 *          at the end
 *   fill   "yes": afterwards fill the file system until a write fails,
 *          check what is left, delete, write again
 *   files  number of files of the many-files step
 *
 * Log: "fs_ops: [<step>] OK|FAIL <what>" and at the end exactly one of
 *
 *   fs_ops: PASS (<n> checks)
 *   fs_ops: FAIL (<k> of <n> checks failed)
 *
 * With mode="inspect" nothing of that is done. The component says what it
 * finds and whether it can write, for volumes made on the host and for
 * read-only mounts:
 *
 *   + config | mode: inspect | probe: hello | probe2: sparse
 *     + vfs ...
 *
 *   fs_ops: root: <names>
 *   fs_ops: probe <path> size=<n> crc=<CRC-32, 8 hex digits> | missing
 *   fs_ops: write done | write denied      (creates 'written-by-genode')
 *   fs_ops: inspected
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/log.h>
#include <os/vfs.h>

/* MüesliOS includes */
#include <mueslios/crc.h>

namespace Fs_ops {

	using namespace Genode;

	struct Main;
}


struct Fs_ops::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	using Path = Directory::Path;
	using Name = String<64>;

	Name     const _dir_name = _config.node().attribute_value("dir", Name("ops"));
	Name     const _mode     = _config.node().attribute_value("mode", Name("ops"));
	Name     const _probe    = _config.node().attribute_value("probe", Name());
	Name     const _probe2   = _config.node().attribute_value("probe2", Name());
	bool     const _fill     = _config.node().attribute_value("fill", false);
	unsigned const _files    = _config.node().attribute_value("files", 60u);

	Root_directory _root = _config.node().with_sub_node("vfs",
		[&] (Node const &vfs) -> Root_directory { return { _env, _heap, vfs }; },
		[&] ()                -> Root_directory { return { _env, _heap }; });

	Vfs::Env &_vfs_env = _root;

	Vfs::Timestamp const _ts { 0 };

	/**
	 * Whether 'path' (absolute) opens, the channel is closed again at once
	 */
	bool _opens(char const *path, bool writeable, bool create)
	{
		bool ok = false;
		_vfs_env.fs().open(path, { .writeable = writeable, .create = create }, _heap)
			.with_result([&] (Vfs::File_channel &c) { ok = true; c.destruct(); },
			             [&] (Vfs::Open_error) { });
		return ok;
	}

	unsigned _checks = 0, _failed = 0;

	void _check(char const *step, bool ok, auto &&... what)
	{
		_checks++;
		if (!ok) _failed++;
		log("fs_ops: [", step, "] ", ok ? "OK" : "FAIL", " ", what...);
	}

	enum { MAX = 2*1024*1024 };

	static char _buf[MAX], _cmp[MAX];

	static void _pattern(char *dst, size_t n, unsigned seed)
	{
		for (size_t i = 0; i < n; i++)
			dst[i] = (char)(seed*131 + i*7 + (i >> 8)*3);
	}

	Path _path(auto &&... name) { return Path(_dir_name, "/", name...); }

	bool _write_new(Path const &path, size_t n, unsigned seed)
	{
		_pattern(_buf, n, seed);
		try {
			New_file file(_root, path, _ts);
			return file.append(_buf, n) == New_file::Append_result::OK;
		}
		catch (...) { return false; }
	}

	/* the file has exactly 'n' bytes of the pattern 'seed' */
	bool _holds(Path const &path, size_t n, unsigned seed)
	{
		if (!_root.file_exists(path) || _root.file_size(path) != n)
			return false;
		if (!n) return true;

		bool equal = false;
		try {
			File_content const content(_heap, _root, path, File_content::Limit { MAX });
			content.bytes([&] (char const *ptr, size_t size) {
				_pattern(_cmp, n, seed);
				equal = (size == n) && !memcmp(ptr, _cmp, n); });
		}
		catch (...) { }
		return equal;
	}

	unsigned _entries(Path const &dir, auto const &fn)
	{
		unsigned count = 0;
		try {
			Directory(_root, dir).for_each_entry([&] (Directory::Entry const &e) {
				count++; fn(e); });
		}
		catch (...) { return ~0u; }
		return count;
	}

	Vfs::File_system::Stat _stat(Path const &path)
	{
		Vfs::File_system::Stat stat { };
		(void)_vfs_env.fs().stat(Path("/", path).string(), stat);
		return stat;
	}

	void _basic()
	{
		/* directories */
		_root.create_sub_directory(_dir_name.string(), _ts);
		_check("mkdir", _root.directory_exists(_dir_name.string()), _dir_name);

		_root.create_sub_directory(_path("d1"), _ts);
		_check("mkdir", _root.directory_exists(_path("d1")), "sub directory d1");

		{
			auto const r = _vfs_env.fs().mkdir(Path("/", _path("d1")).string(), _ts);
			_check("mkdir", r == Vfs::Mkdir_result::UPDATED,
			       "creating d1 again finds it existing");
		}

		/* create, write, read back */
		_check("create", _write_new(_path("f1"), 5000, 1) && _holds(_path("f1"), 5000, 1),
		       "f1, 5000 bytes, read back");

		/* a shorter version over it: New_file truncates */
		_check("truncate", _write_new(_path("f1"), 1000, 2) && _holds(_path("f1"), 1000, 2),
		       "f1 rewritten with 1000 bytes, the rest is cut off");

		/* append */
		{
			bool ok = false;
			_pattern(_buf, 4000, 2);
			try {
				Append_file file(_root, _path("f1"), _ts);
				ok = file.append(_buf + 1000, 3000) == Append_file::Append_result::OK;
			} catch (...) { }
			_check("append", ok && _holds(_path("f1"), 4000, 2), "f1 grown to 4000 bytes");
		}

		/* empty file */
		_check("create", _write_new(_path("empty"), 0, 0) && _holds(_path("empty"), 0, 0),
		       "an empty file");

		/* one block and one byte more than a block */
		_check("create", _write_new(_path("b4096"), 4096, 3) && _holds(_path("b4096"), 4096, 3)
		              && _write_new(_path("b4097"), 4097, 4) && _holds(_path("b4097"), 4097, 4),
		       "files of 4096 and 4097 bytes");

		/* larger than one extent tree in the inode usually needs: 1.5 MiB */
		_check("create", _write_new(_path("big"), 1536*1024 + 123, 5)
		              && _holds(_path("big"), 1536*1024 + 123, 5), "big, 1.5 MiB, read back");

		/* rename to a new name */
		_root.rename(_path("f1"), _path("f2"));
		_check("rename", !_root.file_exists(_path("f1")) && _holds(_path("f2"), 4000, 2),
		       "f1 -> f2");

		/* rename over an existing file */
		bool const f3 = _write_new(_path("f3"), 7000, 6);
		_root.rename(_path("f3"), _path("f2"));
		_check("rename", f3 && !_root.file_exists(_path("f3")) && _holds(_path("f2"), 7000, 6),
		       "f3 over the existing f2: f2 has the content of f3, f3 is gone");

		/* the store pattern, several times: file.new, rename over file */
		{
			bool ok = true;
			for (unsigned gen = 1; gen <= 5 && ok; gen++) {
				ok = _write_new(_path("store.new"), 20000 + gen*777, 100 + gen);
				_root.rename(_path("store.new"), _path("store"));
				ok = ok && !_root.file_exists(_path("store.new"))
				        && _holds(_path("store"), 20000 + gen*777, 100 + gen);
			}
			_check("rename", ok, "store.new over store, five generations");
		}

		/* rename into another directory, rename a directory */
		_root.rename(_path("f2"), _path("d1/f2"));
		_check("rename", !_root.file_exists(_path("f2")) && _holds(_path("d1/f2"), 7000, 6),
		       "f2 -> d1/f2");

		_root.rename(_path("d1"), _path("d2"));
		_check("rename", !_root.directory_exists(_path("d1")) && _root.directory_exists(_path("d2"))
		              && _holds(_path("d2/f2"), 7000, 6), "directory d1 -> d2 with its file");

		/* a missing source, a missing target directory */
		{
			auto const r1 = _vfs_env.fs().rename(Path("/", _path("nothing")).string(),
			                                     Path("/", _path("x")).string());
			auto const r2 = _vfs_env.fs().rename(Path("/", _path("big")).string(),
			                                     Path("/", _path("nodir/big")).string());
			_check("rename", r1 == Vfs::Rename_result::DENIED
			              && r2 != Vfs::Rename_result::OK
			              && _root.file_exists(_path("big")),
			       "a missing source and a missing target directory are refused");
		}

		/* listing */
		{
			bool store = false, big = false, d2 = false, d2_is_dir = false, dots = false;
			unsigned const n = _entries(_dir_name.string(), [&] (Directory::Entry const &e) {
				if (e.name() == "store") store = true;
				if (e.name() == "big")   big   = true;
				if (e.name() == "d2")    { d2 = true; d2_is_dir = (e.type() == Vfs::Dirent_type::DIRECTORY); }
				if (e.name() == "." || e.name() == "..") dots = true;
			});
			/* store, big, d2, empty, b4096, b4097 */
			_check("list", n == 6 && store && big && d2 && d2_is_dir && !dots,
			       n, " entries: store, big, empty, b4096, b4097 and the directory d2");
		}

		/* stat */
		{
			auto const file = _stat(_path("big"));
			auto const dir  = _stat(_path("d2"));
			Vfs::File_system::Stat none { };
			auto const r = _vfs_env.fs().stat(Path("/", _path("nothing")).string(), none);
			_check("stat", file.type == Vfs::Dirent_type::FILE
			            && file.size == 1536*1024 + 123 && file.rwx.writeable
			            && dir.type == Vfs::Dirent_type::DIRECTORY
			            && r == Vfs::Stat_result::DENIED,
			       "type and size of a file, a directory, a missing name");
		}

		/* time stamp, resize through the file handle */
		{
			Vfs::File_channel *h = nullptr;
			_vfs_env.fs().open(Path("/", _path("b4096")).string(),
			                   { .writeable = true, .create = false }, _heap)
				.with_result([&] (Vfs::File_channel &c) { h = &c; },
				             [&] (Vfs::Open_error) { });
			bool const attached = (h != nullptr);

			using Channel = Vfs::File_channel;

			/* 2026-10-01 12:00:00 UTC */
			Vfs::Timestamp const t { .ms_since_1970 = 1790856000ull*1000 };
			bool const set = attached && h->update_mtime(t) == Channel::Update_mtime_result::OK;

			bool const grown = attached && h->resize(10000) == Channel::Resize_result::OK;
			if (attached) (void)h->sync();
			bool const grown_ok = grown && _root.file_size(_path("b4096")) == 10000;

			/* the old content, then zeros */
			bool zeros = false;
			try {
				File_content const content(_heap, _root, _path("b4096"), File_content::Limit { MAX });
				content.bytes([&] (char const *ptr, size_t size) {
					_pattern(_cmp, 4096, 3);
					zeros = (size == 10000) && !memcmp(ptr, _cmp, 4096);
					for (size_t i = 4096; i < size; i++) if (ptr[i]) zeros = false; });
			} catch (...) { }

			bool const shrunk = attached && h->resize(100) == Channel::Resize_result::OK;
			if (attached) h->destruct();

			_check("mtime", set && _stat(_path("b4096")).modification_time.ms_since_1970
			                       == t.ms_since_1970,
			       "modification time set and read back (", _stat(_path("b4096")).modification_time.ms_since_1970/1000, ")");
			_check("resize", grown_ok && zeros, "b4096 grown to 10000 bytes, zeros after the content");
			_check("resize", shrunk && _holds(_path("b4096"), 100, 3), "b4096 cut to 100 bytes");
		}

		/* what must fail */
		{
			bool const missing = _opens(Path("/", _path("nothing")).string(), false, false);
			bool const no_dir  = _opens(Path("/", _path("nodir/file")).string(), true, true);
			bool const exists  = _opens(Path("/", _path("big")).string(), true, true);

			_check("open", !missing && !no_dir && !_root.directory_exists(_path("nodir"))
			            && !exists,
			       "missing file, missing directory (not created on the way), existing file");

			/* lwext4 takes names of up to 254 characters */
			char name[258] { };
			for (unsigned i = 0; i < 255; i++) name[i] = 'n';
			using Long_path = String<400>;
			bool const too_long = _opens(Long_path("/", _dir_name, "/", Cstring(name)).string(),
			                             true, true);
			name[254] = 0;
			Long_path const longest("/", _dir_name, "/", Cstring(name));
			bool const fits = _opens(longest.string(), true, true);
			auto const removed = _vfs_env.fs().unlink(longest.string());
			_check("open", !too_long && fits && removed == Vfs::Unlink_result::OK,
			       "a name of 255 characters is refused, one of 254 created and removed");
		}

		/* unlink */
		{
			auto const not_empty = _vfs_env.fs().unlink(Path("/", _path("d2")).string());
			/* the VFS reports the refusal of the plug-in as "no permission" */
			_check("unlink", not_empty != Vfs::Unlink_result::OK
			              && _root.directory_exists(_path("d2"))
			              && _holds(_path("d2/f2"), 7000, 6),
			       "a directory that is not empty stays, with its file");

			_root.unlink(_path("d2/f2"));
			auto const empty = _vfs_env.fs().unlink(Path("/", _path("d2")).string());
			_check("unlink", !_root.file_exists(_path("d2/f2"))
			              && empty == Vfs::Unlink_result::OK
			              && !_root.directory_exists(_path("d2")), "file, then the empty directory");

			auto const none = _vfs_env.fs().unlink(Path("/", _path("nothing")).string());
			_check("unlink", none == Vfs::Unlink_result::DENIED,
			       "a missing name is reported");
		}

		/* many files in one directory, then all removed again */
		{
			_root.create_sub_directory(_path("many"), _ts);
			bool ok = true;
			for (unsigned i = 0; i < _files && ok; i++)
				ok = _write_new(_path("many/file-with-a-longer-name-", i), 100 + i, i);

			unsigned const n = _entries(_path("many"), [&] (Directory::Entry const &) { });

			bool content = true;
			for (unsigned i = 0; i < _files && content; i += 7)
				content = _holds(_path("many/file-with-a-longer-name-", i), 100 + i, i);

			_check("many", ok && n == _files && content, _files, " files created, listed, read");

			for (unsigned i = 0; i < _files; i++)
				_root.unlink(_path("many/file-with-a-longer-name-", i));

			unsigned const left = _entries(_path("many"), [&] (Directory::Entry const &) { });
			_root.unlink(_path("many"));
			_check("many", left == 0 && !_root.directory_exists(_path("many")),
			       "all removed, the directory too");
		}
	}

	void _fill_up()
	{
		enum { CHUNK = 1024*1024 };

		_check("full", _write_new(_path("keep"), 30000, 77), "a file to keep");

		/* files of 1 MiB until one cannot be written */
		unsigned written = 0;
		for (; written < 4096; written++)
			if (!_write_new(_path("fill-", written), CHUNK, 1000 + written))
				break;

		_check("full", written > 0 && written < 4096,
		       "the write of file ", written, " failed after ", written, " MiB");

		/* a small file does not fit either, a rename still works */
		bool const small = _write_new(_path("small"), 200000, 5);
		_root.rename(_path("keep"), _path("kept"));
		_check("full", !small && _holds(_path("kept"), 30000, 77),
		       "no room for 200 KiB more; the kept file is intact and can be renamed");

		bool intact = true;
		for (unsigned i = 0; i < written && intact; i += 5)
			intact = _holds(_path("fill-", i), CHUNK, 1000 + i);
		_check("full", intact, "the files written before are complete");

		/* what the failed writes left behind is removed, then there is room */
		for (unsigned i = 0; i <= written; i++)
			_root.unlink(_path("fill-", i));
		_root.unlink(_path("small"));

		_check("full", _write_new(_path("after"), CHUNK, 9) && _holds(_path("after"), CHUNK, 9),
		       "after removing them a file of 1 MiB fits again");

		_root.unlink(_path("after"));
		_root.unlink(_path("kept"));
	}

	struct Root_names
	{
		Main &main;

		void print(Output &out) const
		{
			unsigned count = 0;
			main._entries("", [&] (Directory::Entry const &e) {
				Genode::print(out, count++ ? " " : "", e.name(),
				              e.type() == Vfs::Dirent_type::DIRECTORY ? "/" : ""); });
			if (!count) Genode::print(out, "(empty)");
		}
	};

	void _inspect()
	{
		/*
		 * Not as an argument of 'log': the names would be read while the
		 * log is locked, and a file system that logs on its own (the
		 * read-only ext4 plug-in does, for its first block requests) would
		 * lock it again.
		 */
		String<1024> const names { Root_names { *this } };
		log("fs_ops: root: ", names);

		Name const * const probes[] { &_probe, &_probe2 };
		for (Name const *probe : probes) {
			if (probe->length() <= 1) continue;
			Path const path(*probe);
			bool read = false;
			if (_root.file_exists(path)) {
				try {
					File_content const content(_heap, _root, path, File_content::Limit { MAX });
					content.bytes([&] (char const *ptr, size_t size) {
						log("fs_ops: probe ", path, " size=", size, " crc=",
						    Hex(Mueslios::Crc::crc32(ptr, size), Hex::OMIT_PREFIX, Hex::PAD));
						read = true; });
				} catch (...) { }
			}
			if (!read) log("fs_ops: probe ", path, " missing");
		}

		bool const written = _write_new("written-by-genode", 1000, 42)
		                  && _root.file_exists("written-by-genode");
		log("fs_ops: write ", written ? "done" : "denied");
		log("fs_ops: inspected");
	}

	Main(Env &env) : _env(env)
	{
		if (_mode == "inspect") { _inspect(); return; }

		if (_root.directory_exists(_dir_name.string())) {
			log("fs_ops: FAIL (the directory ", _dir_name, " exists, nothing done)");
			return;
		}

		_basic();

		if (_fill) _fill_up();

		/* leave nothing behind */
		char const * const names[] { "store", "big", "empty", "b4096", "b4097" };
		for (char const *name : names)
			_root.unlink(_path(name));

		unsigned const left = _entries(_dir_name.string(), [&] (Directory::Entry const &e) {
			log("fs_ops: left over: ", e.name()); });
		_root.unlink(_dir_name.string());
		_check("cleanup", left == 0 && !_root.directory_exists(_dir_name.string()),
		       "the test directory is empty and removed");

		if (_failed) log("fs_ops: FAIL (", _failed, " of ", _checks, " checks failed)");
		else         log("fs_ops: PASS (", _checks, " checks)");
	}
};


char Fs_ops::Main::_buf[MAX];
char Fs_ops::Main::_cmp[MAX];


Genode::size_t Component::stack_size() { return 128*1024; }


void Component::construct(Genode::Env &env) { static Fs_ops::Main main(env); }
