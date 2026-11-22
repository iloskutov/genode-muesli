/*
 * \brief  Uninstalling depot packages, cleaning the depot
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * The request 'uninstall | name: <child>' (or 'pkg: <user>/pkg/<name>[/
 * <version>]', the one child of /model/deploy that runs this pkg) with the
 * optional 'keep: yes' and 'force: yes' removes the child from
 * /model/deploy, or a UI app from the catalog /model/catalog ('apps.h';
 * a running app also leaves the option /model/option/apps then):
 *
 * - It is refused while other children of /model/deploy route a session to
 *   the child, directly ('+ child <name>') or through an alias of the
 *   deploy ('+ alias <a> | child: <name>', '+ child <a>'): 'failed |
 *   <name> is used by <a>, <b>, use --force'. With 'force: yes' the
 *   dependants stay and stall.
 *
 * - The child is removed with Hid_edit as the Leitzentrale's "remove"
 *   does. The request runs until the child has left the state report
 *   /report/state, so that a new install may take its name again and no
 *   archive is removed under a running child. If it is still there after
 *   'leave_ms' (Main's 'REMOVE_MS'): 'failed | <name> removed from the
 *   deploy, did not stop: archives kept'.
 *
 * - Unless 'keep: yes' is given or another child of /model/deploy runs the
 *   same pkg, Sculpt's depot_remove deletes the pkg from the depot with
 *   every archive no other pkg in the depot lists (depot_remove decides;
 *   a pkg that another pkg of the depot lists stays, '0 archives
 *   removed'). Each removed archive loses its downloaded copy in /public
 *   as well ('download.h'), so that an install downloads it anew.
 *   It is the child 'depot_remove' of the option /model/option/managed
 *   ('gen_children'), with a new 'version' per run:
 *
 *     + child depot_remove | binary: depot_remove | ram: 8M | caps: 200 | version: 3
 *       + config | arch: arm_v8a | report: yes
 *         + vfs | + fs | label: target -> /
 *         + remove | user: mueslitest | pkg: muesli_hello | version: 2026-10-24-a
 *       + connect
 *         + fs target | + child default_fs_rw
 *         + rom vfs.lib.so | + parent | label: vfs.lib.so
 *         + report | + child report
 *
 *   depot_remove does not exit. It is done once it wrote its report
 *   /report/depot_remove/archive_list ('removed | path' per archive),
 *   which may list nothing. The report as it was when the child was added
 *   is kept: a report counts if it differs from that one, or once the
 *   child 'depot_remove' of this run's version was in /report/state (then
 *   any report, also one with the old content that came before; the
 *   stale guard of 'download.h'). Only depot_remove writes the report,
 *   and the child of an earlier run is gone from the option. Its deadline
 *   is 'remove_timeout_s' (top node of /model/manager, default 60); then
 *   the child is gone from the deploy but the archives may be left:
 *   'failed | <name> uninstalled, depot_remove did not finish (see lf
 *   log)'.
 *
 * Answers: 'done | uninstalled <name>, <n> archives removed', '...,
 * archives kept' (keep), '..., pkg kept (used by <other>)', 'uninstalled
 * <name>' (a child without pkg). Refusals: 'not installed: <name|pkg>',
 * 'several children run the pkg: <a>, <b>; name one'. A list of names that
 * does not fit into the answer ends in 'and <n> more'.
 *
 * The request 'clean' removes every pkg from the depot that no child
 * uses, with the archives no remaining pkg lists, also those an
 * 'uninstall' with 'keep: yes' left. depot_remove runs as above with
 * 'remove-all' and a 'keep' per pkg of a child of /model/deploy, of the
 * catalog, of any
 * file in /model/option and of any profile in /model/presets (if there
 * is that directory), and the pkg of the last 'prepare' until its deploy
 * ('install.h'), collected when the request comes, each pkg once; without
 * a version in the path every version is kept. depot_remove keeps the
 * pkgs that a kept pkg lists as well (nested pkgs):
 *
 *   + remove-all
 *     + keep | user: mueslitest | pkg: muesli_hello | version: 2026-10-24-a
 *
 * Refused if one of these files cannot be read or is not a deploy or
 * option file ('cannot read <file>'), if a pkg path is no
 * '<user>/pkg/<name>[/<version>]' ('not a pkg path: <path>') and with
 * more than 'MAX_KEEPS' pkgs: nothing may be removed that a child needs.
 * Done as an uninstall. Answer: 'done | <n> archives removed', at the
 * deadline 'failed | depot_remove did not finish (see lf log)'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _UNINSTALL_H_
#define _UNINSTALL_H_

/* Genode includes */
#include <depot/archive.h>

