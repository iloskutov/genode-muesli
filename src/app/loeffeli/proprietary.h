/*
 * \brief  'lf proprietary': the phone's proprietary files in the storage
 * \author Ivan Loskutov
 * \date   2026-10-27
 *
 *   lf proprietary            what /data/proprietary holds: the build it
 *                             came from and whether it was tested, the
 *                             files of the import, those of them missing,
 *                             the files to push by hand ('by_hand')
 *                             present or missing, the files added by hand
 *   lf proprietary import <bundle> [--yes]
 *                             one request 'import' to Chacheli (chacheli/
 *                             import.h): copies a bundle made on the PC by
 *                             tool/proprietary_bundle and pushed into
 *                             /data; files pushed by hand stay, the
 *                             former import stays as proprietary.old; an
 *                             existing copy is replaced with '--yes' or
 *                             after a question on a terminal
 *   lf proprietary rollback [--yes]
 *                             swaps /data/proprietary and the former
 *                             import
 *   lf proprietary list       every file: imported (with its size) or
 *                             missing, to push by hand, added by hand
 *   lf proprietary check      every imported file against its size and
 *                             sha256 at the import
 *
 * The facts come from /data/proprietary/SOURCE, written by
 * proprietary_import ('file <path> <size> <sha256>', 'by_hand <path>',
 * 'vendor_fingerprint', 'tested', 'bundle', 'imported').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PROPRIETARY_H_
#define _PROPRIETARY_H_

/* libc includes */
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* MüesliOS includes */
#include <mueslios/sha256.h>

/* local includes */
#include <request.h>
#include <prompt.h>

namespace Loeffeli::Proprietary {

	static constexpr char const *synopsis =
		"lf proprietary [import <bundle> [--yes] | rollback [--yes] | list | check]";

	static constexpr char const *root        = "/data/proprietary";
	static constexpr char const *source_path = "/data/proprietary/SOURCE";
	static constexpr char const *manager     = "/model/manager";

	static constexpr unsigned DEFAULT_TIMEOUT_S = 600, MARGIN_S = 60;
	static constexpr unsigned MAX_LISTED = 10;

	using Path = Genode::String<256>;
	using Line = Genode::String<512>;

	int command(Args &);
	int show();
	int import(char const *bundle, bool yes);
	int rollback(bool yes);
	int list();
	int check();

	static inline bool exists(char const *path)
	{
		struct stat st;
		return lstat(path, &st) == 0;
	}

	/**
	 * Call 'fn(char const *line)' for each line of 'buffer'
	 */
	static inline void for_each_line(Buffer const &buffer, auto const &fn)
	{
		Span const s = buffer.span();
		char const *p = s.start, *end = s.start + s.num_bytes;
		while (p < end) {
			char const *e = p;
			while (e < end && *e != '\n') e++;
			fn(Line(Genode::Cstring(p, size_t(e - p))));
			p = e + 1;
		}
	}

	/**
	 * Word 'index' (1: the one after the key) of 'line' if its first is
	 * 'key', else invalid
	 */
	static inline Path value(Line const &line, char const *key, unsigned index = 1)
	{
		if (!line.valid())
			return { };

		char const *s = line.string();
		size_t const klen = strlen(key);
		if (strncmp(s, key, klen) != 0 || s[klen] != ' ')
			return { };
		s += klen + 1;
		for (unsigned i = 1; i < index; i++) {
			while (*s && *s != ' ') s++;
			if (!*s) return { };
			s++;
		}
		size_t n = 0;
		while (s[n] && s[n] != ' ') n++;
		return Path(Genode::Cstring(s, n));
	}

	/**
	 * Size and sha256 (hex) of the file at 'path', false if unreadable
	 */
	static inline bool hash_file(char const *path, unsigned long long &size,
	                             Path &hex)
	{
		int const fd = open(path, O_RDONLY);
		if (fd < 0)
			return false;

		static char buf[64*1024];   /* the store reads 64 KiB pieces fastest */
		Mueslios::Sha256 sha { };
		size = 0;
		ssize_t n;
		while ((n = read(fd, buf, sizeof(buf))) > 0) {
			sha.update((unsigned char const *)buf, size_t(n));
			size += (unsigned long long)n;
		}
		close(fd);
		if (n < 0)
			return false;

		unsigned char digest[Mueslios::Sha256::DIGEST_SIZE];
		sha.finish(digest);
		char s[2*sizeof(digest) + 1];
		for (unsigned i = 0; i < sizeof(digest); i++)
			snprintf(s + 2*i, 3, "%02x", digest[i]);
		hex = Path(Genode::Cstring(s));
		return true;
	}

	/*
	 * The 'file' paths of SOURCE, sorted: an import has thousands of files,
	 * a scan of SOURCE per file would take minutes on the phone
	 */
	struct Imported
	{
		char        *_names  = nullptr;   /* the paths, each with its null */
		char const **_sorted = nullptr;
		unsigned     _count  = 0;

