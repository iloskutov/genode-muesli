/*
 * \brief  'lf depot install': install a pkg of the depot with its routes
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 *   lf depot install <user>/pkg/<name>[/<version>] [--name <n>]
 *                    [--route <requirement>=<candidate>]... [--ram <n>[KMG]]
 *                    [--caps <n>] [--priority driver|media|default|bg]
 *                    [--title <t>] [--yes]
 *
 * The Leitzentrale's "+ install" as a command, two requests to Chacheli
 * (chacheli/install.h): 'prepare' downloads the pkg if needed and answers
 * its requirements with the services that fit; lf chooses a service per
 * requirement and sends 'deploy', which adds the child to /model/deploy and
 * answers once it runs; lf prints 'installed <name>'. A pkg with an 'app'
 * file (in the depot, /data/depot/<pkg>/app: 'app | title: Phone | color:
 * #43a047') is a UI app: 'deploy' carries 'app: yes' with the title and the
 * colour, Chacheli puts the child into the catalog of the shell's launcher
 * instead, and lf prints 'installed <name> in the launcher'. '--title'
 * gives the app another title than its 'app' file (two VMs of one pkg).
 *
 * Without a version lf takes the newest one of the provider's index. Per
 * requirement ('fs:data', 'gui', ...): a '--route' flag names the
 * candidate, for a file system with a directory as '<candidate>:/<dir>'
 * (the route's 'prepend_resource', as the Leitzentrale's choice of a
 * directory; lf makes the directory in /data if the candidate is
 * 'default_fs_rw'); exit 2 if the pkg has no such requirement or the
 * requirement no such candidate, with the valid names; without a flag the
 * rules of 'autoroute.h' choose, else a single candidate is taken, several
 * are offered as numbered list on a terminal and refused without one (exit 1,
 * 'requirement <r> has several candidates: <ids>; use --route <r>=<id>'),
 * none fails ('no service for <r>'). On a terminal lf asks before the
 * deploy unless '--yes' is given, and marks the routes the rules chose
 * that are permissions; without a terminal such a route needs '--yes'
 * (exit 1, '<name> needs the permission of <r> -> <id>; use --yes'). Whether
 * stdin is a terminal: as 'lf partitions format'. Name, RAM, caps,
 * priority and CPUs default to the pkg's (the free name Chacheli chose,
 * priority 'default', all CPUs).
 *
 * If the prepare fails and 256 KiB do not fit into /data, lf says that
 * the storage in use is full (the download manager tells it as a failed
 * download only).
 *
 * If the prepare fails and the pkg's archives (its 'archives' file, in
 * the depot by then) are of a depot user that has no provider, lf names
 * it: '<pkg> needs archives of <user>, which has no provider; add it with
 * lf depot add <user> <url> --pubkey <file>'.
 *
 * An update: if a child of /model/deploy or of the catalog runs another
 * version of the pkg (the one of '--name' if given), the new version
 * replaces it under its name ('deploy' with 'replace: yes'), lf prints
 * 'updated <name> to <pkg>'. The routes are chosen anew as above. Several
 * such children without '--name' are refused (exit 1, name one).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INSTALL_H_
#define _INSTALL_H_

/* local includes */
#include <depot.h>
#include <prompt.h>
#include <autoroute.h>

namespace Loeffeli::Install {

	static constexpr char const *synopsis =
		"lf depot install <user>/pkg/<name>[/<version>] [--name <n>] "
		"[--route <requirement>=<candidate>]... [--ram <n>[KMG]] [--caps <n>] "
		"[--priority driver|media|default|bg] [--title <t>] [--yes]";

	using Id   = Genode::String<100>;
	using Info = Genode::String<64>;
	using Path = Depot::Path;

	/* Chacheli's deadlines ('download_timeout_s', 'deploy_timeout_s') plus a margin */
	static constexpr unsigned DEFAULT_DEPLOY_S = 30, DEPLOY_MARGIN_S = 30;

	enum { MAX_REQUIREMENTS = 32, MAX_CANDIDATES = 32, MAX_ROUTES = 32 };

	struct Candidate { Id id { }; Info info { }; };