/* sculpt_manager includes */
#include <vfs.h>
#include <runtime.h>
#include <model/child_exit_state.h>

/* MüesliOS includes */
#include <mueslios/dependants.h>

/* local includes */
#include <request.h>
#include <managed_option.h>
#include <apps.h>
#include <download.h>

namespace Chacheli {

	using namespace Genode;

	class Uninstall;
}


class Chacheli::Uninstall : Noncopyable
{
	public:

		using Answer  = Request::Answer;
		using Message = Request::Message;
		using Name    = Request::Name;
		using Pkg     = Request::Pkg;
		using Arch    = String<32>;

	private:

		using State = Request::State;

		Allocator         &_alloc;
		Sculpt::Vfs       &_vfs;
		Timer::Connection &_timer;
		Requests          &_requests;
		Managed_option    &_managed;
		Apps              &_apps;
		Download          &_download;
		Arch const         _arch;
		uint64_t const     _leave_ms;  /* for the child to leave the state */

		struct Job
		{
			enum class Phase { LEAVING, REMOVING };

			Name     child;
			Pkg      pkg;        /* invalid: no archives to remove */
			Message  kept;       /* answer if no archives are removed */
			Phase    phase;
			unsigned version;    /* of the child 'depot_remove' */
			uint64_t timeout_s;  /* for depot_remove */
			uint64_t deadline;   /* ms, of the phase */
			bool     reported;   /* depot_remove of this run reported */
			bool     clean;      /* 'remove-all' with '_keeps' */
			bool     seen;       /* child of 'version' in the state */
			bool     stale;      /* report with the old content came */
		};

		Constructible<Job> _job { };

		/* pkgs a clean keeps, collected at its start */
		static constexpr unsigned MAX_KEEPS = 64;

		Pkg      _keeps[MAX_KEEPS] { };
		unsigned _keep_count = 0;

		/* report as it was when the child 'depot_remove' was added */
		Constructible<Buffered_node> _old_report { };

		unsigned _version;

		/**
		 * True if 'path' is 'pkg' or a version of it ('pkg' without one)
		 */
		static bool _of_pkg(Pkg const &path, Pkg const &pkg)
		{
			Pkg const prefix { pkg, "/" };
			return path == pkg
			    || !strcmp(path.string(), prefix.string(), prefix.length() - 1);
		}

		void _handle_report(Node const &report)
		{
			if (!_job.constructed() || _job->phase != Job::Phase::REMOVING)
				return;

			if (_job->reported)
				return;

			if (_job->seen || _old_report->differs_from(report)) {
				_job->reported = true;
				log(_what(), ": report taken (", _job->seen ? "child seen" : "new content", ")");
			}
			else
				_job->stale = true;
		}

		void _handle_state(Node const &state)
		{
			if (_job.constructed() && _job->phase == Job::Phase::REMOVING && !_job->seen) {
				Sculpt::Child_exit_state const child { state, "depot_remove" };
				if (child.exists
				 && child.version == Sculpt::Child_exit_state::Version(_job->version)) {
					_job->seen = true;
					if (_job->stale && !_job->reported) {
						_job->reported = true;
						log(_what(), ": report taken (old content, child seen)");
					}
				}
			}
			_update();
		}

		char const *_what() const { return _job->clean ? "clean" : "uninstall"; }

		/**
		 * Add the child 'depot_remove' of a new version to the option
		 */
		void _start_remove()
		{
			_report_handler.with_node([&] (Node const &report) {
				_old_report.construct(_alloc, report); });

			_job->phase    = Job::Phase::REMOVING;
			_job->version  = ++_version;
			_job->deadline = _timer.elapsed_ms() + max(_job->timeout_s, uint64_t(1))*1000;
			_managed.update();
		}

		Sculpt::Vfs::Handler<Uninstall> _report_handler {
			_vfs, "/report/depot_remove/archive_list", *this, &Uninstall::_handle_report };

		Sculpt::Vfs::Handler<Uninstall> _state_handler {
			_vfs, "/report/state", *this, &Uninstall::_handle_state };

		/**
		 * Call 'fn(Node const &child)' for each child of /model/deploy and
		 * of the catalog of the UI apps
		 */
		void _for_each_child(auto const &fn)
		{
			_with_deploy([&] (Node const &deploy) {
				deploy.for_each_sub_node("child", fn); });
			_apps.for_each_child(fn);
		}

		void _with_deploy(auto const &fn)
		{
			try {
				File_content const content { _alloc, _vfs._root, "/model/deploy",
				                             File_content::Limit { 64*1024 } };
				content.node([&] (Node const &deploy) { fn(deploy); });
			}
			catch (...) { }
		}

