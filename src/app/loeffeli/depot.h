/*
 * \brief  'lf depot': the depot providers on the storage in use
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * A provider is a depot user as in Sculpt OS: /data/depot/<name>/download
 * holds its URL, /data/depot/<name>/pubkey the key its archives are
 * signed with, /data/depot/<name>/index/<VERSION> its index (VERSION:
 * /model/VERSION). lf reads and writes these files directly (/data is
 * default_fs_rw, the storage in use).
 *
 *   lf depot                  '<name>  <url>  key: yes|no  index:
 *                             <VERSION>|none' per provider
 *   lf depot add <name> <url> --pubkey <file>
 *                             writes download and copies the pubkey;
 *                             refused without --pubkey (usage) and for an
 *                             existing name; on ram_fs it is lost at the
 *                             next boot, as in Sculpt
 *   lf depot remove <name>    removes download, pubkey and the index; the
 *                             installed archives stay
 *   lf depot list [<name>]    the packages of the index of the provider
 *                             (of every provider), sorted, one per line:
 *                             '<group>/<subgroup>: <user>/pkg/<name>  <info>'
 *                             and ' [installed]' if /data/depot/<user>/pkg/
 *                             <name> exists; exit 1 without an index
 *   lf depot sync [<name>]    downloads the index of the provider (of
 *                             every provider) anew: one request 'sync'
 *                             to Chacheli per provider (chacheli/main.cc),
 *                             'synced <name>' for each; the update removes
 *                             the index first (as Sculpt's), so lf keeps
 *                             the former one and writes it back if the
 *                             sync failed ('kept the former index')
 *   lf depot install <pkg> ...  installs a pkg with its routes (install.h)
 *   lf depot uninstall <child>|<user>/pkg/<name>[/<version>] [--keep] [--force]
 *                             removes the child (the one child of the pkg)
 *                             from /model/deploy and, unless --keep, the pkg
 *                             with the archives no other pkg needs from the
 *                             depot: one request 'uninstall' to Chacheli
 *                             (chacheli/uninstall.h), refused while other
 *                             children route to it unless --force; prints
 *                             Chacheli's 'uninstalled <child>, ...'
 *   lf depot clean [--yes]    removes every pkg from the depot that no
 *                             child of /model/deploy, of a file in
 *                             /model/option or of a profile names (nor a
 *                             pkg they list), with the archives no
 *                             remaining pkg lists (also those kept by
 *                             'uninstall --keep'): one request 'clean' to
 *                             Chacheli (chacheli/uninstall.h), prints
 *                             '<n> archives removed'; asks first on a
 *                             terminal, refused without one unless --yes
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _DEPOT_H_
#define _DEPOT_H_

/* libc includes */
#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>

/* local includes */
#include <configs.h>
#include <request.h>
#include <prompt.h>

namespace Loeffeli::Depot {

	static constexpr char const *synopsis =
		"lf depot [add <name> <url> --pubkey <file> | remove <name> | list [<name>] | sync [<name>] |\n"
		"          install <user>/pkg/<name>[/<version>] [--route <requirement>=<candidate>]... ... |\n"
		"          uninstall <child>|<user>/pkg/<name>[/<version>] [--keep] [--force] |\n"
		"          clean [--yes]]";

	static constexpr char const *depot_dir    = "/data/depot";
	static constexpr char const *manager_path = "/model/manager";

	/* Chacheli's deadline ('download_timeout_s') plus the removal before */
	static constexpr unsigned DEFAULT_SYNC_S = 120, SYNC_MARGIN_S = 60;

	/*
	 * Chacheli's deadline for depot_remove ('remove_timeout_s'), for the
	 * child to leave the runtime (chacheli/main.cc 'REMOVE_MS') and a margin
	 */
	static constexpr unsigned DEFAULT_REMOVE_S = 60, LEAVE_S = 30, REMOVE_MARGIN_S = 30;

	using Path = Configs::Path;
	using Name = Genode::String<64>;
	using Url  = Genode::String<256>;

	int command(Args &);
	int list();
	int add(char const *name, char const *url, char const *pubkey);
	int remove(char const *name);
	int sync(char const *name);
	int list_packages(char const *name);
	int install(Args &);  /* install.h */
	int uninstall(Args &);
	int clean(Args &);

	/* the architecture the image runs, entries for others are skipped */
	static constexpr char const *arch = "arm_v8a";

	static inline bool exists(Path const &path)
	{
		struct stat st { };
		return stat(path.string(), &st) == 0;
	}

