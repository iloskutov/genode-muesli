/*
 * \brief  Installing depot packages with routes
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * The Leitzentrale's "+ install" flow without a GUI, in two requests, with
 * sculpt_manager's parts ('Component', 'Connection', 'Service',
 * 'Runtime_config', by include path) and its steps
 * ('Runtime_state::new_construction', '_query_depot',
 * 'trigger_pkg_download', 'launch_construction'):
 *
 * 'prepare | pkg: <user>/pkg/<name>/<version>' queries the blueprint of the
 * pkg with depot_query (/model/child/depot_query, written whole with
 * 'managed: yes' so that 'lf configs' leaves it alone; its answer is
 * /report/depot_query/blueprint), downloads the pkg and its archives if
 * the blueprint misses them ('Download::download'), queries again and
 * answers with the pkg's resources, a free child name ('name', 'name.2', ...
 * as 'new_construction') and per requirement of its runtime the services
 * of that type ('Runtime_config::for_each_service' over the runtime config
 * /report/runtime: parent services, default_fs_rw, the 'provides' of the
 * children; Sculpt's component_add_widget.h):
 *
 *   request | id: 9 | action: prepare | state: done | message: prepared muesli_hello
 *           | pkg: mueslitest/pkg/muesli_hello/2026-10-24-a | name: muesli_hello
 *           | ram: 4M | caps: 200
 *   + requirement fs:data | type: fs | label: data
 *     + candidate default_fs_rw | info: used file system
 *     + candidate ram_fs        | info: ram fs
 *
 * A requirement is '<type>' or '<type>:<label>', a candidate '<server>' or
 * '<server>:<label>' ('parent' for a service of the parent). The answer
 * repeats the request's 'action' ('request.h'); its 'pkg' is the
 * payload's, the path of the request (never cut, a longer one is refused
 * as 'pkg too long'), which lf compares with the one it sent.
 *
 * 'deploy | pkg | name | ram | caps | priority' with sub nodes
 * '+ route <requirement> | candidate: <id>' (one per requirement, with
 * 'path: /<dir>' a directory of a file system, the route's
 * 'prepend_resource' as the Leitzentrale's choice of a directory) appends
 * the child to /model/deploy as 'launch_construction' does:
 *
 *   + child muesli_hello | pkg: mueslitest/pkg/muesli_hello/2026-10-24-a | priority: default
 *     + connect
 *       + fs data | + child default_fs_rw
 *
 * ('ram'/'caps' only if they differ from the pkg's; no affinity,
 * cpu_placer places the threads). A Mesa app's driver, the ROM
 * 'mesa26_gpu.lib.so', follows its 'gpu', so that the two always match: it
 * comes from the GPU server if that one provides ROMs (the pkg
 * 'mesa26_gpu-softpipe', with a dummy GPU), else from the child that
 * provides ROMs and routes its own Gpu to that server (the pkg
 * 'mesa26_gpu-panfrost' of 'panthor_gpu'):
 *
 *       + gpu                   | + child panthor_gpu
 *       + rom mesa26_gpu.lib.so | + child mesa26_gpu-panfrost
 *
 * A UI app whose 'gpu' has no such driver is refused ('no Mesa driver for
 * <server>').
 *
 * A named ROM or report routed to the system's report server 'report' is a
 * channel: the file /report/channel/<name>, which one pkg reports and
 * others read without naming each other (lf's rules route them so):
 *
 *       + report call_state | + child report | label: channel -> call_state
 *       + rom    call_state | + child report | label: channel/call_state
 *
 * The ROMs of the shell, the pkg that reports the channel of the apps
 * ('apps_report' of /model/manager), come from the server 'shell_rom' of
 * /model/manager instead, if given: an fs_rom of their own on /report, so
 * that a ROM server stuck by another pkg leaves the shell working:
 *
 *       + rom    call_state | + child shell_reports | label: channel/call_state
 *
 * Except the report 'state': the state report of a pkg that is an init
 * (with its children's RAM) keeps its label, the file
 * /report/<child>/state, which 'lf components' shows as the child's tree:
 *
 *       + report state | + child report
 *
 * With 'app: yes' (lf found an 'app' file in the
 * pkg) and its 'title' and 'color', the child goes to the catalog of the
 * UI apps instead ('apps.h'), the answer is 'done' at once: the shell
 * starts it. It is done once the child is in the state report with all its
 * sessions (not 'incomplete') and the runtime config has it as 'start'. If it is not by 'deploy_timeout_s'
 * (top node of /model/manager, default 30), the child is removed again and
 * the answer is 'failed' with the reason depot_deploy reports for the
 * stalled child. Deploy needs the prepared pkg (the last 'prepare').
 *
 * With 'replace: yes' the 'name' is that of an installed child (another
 * version of the pkg, lf's 'update'), which the new one replaces: in the
 * catalog at once; in /model/deploy the former child is removed first and
 * the new one added once the former left the runtime and the state (so
 * that its name is free and the check above sees the new one), by
 * 'deploy_timeout_s' as well, else 'failed | <name> did not stop'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INSTALL_H_
#define _INSTALL_H_

/* sculpt_manager includes */
#include <vfs.h>
#include <model/component.h>
#include <model/runtime_config.h>
#include <model/child_exit_state.h>

