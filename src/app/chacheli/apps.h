/*
 * \brief  The installed UI apps and the running ones
 * \author Ivan Loskutov
 * \date   2026-11-15
 *
 * A pkg with an 'app' file is a UI app. Its install ('install.h')
 * does not add it to /model/deploy but to the catalog /model/catalog, as
 * the child the deploy would get, with the title and colour of its 'app'
 * file:
 *
 *   catalog
 *   + app phone | title: Phone | color: #43a047
 *     + child phone | pkg: iloskutov_pixel7/pkg/phone/2026-11-13 | priority: default
 *       + connect
 *         + gui | + child faenschterli
 *         ...
 *
 * The shell (Fänschterli with 'apps: names') reads the catalog as ROM
 * and shows the apps; a tap makes it report the names of the apps that
 * shall run, at the path 'apps_report' of /model/manager below /report
 * (default 'channel/apps', the shell's report 'apps' as a channel,
 * 'install.h'):
 *
 *   apps
 *   + app phone
 *
 * Chacheli writes the option /model/option/apps with the children of the
 * catalog entries of these names, anew whenever the catalog or the report
 * changes, and depot_deploy starts and stops them. So the shell starts
 * nothing that is not installed, with no routes but those granted at the
 * install. A name the catalog does not have is ignored.
 *
 * lf starts and stops an app in the same way (requests 'app_start' and
 * 'app_stop' with its 'name', 'lf apps'): Chacheli keeps the names lf
 * started and adds them to those of the shell's report. The shell takes
 * such an app as running once its window is there, so it reports it too;
 * when the shell stops it then (the name leaves the report), Chacheli
 * forgets that lf started it.
 *
 * Before a reboot, 'stop_all' stops every app and keeps them stopped
 * whatever the shell reports; 'running' tells whether one of them is
 * still in the runtime's state report.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _APPS_H_
#define _APPS_H_

/* sculpt_manager includes */
#include <vfs.h>
#include <model/child_exit_state.h>

namespace Chacheli {

	using namespace Genode;

	class Apps;
}


class Chacheli::Apps : Noncopyable
{
	public:

		using Name = String<64>;
		using Path = Sculpt::Vfs::Path;

		static constexpr char const *catalog_path = "/model/catalog";
		static constexpr char const *option_path  = "/model/option/apps";

	private:

		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;

		Path _report_path { "/report/channel/apps" };

		char _buf[32*1024] { };

		/* the apps started by lf */
		static constexpr unsigned MAX_STARTED = 16;
		Name     _started[MAX_STARTED] { };
		bool     _reported[MAX_STARTED] { };  /* seen in the shell's report */
		unsigned _num_started = 0;

		/* forget the apps of lf that the shell reported and now stopped */
		void _sync_started(Node const &running)
		{
			for (unsigned i = 0; i < _num_started; ) {
				bool in_report = false;
				running.for_each_sub_node("app", [&] (Node const &app) {
					if (app.attribute_value("name", Name()) == _started[i])
						in_report = true; });

				if (in_report || !_reported[i]) {
					_reported[i] |= in_report;
					i++;
					continue;
				}
				--_num_started;
				_started[i]  = _started[_num_started];
				_reported[i] = _reported[_num_started];
				_started[_num_started]  = Name();
				_reported[_num_started] = false;
			}
		}

		bool _lf_started(Name const &name) const
		{
			for (unsigned i = 0; i < _num_started; i++)
				if (_started[i] == name) return true;
			return false;
		}

		bool _halted = false;   /* all apps stopped for a reboot */

		/* the content of the option file as written last */
		size_t _written = 0;
		char   _last[sizeof(_buf)] { };

		void _with_catalog(auto const &fn)
		{
			try {
				File_content const content { _alloc, _vfs._root, catalog_path,
				                             File_content::Limit { 64*1024 } };
				content.node([&] (Node const &catalog) { fn(catalog); });
			}
			catch (...) { }
		}

		void _write(char const *path, Span const &content)
		{
			try {
				New_file file { _vfs._root, path, { } };
				if (file.append(content.start, content.num_bytes) != New_file::Append_result::OK)
					warning("apps: write error on ", path);
			}
			catch (...) { warning("apps: cannot write ", path); }
		}

		void _update(Node const &running)
		{
			if (running.has_type("apps"))
				_sync_started(running);

			if (_halted) {
				static char const empty[] = "option\n-\n";
				if (_written != sizeof(empty) - 1 || memcmp(_last, empty, _written)) {
					memcpy(_last, empty, sizeof(empty) - 1);
					_written = sizeof(empty) - 1;
					_write(option_path, Span(empty, _written));
				}
				return;
			}

			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, "option", [&] (Generator &g) {
					_with_catalog([&] (Node const &catalog) {
						auto add = [&] (Name const &name) {
							catalog.for_each_sub_node("app", [&] (Node const &entry) {
								if (entry.attribute_value("name", Name()) != name)
									return;
								entry.with_optional_sub_node("child", [&] (Node const &child) {
									g.append_node(child); }); }); };
						running.for_each_sub_node("app", [&] (Node const &app) {
							Name const name = app.attribute_value("name", Name());
							if (!_lf_started(name))
								add(name); });
						for (unsigned i = 0; i < _num_started; i++)
							add(_started[i]); }); });