		static int _cmp(void const *a, void const *b)
		{
			return strcmp(*(char const * const *)a, *(char const * const *)b);
		}

		Imported(Buffer const &source)
		{
			size_t bytes = 0;
			unsigned count = 0;
			for_each_line(source, [&] (Line const &l) {
				Path const f = value(l, "file");
				if (f.valid()) { bytes += strlen(f.string()) + 1; count++; } });

			_names  = (char *)malloc(bytes + 1);
			_sorted = (char const **)malloc(sizeof(char *)*(count + 1));
			if (!_names || !_sorted)
				return;

			char *n = _names;
			for_each_line(source, [&] (Line const &l) {
				Path const f = value(l, "file");
				if (!f.valid() || _count == count) return;
				size_t const len = strlen(f.string()) + 1;
				memcpy(n, f.string(), len);
				_sorted[_count++] = n;
				n += len; });
			qsort(_sorted, _count, sizeof(char *), _cmp);
		}

		~Imported() { free(_names); free(_sorted); }

		Imported(Imported const &) = delete;
		Imported &operator = (Imported const &) = delete;

		/* whether 'rel' (path below the root) is listed as imported */
		bool contains(char const *rel) const
		{
			return bsearch(&rel, _sorted, _count, sizeof(char *), _cmp) != nullptr;
		}
	};

	/* the 'by_hand' paths of SOURCE, read once */
	struct By_hand
	{
		enum { MAX = 32 };

		Path     _path[MAX];
		unsigned _count = 0;

		By_hand(Buffer const &source)
		{
			for_each_line(source, [&] (Line const &l) {
				Path const b = value(l, "by_hand");
				if (b.valid() && _count < MAX) _path[_count++] = b; });
		}

		/* whether 'rel' lies below one of them */
		bool covers(char const *rel) const
		{
			for (unsigned i = 0; i < _count; i++) {
				size_t const n = _path[i].length() - 1;
				if (!strncmp(rel, _path[i].string(), n) && (rel[n] == '/' || !rel[n]))
					return true;
			}
			return false;
		}
	};

	/**
	 * Call 'fn(char const *rel)' for each non-directory below the root
	 */
	static inline void walk(char const *rel, auto const &fn)
	{
		Path const dir = rel[0] ? Path(root, "/", rel) : Path(root);
		DIR *d = opendir(dir.string());
		if (!d) return;
		while (dirent *e = readdir(d)) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			char const * const name = e->d_name;
			Path const r = rel[0] ? Path(rel, "/", name) : Path(name);
			struct stat st;
			if (lstat(Path(root, "/", r).string(), &st) == 0 && S_ISDIR(st.st_mode))
				walk(r.string(), fn);
			else
				fn(r.string());
		}
		closedir(d);
	}
}


namespace Loeffeli::Proprietary {

	/* a request to Chacheli with the import's timeout from /model/manager */
	static inline int _run(char const *action, Request_attr attr)
	{
		unsigned timeout_s = DEFAULT_TIMEOUT_S;
		Buffer buffer { };
		if (read_file(manager, buffer))
			Node(buffer.span()).with_optional_sub_node("import", [&] (Node const &import) {
				timeout_s = import.attribute_value("timeout_s", timeout_s); });

		Text message { };
		if (lf_request(action, attr, timeout_s + MARGIN_S, message) != OK)
			return failed(message.string());

		printf("%s\n", message.string());
		return OK;
	}
}


inline int Loeffeli::Proprietary::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub)
		return args.empty() ? show() : usage(synopsis);

	bool const yes = args.flag("--yes");

	if (strcmp(sub, "import") == 0) {
		char const * const bundle = args.take();
		if (!bundle || !args.empty())
			return usage(synopsis);
		return import(bundle, yes);
	}
	if (strcmp(sub, "rollback") == 0) {
		if (!args.empty())
			return usage(synopsis);
		return rollback(yes);
	}
	if (!args.empty())
		return usage(synopsis);
	if (strcmp(sub, "list")  == 0) return list();
	if (strcmp(sub, "check") == 0) return check();
	return usage(synopsis);
}