/* local includes */
#include <request.h>
#include <download.h>
#include <apps.h>

namespace Chacheli {

	using namespace Genode;

	class Install;
}


class Chacheli::Install : Noncopyable
{
	/* whether 'path' has a '..' */
	static bool _has_dotdot(Sculpt::Path const &path)
	{
		char const *p = path.string();
		for (; *p; p++)
			if (p[0] == '.' && p[1] == '.')
				return true;
		return false;
	}

	public:

		using Answer  = Request::Answer;
		using Message = Request::Message;
		using Pkg     = Sculpt::Component::Path;
		using Name    = Sculpt::Start_name;
		using Id      = String<100>;

	private:

		using State     = Request::State;
		using Component = Sculpt::Component;
		using Service   = Sculpt::Service;

		Allocator         &_alloc;
		Sculpt::Vfs       &_vfs;
		Timer::Connection &_timer;
		Download          &_download;
		Requests          &_requests;
		Apps              &_apps;

		Sculpt::Runtime_config _runtime_config { _alloc };

		/* the server of the shell's channel ROMs, the shell's channel 'apps' */
		Name _shell_rom { }, _apps_channel { };

		/* the pkg of the last 'prepare' with its blueprint */
		Constructible<Component> _construction { };

		struct Prepare_job
		{
			enum class Phase { QUERY, DOWNLOAD };

			Phase    phase;
			bool     downloaded;
			uint64_t deadline;  /* ms */
		};

		Constructible<Prepare_job> _prepare { };

		struct Deploy_job
		{
			Name          name;
			uint64_t      deadline;  /* ms */
			bool          leaving;   /* the former child of 'replace' */
			String<32>    priority;
			size_t        ram, caps;
		};

		Constructible<Deploy_job> _deploy { };

		unsigned long _query_version = 0;

		char _buf[64*1024] { };  /* the answer to 'prepare': per requirement its candidates */

		/**
		 * Requirement id, '<type>' or '<type>:<label>'
		 */
		static Id _requirement_id(Sculpt::Connection const &conn)
		{
			char const * const type = Service::node_type(conn.required);
			return conn.required_name.valid() ? Id(type, ":", conn.required_name)
			                                  : Id(type);
		}

		/**
		 * Candidate id, '<server>[:<label>]', 'parent[:<label>]'
		 */
		static Id _candidate_id(Service const &service)
		{
			Id const server = service.server.valid() ? Id(service.server) : Id("parent");
			return service.name.valid() ? Id(server, ":", service.name) : server;
		}

		void _write(char const *path, char const *type, auto const &fn)
		{
			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, type, fn);

