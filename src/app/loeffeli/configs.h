/*
 * \brief  'lf configs': keep changed model files on the storage in use
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * As in Sculpt OS, a model file changed at runtime survives a reboot as a
 * copy in /data/config/<VERSION>/ (VERSION: /model/VERSION, trimmed) on
 * the storage in use; Sculpt's prepare copies that directory into /model
 * when Chacheli uses the storage.
 *
 * Considered are the regular files of /model except the image's originals
 * /model/orig/, the files Chacheli and the image write themselves
 * ('excluded_paths') and the files whose top node has 'managed: yes',
 * but for those managed for the user ('saved_managed': the WiFi
 * connection, which Chacheli writes on requests of lf and of the Settings
 * app, as it writes the saved networks /model/wifi_networks).
 *
 * As in Sculpt, nothing is saved by itself: a change to /model stays in
 * memory until 'lf configs save' copies it, and is gone at
 * the next boot otherwise.
 *
 *   lf configs diff     'changed <path>' for a considered file that differs
 *                       from /model/orig/<path> or has no original,
 *                       'saved-differs <path>' if its copy in
 *                       config/<VERSION>/ differs from it
 *   lf configs save     copies every changed file to config/<VERSION>/,
 *                       'saved <path>'; refused while the storage is ram
 *   lf configs restore  copies every file of config/<VERSION>/ into /model
 *                       (what prepare does), 'restored <path>'
 *
 * Paths are relative to /model. Nothing is ever removed from
 * config/<VERSION>/.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _CONFIGS_H_
#define _CONFIGS_H_

/* libc includes */
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

/* local includes */
#include <files.h>

namespace Loeffeli::Configs {

	static constexpr char const *synopsis = "lf configs diff|save|restore";

	static constexpr char const *model_dir    = "/model";
	static constexpr char const *orig_dir     = "/model/orig";
	static constexpr char const *storage_path = "/report/chacheli/storage";

	/* written by Chacheli, lf and the image, never saved */
	static char const * const excluded_paths[] = {
		"request", "install", "option/managed", "depot/version",
		"README", "VERSION", "child/screen_dev" };

	/* 'managed: yes', but written for the user: saved */
	static char const * const saved_managed[] = { "child/wifi" };

	using Path = Genode::String<512>;

	int command(Args &);
	int diff();
	int save();
	int restore();
}


namespace Loeffeli::Configs {

	/**
	 * Call 'fn' with the path relative to 'root' of every regular file
	 * below 'root'
	 */
	template <typename FN>
	void for_each_file(Path const &root, Path const &rel, FN const &fn)
	{
		Path const dir = (rel.length() > 1) ? Path(root, "/", rel) : root;

		DIR * const d = opendir(dir.string());
		if (!d)
			return;

		while (dirent const * const e = readdir(d)) {

			char const * const name = e->d_name;
			if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
				continue;

			Path const sub = (rel.length() > 1) ? Path(rel, "/", name) : Path(name);

			struct stat st { };
			if (stat(Path(root, "/", sub).string(), &st) != 0)
				continue;

			if (S_ISDIR(st.st_mode))
				for_each_file(root, sub, fn);
			else if (S_ISREG(st.st_mode))
				fn(sub);
		}
		closedir(d);
	}

	/**
	 * Read the file at 'path' into 'buffer'
	 *
	 * \return  false if the file is missing or cannot be read
	 *          (an empty file is read as empty)
	 */
	static inline bool load(Path const &path, Buffer &buffer)
	{
		if (read_file(path.string(), buffer))
			return true;

		struct stat st { };
		return stat(path.string(), &st) == 0 && S_ISREG(st.st_mode)
		    && st.st_size == 0;
	}

	static inline bool equal(Buffer const &a, Buffer const &b)
	{
		return a.size() == b.size()
		    && (a.size() == 0 || memcmp(a.start(), b.start(), a.size()) == 0);
	}

	/**
	 * Create the directories of 'path' up to its last element
	 */
	static inline void make_dirs(Path const &path)
	{
		char dir[Path::capacity()] { };
		Genode::copy_cstring(dir, path.string(), sizeof(dir));

		for (char *p = dir + 1; *p; p++) {
			if (*p != '/')
				continue;
			*p = 0;
			mkdir(dir, 0755);
			*p = '/';
		}
	}