		/**
		 * Names for an answer, as many as fit into 'room' characters
		 */
		struct List
		{
			size_t   room;
			Message  text  { };
			unsigned count { 0 };
			unsigned more  { 0 };

			void add(Name const &name)
			{
				count++;
				Message const longer = text.valid() ? Message(text, ", ", name)
				                                    : Message(name);
				if (!more && longer.length() - 1 <= room)
					text = longer;
				else
					more++;
			}

			Message string() const
			{
				if (!more)        return text;
				if (!text.valid()) return { more, " children" };
				return { text, " and ", more, " more" };
			}
		};

		/* room of a list in an answer with 'fixed' further characters */
		static size_t _room(size_t fixed)
		{
			size_t const tail = strlen(" and 9999 more"), max = Message::capacity() - 1;
			return (fixed + tail < max) ? max - fixed - tail : 0;
		}

		/**
		 * The children of the deploy that route a session to 'child'
		 */
		List _dependants(Name const &child, size_t room)
		{
			List list { .room = room };
			_with_deploy([&] (Node const &deploy) {
				Mueslios::for_each_dependant(deploy, child, [&] (Name const &name) {
					list.add(name); }); });
			return list;
		}

		/**
		 * Add 'path' to the pkgs a clean keeps
		 *
		 * \return  the refusal, invalid if added or kept already
		 */
		Message _add_keep(String<256> const &path)
		{
			Pkg const pkg { path };

			auto known = [&] (auto const &result) {
				return result.template convert<bool>(
					[&] (auto const &)            { return true;  },
					[&] (Depot::Archive::Unknown) { return false; }); };

			bool const is_pkg = path.length() <= Pkg::capacity()
			                 && Depot::Archive::type(pkg).convert<bool>(
				[&] (Depot::Archive::Type t) { return t == Depot::Archive::PKG; },
				[&] (Depot::Archive::Unknown) { return false; })
			                 && known(Depot::Archive::user(pkg))
			                 && known(Depot::Archive::name(pkg));
			if (!is_pkg)
				return { "not a pkg path: ", path };

			for (unsigned i = 0; i < _keep_count; i++)
				if (_keeps[i] == pkg)
					return { };

			if (_keep_count == MAX_KEEPS)
				return { "more than ", MAX_KEEPS, " pkgs in use" };

			_keeps[_keep_count++] = pkg;
			return { };
		}

		/**
		 * Child of the deploy named 'request.name', or the one child that
		 * runs 'request.pkg' (any version if it names none)
		 *
		 * \return  the refusal, invalid if the child was found
		 */
		Message _resolve(Request const &request, Name &child, Pkg &pkg)
		{
			if (!request.name.valid() && !request.pkg.valid())
				return "uninstall needs a name or a pkg";

			char const * const several = "several children run the pkg: ";
			char const * const one     = "; name one";

			List names { .room = _room(strlen(several) + strlen(one)) };
			_for_each_child([&] (Node const &node) {
				Name const name  = node.attribute_value("name", Name());
				Pkg  const path  = node.attribute_value("pkg",  Pkg());
				bool const match = request.name.valid()
				                 ? (name == request.name)
				                 : (path.valid() && _of_pkg(path, request.pkg));
				if (!match)
					return;
				names.add(name);
				child = name;
				pkg   = path;
			});

			if (names.count == 0)
				return { "not installed: ", request.name.valid() ? Pkg(request.name)
				                                                   : request.pkg };
			if (names.count > 1)
				return { several, names.string(), one };

			return { };
		}

		/**
		 * Another child of the deploy or the catalog that runs 'pkg',
		 * invalid if none
		 */
		Name _other_user(Pkg const &pkg)
		{
			Name user { };
			_for_each_child([&] (Node const &node) {
				if (!user.valid() && node.attribute_value("pkg", Pkg()) == pkg)
					user = node.attribute_value("name", Name()); });
			return user;
		}

		/* in the deploy or the catalog */
		bool _in_deploy(Name const &child)
		{
			bool result = false;
			_for_each_child([&] (Node const &node) {
				if (node.attribute_value("name", Name()) == child)
					result = true; });
			return result;
		}

		bool _in_state(Name const &child)
		{
			bool result = false;
			_state_handler.with_node([&] (Node const &state) {
				result = Sculpt::Child_exit_state(state, child).exists; });
			return result;
		}

		void _finish(Answer const &answer)
		{
			bool const removing = (_job->phase == Job::Phase::REMOVING);
			_job.destruct();
			if (removing)
				_managed.update();
			_requests.finish(answer);
		}