			result.with_result(
				[&] (size_t num_bytes) {
					try {
						New_file file { _vfs._root, path, { } };
						if (file.append(_buf, num_bytes) != New_file::Append_result::OK)
							warning("install: write error on ", path);
					}
					catch (...) { warning("install: cannot write ", path); }
				},
				[&] (Buffer_error) { warning("install: buffer exceeded for ", path); });
		}

		/**
		 * Ask depot_query for the blueprint of the prepared pkg anew
		 */
		void _query()
		{
			_query_version++;
			_write("/model/child/depot_query", "query", [&] (Generator &g) {
				g.attribute("managed", "yes");
				g.attribute("arch",    _download.arch());
				g.attribute("version", _query_version);
				g.node("blueprint", [&] {
					g.attribute("pkg", _construction->path); }); });
		}

		bool _child_in_deploy(Name const &name)
		{
			bool result = false;
			try {
				File_content const content { _alloc, _vfs._root, "/model/deploy",
				                             File_content::Limit { 64*1024 } };
				content.node([&] (Node const &deploy) {
					deploy.for_each_sub_node("child", [&] (Node const &child) {
						if (child.attribute_value("name", Name()) == name)
							result = true; }); });
			}
			catch (...) { }
			return result;
		}

		bool _child_in_state(Name const &name, bool &exists)
		{
			exists = false;
			_state_handler.with_node([&] (Node const &state) {
				exists = Sculpt::Child_exit_state(state, name).exists; });
			return exists;
		}

		/**
		 * True if child 'name' is in the state report with all its
		 * sessions (not 'state: incomplete')
		 */
		bool _complete_in_state(Name const &name)
		{
			bool result = false;
			_state_handler.with_node([&] (Node const &state) {
				state.for_each_sub_node("child", [&] (Node const &child) {
					if (child.attribute_value("name", Name()) == name
					 && child.attribute_value("state", String<16>()) != "incomplete")
						result = true; }); });
			return result;
		}

		bool _in_use(Name const &name)
		{
			bool in_state = false;
			return _runtime_config.present_in_runtime(name)
			    || _child_in_state(name, in_state)
			    || _child_in_deploy(name)
			    || _apps.installed(name);
		}

		/**
		 * Free child name for the prepared pkg ('new_construction')
		 */
		Name _free_name()
		{
			Name const base = _construction->name;
			Name name = base;
			for (unsigned cnt = 1; _in_use(name); )
				name = Name(base, ".", ++cnt);
			return name;
		}

		void _finish_prepare(Answer const &answer)
		{
			_prepare.destruct();
			if (answer.state == State::FAILED)
				_construction.destruct();
			_requests.finish(answer);
		}

		void _finish_prepared()
		{
			Component const &c = *_construction;
			Name const name = _free_name();

			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, "payload", [&] (Generator &g) {
					g.attribute("pkg",  c.path);
					g.attribute("name", name);
					g.attribute("ram",  String<32>(Num_bytes { c.ram }));
					g.attribute("caps", c.caps);

					c.connect.for_each([&] (Sculpt::Connection const &conn) {
						g.node("requirement", [&] {
							g.attribute("name", _requirement_id(conn));
							g.attribute("type", Service::node_type(conn.required));
							if (conn.required_name.valid())
								g.attribute("label", conn.required_name);

							_runtime_config.for_each_service([&] (Service const &service) {
								if (service.type != conn.required)
									return;
								g.node("candidate", [&] {
									g.attribute("name", _candidate_id(service));
									g.attribute("info", service.info); }); });
						});
					});
				});

			log("install: ", c.path, " prepared as '", name, "'");

			_prepare.destruct();

			result.with_result(
				[&] (size_t num_bytes) {
					_requests.finish({ State::DONE, { "prepared ", name } },
					                 Node(Span(_buf, num_bytes))); },
				[&] (Buffer_error) {
					_construction.destruct();
					_requests.finish({ State::FAILED, "too many route candidates" }); });
		}

		void _handle_blueprint(Node const &blueprint)
		{
			if (!_prepare.constructed()
			 || _prepare->phase != Prepare_job::Phase::QUERY
			 || blueprint.attribute_value("version", 0ul) != _query_version)
				return;

			_construction->try_apply_blueprint(blueprint);
			Component::Blueprint_info const info = _construction->blueprint_info;

			if (!info.known)
				return;

			if (info.ready_to_deploy()) {
				_finish_prepared();
				return;
			}

			if (_prepare->downloaded) {
				Download::State const failure = _download.failure();
				_finish_prepare({ State::FAILED, failure.valid()
					? Download::failure_message(failure)
					: Message("pkg incomplete after the download: ", _construction->path) });
				return;
			}

			log("install: downloading ", _construction->path);
			_prepare->phase = Prepare_job::Phase::DOWNLOAD;
			_download.download(_construction->path);
		}

		void _handle_runtime(Node const &config)
		{
			/* nothing is selected, the storage target is not looked at */
			_runtime_config.update_from_node(config, Sculpt::Storage_target { });
			_update_deploy();
		}

		void _handle_state(Node const &) { _update_deploy(); }

		Sculpt::Vfs::Handler<Install> _blueprint_handler {
			_vfs, "/report/depot_query/blueprint", *this, &Install::_handle_blueprint };

		Sculpt::Vfs::Handler<Install> _runtime_handler {
			_vfs, "/report/runtime", *this, &Install::_handle_runtime };

		Sculpt::Vfs::Handler<Install> _state_handler {
			_vfs, "/report/state", *this, &Install::_handle_state };

		/**
		 * Why depot_deploy reports child 'name' stalled, invalid if it does
		 * not
		 */
		Message _stalled_reason(Name const &name) const
		{
			Message reason { };
			_runtime_config.for_each_stalled([&] (Node const &stalled) {
				if (stalled.attribute_value("name", Name()) != name)
					return;
				reason = "stalled";
				stalled.with_optional_sub_node("deploy", [&] (Node const &deploy) {
					if (deploy.has_sub_node("pkg_missing"))      reason = "pkg missing";
					if (deploy.has_sub_node("pkg_undiscovered")) reason = "pkg not discovered";
					if (deploy.has_sub_node("pkg_corrupt"))      reason = "pkg corrupt";
					deploy.with_optional_sub_node("deps", [&] (Node const &deps) {
						deps.for_each_sub_node([&] (Node const &dep) {
							Name const server = dep.attribute_value("name", Name());
							if (dep.has_type("missing_server"))
								reason = Message("missing server ", server);
							if (dep.has_type("stalled_server"))
								reason = Message("server ", server, " not ready");
						}); });
				});
			});
			return reason;
		}

		/**
		 * The child node of the prepared pkg with its selected services
		 */
		void _gen_child(Generator &g, Name const &name, String<32> const &priority,
		                size_t ram, size_t caps)
		{
			Component &c = *_construction;
			g.node("child", [&] {
				g.attribute("name",     name);
				g.attribute("pkg",      c.path);
				g.attribute("priority", priority);
				if (ram && ram != c.ram)
					g.attribute("ram", String<32>(Num_bytes { ram }));
				if (caps && caps != c.caps)
					g.attribute("caps", caps);

				bool shell = false;
				c.connect.for_each([&] (Sculpt::Connection const &conn) {
					if (conn.required == Service::Type::REPORT
					 && conn.required_name == _apps_channel && _channel(conn))
						shell = true; });

				Name const rom_server = (shell && _shell_rom.valid())
				                      ? _shell_rom : Name("report");

				g.tabular_node("connect", [&] {
					c.connect.for_each([&] (Sculpt::Connection const &conn) {
						if (!_gen_channel(g, conn, rom_server))
							conn.generate(g); });
					_gen_mesa_driver(g, c); });
			});
		}

		/**
		 * Whether 'conn' is a named ROM or report to the report server
		 */
		static bool _channel(Sculpt::Connection const &conn)
		{
			bool const rom = (conn.required == Service::Type::ROM);
			return (rom || conn.required == Service::Type::REPORT)
			    && conn.required_name.valid() && conn.required_name != "state"
			    && conn.selected_service.constructed()
			    && conn.selected_service->server == "report"
			    && !conn.selected_service->name.valid();
		}

		/**
		 * A named ROM or report to the report server as its channel, a ROM
		 * from 'rom_server'
		 *
		 * \return  false if 'conn' is no channel
		 */
		static bool _gen_channel(Generator &g, Sculpt::Connection const &conn,
		                         Name const &rom_server)
		{
			if (!_channel(conn))
				return false;

			bool const rom = (conn.required == Service::Type::ROM);
			g.node(Service::node_type(conn.required), [&] {
				g.attribute("name", conn.required_name);
				g.node("child", [&] {
					g.attribute("name",  rom ? rom_server : Name("report"));
					g.attribute("label", rom ? Id("channel/",    conn.required_name)
					                         : Id("channel -> ", conn.required_name)); }); });
			return true;
		}

		/**
		 * Server of the ROM 'mesa26_gpu.lib.so' of a client whose 'gpu' goes
		 * to 'gpu_server', invalid if there is none
		 */
		Name _mesa_driver(Name const &gpu_server) const
		{
			if (!gpu_server.valid())
				return { };

			bool roms = false;
			_runtime_config.for_each_service([&] (Service const &service) {
				if (service.server == gpu_server && service.type == Service::Type::ROM)
					roms = true; });
			if (roms)
				return gpu_server;

			/* the child that provides ROMs and routes its Gpu to the server */
			Name driver { };
			_runtime_handler.with_node([&] (Node const &config) {
				config.for_each_sub_node("start", [&] (Node const &start) {
					bool provides_roms = false, of_gpu = false;
					start.with_optional_sub_node("provides", [&] (Node const &provides) {
						provides.for_each_sub_node("service", [&] (Node const &service) {
							if (service.attribute_value("name", Name()) == "ROM")
								provides_roms = true; }); });
					start.with_optional_sub_node("route", [&] (Node const &route) {
						route.for_each_sub_node("service", [&] (Node const &service) {
							if (service.attribute_value("name", Name()) != "Gpu")
								return;
							service.with_optional_sub_node("child", [&] (Node const &child) {
								if (child.attribute_value("name", Name()) == gpu_server)
									of_gpu = true; }); }); });
					if (provides_roms && of_gpu && !driver.valid())
						driver = start.attribute_value("name", Name()); }); });
			return driver;
		}

		/**
		 * Server of the 'gpu' of the prepared pkg, invalid without one
		 */
		Name _gpu_server(Component const &c) const
		{
			Name server { };
			c.connect.for_each([&] (Sculpt::Connection const &conn) {
				if (conn.required == Service::Type::GPU && conn.selected_service.constructed())
					server = conn.selected_service->server; });
			return server;
		}

		/**
		 * The ROM 'mesa26_gpu.lib.so' that matches the 'gpu'
		 */
		void _gen_mesa_driver(Generator &g, Component const &c) const
		{
			Name const driver = _mesa_driver(_gpu_server(c));
			if (driver.valid())
				g.node("rom", [&] {
					g.attribute("name", "mesa26_gpu.lib.so");
					g.node("child", [&] { g.attribute("name", driver); }); });
		}

		void _update_deploy()
		{
			if (!_deploy.constructed())
				return;

			Name const name = _deploy->name;

			if (_deploy->leaving) {
				bool in_state = false;
				bool const gone = !_runtime_config.present_in_runtime(name)
				               && !_child_in_state(name, in_state);
				if (gone) {
					Deploy_job &job = *_deploy;
					_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
						edit.append("deploy", [&] (Generator &g) {
							_gen_child(g, name, job.priority, job.ram, job.caps); }); });
					job.leaving = false;
					log("install: '", name, "' replaced, deploying ", _construction->path);
					return;
				}
				if (_timer.elapsed_ms() < _deploy->deadline)
					return;

				warning("install: former '", name, "' did not stop");
				_deploy.destruct();
				_construction.destruct();
				_requests.finish({ State::FAILED, { name, " did not stop" } });
				return;
			}

			bool running = false;
			_runtime_config.with_component(name,
				[&] (Sculpt::Runtime_config::Component const &c) {
					running = !c._stalled.constructed() && _complete_in_state(name); },
				[&] { });

			if (running) {
				log("install: '", name, "' runs");
				_deploy.destruct();
				_construction.destruct();
				_requests.finish({ State::DONE, name });
				return;
			}

			if (_timer.elapsed_ms() < _deploy->deadline)
				return;

			Message reason = _stalled_reason(name);
			if (!reason.valid())
				reason = "not started";

			_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
				edit.remove({ "deploy | : child ", name }); });

			warning("install: '", name, "' did not start (", reason, "), removed");
			_deploy.destruct();
			_requests.finish({ State::FAILED, { name, " did not start: ", reason } });
		}

		static bool _valid_name(Name const &name)
		{
			if (!name.valid() || name.string()[0] == '.')
				return false;
			for (char const *s = name.string(); *s; s++) {
				char const c = *s;
				bool const ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
				             || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
				if (!ok)
					return false;
			}
			return true;
		}

	public:

		Install(Allocator &alloc, Sculpt::Vfs &vfs, Timer::Connection &timer,
		        Download &download, Requests &requests, Apps &apps)
		:
			_alloc(alloc), _vfs(vfs), _timer(timer), _download(download),
			_requests(requests), _apps(apps)
		{ }

		bool busy() const { return _prepare.constructed() || _deploy.constructed(); }

		/**
		 * The server of the ROMs of the shell, the pkg that reports the
		 * channel 'apps_channel' (invalid: 'report')
		 */
		void shell_rom(Name const &server, Name const &apps_channel)
		{
			_shell_rom    = server;
			_apps_channel = apps_channel;
		}

		/**
		 * The pkg of the last 'prepare' until its deploy ran, invalid if none
		 */
		Pkg prepared() const
		{
			return _construction.constructed() ? _construction->path : Pkg();
		}

		/**
		 * Request 'prepare'
		 *
		 * \param timeout_s  for the download and the queries
		 */
		Answer prepare(Pkg const &pkg, uint64_t timeout_s)
		{
			bool const is_pkg = Depot::Archive::type(pkg).convert<bool>(
				[&] (Depot::Archive::Type t) { return t == Depot::Archive::PKG; },
				[&] (Depot::Archive::Unknown) { return false; });

			bool const versioned = Depot::Archive::version(pkg).convert<bool>(
				[&] (Depot::Archive::Version const &v) { return v.valid(); },
				[&] (Depot::Archive::Unknown) { return false; });

			Name const name = Depot::Archive::name(pkg).convert<Name>(
				[&] (Depot::Archive::Name const &n) { return Name(n); },
				[&] (Depot::Archive::Unknown) { return Name(); });

			if (!is_pkg || !versioned || !_valid_name(name))
				return { State::FAILED, { "not a pkg path with a version: ", pkg } };

			_construction.destruct();
			_construction.construct(_alloc, name, pkg, Sculpt::Verify { true },
			                        Component::Info(), Affinity::Space(1, 1));

			/* above the version of a report left by a predecessor */
			_blueprint_handler.with_node([&] (Node const &blueprint) {
				_query_version = max(_query_version,
				                     blueprint.attribute_value("version", 0ul)); });

			_prepare.construct(Prepare_job {
				.phase      = Prepare_job::Phase::QUERY,
				.downloaded = false,
				.deadline   = _timer.elapsed_ms() + max(timeout_s, uint64_t(1))*1000 });

			_query();

			return { State::RUNNING, { "preparing ", pkg } };
		}

		/**
		 * Request 'deploy'
		 *
		 * \param node       the request with its 'route' nodes
		 * \param timeout_s  for the child to start
		 */
		Answer deploy(Request const &request, Node const &node, uint64_t timeout_s)
		{
			using Value = Request::Value;

			if (!_construction.constructed() || _construction->path != request.pkg
			 || !_construction->blueprint_info.ready_to_deploy())
				return { State::FAILED, { "not prepared: ", request.pkg } };

			Component &c = *_construction;

			Name const name = request.name;
			if (!_valid_name(name))
				return { State::FAILED, { "invalid name: ", name } };

			bool const replace = request.replace;
			if (replace && !_child_in_deploy(name) && !_apps.installed(name))
				return { State::FAILED, { "not installed: ", name } };

			if (!replace && _in_use(name))
				return { State::FAILED, { "name in use: ", name } };

			Value const priority = request.priority.valid() ? request.priority
			                                                : Value("default");
			if (priority != "driver" && priority != "media"
			 && priority != "default" && priority != "bg")
				return { State::FAILED, { "invalid priority: ", priority } };

			size_t const ram  = node.attribute_value("ram",  Num_bytes { 0 });
			size_t const caps = node.attribute_value("caps", size_t(0));
			if ((request.ram.valid() && !ram) || (request.caps.valid() && !caps))
				return { State::FAILED, "invalid ram or caps" };

			/* every route names a requirement */
			Message refusal { };
			node.for_each_sub_node("route", [&] (Node const &route) {
				Id const req = route.attribute_value("name", Id());
				bool known = false;
				c.connect.for_each([&] (Sculpt::Connection const &conn) {
					if (_requirement_id(conn) == req)
						known = true; });
				if (!known && !refusal.valid())
					refusal = Message("unknown requirement: ", req);
			});
			if (refusal.valid())
				return { State::FAILED, refusal };

			/* the service of each requirement */
			c.connect.for_each([&] (Sculpt::Connection &conn) {
				conn.deselect();
				if (refusal.valid())
					return;

				Id const req = _requirement_id(conn);
				Id candidate { };
				Sculpt::Path path { };
				node.for_each_sub_node("route", [&] (Node const &route) {
					if (route.attribute_value("name", Id()) == req) {
						candidate = route.attribute_value("candidate", Id());
						path      = route.attribute_value("path", Sculpt::Path()); } });

				if (!candidate.valid()) {
					refusal = Message("no route for ", req);
					return;
				}

				_runtime_config.for_each_service([&] (Service const &service) {
					if (!conn.selected_service.constructed()
					 && service.type == conn.required && _candidate_id(service) == candidate) {
						conn.selected_service.construct(service);
						conn.selected_service_id = candidate;
					} });

				if (!conn.selected_service.constructed()) {
					refusal = Message("unknown candidate ", candidate, " for ", req);
					return;
				}

				/* a directory of a file system, as the Leitzentrale's */
				if (path.length() > 1) {
					if (conn.selected_service->type != Service::Type::FS)
						refusal = Message("a directory for ", req, ", not a file system");
					else if (path.string()[0] != '/' || _has_dotdot(path))
						refusal = Message("invalid directory ", path, " for ", req);
					else
						conn.selected_path = path;
				}
			});
			if (refusal.valid())
				return { State::FAILED, refusal };

			/* a UI app with a GPU needs the Mesa driver of that GPU */
			if (node.attribute_value("app", false)) {
				Name const gpu = _gpu_server(c);
				if (gpu.valid() && !_mesa_driver(gpu).valid())
					return { State::FAILED, { "no Mesa driver for ", gpu,
					                          ", install its pkg mesa26_gpu-<driver>" } };
			}

			auto gen_child = [&] (Generator &g) {
				_gen_child(g, name, priority, ram, caps); };

			/* the former child of 'replace', wherever it is */
			bool leaving = false;
			if (replace) {
				if (_apps.installed(name))
					_apps.remove(name);
				if (_child_in_deploy(name)) {
					_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
						edit.remove({ "deploy | : child ", name }); });
					leaving = true;
				}
			}

			/* a UI app: into the catalog, the shell starts it ('apps.h') */
			if (node.attribute_value("app", false)) {
				_apps.add(name, node.attribute_value("title", String<64>()),
				          node.attribute_value("color", String<16>()), gen_child);

				if (!_apps.installed(name))
					return { State::FAILED, { "cannot write ", Apps::catalog_path } };

				log("install: '", name, "' (", c.path, ") in the catalog");
				_construction.destruct();
				return { State::DONE, { name, " in the catalog" } };
			}

			uint64_t const deadline = _timer.elapsed_ms() + max(timeout_s, uint64_t(1))*1000;

			if (leaving) {
				log("install: replacing '", name, "' by ", c.path);
				_deploy.construct(Deploy_job {
					.name = name, .deadline = deadline, .leaving = true,
					.priority = priority, .ram = ram, .caps = caps });
				_update_deploy();
				return { State::RUNNING, { "replacing ", name } };
			}

			_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
				edit.append("deploy", gen_child); });

			if (!_child_in_deploy(name))
				return { State::FAILED, "cannot write /model/deploy" };

			log("install: deploying '", name, "' (", c.path, ")");

			_deploy.construct(Deploy_job {
				.name = name, .deadline = deadline, .leaving = false,
				.priority = priority, .ram = ram, .caps = caps });

			return { State::RUNNING, { "deploying ", name } };
		}

		/**
		 * The downloads changed ('Download::Action')
		 */
		void download_changed()
		{
			if (!_prepare.constructed() || _prepare->phase != Prepare_job::Phase::DOWNLOAD)
				return;

			Download::State state { };
			Download::Result const result =
				_download.archive_result(_construction->path, state);

			if (result == Download::Result::RUNNING)
				return;

			_download.release();

			if (result == Download::Result::FAILED) {
				warning("install: ", _construction->path, ": ",
				        Download::failure_message(state));
				_finish_prepare({ State::FAILED, Download::failure_message(state) });
				return;
			}

			_prepare->downloaded = true;
			_prepare->phase      = Prepare_job::Phase::QUERY;
			_query();
		}

		/**
		 * Periodic check of the deadlines
		 *
		 * \param timeout_message  message for a download that timed out
		 */
		void tick(Message const &timeout_message)
		{
			_update_deploy();

			if (!_prepare.constructed() || _timer.elapsed_ms() < _prepare->deadline)
				return;

			Message message { "blueprint query timed out (depot_query)" };
			if (_prepare->phase == Prepare_job::Phase::DOWNLOAD) {
				Download::State const failure = _download.failure();
				message = failure.valid() ? Download::failure_message(failure)
				                          : timeout_message;
				_download.abort();
			}
			warning("install: ", _construction->path, ": ", message);
			_finish_prepare({ State::FAILED, message });
		}
};

#endif /* _INSTALL_H_ */