inline int Loeffeli::Proprietary::show()
{
	Buffer source { };
	if (!read_file(source_path, source))
		return failed("no proprietary files: run 'lf proprietary import'");

	Path fingerprint { }, tested { }, bundle { };
	unsigned files = 0, missing = 0, extra = 0;

	for_each_line(source, [&] (Line const &l) {
		if (Path const v = value(l, "vendor_fingerprint"); v.valid()) fingerprint = v;
		if (Path const v = value(l, "tested");             v.valid()) tested      = v;
		if (Path const v = value(l, "bundle");             v.valid()) bundle      = v;
	});

	printf("build    %s%s\n", fingerprint.string(),
	       tested == "yes" ? "" : " (untested)");
	printf("bundle   %s\n", bundle.string());
	if (exists(Path(root, ".old").string()))
		printf("former   kept, 'lf proprietary rollback' returns to it\n");

	for_each_line(source, [&] (Line const &l) {
		Path const f = value(l, "file");
		if (!f.valid()) return;
		files++;
		if (exists(Path(root, "/", f).string())) return;
		if (missing++ < MAX_LISTED)
			printf("missing  %s\n", f.string());
	});
	if (missing > MAX_LISTED)
		printf("missing  ... and %u more\n", missing - MAX_LISTED);

	for_each_line(source, [&] (Line const &l) {
		Path const b = value(l, "by_hand");
		if (b.valid())
			printf("by hand  %s: %s\n", b.string(),
			       exists(Path(root, "/", b).string()) ? "present"
			                                            : "missing, push it with adb");
	});

	static Imported const imported { source };
	By_hand const by_hand { source };
	walk("", [&] (char const *rel) {
		if (!strcmp(rel, "SOURCE") || imported.contains(rel) || by_hand.covers(rel))
			return;
		if (extra++ < MAX_LISTED)
			printf("added    %s\n", rel);
	});
	if (extra > MAX_LISTED)
		printf("added    ... and %u more\n", extra - MAX_LISTED);

	printf("%u files imported, %u missing, %u added by hand\n", files, missing, extra);
	return missing ? FAILED : OK;
}


inline int Loeffeli::Proprietary::import(char const *bundle, bool yes)
{
	/* the bundle's path below /data, as the copier sees it */
	char const *rel = bundle;
	if (!strncmp(rel, "/data/", 6)) rel += 6;
	if (rel[0] == '/' || !exists(Path("/data/", rel).string()))
		return failed(Text("no bundle /data/", rel, ", push it there with adb").string());

	if (exists(root) && !yes) {
		if (!terminal())
			return failed("refusing to replace /data/proprietary without --yes");
		if (!confirmed("replace the proprietary files (files pushed by hand stay)?"))
			return failed("not imported");
	}
	return _run("import", Request_attr { "name", rel });
}


inline int Loeffeli::Proprietary::rollback(bool yes)
{
	if (!exists(Path(root, ".old").string()))
		return failed("no former import to roll back to");

	if (!yes) {
		if (!terminal())
			return failed("refusing to roll back without --yes");
		if (!confirmed("return to the former proprietary files?"))
			return failed("not rolled back");
	}
	return _run("proprietary_rollback", Request_attr { });
}

inline int Loeffeli::Proprietary::list()
{
	Buffer source { };
	if (!read_file(source_path, source))
		return failed("no proprietary files: run 'lf proprietary import'");

	unsigned files = 0, missing = 0, extra = 0;
	for_each_line(source, [&] (Line const &l) {
		Path const f = value(l, "file");
		if (!f.valid()) return;
		files++;
		if (exists(Path(root, "/", f).string()))
			printf("%10s  %s\n", value(l, "file", 2).string(), f.string());
		else {
			printf("   missing  %s\n", f.string());
			missing++;
		}
	});

	By_hand const by_hand { source };
	for_each_line(source, [&] (Line const &l) {
		Path const b = value(l, "by_hand");
		if (b.valid())
			printf("   by hand  %s%s\n", b.string(),
			       exists(Path(root, "/", b).string()) ? "" : " (missing)");
	});

	static Imported const imported { source };
	walk("", [&] (char const *rel) {
		if (!strcmp(rel, "SOURCE") || imported.contains(rel)) return;
		printf("     added  %s\n", rel);
		extra++;
	});

	printf("%u files imported, %u missing, %u added by hand\n", files, missing, extra);
	return missing ? FAILED : OK;
}


inline int Loeffeli::Proprietary::check()
{
	Buffer source { };
	if (!read_file(source_path, source))
		return failed("no proprietary files: run 'lf proprietary import'");

	unsigned files = 0, bad = 0, unhashed = 0;
	unsigned long long bytes = 0;
	for_each_line(source, [&] (Line const &l) {
		Path const f = value(l, "file");
		if (!f.valid()) return;
		files++;

		Path const want = value(l, "file", 3);
		if (!want.valid()) { unhashed++; return; }

		unsigned long long size = 0;
		Path hex { };
		if (!hash_file(Path(root, "/", f).string(), size, hex)) {
			printf("missing  %s\n", f.string());
			bad++;
			return;
		}
		bytes += size;
		if (Path(size) != value(l, "file", 2) || hex != want) {
			printf("changed  %s\n", f.string());
			bad++;
		}
	});

	if (unhashed)
		return failed(Text(unhashed, " files without a hash in SOURCE: "
		                   "import the bundle again").string());

	printf("%u files, %llu MiB checked%s\n", files, bytes >> 20,
	       bad ? "" : ", all as imported");
	if (bad)
		return failed(Text(bad, " files missing or changed").string());
	return OK;
}

#endif /* _PROPRIETARY_H_ */