		void _update()
		{
			if (!_job.constructed())
				return;

			Job &job = *_job;
			uint64_t const now = _timer.elapsed_ms();

			if (job.phase == Job::Phase::LEAVING) {
				bool const left = !_in_state(job.child);
				if (!left && now < job.deadline)
					return;

				if (!left) {
					warning("uninstall: '", job.child, "' did not stop, archives kept");
					_finish({ State::FAILED, { job.child, " removed from the deploy, "
					                           "did not stop: archives kept" } });
					return;
				}

				if (!job.pkg.valid()) {
					_finish({ State::DONE, job.kept });
					return;
				}

				log("uninstall: removing ", job.pkg, " from the depot");
				_start_remove();
				return;
			}

			/* REMOVING */
			char const * const what = _what();
			if (job.reported) {
				unsigned count = 0;
				_report_handler.with_node([&] (Node const &report) {
					report.for_each_sub_node("removed", [&] (Node const &removed) {
						Pkg const path = removed.attribute_value("path", Pkg());
						log(what, ": removed ", path);
						_download.remove_downloaded(Download::Path(path));
						count++; }); });
				if (job.clean)
					_finish({ State::DONE, { count, " archives removed" } });
				else
					_finish({ State::DONE, { "uninstalled ", job.child, ", ", count,
					                         " archives removed" } });
				return;
			}

			if (now >= job.deadline) {
				if (job.clean) {
					warning("clean: depot_remove did not report");
					_finish({ State::FAILED, "depot_remove did not finish (see lf log)" });
					return;
				}
				warning("uninstall: depot_remove did not report for ", job.pkg);
				_finish({ State::FAILED, { job.child, " uninstalled, depot_remove "
				                           "did not finish (see lf log)" } });
			}
		}

	public:

		/**
		 * Constructor
		 *
		 * \param last_version  highest version of a 'depot_remove' child seen
		 * \param leave_ms      for the child to leave the state report
		 */
		Uninstall(Allocator &alloc, Sculpt::Vfs &vfs, Timer::Connection &timer,
		          Requests &requests, Managed_option &managed, Apps &apps,
		          Download &download, unsigned last_version, uint64_t leave_ms)
		:
			_alloc(alloc), _vfs(vfs), _timer(timer), _requests(requests),
			_managed(managed), _apps(apps), _download(download),
			_arch(download.arch()), _leave_ms(leave_ms),
			_version(last_version)
		{ }

		bool busy() const { return _job.constructed(); }

