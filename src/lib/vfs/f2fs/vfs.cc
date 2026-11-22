/*
 * \brief  Read-only f2fs VFS plug-in
 * \author Ivan Loskutov
 * \date   2026-11-21
 *
 *   + vfs
 *     + dir dev | + block | name: efs
 *     + f2fs | block: /dev/efs
 *
 * Mounts the f2fs of the file 'block' of the VFS read-only (reader:
 * f2fs.h), as of its last checkpoint, usually the file of the VFS plug-in
 * 'block' for a Block session. The volume is mounted when the VFS is
 * complete; if that fails, the log says why and the plug-in shows nothing.
 * Reads are synchronous, as those of the ext4 plug-in.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <vfs/file_system.h>
#include <vfs/env.h>
#include <base/log.h>

/* MüesliOS includes */
#include <mueslios/sync_file.h>

/* local includes */
#include "f2fs.h"

namespace Vfs_f2fs {

	using namespace Genode;
	using namespace Vfs;

	struct Drive;
	class  File_system;
}


struct Vfs_f2fs::Drive : F2fs::Device
{
	Constructible<Mueslios::Sync_file> file { };

	uint64_t blocks = 0;

	bool read(uint64_t nr, uint8_t *dst) override
	{
		if (!file.constructed() || nr >= blocks)
			return false;

		return file->read(nr*F2fs::BLOCK_SIZE, { (char *)dst, F2fs::BLOCK_SIZE });
	}
};


class Vfs_f2fs::File_system : public Vfs::File_system
{
	private:

		Vfs::Env  &_env;
		Allocator &_alloc;

		Mueslios::Sync_file::Path const _block_path;

		Drive        _drive  { };
		F2fs::Volume _volume { _drive };

		bool _mounted = false;

		static Dirent_type _dirent_type(F2fs::Type type)
		{
			switch (type) {
			case F2fs::Type::FILE:      return Dirent_type::FILE;
			case F2fs::Type::DIRECTORY: return Dirent_type::DIRECTORY;
			case F2fs::Type::SYMLINK:   return Dirent_type::SYMLINK;
			default: break;
			}
			return Dirent_type::DEVICE;
		}

		/* the f2fs dentry's file_type: F2FS_FT_REG_FILE 1, DIR 2, SYMLINK 7 */
		static Dirent_type _dentry_type(uint8_t ft)
		{
			switch (ft) {
			case 1: return Dirent_type::FILE;
			case 2: return Dirent_type::DIRECTORY;
			case 7: return Dirent_type::SYMLINK;
			}
			return Dirent_type::DEVICE;
		}

		bool _with_inode(char const *path, auto const &fn)
		{
			uint32_t const ino = _volume.lookup(path);
			F2fs::Inode inode { };
			if (!ino || !_volume.inode(ino, inode))
				return false;
			fn(inode);
			return true;
		}

		F2fs::Type _type(char const *path)
		{
			F2fs::Type type = F2fs::Type::NONE;
			_with_inode(path, [&] (F2fs::Inode const &i) { type = i.type; });
			return type;
		}

		static bool _dot(char const *name, unsigned len)
		{
			return (len == 1 && name[0] == '.')
			    || (len == 2 && name[0] == '.' && name[1] == '.');
		}

		struct File_channel : Vfs::File_channel
		{
			Allocator    &_alloc;
			F2fs::Volume &_volume;
			uint32_t const _ino;

			File_channel(Allocator &alloc, F2fs::Volume &volume, uint32_t ino)
			:
				Vfs::File_channel({ .writeable = false }),
				_alloc(alloc), _volume(volume), _ino(ino)
			{ }

			Read_result read(At const at, Byte_range_ptr const &dst) override
			{
				long const n = _volume.read(_ino, at.pos, (uint8_t *)dst.start,
				                            dst.num_bytes);
				if (n < 0)
					return Read_error::DENIED;
				return size_t(n);
			}

			bool read_ready () const override { return true; }
			bool write_ready() const override { return false; }

			void destruct() override { destroy(_alloc, this); }
		};

		struct Dir_channel : Vfs::Dir_channel
		{
			Allocator    &_alloc;
			F2fs::Volume &_volume;
			uint32_t const _ino;

			Dir_channel(Allocator &alloc, F2fs::Volume &volume, uint32_t ino)
			: _alloc(alloc), _volume(volume), _ino(ino) { }

			Read_dir_result read_dir(At const at, Dirent_range_ptr const &dst) override
			{
				unsigned index = 0, n = 0;
				_volume.for_each_dirent(_ino,
					[&] (char const *name, unsigned len, uint32_t, uint8_t ft) {
						if (_dot(name, len))
							return false;
						if (index++ < at.pos)
							return false;
						if (n == dst.num_entries)
							return true;

						char buf[Dirent::Name::MAX_LEN] { };
						copy_cstring(buf, name, min(sizeof(buf), size_t(len) + 1));

						dst.start[n++] = { .type = _dentry_type(ft),
						                   .rwx  = Node_rwx::rx(),
						                   .name = { buf } };
						return false;
					});

				if (!n && dst.num_entries)
					return Read_dir_end();
				return n;
			}

