/*
 * \brief  'lf profiles': saved deploy files, Sculpt's presets
 * \author Ivan Loskutov
 * \date   2026-10-25
 *
 * A profile is a copy of /model/deploy in /model/presets/<name>, the
 * presets of Sculpt OS. Loading one copies it to /model/deploy as the
 * Leitzentrale's "load" does (gems/src/app/sculpt_manager/main.cc,
 * 'load_deploy_preset'); depot_deploy then starts and stops children.
 *
 *   lf profiles               one line per preset, sorted, '* ' marks the
 *                             one equal to /model/deploy, else '  '
 *   lf profiles save <name>   copies /model/deploy to the preset (the
 *                             directory is created if missing); an
 *                             existing one is replaced with '--yes' or
 *                             after a question on a terminal
 *   lf profiles load <name>   copies the preset to /model/deploy; refused
 *                             if it lacks an option the deploy marks
 *                             'required: yes' (unless '--force') or, in a
 *                             session over TCP, the option adb_tcp of the
 *                             deploy (unless '--yes')
 *   lf profiles delete <name> removes the preset and its saved copy
 *
 * Presets are model files: 'lf configs save' keeps them on the storage in
 * use (config/<VERSION>/presets/<name>) and the boot brings them back. The
 * saved copy goes with 'delete', or the preset would return at the next
 * boot ('lf configs' never removes a saved file).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PROFILES_H_
#define _PROFILES_H_

/* libc includes */
#include <dirent.h>
#include <sys/stat.h>

/* local includes */
#include <configs.h>
#include <prompt.h>

namespace Loeffeli::Profiles {

	using Name = Genode::String<64>;
	using Path = Configs::Path;

	static constexpr char const *synopsis =
		"lf profiles [save <name> [--yes] | load <name> [--force] [--yes] |\n"
		"          delete <name>]";

	static constexpr char const *presets_dir = "/model/presets";
	static constexpr char const *deploy_path = "/model/deploy";

	int command(Args &);
	int list();
	int save(Name const &, bool yes);
	int load(Name const &, bool force, bool yes);
	int remove(Name const &);
}


namespace Loeffeli::Profiles {

	/**
	 * Return true if 'name' can name a preset file
	 */
	static inline bool valid(char const *name)
	{
		return name[0] && name[0] != '.' && !strchr(name, '/')
		    && strlen(name) < Name::capacity();
	}

	static inline Path path(Name const &name) { return Path(presets_dir, "/", name); }

	static inline bool exists(Path const &path)
	{
		struct stat st { };
		return stat(path.string(), &st) == 0 && S_ISREG(st.st_mode);
	}

	/**
	 * Call 'fn' with the name of every preset
	 */
	template <typename FN>
	void for_each_preset(FN const &fn)
	{
		DIR * const d = opendir(presets_dir);
		if (!d)
			return;

		while (dirent const * const e = readdir(d))
			if (valid(e->d_name) && exists(path(Name(e->d_name))))
				fn(Name(e->d_name));

		closedir(d);
	}

	static inline bool has_option(Node const &deploy, Name const &option)
	{
		bool result = false;
		deploy.for_each_sub_node("option", [&] (Node const &node) {
			if (node.attribute_value("name", Name()) == option)
				result = true; });
		return result;
	}

}


inline int Loeffeli::Profiles::command(Args &args)
{
	bool const yes   = args.flag("--yes");
	bool const force = args.flag("--force");

	char const * const verb = args.take();
	if (!verb)
		return (yes || force || !args.empty()) ? usage(synopsis) : list();

	char const * const name = args.take();
	if (!name || !args.empty())
		return usage(synopsis);

	if (strcmp(verb, "save") == 0) {
		if (force)
			return usage(synopsis);
		if (!valid(name))
			return failed("not a profile name: ", name);
		return save(Name(name), yes);
	}

	bool const load_verb = strcmp(verb, "load") == 0;
	if (!load_verb && (strcmp(verb, "delete") != 0 || yes || force))
		return usage(synopsis);

	if (!valid(name) || !exists(path(Name(name))))
		return failed("no profile: ", name);

	return load_verb ? load(Name(name), force, yes) : remove(Name(name));
}