	static inline bool provider(char const *name)
	{
		return exists(Path(depot_dir, "/", name, "/download"));
	}

	/**
	 * A name is one path element below /data/depot
	 */
	static inline bool valid_name(char const *name)
	{
		size_t const len = strlen(name);
		return len > 0 && len < Name::capacity() && name[0] != '.'
		    && !strchr(name, '/');
	}

	/**
	 * Call 'fn(name)' for every provider, sorted by name
	 */
	template <typename FN>
	void for_each_provider(FN const &fn)
	{
		enum { MAX = 64 };
		static Name names[MAX];
		unsigned count = 0;

		DIR * const d = opendir(depot_dir);
		if (!d)
			return;

		while (dirent const * const e = readdir(d))
			if (count < MAX && valid_name(e->d_name) && provider(e->d_name))
				names[count++] = Name(e->d_name);
		closedir(d);

		qsort(names, count, sizeof(Name), [] (void const *a, void const *b) {
			return strcmp(((Name const *)a)->string(), ((Name const *)b)->string()); });

		for (unsigned i = 0; i < count; i++)
			fn(names[i].string());
	}

	/**
	 * First line of the download file of provider 'name'
	 */
	static inline Url url(char const *name)
	{
		Buffer buffer { };
		if (!read_file(Path(depot_dir, "/", name, "/download").string(), buffer))
			return { };

		size_t n = 0;
		while (n < buffer.size() && buffer.start()[n] != '\n' && buffer.start()[n] != '\r')
			n++;
		return Url(Genode::Cstring(buffer.start(), n));
	}

	/**
	 * Call 'fn(group, path, info)' for every pkg entry of the index of
	 * provider 'name' for the image's architecture
	 *
	 * 'group' is the nesting of the 'index' nodes ('A/B'), 'path' the
	 * 'path' (or 'name') of the pkg node as in the index, either
	 * '<user>/pkg/<name>[/<version>]' or '<name>' (the provider is the user).
	 * The index is in the grammar of Sculpt OS, HID or XML.
	 *
	 * \return  false if the provider has no index
	 */
	template <typename FN>
	bool for_each_index_entry(char const *name, FN const &fn)
	{
		Path version { };
		if (!Configs::model_version(version))
			return false;

		Buffer buffer { };
		if (!read_file(Path(depot_dir, "/", name, "/index/", version).string(), buffer))
			return false;

		using Group = Genode::String<256>;
		using Info  = Genode::String<256>;
		using Arch  = Genode::String<32>;

		auto supported = [&] (Node const &node) {
			return node.attribute_value("arch", Arch(arch)) == arch; };

		auto walk = [&] (auto const &self, Node const &index, Group const &group) -> void {
			index.for_each_sub_node([&] (Node const &node) {
				if (!supported(node))
					return;
				if (node.has_type("index"))
					self(self, node, group.length() > 1
					         ? Group(group, "/", node.attribute_value("name", Group()))
					         : node.attribute_value("name", Group()));
				if (node.has_type("pkg"))
					fn(group, node.attribute_value("name",
					             node.attribute_value("path", Path())),
					   node.attribute_value("info", Info()));
			});
		};
		Node const root(buffer.span());
		walk(walk, root, Group());
		return true;
	}

	/**
	 * Archive path of the newest version of pkg 'pkg' ('<user>/pkg/<name>')
	 * in the index of its provider
	 *
	 * For 'lf depot install': the entry with the greatest version
	 * (versions sort as strings: 'YYYY-MM-DD-x'). An entry without a version
	 * yields 'pkg' itself.
	 *
	 * \return  false if the index has no such pkg or no index
	 */
	bool newest_pkg_version(char const *user, Path const &pkg, Path &result);

	/**
	 * Split 'path' of an index entry into '<user>/pkg/<name>' and version
	 *
	 * 'provider' is the user of a path that is a plain name.
	 */
	static inline void split_pkg_path(char const *provider, Path const &path,
	                                  Path &pkg, Path &version)
	{
		char const * const s = path.string();
		size_t const len = path.length() - 1;

		/* '<user>/pkg/<name>[/<version>]' */
		unsigned slashes = 0;
		size_t   end     = len;
		for (size_t i = 0; i < len; i++)
			if (s[i] == '/' && ++slashes == 3)
				end = i;

		if (slashes >= 2) {
			pkg     = Path(Genode::Cstring(s, end));
			version = (end < len) ? Path(s + end + 1) : Path();
		} else {
			pkg     = Path(provider, "/pkg/", path);
			version = Path();
		}
	}
}