		/**
		 * Request 'uninstall'
		 *
		 * \param timeout_s  for depot_remove
		 */
		Answer uninstall(Request const &request, uint64_t timeout_s)
		{
			Name child { };
			Pkg  pkg   { };
			Message const refusal = _resolve(request, child, pkg);
			if (refusal.valid())
				return { State::FAILED, refusal };

			char const * const used  = " is used by ";
			char const * const force = ", use --force";

			List const dependants =
				_dependants(child, _room(child.length() - 1 + strlen(used) + strlen(force)));
			if (dependants.count && !request.force)
				return { State::FAILED, { child, used, dependants.string(), force } };

			_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
				edit.remove({ "deploy | : child ", child }); });

			/* a UI app: out of the catalog, out of the option of the running apps */
			if (_apps.installed(child))
				_apps.remove(child);

			if (_in_deploy(child))
				return { State::FAILED, "cannot write /model/deploy" };

			log("uninstall: '", child, "' removed from the deploy",
			    dependants.count ? Message(" (used by ", dependants.string(), ")") : Message());

			Message kept { "uninstalled ", child };
			Name const user = pkg.valid() ? _other_user(pkg) : Name();
			if (request.keep && pkg.valid())
				kept = Message(kept, ", archives kept");
			else if (user.valid())
				kept = Message(kept, ", pkg kept (used by ", user, ")");

			bool const remove = pkg.valid() && !request.keep && !user.valid();

			_job.construct(Job {
				.child     = child,
				.pkg       = remove ? pkg : Pkg(),
				.kept      = kept,
				.phase     = Job::Phase::LEAVING,
				.version   = 0,
				.timeout_s = timeout_s,
				.deadline  = _timer.elapsed_ms() + _leave_ms,
				.reported  = false,
				.clean     = false,
				.seen      = false,
				.stale     = false });

			return { State::RUNNING, { "uninstalling ", child } };
		}

		/**
		 * Request 'clean'
		 *
		 * \param timeout_s  for depot_remove
		 * \param prepared   pkg of the last 'prepare', invalid if none
		 */
		Answer clean(uint64_t timeout_s, Pkg const &prepared)
		{
			_keep_count = 0;

			Message refusal = prepared.valid() ? _add_keep(prepared) : Message();

			/* keep the pkgs of the children of 'file', of top node 'type' */
			auto collect = [&] (Directory::Path const &file, char const *type) {
				try {
					File_content const content { _alloc, _vfs._root, file,
					                             File_content::Limit { 1024*1024 } };
					content.node([&] (Node const &node) {
						if (!node.has_type(type)) {
							refusal = Message("cannot read ", file);
							return;
						}
						node.for_each_sub_node("child", [&] (Node const &child) {
							if (refusal.valid() || !child.has_attribute("pkg"))
								return;
							refusal = _add_keep(child.attribute_value("pkg", String<256>())); });
					});
				}
				catch (...) { refusal = Message("cannot read ", file); }
			};

			if (!refusal.valid())
				collect("/model/deploy", "deploy");

			/* the UI apps of the catalog */
			_apps.for_each_child([&] (Node const &child) {
				if (!refusal.valid() && child.has_attribute("pkg"))
					refusal = _add_keep(child.attribute_value("pkg", String<256>())); });

			/* every file of 'dir' */
			auto collect_dir = [&] (char const *dir, char const *type) {
				try {
					Directory const files { _vfs._root, dir };
					files.for_each_entry([&] (Directory::Entry const &entry) {
						if (!refusal.valid() && entry.name() != "." && entry.name() != "..")
							collect(Directory::join(dir, entry.name()), type); });
				}
				catch (...) { refusal = Message("cannot read ", dir); }
			};

			if (!refusal.valid())
				collect_dir("/model/option", "option");

			/* Sculpt has /model/presets only with presets, 'lf profiles save' */
			if (!refusal.valid() && _vfs._root.directory_exists("/model/presets"))
				collect_dir("/model/presets", "deploy");

			if (refusal.valid())
				return { State::FAILED, refusal };

			_job.construct(Job {
				.child     = { },
				.pkg       = { },
				.kept      = { },
				.phase     = Job::Phase::LEAVING,
				.version   = 0,
				.timeout_s = timeout_s,
				.deadline  = 0,
				.reported  = false,
				.clean     = true,
				.seen      = false,
				.stale     = false });

			log("clean: removing the pkgs no child uses, ", _keep_count, " kept");
			_start_remove();

			return { State::RUNNING, "cleaning the depot" };
		}

		/**
		 * Periodic check of the deadlines
		 */
		void tick() { _update(); }

		/**
		 * Generate the child 'depot_remove' into the option
		 */
		void gen_children(Generator &g) const
		{
			if (!_job.constructed() || _job->phase != Job::Phase::REMOVING)
				return;

			Job const &job = *_job;

			auto element = [&] (auto const &result) {
				return result.template convert<Pkg>(
					[&] (auto const &value)     { return Pkg(value); },
					[&] (Depot::Archive::Unknown) { return Pkg(); }); };

			g.node("child", [&] {
				Sculpt::gen_child_attr(g, Sculpt::Child_name { "depot_remove" },
				                       Sculpt::Binary_name { "depot_remove" },
				                       Cap_quota { 200 }, Ram_quota { 8*1024*1024 },
				                       Sculpt::Priority::STORAGE);
				g.attribute("version", job.version);

				auto gen_pkg = [&] (Pkg const &pkg) {
					Pkg const version = element(Depot::Archive::version(pkg));
					g.attribute("user", element(Depot::Archive::user(pkg)));
					g.attribute("pkg",  element(Depot::Archive::name(pkg)));
					if (version.valid())
						g.attribute("version", version); };

				g.node("config", [&] {
					g.attribute("arch",   _arch);
					g.attribute("report", "yes");
					g.node("vfs", [&] {
						g.node("fs", [&] { g.attribute("label", "target -> /"); }); });
					if (job.clean)
						g.node("remove-all", [&] {
							for (unsigned i = 0; i < _keep_count; i++)
								g.node("keep", [&] { gen_pkg(_keeps[i]); }); });
					else
						g.node("remove", [&] { gen_pkg(job.pkg); });
				});

				g.tabular_node("connect", [&] {
					Sculpt::gen_named_node(g, "fs", "target", [&] {
						Sculpt::gen_named_node(g, "child", "default_fs_rw"); });
					Sculpt::connect_parent_rom(g, "vfs.lib.so");
					Sculpt::connect_report(g);
				});
			});
		}
};

#endif /* _UNINSTALL_H_ */