inline int Loeffeli::Profiles::list()
{
	Buffer deploy { };
	bool const has_deploy = Configs::load(deploy_path, deploy);

	/* in order of the names, the next one after 'last' in each pass */
	Name last { };
	for (;;) {
		Name next { };
		for_each_preset([&] (Name const &name) {
			if (last.valid() && strcmp(name.string(), last.string()) <= 0)
				return;
			if (!next.valid() || strcmp(name.string(), next.string()) < 0)
				next = name; });

		if (!next.valid())
			return OK;

		Buffer preset { };
		bool const current = has_deploy && Configs::load(path(next), preset)
		                  && Configs::equal(preset, deploy);

		printf("%s %s\n", current ? "*" : " ", next.string());
		last = next;
	}
}


inline int Loeffeli::Profiles::save(Name const &name, bool yes)
{
	Path const to = path(name);

	if (exists(to) && !yes) {
		if (!terminal()) {
			fprintf(stderr, "profile %s exists; use --yes\n", name.string());
			return FAILED;
		}
		if (!confirmed(Text("replace profile ", name, "?").string()))
			return failed("not saved");
	}

	Buffer deploy { };
	if (!read_file(deploy_path, deploy))
		return failed("no model file: ", deploy_path);

	/* Sculpt has the directory only if the image brings presets */
	mkdir(presets_dir, 0755);

	if (!write_file(to.string(), deploy.span()))
		return failed("failed to save ", to.string());

	printf("saved %s\n", name.string());
	return OK;
}


inline int Loeffeli::Profiles::load(Name const &name, bool force, bool yes)
{
	Buffer preset { };
	if (!read_file(path(name).string(), preset))
		return failed("empty profile: ", name.string());

	Buffer deploy { };
	if (!read_file(deploy_path, deploy))
		return failed("no model file: ", deploy_path);

	Node const from    { preset.span() };
	Node const current { deploy.span() };

	if (!from.has_type("deploy"))
		return failed("not a deploy file: ", path(name).string());

	/* the options the deploy needs, e.g., the base and adb */
	if (!force) {
		unsigned count = 0;
		current.for_each_sub_node("option", [&] (Node const &option) {
			Name const option_name = option.attribute_value("name", Name());
			if (!option.attribute_value("required", false) || has_option(from, option_name))
				return;
			if (count++) fprintf(stderr, ", %s", option_name.string());
			else         fprintf(stderr, "profile %s lacks required options: %s",
			                     name.string(), option_name.string());
		});
		if (count) {
			fprintf(stderr, "; use --force\n");
			return FAILED;
		}
	}

	/* without adb_tcp the session over TCP ends, rule of 'lf adb tcp off' */
	char const * const transport = getenv("ADB_TRANSPORT");
	if (!yes && transport && strcmp(transport, "tcp") == 0
	 && has_option(current, "adb_tcp") && !has_option(from, "adb_tcp")) {
		fprintf(stderr, "this session runs over TCP; 'lf profiles load %s --yes' cuts it\n",
		        name.string());
		return FAILED;
	}

	if (!write_file(deploy_path, preset.span()))
		return failed("failed to write ", deploy_path);

	printf("loaded %s\n", name.string());
	return OK;
}


inline int Loeffeli::Profiles::remove(Name const &name)
{
	if (unlink(path(name).string()) != 0)
		return failed("failed to delete ", path(name).string());

	printf("deleted %s\n", name.string());

	Path version { };
	if (!Configs::model_version(version))
		return FAILED;

	Path const saved("/data/config/", version, "/presets/", name);
	if (exists(saved)) {
		if (unlink(saved.string()) != 0)
			return failed("failed to delete ", saved.string());
		printf("removed the saved copy config/%s/presets/%s\n",
		       version.string(), name.string());
	}
	return OK;
}

#endif /* _PROFILES_H_ */