inline bool Loeffeli::Depot::newest_pkg_version(char const *user, Path const &pkg, Path &result)
{
	bool found = false;
	Path newest { };

	for_each_index_entry(user, [&] (Genode::String<256> const &, Path const &path,
	                                Genode::String<256> const &) {
		Path entry { }, version { };
		split_pkg_path(user, path, entry, version);
		if (entry != pkg || (found && strcmp(newest.string(), version.string()) >= 0))
			return;
		newest = version;
		found  = true;
	});

	if (found)
		result = newest.length() > 1 ? Path(pkg, "/", newest) : pkg;
	return found;
}


inline int Loeffeli::Depot::command(Args &args)
{
	char const *pubkey = nullptr;
	if (!args.option("--pubkey", pubkey))
		return usage(synopsis);

	/* the first word, the others are install's */
	char const * const sub = args.take();
	if (sub && strcmp(sub, "install") == 0)
		return pubkey ? usage(synopsis) : install(args);

	if (sub && strcmp(sub, "uninstall") == 0)
		return pubkey ? usage(synopsis) : uninstall(args);

	if (sub && strcmp(sub, "clean") == 0)
		return pubkey ? usage(synopsis) : clean(args);

	if (!sub)
		return (args.empty() && !pubkey) ? list() : usage(synopsis);

	if (strcmp(sub, "add") == 0) {
		char const * const name = args.take();
		char const * const url  = args.take();
		if (!name || !url || !pubkey || !args.empty())
			return usage(synopsis);
		return add(name, url, pubkey);
	}

	char const * const name = args.take();
	if (pubkey || !args.empty())
		return usage(synopsis);

	if (strcmp(sub, "remove") == 0 && name)
		return remove(name);

	if (strcmp(sub, "list") == 0)
		return list_packages(name);

	if (strcmp(sub, "sync") == 0)
		return sync(name);

	return usage(synopsis);
}


inline int Loeffeli::Depot::list()
{
	Path version { };
	if (!Configs::model_version(version))
		return FAILED;

	int width = 0;
	for_each_provider([&] (char const *name) {
		width = Genode::max(width, int(strlen(name))); });

	for_each_provider([&] (char const *name) {
		bool const key   = exists(Path(depot_dir, "/", name, "/pubkey"));
		bool const index = exists(Path(depot_dir, "/", name, "/index/", version));
		printf("%-*s  %s  key: %s  index: %s\n", width, name, url(name).string(),
		       key ? "yes" : "no", index ? version.string() : "none");
	});
	return OK;
}


inline int Loeffeli::Depot::add(char const *name, char const *url, char const *pubkey)
{
	if (!valid_name(name))
		return failed("invalid provider name: ", name);

	for (char const *s = url; *s; s++)
		if ((unsigned char)*s <= ' ' || *s == '"' || *s == 0x7f)
			return failed("invalid url: ", url);

	/* the URL and the newline of the download file */
	if (strlen(url) + 2 > Url::capacity())
		return failed("url too long: ", url);

	if (provider(name))
		return failed("provider exists: ", name);

	Buffer key { };
	if (!read_file(pubkey, key))
		return failed("cannot read ", pubkey);

	/* the pubkey first: the download file makes it a provider */
	Path const key_path(depot_dir, "/", name, "/pubkey");
	Path const url_path(depot_dir, "/", name, "/download");
	Url  const content(url, "\n");

	Configs::make_dirs(key_path);
	if (!write_file(key_path.string(), key.span())
	 || !write_file(url_path.string(), { content.string(), content.length() - 1 }))
		return failed("cannot write ", Path(depot_dir, "/", name).string());

	printf("added %s\n", name);
	return OK;
}


inline int Loeffeli::Depot::remove(char const *name)
{
	if (!valid_name(name) || !provider(name))
		return failed("no provider: ", name);

	Path const dir(depot_dir, "/", name);

	int result = OK;
	auto remove_file = [&] (Path const &path) {
		if (exists(path) && unlink(path.string()) != 0)
			result = failed("cannot remove ", path.string()); };

	remove_file(Path(dir, "/download"));
	remove_file(Path(dir, "/pubkey"));

	Configs::for_each_file(Path(dir, "/index"), "", [&] (Path const &rel) {
		remove_file(Path(dir, "/index/", rel)); });
	rmdir(Path(dir, "/index").string());

	/* left if archives are installed */
	rmdir(dir.string());

	if (result == OK)
		printf("removed %s\n", name);
	return result;
}


