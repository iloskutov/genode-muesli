/*
 * \brief  One directory per boot, the last few kept
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * The directories are numbered (/log/0001, /log/0002, ...), the number of
 * the new boot follows the highest there. Before it is created, the oldest
 * are removed with their files so that 'boots' remain with the new one.
 * The numbers have four digits at least, so that they sort by name.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__BOOT_DIRS_H_
#define _INCLUDE__MUESLIOS__BOOT_DIRS_H_

#include <os/vfs.h>

namespace Mueslios { struct Boot_dirs; }


struct Mueslios::Boot_dirs : Genode::Noncopyable
{
	using Directory = Genode::Directory;
	using Path      = Directory::Path;

	Directory &_root;
	Path const _dir;

	Genode::Vfs::Timestamp const _ts { 0 };

	struct Right_aligned_number
	{
		unsigned value;

		void print(Genode::Output &out) const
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
		Directory dir { _root, _dir };
		dir.for_each_entry([&] (Directory::Entry const &e) {
			if (!e.dir() || _count == MAX_BOOTS) return;
			unsigned n = 0;
			if (Genode::ascii_to(e.name().string(), n) != e.name().length() - 1) return;
			_numbers[_count++] = n;
		});

		/* insertion sort, there are few */
		for (unsigned i = 1; i < _count; i++)
			for (unsigned j = i; j > 0 && _numbers[j - 1] > _numbers[j]; j--) {
				unsigned const t = _numbers[j]; _numbers[j] = _numbers[j - 1]; _numbers[j - 1] = t; }
	}

	void _remove(unsigned boot)
	{
		Path const p = path(boot);
		{
			Directory dir { _root, p };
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
		_root.unlink(p);
		Genode::log("removed ", p);
	}

	Path path(unsigned boot) const { return Path(_dir, "/", Right_aligned_number(boot)); }

	/* the boot before this one, 0 if there is none */
	unsigned const previous;

	unsigned const current;

	unsigned _prune(unsigned boots)
	{
		_root.create_sub_directory(_dir, _ts);
		_scan();
		while (_count >= boots) {
			_remove(_numbers[0]);
			for (unsigned i = 1; i < _count; i++) _numbers[i - 1] = _numbers[i];
			_count--;
		}
		return _count ? _numbers[_count - 1] : 0;
	}

	Boot_dirs(Directory &root, Path const &dir, unsigned boots)
	:
		_root(root), _dir(dir),
		previous(_prune(Genode::max(boots, 1u))), current(previous + 1)
	{
		_root.create_sub_directory(path(current), _ts);
	}
};

#endif /* _INCLUDE__MUESLIOS__BOOT_DIRS_H_ */