			void destruct() override { destroy(_alloc, this); }
		};

	public:

		File_system(Vfs::Env &env, Node const &config)
		:
			Vfs::File_system(Ident::from_node(config)),
			_env(env), _alloc(env.alloc()),
			_block_path(config.attribute_value("block", Mueslios::Sync_file::Path()))
		{ }

		/**
		 * The VFS is complete: mount the volume (once)
		 */
		void resume_after_update() override
		{
			if (_mounted)
				return;

			Mueslios::Sync_file::Stat const st = Mueslios::Sync_file::stat(_env, _block_path);
			if (!st.exists) {
				error("f2fs: no file '", _block_path, "' in the VFS");
				return;
			}

			_drive.file.construct(_env, Mueslios::Sync_file::Attr { _block_path, false });
			_drive.blocks = st.size / F2fs::BLOCK_SIZE;

			_mounted = _volume.mount();
			if (!_mounted) {
				error("f2fs: no f2fs of a known layout in '", _block_path, "'");
				_drive.file.destruct();
			}
		}

		void destruct() override { destroy(_alloc, this); }

		Open_result open(char const *path, Open_attr attr, Allocator &alloc) override
		{
			if (attr.writeable || attr.create)
				return Open_error::DENIED;

			uint32_t const ino = _volume.lookup(path);
			F2fs::Inode inode { };
			if (!ino || !_volume.inode(ino, inode) || inode.type != F2fs::Type::FILE)
				return Open_error::DENIED;

			try { return *new (alloc) File_channel(alloc, _volume, ino); }
			catch (Out_of_ram)  { return Open_error::OUT_OF_RAM; }
			catch (Out_of_caps) { return Open_error::OUT_OF_CAPS; }
		}

		Opendir_result opendir(char const *path, Allocator &alloc) override
		{
			uint32_t const ino = _volume.lookup(path);
			F2fs::Inode inode { };
			if (!ino || !_volume.inode(ino, inode) || inode.type != F2fs::Type::DIRECTORY)
				return Opendir_error::DENIED;

			try { return *new (alloc) Dir_channel(alloc, _volume, ino); }
			catch (Out_of_ram)  { return Opendir_error::OUT_OF_RAM; }
			catch (Out_of_caps) { return Opendir_error::OUT_OF_CAPS; }
		}

		Stat_result stat(char const *path, Stat &out) override
		{
			out = Stat { };

			bool const found = _with_inode(path, [&] (F2fs::Inode const &inode) {
				out = { .size              = inode.size,
				        .type              = _dirent_type(inode.type),
				        .rwx               = { .readable   = true,
				                               .writeable  = false,
				                               .executable = (inode.mode & 0111) != 0 },
				        .modification_time = { inode.mtime*1000ULL } };
			});
			return found ? Stat_result::OK : Stat_result::DENIED;
		}

		unsigned num_dirent(char const *path) override
		{
			uint32_t const ino = _volume.lookup(path);
			if (!ino)
				return 0;

			unsigned n = 0;
			_volume.for_each_dirent(ino, [&] (char const *name, unsigned len,
			                                  uint32_t, uint8_t) {
				if (!_dot(name, len)) n++;
				return false; });
			return n;
		}

		bool directory(char const *path) override
		{
			return _type(path) == F2fs::Type::DIRECTORY;
		}

		bool dir_entry_exists(char const *path) override
		{
			return _volume.lookup(path) != 0;
		}

		Follow_result follow(char const *path, Byte_range_ptr const &dst) override
		{
			if (!dst.num_bytes) /* no space for the null termination */
				return Follow_error::DENIED;

			return follow_path(Span::from_cstring(path),
				[&] (auto const &partial) {
					return _type(partial.string()) == F2fs::Type::SYMLINK; },
				[&] (Path_elem const elem, auto const &partial) -> Follow_result {
					long const n = _volume.read(_volume.lookup(partial.string()), 0,
					                            (uint8_t *)dst.start, dst.num_bytes - 1);
					if (n < 0)
						return Follow_error::DENIED;
					dst.start[n] = 0;
					return elem;
				});
		}
};


extern "C" Genode::Vfs::File_system::Factory *vfs_file_system_factory(void)
{
	using namespace Genode;

	struct Factory : Vfs::File_system::Factory
	{
		Instance::Attempt create(Vfs::Env &env, Vfs::Parent_fs &,
		                         Node const &config) override
		{
			using Fs = Vfs_f2fs::File_system;

			Fs *fs = nullptr;
			try { fs = new (env.alloc()) Fs(env, config); }
			catch (Out_of_ram)  { return Error::DENIED; }
			catch (Out_of_caps) { return Error::DENIED; }
			return { *this, { *fs } };
		}

		void _free(Instance &instance) override { instance.fs.destruct(); }
	};

	static Factory factory;
	return &factory;
}
