/*
 * \brief  ext2/3/4 VFS plug-in with Linux's ext4 (library lx_ext4)
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 *   + vfs
 *     + lx_ext4 | label: store | writeable: yes
 *     + lx_ext4 | label: modem_a | root: /images/default
 *
 *   label      label of the Block session of the volume
 *   writeable  "no" (default): mounted read-only, the journal not
 *              replayed; "yes": read-write
 *   root       a directory of the volume the plug-in shows instead of its
 *              top; a symbolic link is resolved at the mount, as the
 *              modem's firmware partition names its version directory by
 *              the link images/default
 *
 * The file system is Linux's ext4 with jbd2 and the page cache (lib
 * lx_ext4), mounted when the VFS is complete. Writes go into the page
 * cache; 'sync' of a file is fsync: the file's data and the journal are on
 * the device when it returns. The kernel runs in the component's
 * entrypoint, every operation runs it until done.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <vfs/env.h>
#include <vfs/file_system.h>

#include <lx_ext4/lx_ext4.h>

namespace Vfs_lx_ext4 {

	using namespace Genode;
	using namespace Vfs;

	class File_system;
}


class Vfs_lx_ext4::File_system : public Vfs::File_system
{
	private:

		Vfs::Env &_env;

		using Label = String<64>;
		using Root  = String<128>;
		using Path  = String<MAX_PATH_LEN + Root::capacity()>;

		Label const _label;
		bool  const _want_rw;
		Root  const _config_root;

		/* the directory the plug-in shows ('root'), empty for the whole */
		Root _root { };

		/**
		 * The volume's path for the path 'path' of the plug-in
		 */
		Path _p(char const *path) const { return Path(_root, path); }

		/**
		 * The directory of the config's 'root', a symbolic link resolved
		 *
		 * Android's firmware partition names its current version by the
		 * link 'images/default' (relative, maybe with a trailing slash).
		 */
		static Root _resolved(Root const &root)
		{
			if (!root.valid() || root == "/")
				return Root();

			char target[128] { };
			long n = lx_ext4_readlink(root.string(), target, sizeof(target) - 1);
			if (n < 0)
				return root;

			target[n] = 0;
			while (n > 1 && target[n - 1] == '/') target[--n] = 0;
			char const *t = target;
			if (!strcmp(t, "./", 2)) t += 2;

			if (t[0] == '/')
				return Root(t);

			/* relative to the link's directory */
			char const *r = root.string();
			size_t slash = 0;
			for (size_t i = 0; r[i]; i++) if (r[i] == '/') slash = i;
			return Root(Cstring(r, slash), "/", t);
		}

		bool _mounted = false;
		bool _rw      = false;

		enum { S_IFMT = 0170000, S_IFDIR = 0040000, S_IFLNK = 0120000, S_IFREG = 0100000 };
		enum { DT_DIR = 4, DT_LNK = 10 };

		static bool _dir (unsigned mode) { return (mode & S_IFMT) == S_IFDIR; }
		static bool _link(unsigned mode) { return (mode & S_IFMT) == S_IFLNK; }

		Node_rwx _rwx(bool dir) const
		{
			if (dir) return _rw ? Node_rwx::rwx() : Node_rwx::rx();
			return          _rw ? Node_rwx::rw()  : Node_rwx::ro();
		}

		bool _stat(char const *path, struct lx_ext4_stat &st)
		{
			return _mounted && lx_ext4_stat(_p(path).string(), &st) == 0;
		}

		struct File_channel : Vfs::File_channel
		{
			Allocator &_alloc;
			void      *_file;

			File_channel(Allocator &alloc, bool writeable, void *file)
			:
				Vfs::File_channel({ .writeable = writeable }),
				_alloc(alloc), _file(file)
			{ }

			File_channel(File_channel const &) = delete;
			File_channel &operator = (File_channel const &) = delete;

			bool read_ready()  const override { return true; }
			bool write_ready() const override { return true; }

			Read_result read(At const at, Byte_range_ptr const &dst) override
			{
				long const r = lx_ext4_read(_file, dst.start, dst.num_bytes, at.pos);
				if (r < 0)  return Read_error::DENIED;
				if (r == 0) return Read_eof();
				return (size_t)r;
			}

			Write_result write(At const at, Const_byte_range_ptr const &src) override
			{
				if (!writeable) return Write_error::DENIED;

				long const r = lx_ext4_write(_file, src.start, src.num_bytes, at.pos);
				if (r < 0) {
					error("lx_ext4: write of ", src.num_bytes, " bytes at ", at.pos, " failed (", r, ")");
					return Write_error::DENIED;
				}
				return (size_t)r;
			}

			Resize_result resize(file_size len) override
			{
				if (!writeable) return Resize_result::DENIED;
				return lx_ext4_truncate(_file, len) == 0 ? Resize_result::OK
				                                         : Resize_result::DENIED;
			}

			Sync_result sync() override
			{
				int const r = lx_ext4_fsync(_file);
				if (r != 0)
					error("lx_ext4: fsync failed (", r, ")");
				return Sync_result::OK;
			}

			Update_mtime_result update_mtime(Timestamp) override
			{
				return Update_mtime_result::OK;
			}

			void destruct() override
			{
				lx_ext4_close(_file);
				destroy(_alloc, this);
			}
		};

		struct Dir_channel : Vfs::Dir_channel
		{
			File_system &_fs;
			Allocator   &_alloc;
			void        *_dir;

			Dir_channel(File_system &fs, Allocator &alloc, void *dir)
			: _fs(fs), _alloc(alloc), _dir(dir) { }

			Dir_channel(Dir_channel const &) = delete;
			Dir_channel &operator = (Dir_channel const &) = delete;

			Read_dir_result read_dir(At const at, Dirent_range_ptr const &dst) override
			{
				unsigned n = 0;
				for (; n < dst.num_entries; n++) {
					lx_ext4_dirent de { };
					if (lx_ext4_readdir(_dir, at.pos + n, &de) != 1)
						break;

					Dirent_type const type = (de.type == DT_DIR) ? Dirent_type::DIRECTORY
					                       : (de.type == DT_LNK) ? Dirent_type::SYMLINK
					                       :                       Dirent_type::FILE;

					dst.start[n] = { .type = type,
					                 .rwx  = _fs._rwx(type == Dirent_type::DIRECTORY),
					                 .name = { de.name } };
				}
				return n;
			}

			void destruct() override
			{
				lx_ext4_close(_dir);
				destroy(_alloc, this);
			}
		};

	public:

		File_system(Vfs::Env &env, Parent_fs &, Node const &config)
		:
			Vfs::File_system(Ident::from_node(config)),
			_env(env),
			_label(config.attribute_value("label", Label())),
			_want_rw(config.attribute_value("writeable", false)),
			_config_root(config.attribute_value("root", Root()))
		{ }

		/**
		 * The VFS is complete: start the kernel and mount the volume (once)
		 */
		void resume_after_update() override
		{
			if (_mounted)
				return;

			if (lx_ext4_init(&_env.env(), _label.string()) != 0) {
				error("lx_ext4: no block device");
				return;
			}

			int const r = lx_ext4_mount(_want_rw);
			if (r != 0) {
				error("lx_ext4: mount failed (", r, ")");
				return;
			}
			_mounted = true;
			_rw      = _want_rw;
			log("lx_ext4: \"", _label, "\" mounted ", _rw ? "read-write" : "read-only");

			_root = _resolved(_config_root);
			if (!directory("/")) {
				error("lx_ext4: root '", _config_root, "' is no directory");
				_mounted = false;
				lx_ext4_unmount();
			}
		}

		void destruct() override { destroy(_env.alloc(), this); }

		Open_result open(char const *path, Open_attr attr, Allocator &alloc) override
		{
			if (!_mounted || ((attr.create || attr.writeable) && !_rw))
				return Open_error::DENIED;

			int const flags = (_rw ? LX_EXT4_O_RDWR : LX_EXT4_O_RDONLY)
			                | (attr.create ? (LX_EXT4_O_CREAT | LX_EXT4_O_EXCL) : 0);

			void *file = nullptr;
			if (lx_ext4_open(_p(path).string(), flags, 0644, &file) != 0)
				return Open_error::DENIED;

			try { return *new (alloc) File_channel(alloc, attr.writeable, file); }
			catch (Out_of_ram)  { lx_ext4_close(file); return Open_error::OUT_OF_RAM; }
			catch (Out_of_caps) { lx_ext4_close(file); return Open_error::OUT_OF_CAPS; }
		}

		Opendir_result opendir(char const *path, Allocator &alloc) override
		{
			if (!_mounted)
				return Opendir_error::DENIED;

			void *dir = nullptr;
			if (lx_ext4_open(_p(path).string(), LX_EXT4_O_RDONLY | LX_EXT4_O_DIRECTORY, 0, &dir) != 0)
				return Opendir_error::DENIED;

			try { return *new (alloc) Dir_channel(*this, alloc, dir); }
			catch (Out_of_ram)  { lx_ext4_close(dir); return Opendir_error::OUT_OF_RAM; }
			catch (Out_of_caps) { lx_ext4_close(dir); return Opendir_error::OUT_OF_CAPS; }
		}

		Mkdir_result mkdir(char const *path, Timestamp) override
		{
			struct lx_ext4_stat st { };
			if (_stat(path, st))
				return _dir(st.mode) ? Mkdir_result::UPDATED : Mkdir_result::DENIED;

			if (!_rw) return Mkdir_result::DENIED;

			return lx_ext4_mkdir(_p(path).string(), 0755) == 0 ? Mkdir_result::CREATED
			                                      : Mkdir_result::DENIED;
		}

		Stat_result stat(char const *path, Stat &out) override
		{
			out = Stat { };

			struct lx_ext4_stat st { };
			if (!_stat(path, st))
				return Stat_result::DENIED;

			bool const dir = _dir(st.mode);

			out.type = dir           ? Dirent_type::DIRECTORY
			         : _link(st.mode) ? Dirent_type::SYMLINK
			         :                  Dirent_type::FILE;
			out.rwx  = _rwx(dir);
			out.rwx.executable = dir || (st.mode & 0111);
			out.size = dir ? 0 : st.size;
			out.modification_time = { .ms_since_1970 = (uint64_t)st.mtime * 1000 };
			return Stat_result::OK;
		}

		bool directory(char const *path) override
		{
			struct lx_ext4_stat st { };
			return _stat(path, st) && _dir(st.mode);
		}

		bool dir_entry_exists(char const *path) override
		{
			struct lx_ext4_stat st { };
			return _stat(path, st);
		}

		unsigned num_dirent(char const *path) override
		{
			void *dir = nullptr;
			if (!_mounted || lx_ext4_open(_p(path).string(), LX_EXT4_O_RDONLY | LX_EXT4_O_DIRECTORY, 0, &dir) != 0)
				return 0;

			unsigned count = 0;
			lx_ext4_dirent de { };
			while (lx_ext4_readdir(dir, count, &de) == 1)
				count++;

			lx_ext4_close(dir);
			return count;
		}

		Follow_result follow(char const *path, Byte_range_ptr const &dst) override
		{
			if (!dst.num_bytes)
				return Follow_error::DENIED;

			return follow_path(Span::from_cstring(path),
				[&] (auto const &partial) {
					struct lx_ext4_stat st { };
					return _stat(partial.string(), st) && _link(st.mode); },
				[&] (Path_elem const elem, auto const &partial) -> Follow_result {
					long const n = lx_ext4_readlink(_p(partial.string()).string(), dst.start,
					                                dst.num_bytes - 1);
					if (n < 0)
						return Follow_error::DENIED;
					dst.start[n] = 0;
					return elem;
				});
		}

		Unlink_result unlink(char const *path) override
		{
			if (!_rw) return Unlink_result::DENIED;

			int const r = directory(path) ? lx_ext4_rmdir (_p(path).string())
			                              : lx_ext4_unlink(_p(path).string());
			return r == 0 ? Unlink_result::OK : Unlink_result::DENIED;
		}

		Rename_result rename(char const *from, char const *to) override
		{
			if (!_rw) return Rename_result::DENIED;

			return lx_ext4_rename(_p(from).string(), _p(to).string()) == 0 ? Rename_result::OK
			                                     : Rename_result::DENIED;
		}
};


extern "C" Genode::Vfs::File_system::Factory *vfs_file_system_factory(void)
{
	using namespace Genode;

	struct Factory : Vfs::File_system::Factory
	{
		using Fs = Vfs_lx_ext4::File_system;

		Instance::Attempt create(Vfs::Env &env, Vfs::Parent_fs &parent_fs,
		                         Genode::Node const &node) override
		{
			try { return { *this, { *new (env.alloc()) Fs(env, parent_fs, node) } }; }
			catch (...) { return Error::DENIED; }
		}

		void _free(Instance &instance) override { instance.fs.destruct(); }
	};

	static Factory factory;
	return &factory;
}