	struct Requirement
	{
		Id        id     { };
		Id        type   { };   /* 'rom', 'gui', ... */
		Id        label  { };   /* 'call_state', empty if unnamed */
		unsigned  count  { 0 };
		Candidate candidates[MAX_CANDIDATES] { };
		int       chosen { -1 };  /* index, -1 if none */
		Path      dir    { };     /* directory of a file system, '/...' */
		bool      ruled  { false }; /* chosen by the rules ('autoroute.h') */
	};

	struct Prepared
	{
		Path        pkg   { };
		Id          name  { };
		Info        ram   { }, caps { };
		unsigned    count { 0 };
		Requirement requirements[MAX_REQUIREMENTS] { };
	};

	static inline bool digits(char const *s, size_t n)
	{
		if (!n) return false;
		for (size_t i = 0; i < n; i++)
			if (s[i] < '0' || s[i] > '9')
				return false;
		return true;
	}

	static inline bool valid_ram(char const *s)
	{
		size_t const len = strlen(s);
		if (len && strchr("KMG", s[len - 1]))
			return digits(s, len - 1);
		return digits(s, len);
	}

	static inline bool valid_child_name(char const *s)
	{
		size_t const len = strlen(s);
		if (!len || len >= 64 || s[0] == '.')
			return false;
		for (char const *p = s; *p; p++) {
			char const c = *p;
			bool const ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			             || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
			if (!ok)
				return false;
		}
		return true;
	}

	static inline void ids(Requirement const &r, char *buf, size_t size)
	{
		buf[0] = 0;
		for (unsigned i = 0; i < r.count; i++)
			snprintf(buf + strlen(buf), size - strlen(buf), "%s%s",
			         i ? ", " : "", r.candidates[i].id.string());
	}

	/**
	 * Ask on the terminal which candidate requirement 'r' gets
	 *
	 * \return  false if no valid choice was given
	 */
	static inline bool prompt(Requirement &r)
	{
		printf("requirement %s:\n", r.id.string());
		for (unsigned i = 0; i < r.count; i++)
			printf("  %u) %s  %s\n", i + 1, r.candidates[i].id.string(),
			       r.candidates[i].info.string());
		printf("choose 1-%u: ", r.count);
		fflush(stdout);

		char line[32] { };
		if (!fgets(line, sizeof(line), stdin))
			return false;

		unsigned n = 0;
		if (sscanf(line, "%u", &n) != 1 || n < 1 || n > r.count)
			return false;

		r.chosen = int(n - 1);
		return true;
	}

	static inline unsigned manager_value(char const *attr, unsigned value)
	{
		Buffer buffer { };
		if (read_file(Depot::manager_path, buffer))
			value = Node(buffer.span()).attribute_value(attr, value);
		return value;
	}

	/**
	 * Whether the storage in use has no room for 256 KiB (libc has no
	 * statfs): a file written and removed again. A write the file system
	 * refuses still returns its count (the File_system session only logs
	 * the failed acknowledgement), so the size after 'fsync' tells.
	 */
	static inline bool storage_full()
	{
		char const * const probe = "/data/.lf_space_probe";
		enum { CHUNK = 64*1024, SIZE = 4*CHUNK };
		int const fd = open(probe, O_CREAT | O_WRONLY | O_TRUNC, 0600);
		if (fd < 0)
			return errno == ENOSPC;

		static char zeros[CHUNK];
		bool full = false;
		for (unsigned i = 0; i < SIZE/CHUNK && !full; i++)
			full = write(fd, zeros, CHUNK) != ssize_t(CHUNK);
		fsync(fd);
		close(fd);

		struct stat st { };
		if (stat(probe, &st) != 0 || st.st_size < SIZE)
			full = true;
		unlink(probe);
		return full;
	}

	/**
	 * Name the depot users of the archives of 'pkg' (in the depot) that
	 * have no provider, on stderr
	 */
	static inline void missing_providers(Path const &pkg)
	{
		Buffer buffer { };
		if (!read_file(Path(Depot::depot_dir, "/", pkg, "/archives").string(), buffer))
			return;

		using User = Genode::String<64>;
		User named[8] { };
		unsigned count = 0;

		Span const s = buffer.span();
		char const *p = s.start, *end = s.start + s.num_bytes;
		while (p < end) {
			char const *e = p;
			while (e < end && *e != '/' && *e != '\n') e++;
			User const user { Genode::Cstring(p, size_t(e - p)) };
			while (e < end && *e != '\n') e++;
			p = e + 1;

			if (!user.valid() || !Depot::valid_name(user.string())
			 || Depot::provider(user.string()))
				continue;
			bool known = false;
			for (unsigned i = 0; i < count; i++)
				if (named[i] == user) known = true;
			if (known || count == 8)
				continue;
			named[count++] = user;
			fprintf(stderr, "%s needs archives of %s, which has no provider; add it "
			        "with lf depot add %s <url> --pubkey <file>\n",
			        pkg.string(), user.string(), user.string());
		}
	}
}


