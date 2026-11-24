/*
 * \brief  A file of the VFS whose operations are awaited
 * \author Ivan Loskutov
 * \date   2026-11-24
 *
 * For VFS plug-ins on top of a library that reads and writes its device
 * synchronously (lwext4, the f2fs reader). The device is a file of the same
 * VFS, typically the one of the VFS plug-in 'block' for a Block session
 * ('/dev/modem'), which splits requests to fit the packet buffer, observes
 * the driver's alignment and turns 'sync' into a Block SYNC. Each call
 * returns when the operation is done ('Vfs::Env::Io::commit_and_wait', as
 * the VFS plug-in 'device' waits).
 *
 * A plug-in uses the file only when the VFS is complete
 * ('Vfs::File_system::resume_after_update'), not while it is built.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__SYNC_FILE_H_
#define _INCLUDE__MUESLIOS__SYNC_FILE_H_

#include <vfs/env.h>
#include <vfs/file_handle.h>

namespace Mueslios { class Sync_file; }


class Mueslios::Sync_file : Genode::Noncopyable
{
	public:

		using Path      = Genode::Vfs::File_handle::Path;
		using file_size = Genode::Vfs::file_size;
		using size_t    = Genode::size_t;

		struct Attr { Path path; bool writeable; };

		struct Stat { bool exists; file_size size; bool writeable; };

		static Stat stat(Genode::Vfs::Env &env, Path const &path)
		{
			Genode::Vfs::File_system::Stat st { };
			if (env.fs().stat(path.string(), st) != Genode::Vfs::Stat_result::OK
			 || st.type == Genode::Vfs::Dirent_type::DIRECTORY)
				return { };

			return { .exists = true, .size = st.size, .writeable = st.rwx.writeable };
		}

	private:

		Genode::Vfs::Env        &_env;
		Genode::Vfs::File_handle _handle;

		void _wait() { _env.io().commit_and_wait(); }

	public:

		Sync_file(Genode::Vfs::Env &env, Attr const &attr)
		:
			_env(env),
			_handle(env.file_handles(), env.fs(), env.alloc(),
			        { .path = attr.path, .writeable = attr.writeable })
		{ }

		~Sync_file()
		{
			while (_handle.detach() == Genode::Vfs::File_handle::Detach_result::RETRY)
				_wait();
		}

		/**
		 * Read 'dst.num_bytes' at 'pos', false on an error or the end of the file
		 */
		bool read(file_size pos, Genode::Byte_range_ptr const &dst)
		{
			using Genode::Vfs::Read_error;

			size_t done = 0;
			while (done < dst.num_bytes) {
				Genode::Vfs::Read_result const r =
					_handle.read({ .pos = pos + done },
					             { dst.start + done, dst.num_bytes - done });

				if (r == Read_error::RETRY) { _wait(); continue; }

				size_t n = 0;
				r.with_result([&] (size_t v) { n = v; }, [&] (Read_error) { });
				if (!n)
					return false;
				done += n;
			}
			return true;
		}

		/**
		 * Write 'src' at 'pos', false on an error
		 */
		bool write(file_size pos, Genode::Const_byte_range_ptr const &src)
		{
			using Genode::Vfs::Write_error;

			size_t done = 0;
			while (done < src.num_bytes) {
				Genode::Vfs::Write_result const r =
					_handle.write({ .pos = pos + done },
					              { src.start + done, src.num_bytes - done });

				if (r == Write_error::RETRY) { _wait(); continue; }

				size_t n = 0;
				r.with_result([&] (size_t v) { n = v; }, [&] (Write_error) { });
				if (!n)
					return false;
				done += n;
			}
			return true;
		}

		/**
		 * Make what was written durable
		 *
		 * The VFS plug-in 'block' repeats a failed Block SYNC until it
		 * succeeds, so this returns only then.
		 */
		void sync()
		{
			while (_handle.sync() == Genode::Vfs::Sync_result::RETRY)
				_wait();
		}
};

#endif /* _INCLUDE__MUESLIOS__SYNC_FILE_H_ */
