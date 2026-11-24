/*
 * \brief  Read-only ext2/3/4 VFS plug-in, backed by lwext4
 * \author Ivan Loskutov
 * \date   2026-05-30
 *
 *   + vfs
 *     + dir dev | + block | name: modem
 *     + ext4 | block: /dev/modem | root: /images/default
 *
 * lwext4 is the library 'lwext4', on the file 'block' of the VFS through
 * 'Lwext4::File_device', which writes nothing unless asked to. The volume
 * is mounted when the VFS is complete. One volume per component.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <vfs/file_system.h>
#include <vfs/env.h>

/* MüesliOS includes */
#include <lwext4/file_device.h>

/* lwext4 includes */
extern "C" {
#include <ext4.h>
#include <ext4_errno.h>
#include <ext4_inode.h>
}

namespace Vfs_ext4 {

	using namespace Genode;
	using namespace Vfs;

	class File_system;

	static char const *DEVICE = "ext4";
	static char const *MOUNT  = "/";
}


class Vfs_ext4::File_system : public Vfs::File_system
{
	private:

		Vfs::Env  &_env;
		Allocator &_alloc;

	public:

		using Root = String<128>;
		using Path = Mueslios::Sync_file::Path;

	private:

		Path const _block_path;
		Root const _config_root;

		Constructible<Mueslios::Sync_file> _file   { };
		Constructible<Lwext4::File_device> _device { };

		bool _mounted = false;

		using Lw_path = String<Vfs::MAX_PATH_LEN + Root::capacity()>;

		/* the directory the plug-in shows ('root'), empty for the whole */
		Root _root { };

		/**
		 * The path of lwext4 for the path 'path' of the plug-in
		 */
		Lw_path _lw(char const *path) const { return Lw_path(_root, path); }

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
			size_t n = 0;
			if (ext4_readlink(root.string(), target, sizeof(target) - 1, &n) != EOK)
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

		struct Inode
		{
			Dirent_type type;
			file_size   size;
			bool        executable;
			uint32_t    mtime;
		};

		/**
		 * Look up the inode of 'path', call 'fn' with it if it exists
		 */
		bool _with_inode(char const *path, auto const &fn)
		{
			uint32_t    ino   = 0;
			ext4_inode  inode { };
			ext4_sblock *sb   = nullptr;

			if (ext4_raw_inode_fill(_lw(path).string(), &ino, &inode) != EOK
			 || ext4_get_sblock(MOUNT, &sb) != EOK)
				return false;

			auto type = [&] {
				switch (ext4_inode_type(sb, &inode)) {
				case EXT4_INODE_MODE_DIRECTORY: return Dirent_type::DIRECTORY;
				case EXT4_INODE_MODE_SOFTLINK:  return Dirent_type::SYMLINK;
				case EXT4_INODE_MODE_FILE:      return Dirent_type::FILE;
				}
				return Dirent_type::DEVICE;
			};

			fn(Inode { .type       = type(),
			           .size       = ext4_inode_get_size(sb, &inode),
			           .executable = (ext4_inode_get_mode(sb, &inode) & 0111) != 0,
			           .mtime      = ext4_inode_get_modif_time(&inode) });
			return true;
		}

		Dirent_type _type(char const *path)
		{
			Dirent_type type = Dirent_type::DEVICE;
			_with_inode(path, [&] (Inode const &inode) { type = inode.type; });
			return type;
		}

		struct File_channel : Vfs::File_channel
		{
			Allocator &_alloc;
			ext4_file  _file { };

			File_channel(Allocator &alloc)
			: Vfs::File_channel({ .writeable = false }), _alloc(alloc) { }

			~File_channel() { ext4_fclose(&_file); }

			Read_result read(At const at, Byte_range_ptr const &dst) override
			{
				/* at or behind the end: nothing to read (lwext4 refuses the seek) */
				if (at.pos >= ext4_fsize(&_file)) return 0;

				size_t count = 0;
				if (ext4_fseek(&_file, (int64_t)at.pos, SEEK_SET) != EOK
				 || ext4_fread(&_file, dst.start, dst.num_bytes, &count) != EOK)
					return Read_error::DENIED;

				return count;
			}

			bool read_ready () const override { return true; }
			bool write_ready() const override { return false; }

			void destruct() override { destroy(_alloc, this); }
		};

		struct Dir_channel : Vfs::Dir_channel
		{
			Allocator &_alloc;
			ext4_dir   _dir { };
			unsigned   _pos = 0;   /* index of the next entry of '_dir' */

			Dir_channel(Allocator &alloc) : _alloc(alloc) { }

			~Dir_channel() { ext4_dir_close(&_dir); }

			static bool dot(ext4_direntry const &e)
			{
				return (e.name_length == 1 && e.name[0] == '.')
				    || (e.name_length == 2 && e.name[0] == '.' && e.name[1] == '.');
			}

			/**
			 * Return the next entry other than "." and ".."
			 */
			ext4_direntry const *_next()
			{
				for (;;) {
					ext4_direntry const *e = ext4_dir_entry_next(&_dir);
					if (!e || !dot(*e))
						return e;
				}
			}

			Read_dir_result read_dir(At const at, Dirent_range_ptr const &dst) override
			{
				if (at.pos < _pos) {
					ext4_dir_entry_rewind(&_dir);
					_pos = 0;
				}
				for (; _pos < at.pos; _pos++)
					if (!_next())
						return Read_dir_end();

				unsigned n = 0;
				for (; n < dst.num_entries; n++) {

					ext4_direntry const *e = _next();
					if (!e)
						break;
					_pos++;

					auto type = [&] {
						switch (e->inode_type) {
						case EXT4_DE_DIR:      return Dirent_type::DIRECTORY;
						case EXT4_DE_SYMLINK:  return Dirent_type::SYMLINK;
						case EXT4_DE_REG_FILE: return Dirent_type::FILE;
						}
						return Dirent_type::DEVICE;
					};

					char name[Dirent::Name::MAX_LEN] { };
					copy_cstring(name, (char const *)e->name,
					             min(sizeof(name), size_t(e->name_length) + 1));

					dst.start[n] = { .type = type(),
					                 .rwx  = Node_rwx::rx(),
					                 .name = { name } };
				}
				return n;
			}