inline int Loeffeli::Depot::install(Args &args)
{
	using namespace Install;

	char const *name = nullptr, *ram = nullptr, *caps = nullptr,
	           *priority = nullptr, *title_arg = nullptr;

	if (!args.option("--name", name) || !args.option("--ram", ram)
	 || !args.option("--caps", caps) || !args.option("--priority", priority)
	 || !args.option("--title", title_arg))
		return usage(Install::synopsis);

	char const *routes[MAX_ROUTES] { };
	unsigned    num_routes = 0;
	for (;;) {
		char const *route = nullptr;
		if (!args.option("--route", route))
			return usage(Install::synopsis);
		if (!route)
			break;
		char const * const eq = strchr(route, '=');
		if (num_routes == MAX_ROUTES || !eq || eq == route || !eq[1])
			return usage(Install::synopsis);
		routes[num_routes++] = route;
	}

	bool const yes = args.flag("--yes");

	char const * const pkg_arg = args.take();
	if (!pkg_arg || !args.empty())
		return usage(Install::synopsis);

	if ((name && !valid_child_name(name)) || (ram && !valid_ram(ram))
	 || (caps && !digits(caps, strlen(caps)))
	 || (title_arg && (!title_arg[0] || strlen(title_arg) >= 64 || strchr(title_arg, '"')))
	 || (priority && strcmp(priority, "driver") && strcmp(priority, "media")
	              && strcmp(priority, "default") && strcmp(priority, "bg")))
		return usage(Install::synopsis);

	/* '<user>/pkg/<name>[/<version>]', no empty element */
	unsigned slashes = 0;
	bool     empty   = (pkg_arg[0] == 0);
	for (char const *p = pkg_arg; *p; p++)
		if (*p == '/') {
			slashes++;
			if (p == pkg_arg || p[1] == '/' || p[1] == 0)
				empty = true;
		}
	char const * const slash = strchr(pkg_arg, '/');
	if ((slashes != 2 && slashes != 3) || empty || strncmp(slash, "/pkg/", 5) != 0
	 || strlen(pkg_arg) >= Path::capacity())
		return usage(Install::synopsis);

	Path pkg { }, version { };
	split_pkg_path("", Path(pkg_arg), pkg, version);
	Name const user { Genode::Cstring(pkg_arg, size_t(slash - pkg_arg)) };

	if (!valid_name(user.string()) || !provider(user.string()))
		return failed("no provider: ", user.string());

	Path archive { pkg_arg };
	if (version.length() <= 1 && !newest_pkg_version(user.string(), pkg, archive))
		return failed(Text("not in the index of ", user, ": ", pkg,
		                   ", run 'lf depot sync ", user, "'").string());

	/* prepare: download, blueprint, candidates */
	/* once per process, too large for the stack */
	static Prepared prepared;
	bool too_many = false;

	unsigned const download_s = manager_value("download_timeout_s", DEFAULT_SYNC_S)
	                          + SYNC_MARGIN_S;
	Text message { };
	if (lf_request_node("prepare",
		[&] (Genode::Generator &g) { g.attribute("pkg", archive); },
		download_s, message,
		[&] (Node const &answer) {
			prepared.pkg  = answer.attribute_value("pkg",  Path());
			prepared.name = answer.attribute_value("name", Id());
			prepared.ram  = answer.attribute_value("ram",  Info());
			prepared.caps = answer.attribute_value("caps", Info());
			answer.for_each_sub_node("requirement", [&] (Node const &node) {
				if (prepared.count == MAX_REQUIREMENTS) {
					too_many = true;
					return;
				}
				Requirement &r = prepared.requirements[prepared.count++];
				r.id     = node.attribute_value("name",  Id());
				r.type   = node.attribute_value("type",  Id());
				r.label  = node.attribute_value("label", Id());
				r.chosen = -1;
				r.ruled  = false;
				node.for_each_sub_node("candidate", [&] (Node const &c) {
					if (r.count < MAX_CANDIDATES)
						r.candidates[r.count++] = {
							.id   = c.attribute_value("name", Id()),
							.info = c.attribute_value("info", Info()) }; });
			}); }) != OK) {
		failed(message.string());
		if (storage_full())
			fprintf(stderr, "the storage in use is full: free some space and "
			        "install again\n");
		missing_providers(archive);
		return FAILED;
	}

	if (!prepared.pkg.valid() || !prepared.name.valid())
		return failed("no answer to 'prepare' from chacheli");

	if (too_many)
		return failed(Text("more than ", unsigned(MAX_REQUIREMENTS), " requirements: ",
		                   prepared.pkg).string());

	/* a UI app: the 'app' file of the pkg, its title and colour */
	bool app = false;
	Genode::String<64> title { }, color { };
	{
		Buffer buffer { };
		if (read_file(Path(Depot::depot_dir, "/", prepared.pkg, "/app").string(), buffer)) {
			Node const node(buffer.span());
			app   = node.has_type("app");
			title = node.attribute_value("title", Genode::String<64>());
			color = node.attribute_value("color", Genode::String<64>());
		}
	}
	if (title_arg)
		title = Genode::String<64>(title_arg);

	char list[1024];

	/* the routes given as flags */
	for (unsigned i = 0; i < num_routes; i++) {
		char const * const eq = strchr(routes[i], '=');
		Id const req(Genode::Cstring(routes[i], size_t(eq - routes[i])));

		/* '<candidate>:/<dir>': a directory of a file system */
		char const * const dir = strstr(eq + 1, ":/");
		Id const cand = dir ? Id(Genode::Cstring(eq + 1, size_t(dir - (eq + 1))))
		                    : Id(eq + 1);

		Requirement *r = nullptr;
		for (unsigned j = 0; j < prepared.count; j++)
			if (prepared.requirements[j].id == req)
				r = &prepared.requirements[j];

		if (!r) {
			list[0] = 0;
			for (unsigned j = 0; j < prepared.count; j++)
				snprintf(list + strlen(list), sizeof(list) - strlen(list), "%s%s",
				         j ? ", " : "", prepared.requirements[j].id.string());
			fprintf(stderr, "unknown requirement %s; requirements: %s\n",
			        req.string(), prepared.count ? list : "none");
			return USAGE;
		}

		r->chosen = -1;
		for (unsigned j = 0; j < r->count; j++)
			if (r->candidates[j].id == cand)
				r->chosen = int(j);

		if (r->chosen < 0) {
			ids(*r, list, sizeof(list));
			fprintf(stderr, "unknown candidate %s for %s; candidates: %s\n",
			        cand.string(), req.string(), r->count ? list : "none");
			return USAGE;
		}

		if (dir) {
			if (r->type != "fs" || strstr(dir + 1, "..") || !dir[2]) {
				fprintf(stderr, "a directory only for a file system: %s\n", routes[i]);
				return USAGE;
			}
			r->dir = Path(dir + 1);
		}
	}

	/* the others: the rules, the single candidate, a choice on a terminal */
	bool const tty = terminal();
	int result = OK;
	for (unsigned i = 0; i < prepared.count; i++) {
		Requirement &r = prepared.requirements[i];
		if (r.chosen >= 0)
			continue;

		r.chosen = Autoroute::choose(r.type, r.label, r.candidates, r.count, app);
		if (r.chosen >= 0) {
			r.ruled = true;
			continue;
		}

		if (r.count == 0) {
			result = failed("no service for ", r.id.string());
			continue;
		}

		if (r.count == 1) {
			r.chosen = 0;
			continue;
		}

		if (tty && result == OK) {
			if (!prompt(r))
				return failed("no choice for ", r.id.string());
			continue;
		}

		ids(r, list, sizeof(list));
		fprintf(stderr, "requirement %s has several candidates: %s; use --route %s=<id>\n",
		        r.id.string(), list, r.id.string());
		result = FAILED;
	}
	if (result != OK)
		return result;

	/* a child that runs another version of the pkg: the update */
	Id former { };
	{
		char const * const p = prepared.pkg.string();
		char const * const last = strrchr(p, '/');
		size_t const prefix_len = last ? size_t(last - p) + 1 : 0;
		unsigned found = 0;
		Text several { };

		auto look = [&] (Node const &child) {
			Path const path = child.attribute_value("pkg", Path());
			Id   const id   = child.attribute_value("name", Id());
			if (!prefix_len || path == prepared.pkg
			 || strncmp(path.string(), p, prefix_len) != 0
			 || strchr(path.string() + prefix_len, '/'))
				return;
			if (name && id != name)
				return;
			former = id;
			several = found++ ? Text(several, ", ", id) : Text(id);
		};

		Buffer buffer { };
		if (read_file("/model/deploy", buffer))
			Node(buffer.span()).for_each_sub_node("child", look);
		Buffer catalog { };
		if (read_file("/model/catalog", catalog))
			Node(catalog.span()).for_each_sub_node("app", [&] (Node const &app) {
				app.for_each_sub_node("child", look); });

		if (found > 1)
			return failed(Text("several children run ", pkg, ": ", several,
			                   "; name one with --name").string());
	}

	Id const child = former.valid() ? former : name ? Id(name) : prepared.name;

	/* routes the rules chose that give access to input or hardware */
	list[0] = 0;
	for (unsigned i = 0; i < prepared.count; i++) {
		Requirement const &r = prepared.requirements[i];
		if (r.ruled && Autoroute::permission(r.type, r.label))
			snprintf(list + strlen(list), sizeof(list) - strlen(list), "%s%s -> %s",
			         list[0] ? ", " : "", r.id.string(),
			         r.candidates[r.chosen].id.string());
	}
	bool const permissions = (list[0] != 0);
	if (permissions && !tty && !yes) {
		fprintf(stderr, "%s needs the permission of %s; use --yes\n",
		        child.string(), list);
		return FAILED;
	}

	if (tty && !yes) {
		printf("install %s as %s (ram %s, caps %s)\n", prepared.pkg.string(),
		       child.string(), ram ? ram : prepared.ram.string(),
		       caps ? caps : prepared.caps.string());
		for (unsigned i = 0; i < prepared.count; i++) {
			Requirement const &r = prepared.requirements[i];
			printf("  %s -> %s%s%s%s\n", r.id.string(), r.candidates[r.chosen].id.string(),
			       r.dir.length() > 1 ? ":" : "", r.dir.string(),
			       r.ruled && Autoroute::permission(r.type, r.label) ? "  (permission)" : "");
		}
		printf("install? [y/N] ");
		fflush(stdout);
		char line[16] { };
		if (!fgets(line, sizeof(line), stdin) || (line[0] != 'y' && line[0] != 'Y'))
			return failed("not installed");
	}

	/* the directories of the file system in use (/data) */
	for (unsigned i = 0; i < prepared.count; i++) {
		Requirement const &r = prepared.requirements[i];
		if (r.dir.length() > 1 && r.candidates[r.chosen].id == "default_fs_rw"
		 && !make_dirs(Path("/data", r.dir).string()))
			return failed("cannot make the directory /data", r.dir.string());
	}

	/* deploy */
	unsigned const deploy_s = manager_value("deploy_timeout_s", DEFAULT_DEPLOY_S)
	                        + DEPLOY_MARGIN_S;
	if (lf_request_node("deploy",
		[&] (Genode::Generator &g) {
			g.attribute("pkg",  prepared.pkg);
			g.attribute("name", child);
			if (former.valid())
				g.attribute("replace", "yes");
			if (app) {
				g.attribute("app", "yes");
				if (title.valid()) g.attribute("title", title);
				if (color.valid()) g.attribute("color", color);
			}
			if (ram)      g.attribute("ram",      ram);
			if (caps)     g.attribute("caps",     caps);
			if (priority) g.attribute("priority", priority);
			for (unsigned i = 0; i < prepared.count; i++) {
				Requirement const &r = prepared.requirements[i];
				g.node("route", [&] {
					g.attribute("name",      r.id);
					g.attribute("candidate", r.candidates[r.chosen].id);
					if (r.dir.length() > 1)
						g.attribute("path", r.dir); });
			} },
		deploy_s, message, [] (Node const &) { }) != OK)
		return failed(message.string());

	if (former.valid())
		printf(app ? "updated %s to %s in the launcher\n" : "updated %s to %s\n",
		       child.string(), prepared.pkg.string());
	else
		printf(app ? "installed %s in the launcher\n" : "installed %s\n", child.string());
	return OK;
}

#endif /* _INSTALL_H_ */
