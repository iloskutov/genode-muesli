/*
 * \brief  ext2/3/4 VFS plug-in, read-write with journal (lwext4)
 * \author Ivan Loskutov
 * \date   2026-05-30
 *
 *   + vfs
 *     + dir dev | + block | name: store
 *     + ext4 | block: /dev/store | writeable: yes
 *
 *   + vfs
 *     + dir dev | + block | name: modem
 *     + ext4 | block: /dev/modem | root: /images/default
 *
 *   block      path of the volume's file in the VFS, usually the one of
 *              the VFS plug-in 'block' for a Block session
 *   writeable  "no" (default): the volume is mounted read-only. Nothing is
 *              written, a journal that needs a replay is not replayed.
 *              "yes": read-write with journal -- if the file is writeable
 *              and the volume has a journal and no feature lwext4
 *              cannot write (include/ext4_probe.h). If not, the volume is
 *              mounted read-only and the log says why. A volume without
 *              journal (ext2, ext4 made without one) is never written to:
 *              the point of writing is a file system that survives a
 *              power cut.
 *   root       a directory of the volume the plug-in shows instead of its
 *              top; a symbolic link is resolved at the mount, as the
 *              modem's firmware partition names its version directory by
 *              the link images/default
 *
 * Read-write mount: the journal is replayed if the last session did not
 * end cleanly, then every operation that changes metadata -- create,
 * write, truncate, unlink, rename, mkdir, rmdir, time stamp -- is one
 * journal transaction (or a few, for files larger than 16 MiB), committed
 * before the operation returns. File content is written before the
 * transaction that makes it part of the file. Rename over an existing file
 * replaces it in one transaction: after a power cut the name refers to the
 * old file or to the new one.
 *
 * The volume is mounted when the VFS is complete; if that fails, the log
 * says why and the plug-in shows nothing.
 *
 * Durability: the block device is flushed where the order of lwext4's
 * writes matters, before and after each commit block and journal
 * superblock (include/lwext4/write_order.h), and at the end of a write
 * whatever it left unflushed, so an operation that has returned is on
 * stable storage and 'sync' has nothing left to do but one more flush.
 * The block cache of lwext4 is write-through.
 *
 * The library is lwext4 as of upstream 2022 with the patches in
 * src/lib/lwext4.
 *
 * Limits: one mounted volume per component; symbolic links are read, not
 * created; no hard links, extended attributes, ownership or permissions; a
 * hole cannot be created (a write must start inside the file or at its
 * end); the time stamps are the ones the client sets, lwext4 has no clock.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/registry.h>
#include <util/reconstructible.h>
#include <vfs/env.h>
#include <vfs/file_system.h>

#include <ext4_probe.h>
#include <lwext4/file_device.h>

extern "C" {
#include <ext4.h>
#include <ext4_errno.h>
#include <ext4_inode.h>
}

namespace Vfs_ext4 {

	using namespace Genode;
	using namespace Vfs;

	class File_system;
}


class Vfs_ext4::File_system : public Vfs::File_system
{
	private:

		Vfs::Env  &_env;
		Parent_fs &_parent_fs;

		static char const *_dev_name()    { return "ext4"; }
		static char const *_mount_point() { return "/"; }

		using Path = String<MAX_PATH_LEN>;

		Mueslios::Sync_file::Path const _block_path;

		bool const _want_rw;

		Constructible<Mueslios::Sync_file> _file   { };
		Constructible<Lwext4::File_device> _device { };

		bool _mounted = false;
		bool _rw      = false;  /* mounted read-write, journal in use */

	public:

		using Root = String<128>;

	private:

		Root const _config_root;

		/* the directory the plug-in shows ('root'), empty for the whole */
		Root _root { };

		using Lw_path = String<MAX_PATH_LEN + Root::capacity()>;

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

		/* file system full: said once per boot */
		bool _full_reported = false;

		void _report(char const *what, char const *path, int r)
		{
			if (r == ENOSPC) {
				if (!_full_reported)
					warning("ext4: file system full (", what, " ", path, ")");
				_full_reported = true;
				return;
			}
			error("ext4: ", what, " ", path, " failed: ", Lwext4::result_name(r));

			/*
			 * A block request failed while the volume was being changed.
			 * What is on the disk is what the journal makes of it at the
			 * next mount; nothing more is written until then.
			 */
			if (r == EIO && _device.constructed() && _device->writeable()) {
				_device->writeable(false);
				error("ext4: block device error, the volume is not written to "
				      "any more (until the next start)");
			}
		}

		/*
		 * An open file. Handles of the same inode share it, so the size
		 * lwext4 keeps in it is current for all of them. It is detached
		 * from its inode when the file is removed or replaced: the inode
		 * may be given to another file.
		 */
		struct File
		{
			Registry<File>::Element elem;

			ext4_file file   { };
			Path      path;
			unsigned  users  = 0;
			bool      gone   = false;

			File(Registry<File> &files, char const *path) : elem(files, *this), path(path) { }
		};

		Registry<File> _files { };

		File *_file_by_inode(uint32_t inode)
		{
			File *result = nullptr;
			_files.for_each([&] (File &f) { if (!f.gone && f.file.inode == inode) result = &f; });
			return result;
		}

		/* inode number of the regular file at 'path', 0 if there is none */
		uint32_t _file_inode(char const *path)
		{
			ext4_file f { };
			if (ext4_fopen2(&f, _lw(path).string(), O_RDONLY) != EOK)
				return 0;
			uint32_t const inode = f.inode;
			ext4_fclose(&f);
			return inode;
		}

		void _detach(uint32_t inode)
		{
			if (inode)
				_files.for_each([&] (File &f) { if (f.file.inode == inode) f.gone = true; });
		}

		void _notify(char const *path)
		{
			_parent_fs.notify_watchers(Span::from_cstring(path));
		}

		void _notify_parent_of(char const *path)
		{
			with_compound_dir(Span::from_cstring(path), [&] (Span const &dir) {
				_parent_fs.notify_watchers(dir); });
		}

		/* the directory that holds 'path' exists */
		bool _parent_exists(char const *path)
		{
			bool exists = true;   /* an entry of the root directory */
			with_compound_dir(Span::from_cstring(path), [&] (Span const &dir) {
				if (dir.num_bytes <= 1) return;
				Path const dir_path { Cstring(dir.start, dir.num_bytes) };
				exists = (ext4_inode_exist(_lw(dir_path.string()).string(), EXT4_DE_DIR) == EOK);
			});
			return exists;
		}

		/*
		 * ext4 allows names of 255 bytes, lwext4's path parser stops one
		 * short of that (ext4_path_check): 254
		 */
		enum { MAX_NAME_LEN = 254 };

		static bool _name_too_long(char const *path)
		{
			size_t len = 0;
			for (char const *p = path; *p; p++)
				len = (*p == '/') ? 0 : len + 1;
			return len > MAX_NAME_LEN;
		}

		bool _sync_failed = false;

		bool _sync()
		{
			if (!_rw) return true;
			bool const flushed = (ext4_cache_flush(_mount_point()) == EOK);
			bool const ok      = _device->sync() && flushed;
			if (!ok && !_sync_failed)
				error("ext4: sync failed (flush of the block device)");
			_sync_failed |= !ok;
			return ok;
		}

		/* what an operation left unflushed (file content without commit) */
		void _flush_pending()
		{
			if (!_rw) return;
			bool const ok = _device->flush_pending();
			if (!ok && !_sync_failed)
				error("ext4: sync failed (flush of the block device)");
			_sync_failed |= !ok;
		}


		struct File_channel : Vfs::File_channel
		{
			File_system &_fs;
			Allocator   &_alloc;
			File        &_file;

			bool modified = false;

			File_channel(File_system &fs, Allocator &alloc, bool writeable, File &file)
			:
				Vfs::File_channel({ .writeable = writeable }),
				_fs(fs), _alloc(alloc), _file(file)
			{
				_file.users++;
			}

			bool read_ready()  const override { return true; }
			bool write_ready() const override { return true; }

			Read_result read(At const at, Byte_range_ptr const &dst) override
			{
				if (_file.gone) return Read_error::DENIED;

				/* lwext4 refreshes the size when reading, not when seeking */
				if (at.pos >= _file.file.fsize)
					return Read_eof();

				_file.file.fpos = at.pos;

				size_t done = 0;
				int const r = ext4_fread(&_file.file, dst.start, dst.num_bytes, &done);
				if (r != EOK) {
					_fs._report("read of", _file.path.string(), r);
					return Read_error::DENIED;
				}
				return done;
			}

			Write_result write(At const at, Const_byte_range_ptr const &src) override
			{
				if (_file.gone || !_fs._rw || !writeable)
					return Write_error::DENIED;

				/* no holes */
				if (at.pos > _file.file.fsize)
					return Write_error::DENIED;

				_file.file.fpos = at.pos;

				size_t done = 0;
				int r = ext4_fwrite(&_file.file, src.start, src.num_bytes, &done);
				modified = true;

				/*
				 * lwext4 reports a full file system as a short write
				 * without error, in the end as a write of nothing. What was
				 * written stays written; the caller gets the count and, when
				 * it tries the rest, the refusal.
				 */
				if (r == EOK && !done && src.num_bytes)
					r = ENOSPC;

				_fs._flush_pending();

				if (r != EOK) {
					_fs._report("write to", _file.path.string(), r);
					if (!done) return Write_error::DENIED;
				}
				return done;
			}

			Resize_result resize(file_size len) override
			{
				if (_file.gone || !_fs._rw || !writeable)
					return Resize_result::DENIED;

				modified = true;

				if (len <= _file.file.fsize) {
					int const r = ext4_ftruncate(&_file.file, len);
					if (r != EOK) {
						_fs._report("truncation of", _file.path.string(), r);
						return Resize_result::DENIED;
					}
					return Resize_result::OK;
				}

				/* grow: lwext4 has no holes to offer, write zeros */
				static char const zeros[4096] { };
				while (_file.file.fsize < len) {
					size_t const n = (size_t)min((file_size)sizeof(zeros),
					                             len - _file.file.fsize);
					size_t done = 0;
					_file.file.fpos = _file.file.fsize;
					int const r = ext4_fwrite(&_file.file, zeros, n, &done);
					if (r != EOK || !done) {
						/* no error and nothing written: full, see 'write' */
						bool const full = (r == ENOSPC || r == EOK);
						_fs._report("extension of", _file.path.string(), full ? ENOSPC : r);
						_fs._flush_pending();
						return Resize_result::DENIED;
					}
				}
				_fs._flush_pending();
				return Resize_result::OK;
			}

			Sync_result sync() override
			{
				_fs._sync();
				if (modified && !_file.gone) {
					modified = false;
					_fs._notify(_file.path.string());
				}
				return Sync_result::OK;
			}

			Update_mtime_result update_mtime(Timestamp time) override
			{
				if (!_file.gone && _fs._rw && writeable)
					ext4_mtime_set(_fs._lw(_file.path.string()).string(),
					               (uint32_t)(time.ms_since_1970 / 1000));
				return Update_mtime_result::OK;
			}

			void destruct() override
			{
				File_system &fs   = _fs;
				File        &file = _file;

				bool const notify = modified && !file.gone;
				Path const path   = file.path;

				destroy(_alloc, this);

				if (--file.users == 0) {
					if (!file.gone) ext4_fclose(&file.file);
					destroy(fs._env.alloc(), &file);
				}
				if (notify) fs._notify(path.string());
			}
		};

		struct Dir_channel : Vfs::Dir_channel
		{
			File_system &_fs;
			Allocator   &_alloc;

			Registry<Dir_channel>::Element _elem;

			ext4_dir dir  { };
			unsigned _pos = 0;   /* index of the next entry of 'dir' */
			bool     gone = false;

			Dir_channel(File_system &fs, Allocator &alloc)
			: _fs(fs), _alloc(alloc), _elem(fs._dirs, *this) { }

			static bool dot(ext4_direntry const &de)
			{
				return (de.name_length == 1 && de.name[0] == '.')
				    || (de.name_length == 2 && de.name[0] == '.'
				                            && de.name[1] == '.');
			}

			/**
			 * Return the next entry other than "." and ".."
			 */
			ext4_direntry const *_next()
			{
				for (;;) {
					ext4_direntry const *de = ext4_dir_entry_next(&dir);
					if (!de || !dot(*de))
						return de;
				}
			}

			Read_dir_result read_dir(At const at, Dirent_range_ptr const &dst) override
			{
				if (gone) return Read_dir_end();

				/* lwext4 only iterates forward */
				if (at.pos < _pos) {
					ext4_dir_entry_rewind(&dir);
					_pos = 0;
				}
				for (; _pos < at.pos; _pos++)
					if (!_next())
						return Read_dir_end();

				unsigned n = 0;
				for (; n < dst.num_entries; n++) {

					ext4_direntry const *de = _next();
					if (!de)
						break;
					_pos++;

					Dirent_type type = Dirent_type::FILE;
					if (de->inode_type == EXT4_DE_DIR)          type = Dirent_type::DIRECTORY;
					else if (de->inode_type == EXT4_DE_SYMLINK) type = Dirent_type::SYMLINK;

					char name[Dirent::Name::MAX_LEN] { };
					size_t const len = min((size_t)de->name_length, sizeof(name) - 1);
					memcpy(name, de->name, len);

					dst.start[n] = { .type = type,
					                 .rwx  = _fs._rwx(type == Dirent_type::DIRECTORY),
					                 .name = { name } };
				}
				return n;
			}

			void destruct() override
			{
				if (!gone) ext4_dir_close(&dir);
				destroy(_alloc, this);
			}
		};

		Registry<Dir_channel> _dirs { };

		Node_rwx _rwx(bool dir) const
		{
			if (dir) return _rw ? Node_rwx::rwx() : Node_rwx::rx();
			return          _rw ? Node_rwx::rw()  : Node_rwx::ro();
		}

		/*
		 * Mount read-write with journal, false if that did not work (the
		 * volume is then not mounted)
		 */
		bool _mount_read_write(bool replay)
		{
			_device->writeable(true);

			char const *step = "mount";
			int r = ext4_mount(_dev_name(), _mount_point(), false);
			bool const mounted = (r == EOK);

			if (r == EOK) { step = "journal replay"; r = ext4_recover(_mount_point()); }
			if (r == EOK) { step = "journal start";  r = ext4_journal_start(_mount_point()); }

			if (r == EOK) {
				if (replay)
					log("ext4: journal replayed (the last session did not end cleanly)");
				return true;
			}

			error("ext4: read-write ", step, " failed: ", Lwext4::result_name(r));
			if (mounted)
				ext4_umount(_mount_point());
			_device->writeable(false);
			return false;
		}

		/*
		 * Mount the volume of the file '_block_path', false if that did
		 * not work (the log says why)
		 */
		bool _mount()
		{
			using Genode_pixel::Ext4_superblock;

			Mueslios::Sync_file::Stat const st = Mueslios::Sync_file::stat(_env, _block_path);
			if (!st.exists) {
				error("ext4: no file '", _block_path, "' in the VFS");
				return false;
			}

			bool const open_rw = _want_rw && st.writeable;
			_file.construct(_env, Mueslios::Sync_file::Attr { _block_path, open_rw });
			_device.construct(*_file, st.size, open_rw);

			auto failed = [&] { _device.destruct(); _file.destruct(); return false; };

			size_t const bs = _device->block_size();

			/* the superblock, before lwext4 sees the volume */
			static char first[4096];
			if (!_device->read(0, sizeof(first)/bs, first)) {
				error("ext4: cannot read the first block of '", _block_path, "'");
				return failed();
			}
			Ext4_superblock const sb = Ext4_superblock::from_bytes(first);

			if (char const * const why = sb.mount_refusal(bs)) {
				error("ext4: not mounted: ", why, " (", sb, ")");
				return failed();
			}

			bool rw = false;
			if (_want_rw) {
				char const * const why = st.writeable
				                       ? sb.read_write_refusal(bs)
				                       : "the file is read-only";
				if (why)
					warning("ext4: read-write requested, but ", why,
					        ": mounted read-only (", sb, ")");
				rw = !why;
			}

			Lwext4::heap(_env.alloc());

			if (ext4_device_register(&Lwext4::blockdev(*_device), _dev_name()) != EOK) {
				error("ext4: a volume is mounted already (one per component)");
				return failed();
			}

			if (rw)
				_rw = _mount_read_write(sb.needs_recovery());

			if (!_rw) {
				int const r = ext4_mount(_dev_name(), _mount_point(), true);
				if (r != EOK) {
					error("ext4: mount failed: ", Lwext4::result_name(r), " (", sb, ")");
					ext4_device_unregister(_dev_name());
					return failed();
				}
				if (sb.needs_recovery())
					warning("ext4: the journal of the volume was not replayed "
					        "(read-only mount): files changed last may be stale");
			}

			log("ext4: \"", Cstring(sb.label), "\" mounted ",
			    _rw ? "read-write with journal" : "read-only");

			_root = _resolved(_config_root);
			if (!directory("/")) {
				error("ext4: root '", _config_root, "' is no directory");
				_unmount();
				return false;
			}
			return true;
		}

		void _unmount()
		{
			if (_rw) {
				ext4_cache_flush(_mount_point());
				ext4_journal_stop(_mount_point());
			}
			ext4_umount(_mount_point());
			_device->sync();
			ext4_device_unregister(_dev_name());
			_device.destruct();
			_file.destruct();
			_root = Root();
			_rw   = false;
		}

	public:

		File_system(Vfs::Env &env, Parent_fs &parent_fs, Node const &config)
		:
			Vfs::File_system(Ident::from_node(config)),
			_env(env), _parent_fs(parent_fs),
			_block_path(config.attribute_value("block", Mueslios::Sync_file::Path())),
			_want_rw(config.attribute_value("writeable", false)),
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

		void destruct() override { destroy(_env.alloc(), this); }

		Open_result open(char const *path, Open_attr attr, Allocator &alloc) override
		{
			if (_name_too_long(path)) return Open_error::DENIED;

			if (attr.create) {
				if (!_rw) return Open_error::DENIED;

				if (ext4_inode_exist(_lw(path).string(), EXT4_DE_UNKNOWN) == EOK)
					return Open_error::DENIED;

				/* lwext4 would create the missing directories of the path */
				if (!_parent_exists(path))
					return Open_error::DENIED;
			}
			else if (ext4_inode_exist(_lw(path).string(), EXT4_DE_REG_FILE) != EOK)
				return Open_error::DENIED;

			if (attr.writeable && !_rw)
				return Open_error::DENIED;

			ext4_file f { };
			int const flags = (_rw ? O_RDWR : O_RDONLY) | (attr.create ? O_CREAT : 0);
			int const r = ext4_fopen2(&f, _lw(path).string(), flags);
			if (r != EOK) {
				if (attr.create) _report("creation of", path, r);
				return Open_error::DENIED;
			}

			File *file = _file_by_inode(f.inode);
			if (!file) {
				try { file = new (_env.alloc()) File(_files, path); }
				catch (Out_of_ram)  { ext4_fclose(&f); return Open_error::OUT_OF_RAM; }
				catch (Out_of_caps) { ext4_fclose(&f); return Open_error::OUT_OF_CAPS; }
				file->file = f;
			} else
				ext4_fclose(&f);

			File_channel *channel = nullptr;
			try { channel = new (alloc) File_channel(*this, alloc, attr.writeable, *file); }
			catch (...) {
				if (file->users == 0) {
					ext4_fclose(&file->file);
					destroy(_env.alloc(), file);
				}
				return Open_error::OUT_OF_RAM;
			}

			if (attr.create)
				_notify_parent_of(path);

			return *channel;
		}

		Opendir_result opendir(char const *path, Allocator &alloc) override
		{
			if (ext4_inode_exist(_lw(path).string(), EXT4_DE_DIR) != EOK)
				return Opendir_error::DENIED;

			Dir_channel *channel = nullptr;
			try { channel = new (alloc) Dir_channel(*this, alloc); }
			catch (Out_of_ram)  { return Opendir_error::OUT_OF_RAM; }
			catch (Out_of_caps) { return Opendir_error::OUT_OF_CAPS; }

			if (ext4_dir_open(&channel->dir, _lw(path).string()) != EOK) {
				channel->gone = true;
				channel->destruct();
				return Opendir_error::DENIED;
			}
			return *channel;
		}

		Mkdir_result mkdir(char const *path, Timestamp ts) override
		{
			if (_name_too_long(path)) return Mkdir_result::DENIED;

			if (ext4_inode_exist(_lw(path).string(), EXT4_DE_UNKNOWN) == EOK) {
				if (!directory(path))
					return Mkdir_result::DENIED;
				if (_rw)
					ext4_mtime_set(_lw(path).string(), (uint32_t)(ts.ms_since_1970 / 1000));
				return Mkdir_result::UPDATED;
			}

			if (!_rw || !_parent_exists(path))
				return Mkdir_result::DENIED;

			int const r = ext4_dir_mk(_lw(path).string());
			if (r != EOK) {
				_report("creation of directory", path, r);
				return Mkdir_result::DENIED;
			}
			ext4_mtime_set(_lw(path).string(), (uint32_t)(ts.ms_since_1970 / 1000));

			_notify(path);
			_notify_parent_of(path);
			return Mkdir_result::CREATED;
		}

		Stat_result stat(char const *path, Stat &out) override
		{
			out = Stat { };

			uint32_t   ino = 0;
			ext4_inode inode { };
			if (ext4_raw_inode_fill(_lw(path).string(), &ino, &inode) != EOK)
				return Stat_result::DENIED;

			struct ext4_sblock *sb = nullptr;
			if (ext4_get_sblock(_mount_point(), &sb) != EOK)
				return Stat_result::DENIED;

			uint32_t const type = ext4_inode_type(sb, &inode);
			bool     const dir  = (type == EXT4_INODE_MODE_DIRECTORY);

			out.type = dir                              ? Dirent_type::DIRECTORY
			         : type == EXT4_INODE_MODE_SOFTLINK ? Dirent_type::SYMLINK
			         :                                    Dirent_type::FILE;
			out.rwx  = _rwx(dir);
			out.rwx.executable = dir || (ext4_inode_get_mode(sb, &inode) & 0111);
			out.size = dir ? 0 : ext4_inode_get_size(sb, &inode);
			out.modification_time =
				{ .ms_since_1970 = (uint64_t)ext4_inode_get_modif_time(&inode) * 1000 };

			/* a file that is being written: the size the channels see */
			if (!dir)
				if (File * const file = _file_by_inode(ino))
					out.size = file->file.fsize;

			return Stat_result::OK;
		}

		bool directory(char const *path) override
		{
			return ext4_inode_exist(_lw(path).string(), EXT4_DE_DIR) == EOK;
		}

		bool dir_entry_exists(char const *path) override
		{
			return ext4_inode_exist(_lw(path).string(), EXT4_DE_UNKNOWN) == EOK;
		}

		unsigned num_dirent(char const *path) override
		{
			ext4_dir d { };
			if (ext4_dir_open(&d, _lw(path).string()) != EOK)
				return 0;

			unsigned count = 0;
			for (ext4_direntry const *de = ext4_dir_entry_next(&d);
			     de; de = ext4_dir_entry_next(&d))
				if (!Dir_channel::dot(*de)) count++;

			ext4_dir_close(&d);
			return count;
		}

		Follow_result follow(char const *path, Byte_range_ptr const &dst) override
		{
			if (!dst.num_bytes) /* no space for the null termination */
				return Follow_error::DENIED;

			return follow_path(Span::from_cstring(path),
				[&] (auto const &partial) {
					return ext4_inode_exist(_lw(partial.string()).string(), EXT4_DE_SYMLINK) == EOK; },
				[&] (Path_elem const elem, auto const &partial) -> Follow_result {
					size_t count = 0;
					if (ext4_readlink(_lw(partial.string()).string(), dst.start,
					                  dst.num_bytes - 1, &count) != EOK)
						return Follow_error::DENIED;
					dst.start[count] = 0;
					return elem;
				});
		}

		Unlink_result unlink(char const *path) override
		{
			if (!_rw) return Unlink_result::DENIED;

			if (directory(path)) {

				/* lwext4 removes a directory with everything in it */
				if (num_dirent(path)) return Unlink_result::DENIED;

				ext4_dir d { };
				uint32_t inode = 0;
				if (ext4_dir_open(&d, _lw(path).string()) == EOK) {
					inode = d.f.inode;
					ext4_dir_close(&d);
				}

				int const r = ext4_dir_rm(_lw(path).string());
				if (r != EOK) {
					_report("removal of directory", path, r);
					return Unlink_result::DENIED;
				}
				_dirs.for_each([&] (Dir_channel &h) {
					if (h.dir.f.inode == inode) {
						ext4_dir_close(&h.dir);
						h.gone = true;
					} });
			}
			else {
				uint32_t const inode = _file_inode(path);
				if (!inode) return Unlink_result::DENIED;

				int const r = ext4_fremove(_lw(path).string());
				if (r != EOK) {
					_report("removal of", path, r);
					return Unlink_result::DENIED;
				}
				_detach(inode);
				_notify(path);
			}

			_notify_parent_of(path);
			return Unlink_result::OK;
		}

		Rename_result rename(char const *from, char const *to) override
		{
			if (!_rw) return Rename_result::DENIED;

			if (_name_too_long(to)) return Rename_result::DENIED;

			if (ext4_inode_exist(_lw(from).string(), EXT4_DE_UNKNOWN) != EOK)
				return Rename_result::DENIED;

			if (!strcmp(from, to)) return Rename_result::OK;

			if (!_parent_exists(to)) return Rename_result::DENIED;

			bool const dir = directory(from);

			/* a directory is not replaced and replaces nothing */
			if (directory(to) || (dir && dir_entry_exists(to)))
				return Rename_result::DENIED;

			uint32_t const moved    = dir ? 0 : _file_inode(from);
			uint32_t const replaced = dir ? 0 : _file_inode(to);

			int r = dir ? ext4_dir_mv(_lw(from).string(), _lw(to).string()) : ext4_frename(_lw(from).string(), _lw(to).string());

			/*
			 * lwext4 replaces an existing file in the transaction of the
			 * rename unless that file is larger than 16 MiB. Then the
			 * steps are separate, and after a power cut in between the
			 * name is gone while 'from' is still there.
			 */
			if (r == EEXIST && replaced) {
				r = ext4_fremove(_lw(to).string());
				if (r == EOK) r = ext4_frename(_lw(from).string(), _lw(to).string());
			}

			if (r != EOK) {
				_report("rename of", from, r);
				return Rename_result::DENIED;
			}

			_detach(replaced);

			if (File * const file = _file_by_inode(moved))
				file->path = Path(to);

			_notify(from);
			_notify(to);
			_notify_parent_of(from);
			_notify_parent_of(to);
			return Rename_result::OK;
		}
};


extern "C" Genode::Vfs::File_system::Factory *vfs_file_system_factory(void)
{
	using namespace Genode;

	struct Factory : Vfs::File_system::Factory
	{
		using Fs = Vfs_ext4::File_system;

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
