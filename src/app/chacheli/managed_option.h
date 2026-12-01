/*
 * \brief  Chacheli's option /model/option/managed
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * The children Chacheli adds to the runtime, as Sculpt's manager does
 * with its option 'managed' (sculpt_manager/main.cc,
 * '_generate_managed_option'): depot_deploy reads the file like every
 * other option of the deploy config. Chacheli writes it whole each time.
 * The partitions are served by the block server that /model/manager
 * names ('block_server', default part_block; extent_block for Müesli's
 * store). While
 * partition P is formatted, upstream mke2fs makes the ext4 volume "MUESLI"
 * on it (as Sculpt's runtime/e2fs.cc, with the options of run/store.inc):
 *
 *   option
 *   + child P.format | binary: mke2fs | ram: 100M | caps: 500 | version: 1
 *     + config
 *       + libc | stdout: /dev/log | stderr: /dev/log | stdin: /dev/null | rtc: /dev/rtc
 *       + vfs | + dir dev ...  (+ block block | label: default)
 *       + arg | value: mkfs.ext4
 *       ...
 *     + connect
 *       + block | + child <block server> | resource: P
 *       + rom   | + parent
 *   -
 *
 * The option always has the alias 'default_fs_rw' (Sculpt's
 * sculpt_manager/storage.cc), to ram_fs from the start or to the
 * file-system child of the partition P in use ('storage'):
 *
 *   + child P.fs | binary: vfs | ram: 64M | caps: 300
 *     + provides | + fs
 *     + config
 *       + vfs
 *         + dir dev | + block | name: volume | label: 0
 *         + dir fs  | + ext4 | block: /dev/volume | writeable: yes
 *       + default-policy | root: /fs | writeable: yes
 *     + connect
 *       + block | + child <block server> | resource: P
 *       + rom   | + parent
 *   + alias default_fs_rw | child: P.fs
 *
 * (its Block session 'P.fs -> P' matches the block server's policy). The alias
 * is there from the start, so that the children of default_fs_rw
 * (tcp_adb, depot) never wait for a disk: switching it to P restarts
 * them. While the storage is prepared, Sculpt's child 'prepare'
 * (runtime/prepare.cc) copies config/<VERSION>/ of the storage into
 * /model.
 *
 * Each format and each prepare gets a new 'version', so that an exited
 * child of the same name is never taken for the new one; the first is
 * above the highest one found at the start (a restarted Chacheli).
 *
 * The children of the downloads (update, depot_rw, public_rw, fs_tool,
 * 'download.h') come from 'Children'.
 *
 * Rule for further children: '_write' generates every child from the
 * state kept here or from 'Children', the file is never appended to or
 * edited.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _MANAGED_OPTION_H_
#define _MANAGED_OPTION_H_

/* sculpt_manager includes */
#include <vfs.h>
#include <runtime.h>

namespace Chacheli {

	using namespace Genode;

	class Managed_option;
}


class Chacheli::Managed_option : Noncopyable
{
	public:

		using Name = String<64>;

		/**
		 * Generator of further children
		 */
		struct Children : Interface
		{
			virtual void gen_children(Generator &) const = 0;
		};

	private:

		Sculpt::Vfs &_vfs;

		Children const &_children;

		struct Format
		{
			Name     partition;
			unsigned version;
		};

		Constructible<Format> _format { };

		Name _block_server { "part_block" };

		Name _storage;  /* "ram" or the partition in use */

		/*
		 * The partition left for ram_fs whose 'P.fs' still runs: removing
		 * it together with the alias change would close the sessions of
		 * its clients before the runtime compares their routes, so they
		 * (e.g. 'depot') would keep their dead sessions instead of being
		 * restarted.
		 */
		Name _leaving { };

		Constructible<Sculpt::Prepare_version> _prepare { };

		unsigned _version = 0;

		char _buf[16*1024] { };

		void _gen_block_connect(Generator &g, Name const &partition) const
		{
			g.node("block", [&] {
				g.node("child", [&] {
					g.attribute("name",     _block_server);
					g.attribute("resource", partition); }); });
		}

		/*
		 * The features of '-t ext4' without metadata_csum, which the
		 * ext4 plug-in does not write; inode tables and journal written
		 * in full, lwext4 initializes nothing later (run/store.inc)
		 */
		void _gen_format_child(Generator &g, Format const &f) const
		{
			g.node("child", [&] {
				g.attribute("name",    Name(f.partition, ".format"));
				g.attribute("binary",  "mke2fs");
				g.attribute("ram",     "100M");
				g.attribute("caps",    500);
				g.attribute("version", f.version);

				g.node("config", [&] {
					g.node("libc", [&] {
						g.attribute("stdout", "/dev/log");
						g.attribute("stderr", "/dev/log");
						g.attribute("stdin",  "/dev/null");
						g.attribute("rtc",    "/dev/rtc"); });
					g.node("vfs", [&] {
						g.node("dir", [&] {
							g.attribute("name", "dev");
							g.node("block", [&] {
								g.attribute("name",  "block");
								g.attribute("label", "default"); });
							g.node("inline", [&] {
								g.attribute("name", "rtc");
								g.append_quoted("2026-11-18 12:00"); });
							g.node("device", [&] { g.node("log");  });
							g.node("device", [&] { g.node("null"); });
						});
					});
					char const * const args[] {
						"mkfs.ext4", "-F", "-L", "MUESLI", "-b", "4096", "-I", "256",
						"-O", "^metadata_csum",
						"-E", "nodiscard,lazy_itable_init=0,lazy_journal_init=0",
						"/dev/block" };
					for (char const *arg : args)
						g.node("arg", [&] { g.attribute("value", arg); });
				});

				g.node("connect", [&] {
					_gen_block_connect(g, f.partition);
					g.node("rom", [&] { g.node("parent"); });
				});
			});
		}