			void destruct() override { destroy(_alloc, this); }
		};

		/**
		 * Mount the volume of the file '_block_path' at "/"
		 */
		bool _mount()
		{
			Mueslios::Sync_file::Stat const st = Mueslios::Sync_file::stat(_env, _block_path);
			if (!st.exists) {
				error("ext4: no file '", _block_path, "' in the VFS");
				return false;
			}

			_file.construct(_env, Mueslios::Sync_file::Attr { _block_path, false });
			_device.construct(*_file, st.size, false);

			Lwext4::heap(_alloc);

			int r = ext4_device_register(&Lwext4::blockdev(*_device), DEVICE);
			if (r != EOK) {
				error("ext4: a volume is mounted already (one per component)");
				_device.destruct(); _file.destruct();
				return false;
			}

			r = ext4_mount(DEVICE, MOUNT, true);
			if (r != EOK) {
				error("ext4: mount of '", _block_path, "' failed: ", Lwext4::result_name(r));
				ext4_device_unregister(DEVICE);
				_device.destruct(); _file.destruct();
				return false;
			}

			_root = _resolved(_config_root);
			if (_type("/") != Dirent_type::DIRECTORY) {
				error("ext4: root '", _config_root, "' is no directory");
				_unmount();
				return false;
			}
			return true;
		}

		void _unmount()
		{
			ext4_umount(MOUNT);
			ext4_device_unregister(DEVICE);
			_device.destruct();
			_file.destruct();
			_root = Root();
		}

	public:

		File_system(Vfs::Env &env, Node const &config)
		:
			Vfs::File_system(Ident::from_node(config)),
			_env(env), _alloc(env.alloc()),
			_block_path(config.attribute_value("block", Path())),
			_config_root(config.attribute_value("root", Root()))
		{ }

		~File_system()
		{
			if (_mounted)
				_unmount();
		}

		/**
		 * The VFS is complete: mount the volume (once)
		 */
		void resume_after_update() override
		{
			if (!_mounted)
				_mounted = _mount();
		}

		void destruct() override { destroy(_alloc, this); }

		Open_result open(char const *path, Open_attr attr, Allocator &alloc) override
		{
			if (attr.writeable || attr.create || _type(path) != Dirent_type::FILE)
				return Open_error::DENIED;

			File_channel *channel = nullptr;
			try { channel = new (alloc) File_channel(alloc); }
			catch (Out_of_ram)  { return Open_error::OUT_OF_RAM; }
			catch (Out_of_caps) { return Open_error::OUT_OF_CAPS; }

			if (ext4_fopen(&channel->_file, _lw(path).string(), "rb") != EOK) {
				destroy(alloc, channel);
				return Open_error::DENIED;
			}
			return *channel;
		}

		Opendir_result opendir(char const *path, Allocator &alloc) override
		{
			if (_type(path) != Dirent_type::DIRECTORY)
				return Opendir_error::DENIED;

			Dir_channel *channel = nullptr;
			try { channel = new (alloc) Dir_channel(alloc); }
			catch (Out_of_ram)  { return Opendir_error::OUT_OF_RAM; }
			catch (Out_of_caps) { return Opendir_error::OUT_OF_CAPS; }

			if (ext4_dir_open(&channel->_dir, _lw(path).string()) != EOK) {
				destroy(alloc, channel);
				return Opendir_error::DENIED;
			}
			return *channel;
		}

		Stat_result stat(char const *path, Stat &out) override
		{
			out = Stat { };

			bool const found = _with_inode(path, [&] (Inode const &inode) {
				out = { .size              = inode.size,
				        .type              = inode.type,
				        .rwx               = { .readable   = true,
				                               .writeable  = false,
				                               .executable = inode.executable },
				        .modification_time = { inode.mtime*1000ULL } };
			});
			return found ? Stat_result::OK : Stat_result::DENIED;
		}

		unsigned num_dirent(char const *path) override
		{
			ext4_dir dir { };
			if (ext4_dir_open(&dir, _lw(path).string()) != EOK)
				return 0;

			unsigned n = 0;
			for (ext4_direntry const *e = ext4_dir_entry_next(&dir); e;
			     e = ext4_dir_entry_next(&dir))
				if (!Dir_channel::dot(*e))
					n++;

			ext4_dir_close(&dir);
			return n;
		}

		bool directory(char const *path) override
		{
			return _type(path) == Dirent_type::DIRECTORY;
		}

		bool dir_entry_exists(char const *path) override
		{
			return _with_inode(path, [] (Inode const &) { });
		}

		Follow_result follow(char const *path, Byte_range_ptr const &dst) override
		{
			if (!dst.num_bytes) /* no space for the null termination */
				return Follow_error::DENIED;

			return follow_path(Span::from_cstring(path),
				[&] (auto const &partial) {
					return _type(partial.string()) == Dirent_type::SYMLINK; },
				[&] (Path_elem const elem, auto const &partial) -> Follow_result {
					size_t count = 0;
					if (ext4_readlink(_lw(partial.string()).string(), dst.start,
					                  dst.num_bytes - 1, &count) != EOK)
						return Follow_error::DENIED;
					dst.start[count] = 0;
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
			using Fs = Vfs_ext4::File_system;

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