			result.with_result(
				[&] (size_t num_bytes) {
					if (num_bytes == _written && !memcmp(_buf, _last, num_bytes))
						return;
					memcpy(_last, _buf, num_bytes);
					_written = num_bytes;
					_write(option_path, Span(_buf, num_bytes)); },
				[&] (Buffer_error) { warning("apps: buffer exceeded for ", option_path); });
		}

		void _handle(Node const &)
		{
			bool reported = false;
			if (_report_handler.constructed())
				_report_handler->with_node([&] (Node const &running) {
					reported = true;
					_update(running); });

			/* no shell's report (yet): no app runs */
			if (!reported)
				_update(Node());
		}

		Sculpt::Vfs::Handler<Apps> _catalog_handler {
			_vfs, catalog_path, *this, &Apps::_handle };

		Constructible<Sculpt::Vfs::Handler<Apps>> _report_handler { };

	public:

		Apps(Allocator &alloc, Sculpt::Vfs &vfs) : _alloc(alloc), _vfs(vfs)
		{
			/* an empty catalog to append to */
			bool exists = false;
			try { exists = _vfs._root.file_exists(catalog_path); } catch (...) { }
			if (!exists) {
				static char const empty[] = "catalog\n-\n";
				_write(catalog_path, Span(empty, sizeof(empty) - 1));
			}
		}

		/**
		 * The path of the shell's report below /report ('apps_report')
		 */
		void report_path(Path const &path)
		{
			Path const full { "/report/", path };
			if (_report_handler.constructed() && full == _report_path)
				return;

			_report_path = full;
			_report_handler.construct(_vfs, _report_path, *this, &Apps::_handle);
			_handle(Node());
		}

		enum class Start_result { OK, NOT_INSTALLED, TOO_MANY };

		/**
		 * Start the app 'name' for lf, as if the shell reported it
		 */
		Start_result start(Name const &name)
		{
			if (!installed(name))
				return Start_result::NOT_INSTALLED;
			if (!_lf_started(name)) {
				if (_num_started == MAX_STARTED)
					return Start_result::TOO_MANY;
				_reported[_num_started]  = false;
				_started[_num_started++] = name;
			}
			_handle(Node());
			return Start_result::OK;
		}

		/**
		 * Stop the app 'name' lf started, false if lf did not start it
		 */
		bool stop(Name const &name)
		{
			for (unsigned i = 0; i < _num_started; i++) {
				if (_started[i] != name)
					continue;
				--_num_started;
				_started[i]  = _started[_num_started];
				_reported[i] = _reported[_num_started];
				_started[_num_started]  = Name();
				_reported[_num_started] = false;
				_handle(Node());
				return true;
			}
			return false;
		}

		/**
		 * Stop all apps until the reboot
		 */
		void stop_all()
		{
			_halted = true;
			_handle(Node());
		}

		/**
		 * Whether a child of the catalog is in the runtime's state report
		 */
		bool running(Node const &state)
		{
			bool result = false;
			for_each_child([&] (Node const &child) {
				Sculpt::Child_exit_state const s {
					state, child.attribute_value("name", Sculpt::Child_exit_state::Name()) };
				if (s.exists)
					result = true; });
			return result;
		}

		/**
		 * Whether the catalog has an app 'name'
		 */
		bool installed(Name const &name)
		{
			bool result = false;
			_with_catalog([&] (Node const &catalog) {
				catalog.for_each_sub_node("app", [&] (Node const &app) {
					if (app.attribute_value("name", Name()) == name)
						result = true; }); });
			return result;
		}

		/**
		 * Call 'fn(Node const &child)' for the child of each catalog entry
		 */
		void for_each_child(auto const &fn)
		{
			_with_catalog([&] (Node const &catalog) {
				catalog.for_each_sub_node("app", [&] (Node const &app) {
					app.with_optional_sub_node("child", [&] (Node const &child) {
						fn(child); }); }); });
		}

		/**
		 * Add an app to the catalog, 'fn(Generator &)' generates its child
		 */
		void add(Name const &name, String<64> const &title, String<16> const &color,
		         auto const &fn)
		{
			_vfs.edit(catalog_path, [&] (Hid_edit &edit) {
				edit.append("catalog", [&] (Generator &g) {
					g.node("app", [&] {
						g.attribute("name", name);
						if (title.valid()) g.attribute("title", title);
						if (color.valid()) g.attribute("color", color);
						fn(g); }); }); });
		}

		void remove(Name const &name)
		{
			_vfs.edit(catalog_path, [&] (Hid_edit &edit) {
				edit.remove({ "catalog | : app ", name }); });
		}
};

#endif /* _APPS_H_ */