	static inline bool copy(Path const &from, Path const &to)
	{
		Buffer buffer { };
		if (!load(from, buffer))
			return false;

		make_dirs(to);
		return write_file(to.string(), buffer.span());
	}

	/**
	 * The image's version, /model/VERSION trimmed
	 *
	 * \return  false (message on stderr) without one
	 */
	static inline bool model_version(Path &version)
	{
		Path const version_path(model_dir, "/VERSION");

		Buffer buffer { };
		if (!read_file(version_path.string(), buffer)) {
			failed("no model file: ", version_path.string());
			return false;
		}

		char const *s = buffer.start();
		size_t      n = buffer.size();
		while (n && isspace((unsigned char)*s))      { s++; n--; }
		while (n && isspace((unsigned char)s[n - 1])) n--;

		if (!n) {
			failed("empty: ", version_path.string());
			return false;
		}

		version = Path(Genode::Cstring(s, n));
		return true;
	}

	/**
	 * Directory of the saved files, config/<VERSION>/ on the storage
	 *
	 * \return  false (message on stderr) without /model/VERSION
	 */
	static inline bool saved_dir(Path &dir)
	{
		Path version { };
		if (!model_version(version))
			return false;

		dir = Path("/data/config/", version);
		return true;
	}

	/**
	 * Call 'fn(rel, content, changed)' for every considered model file
	 */
	template <typename FN>
	void for_each_considered(FN const &fn)
	{
		for_each_file(model_dir, "", [&] (Path const &rel) {

			if (strncmp(rel.string(), "orig/", 5) == 0)
				return;

			for (char const *e : excluded_paths)
				if (rel == e)
					return;

			Buffer content { };
			if (!load(Path(model_dir, "/", rel), content)) {
				fprintf(stderr, "skipped %s: unreadable\n", rel.string());
				return;
			}

			bool kept = false;
			for (char const *m : saved_managed)
				if (rel == m)
					kept = true;

			if (!kept && content.size()
			 && Node(content.span()).attribute_value("managed", false))
				return;

			Buffer original { };
			bool const changed = !load(Path(orig_dir, "/", rel), original)
			                  || !equal(content, original);

			fn(rel, content, changed);
		});
	}
}


inline int Loeffeli::Configs::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub || !args.empty())
		return usage(synopsis);

	if (strcmp(sub, "diff")    == 0) return diff();
	if (strcmp(sub, "save")    == 0) return save();
	if (strcmp(sub, "restore") == 0) return restore();

	return usage(synopsis);
}


inline int Loeffeli::Configs::diff()
{
	Path saved { };
	if (!saved_dir(saved))
		return FAILED;

	for_each_considered([&] (Path const &rel, Buffer const &content, bool changed) {

		if (changed)
			printf("changed %s\n", rel.string());

		Buffer copy { };
		if (load(Path(saved, "/", rel), copy) && !equal(content, copy))
			printf("saved-differs %s\n", rel.string());
	});
	return OK;
}


inline int Loeffeli::Configs::save()
{
	Path saved { };
	if (!saved_dir(saved))
		return FAILED;

	using Name = Genode::String<64>;

	Name used { "ram" };
	Buffer buffer { };
	if (read_file(storage_path, buffer))
		used = Node(buffer.span()).attribute_value("used", used);

	if (used == "ram")
		return failed("no storage in use");

	int result = OK;
	for_each_considered([&] (Path const &rel, Buffer const &content, bool changed) {

		if (!changed)
			return;

		Path const to(saved, "/", rel);
		make_dirs(to);
		if (write_file(to.string(), content.span()))
			printf("saved %s\n", rel.string());
		else
			result = failed("failed to save ", rel.string());
	});
	return result;
}


inline int Loeffeli::Configs::restore()
{
	Path saved { };
	if (!saved_dir(saved))
		return FAILED;

	DIR * const d = opendir(saved.string());
	if (!d) {
		printf("nothing saved for %s\n", saved.string() + strlen("/data/config/"));
		return OK;
	}
	closedir(d);

	int result = OK;
	for_each_file(saved, "", [&] (Path const &rel) {

		if (copy(Path(saved, "/", rel), Path(model_dir, "/", rel)))
			printf("restored %s\n", rel.string());
		else
			result = failed("failed to restore ", rel.string());
	});
	return result;
}

#endif /* _CONFIGS_H_ */