		void _gen_fs_child(Generator &g, Name const &partition) const
		{
			g.node("child", [&] {
				g.attribute("name",   Name(partition, ".fs"));
				g.attribute("binary", "vfs");

				/*
				 * 32M was not enough after a journal replay with VM disk
				 * images of a GiB in the store: the ext4 plug-in asked for
				 * more, which no one answers, and blocked the storage
				 */
				g.attribute("ram",    "64M");
				g.attribute("caps",   300);

				g.node("provides", [&] { g.node("fs"); });

				g.node("config", [&] {
					g.node("vfs", [&] {
						g.node("dir", [&] {
							g.attribute("name", "dev");
							g.node("block", [&] {
								g.attribute("name",  "volume");
								g.attribute("label", "0"); }); });
						g.node("dir", [&] {
							g.attribute("name", "fs");
							g.node("ext4", [&] {
								g.attribute("block",     "/dev/volume");
								g.attribute("writeable", "yes"); }); }); });
					g.node("default-policy", [&] {
						g.attribute("root",      "/fs");
						g.attribute("writeable", "yes"); });
				});

				g.node("connect", [&] {
					_gen_block_connect(g, partition);
					g.node("rom", [&] { g.node("parent"); });
				});
			});
		}

		void _write()
		{
			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, "option",
					[&] (Generator &g) {
						if (_format.constructed())
							_gen_format_child(g, *_format);

						bool const ram = (_storage == "ram");
						if (!ram)
							_gen_fs_child(g, _storage);
						else if (_leaving.valid())
							_gen_fs_child(g, _leaving);

						g.node("alias", [&] {
							g.attribute("name",  "default_fs_rw");
							g.attribute("child", ram ? Name("ram_fs")
							                         : Name(_storage, ".fs")); });

						if (_prepare.constructed())
							g.node("child", [&] {
								Sculpt::gen_prepare_child_content(g, *_prepare); });

						_children.gen_children(g);
					});

			result.with_result(
				[&] (size_t num_bytes) {
					try {
						New_file file { _vfs._root, "/model/option/managed", { } };
						if (file.append(_buf, num_bytes) != New_file::Append_result::OK)
							warning("managed option: write error");
					}
					catch (...) { warning("managed option: cannot write /model/option/managed"); }
				},
				[&] (Buffer_error) { warning("managed option: buffer exceeded"); });
		}

	public:

		/**
		 * Constructor
		 *
		 * The file is written by the first 'update', once 'children' can
		 * generate.
		 *
		 * \param last_version  highest version of a format or prepare
		 *                      child seen
		 * \param storage       "ram", or the partition in use that a
		 *                      restarted Chacheli takes over
		 */
		Managed_option(Sculpt::Vfs &vfs, Children const &children,
		               unsigned last_version, Name const &storage)
		:
			_vfs(vfs), _children(children), _storage(storage),
			_version(last_version)
		{ }

		/**
		 * Write the file anew (the state of 'Children' changed)
		 */
		void update() { _write(); }

		/**
		 * Server of the partitions' Block sessions, from /model/manager
		 */
		void block_server(Name const &server) { _block_server = server; }

		/**
		 * Add the format child of 'partition', '<partition>.format'
		 *
		 * \return  the child's version
		 */
		unsigned format(Name const &partition)
		{
			_format.construct(Format { partition, ++_version });
			_write();
			return _version;
		}

		/**
		 * Remove the format child
		 */
		void format_done()
		{
			_format.destruct();
			_write();
		}

		/**
		 * Route default_fs_rw to ram_fs ("ram") or to the file-system
		 * child of partition 'storage'
		 *
		 * \param prepare  add the child 'prepare', else remove it
		 * \return         the version of the child 'prepare'
		 */
		unsigned storage(Name const &storage, bool prepare)
		{
			_storage = storage;
			if (prepare)
				_prepare.construct(Sculpt::Prepare_version { ++_version });
			else
				_prepare.destruct();
			_write();
			return _version;
		}

		/**
		 * Route default_fs_rw to ram_fs, keeping 'P.fs' of 'partition' until
		 * 'left' (once the runtime applied the alias change)
		 */
		void leave(Name const &partition)
		{
			_leaving = partition;
			storage("ram", false);
		}

		/**
		 * Remove 'P.fs' of the partition left
		 */
		void left()
		{
			_leaving = Name();
			_write();
		}

		/**
		 * Remove the child 'prepare'
		 */
		void prepare_done()
		{
			_prepare.destruct();
			_write();
		}
};

#endif /* _MANAGED_OPTION_H_ */