inline int Loeffeli::Depot::sync(char const *name)
{
	if (name && (!valid_name(name) || !provider(name)))
		return failed("no provider: ", name);

	unsigned timeout_s = DEFAULT_SYNC_S;
	Buffer buffer { };
	if (read_file(manager_path, buffer))
		timeout_s = Node(buffer.span()).attribute_value("download_timeout_s", timeout_s);
	timeout_s += SYNC_MARGIN_S;

	int  result = OK;
	bool any    = false;
	Path version { };
	if (!Configs::model_version(version))
		return FAILED;

	auto sync_one = [&] (char const *user) {
		any = true;

		/* the former index, written back if the sync fails */
		Path const index_path(depot_dir, "/", user, "/index/", version);
		static Buffer former;
		bool const had_index = read_file(index_path.string(), former);

		Text message { };
		if (lf_request("sync", { "user", user }, timeout_s, message) == OK) {
			printf("%s\n", message.string());
			return;
		}

		bool const kept = had_index && !exists(index_path)
		               && write_file(index_path.string(), former.span());
		fprintf(stderr, "sync %s: %s%s\n", user, message.string(),
		        kept ? "; kept the former index" : "");
		result = FAILED;
	};

	if (name)
		sync_one(name);
	else
		for_each_provider(sync_one);

	if (!any)
		return failed("no provider");
	return result;
}

inline int Loeffeli::Depot::list_packages(char const *name)
{
	if (name && (!valid_name(name) || !provider(name)))
		return failed("no provider: ", name);

	using Line = Genode::String<512>;
	enum { MAX_LINES = 1024 };
	static Line lines[MAX_LINES];
	unsigned count = 0;

	int  result = OK;
	bool any    = false;
	auto list_provider = [&] (char const *user) {
		any = true;
		bool const found = for_each_index_entry(user,
			[&] (Genode::String<256> const &group, Path const &path,
			     Genode::String<256> const &info) {

				Path pkg { }, version { };
				split_pkg_path(user, path, pkg, version);

				if (count < MAX_LINES)
					lines[count++] = Line(
						group.length() > 1 ? Line(group, ": ") : Line(),
						pkg, "  ", info,
						exists(Path(depot_dir, "/", pkg)) ? " [installed]" : "");
			});
		if (!found)
			result = failed(Text("no index for ", user, ", run 'lf depot sync ", user, "'").string());
	};

	if (name)
		list_provider(name);
	else
		for_each_provider(list_provider);

	if (!any)
		return failed("no provider");

	qsort(lines, count, sizeof(Line), [] (void const *a, void const *b) {
		return strcmp(((Line const *)a)->string(), ((Line const *)b)->string()); });

	for (unsigned i = 0; i < count; i++)
		printf("%s\n", lines[i].string());

	return result;
}


inline int Loeffeli::Depot::uninstall(Args &args)
{
	bool const keep  = args.flag("--keep");
	bool const force = args.flag("--force");

	char const * const target = args.take();
	if (!target || !target[0] || !args.empty())
		return usage(synopsis);

	/* a child name, or a pkg path (Chacheli's 'Request::Name', 'Pkg') */
	bool const pkg = strchr(target, '/');
	if (strlen(target) >= (pkg ? 100u : 64u))
		return failed("not installed: ", target);

	unsigned timeout_s = DEFAULT_REMOVE_S;
	Buffer buffer { };
	if (read_file(manager_path, buffer))
		timeout_s = Node(buffer.span()).attribute_value("remove_timeout_s", timeout_s);
	timeout_s += LEAVE_S + REMOVE_MARGIN_S;

	Text message { };
	if (lf_request_node("uninstall",
		[&] (Genode::Generator &g) {
			g.attribute(pkg ? "pkg" : "name", target);
			if (keep)  g.attribute("keep",  "yes");
			if (force) g.attribute("force", "yes"); },
		timeout_s, message, [] (Node const &) { }) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	return OK;
}


inline int Loeffeli::Depot::clean(Args &args)
{
	bool const yes = args.flag("--yes");
	if (!args.empty())
		return usage(synopsis);

	if (!yes) {
		if (!terminal())
			return failed("refusing to clean without --yes");

		if (!confirmed("remove every pkg no child uses from the depot?"))
			return failed("not cleaned");
	}

	unsigned timeout_s = DEFAULT_REMOVE_S;
	Buffer buffer { };
	if (read_file(manager_path, buffer))
		timeout_s = Node(buffer.span()).attribute_value("remove_timeout_s", timeout_s);
	timeout_s += REMOVE_MARGIN_S;

	Text message { };
	if (lf_request("clean", { }, timeout_s, message) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	return OK;
}


#endif /* _DEPOT_H_ */
