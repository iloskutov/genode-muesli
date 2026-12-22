/*
 * \brief  Chacheli, the headless manager of MüesliOS
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Chacheli takes the place of Sculpt's manager. It has no GUI: Löffeli
 * ('lf') asks it to act through the request file /model/request, Chacheli
 * answers in its report 'request' (/report/chacheli/request, see
 * 'request.h'). Like sculpt_manager it sees the model and the reports as
 * files (/model writeable, /report read-only, sculpt_manager's 'vfs.h').
 * It reports the known partitions of its config /model/manager and what
 * they hold ('storage.h'), anew when the config or the report of their
 * block server ('block_server' of /model/manager, default part_block)
 * changes. It formats a partition with the child '<P>.format' (mke2fs)
 * in its option /model/option/managed ('managed_option.h'): the request
 * 'format' stays running until the child's exit value is in the runtime's
 * state report /report/state (or its deadline, 'format_timeout_s' of
 * /model/manager, default 600, passed), the child is gone from the report
 * and the partition was probed again.
 *
 * Storage: default_fs_rw is ram_fs from the start. Once the GPT report
 * and the probes are in, Chacheli uses the first partition of
 * /model/manager with an ext4 volume "MUESLI" (Sculpt's
 * 'detect_default_target', by label); without one, or if the inputs are
 * not in within 'boot_use_timeout_s' (top node of /model/manager, default
 * 30), it stays on ram_fs for this boot. The request 'use' chooses one
 * later. A restarted Chacheli takes over the partition its predecessor
 * used if that one's file-system child runs. Using P: the option gets the file-system child
 * 'P.fs', the alias default_fs_rw to it and Sculpt's child 'prepare'
 * (config/<VERSION>/ of the storage into /model); once 'prepare' exited it
 * is removed and the storage report names P. A request is answered
 * 'running' at once and the switch follows 'SWITCH_MS' later: it restarts
 * the clients of default_fs_rw, among them tcp_adb, whose shell runs the
 * client (lf) that waits for the answer. 'use' of "ram" leaves the
 * partition in use, e.g. to format it: default_fs_rw goes back to
 * ram_fs, 'P.fs' is removed once the runtime's state report shows the
 * alias at ram_fs (the clients of default_fs_rw were restarted while
 * 'P.fs' still ran), and the request is done once P could be probed
 * again (its Block session is free).
 *
 * Depot providers: the request 'sync' with a 'user' downloads the index
 * <user>/index/<VERSION> anew with Sculpt's download chain ('download.h')
 * onto the storage in use. It stays running until /report/update/state
 * tells the index done or failed, or 'download_timeout_s' (top node of
 * /model/manager, default 120) passed.
 *
 * Packages: the requests 'prepare' (download a pkg, query its blueprint,
 * answer the route candidates) and 'deploy' (append the child with its
 * routes to /model/deploy, wait until it runs) install a pkg of the depot
 * ('install.h'). A UI app goes to the catalog /model/catalog instead, the
 * shell's report of the apps to run becomes the option /model/option/apps
 * ('apps.h'). The request 'uninstall' removes a child from
 * /model/deploy and, with Sculpt's depot_remove, its pkg from the depot,
 * the request 'clean' every pkg no child uses ('uninstall.h').
 *
 * Reboot: the request 'reboot' first stops all UI apps ('apps.h'), until
 * none is in the runtime's state report any more or REMOVE_MS passed, so
 * that their writes reach the storage and their RAM is free (leaving the
 * storage restarts the clients of default_fs_rw). Then it leaves the
 * partition in use as 'use' of "ram" does, so that no file system of it is
 * mounted any more, and writes
 * Sculpt's system state /model/system with 'state: reset' and the
 * request's 'name' as 'reason' ("bootloader": into fastboot), which the
 * board's reset driver acts on. It is answered 'done' just before.
 *
 * Settings: the requests 'wifi_on', 'wifi_off', 'wifi_connect',
 * 'wifi_disconnect', 'wifi_forget', 'wifi_scan_on', 'wifi_scan_off'
 * ('wifi.h') and 'data_on', 'data_off' ('mobile_data.h') come from lf and, through channels of their own, from
 * the Settings app ('settings.h').
 *
 * The binary includes sculpt_manager sources (Genode Labs, AGPL-3) and is
 * distributed under the AGPL-3 as a whole.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/component.h>
#include <base/heap.h>
#include <timer_session/connection.h>

/* sculpt_manager includes */
#include <vfs.h>
#include <model/child_exit_state.h>
#include <model/sculpt_version.h>

/* local includes */
#include <request.h>
#include <storage.h>
#include <managed_option.h>
#include <download.h>
#include <install.h>
#include <uninstall.h>
#include <import.h>
#include <phone_data.h>
#include <apps.h>
#include <settings.h>

namespace Chacheli {

	using Vfs = Sculpt::Vfs;

	struct Main;
}


struct Chacheli::Main : Action, Managed_option::Children, Download::Action
{
	using Answer = Request::Answer;
	using State  = Request::State;

	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Sculpt::Sculpt_version const _sculpt_version { _env };

	Vfs _vfs { _env, _heap };

	Requests _requests { _env, _heap, *this };

	void _handle_request(Node const &node) { _requests.handle(node); }

	Vfs::Handler<Main> _request_handler {
		_vfs, "/model/request", *this, &Main::_handle_request };

	Storage _storage { _env, _heap };

	/* the UI apps, before the manager config names the shell's report */
	Apps _apps { _heap, _vfs };

	void _handle_manager(Node const &);
	void _handle_store(Node const &);

	Vfs::Handler<Main> _manager_handler {
		_vfs, "/model/manager", *this, &Main::_handle_manager };

	/* the report of the partitions' block server */
	Storage::Name _block_server { };

	Constructible<Vfs::Handler<Main>> _store_handler { };

	void _with_store_report(auto const &fn)
	{
		if (_store_handler.constructed())
			_store_handler->with_node(fn);
	}

	unsigned _last_version();

	Storage::Name _adopted_storage();

	void _fit_deploy();

	/* "ram", or the partition of a predecessor whose 'P.fs' still runs */
	Storage::Name const _adopted { _adopted_storage() };

	unsigned const _last { _last_version() };

	Timer::Connection _timer { _env };

	Download _download { _env, _heap, _vfs, _timer, *this, _last + 1 };

	Managed_option _managed { _vfs, *this, _last, _adopted };

	Install _install { _heap, _vfs, _timer, _download, _requests, _apps };

	/* WiFi, mobile data, and the channels of the Settings app */
	Settings _settings { _env, _heap, _vfs, Settings::Version(_sculpt_version) };

	void _handle_timer();

	Signal_handler<Main> _timer_handler { _env.ep(), *this, &Main::_handle_timer };

	enum : uint64_t {
		TICK_MS           = 500,
		DEFAULT_TIMEOUT_S = 600,
		REMOVE_MS         = 30*1000,  /* for the child to leave the state report */
		PROBE_MS          = 10*1000,  /* to retry a denied probe */
		SWITCH_MS         = 2*1000,   /* for lf's answer to reach the adb client */
		PREPARE_MS        = 120*1000, /* for the child 'prepare' to exit */
		DEFAULT_BOOT_S    = 30,       /* for the storage choice at boot */
		DEFAULT_SYNC_S    = 120,      /* for an index or pkg download */
		DEFAULT_DEPLOY_S  = 30,       /* for an installed child to start */
		DEFAULT_REMOVE_S  = 60,       /* for depot_remove */
	};

	Uninstall _uninstall { _heap, _vfs, _timer, _requests, _managed, _apps,
	                       _download, _last, REMOVE_MS };

	Import _import { _heap, _vfs, _timer, _requests, _managed, _last, REMOVE_MS };

	Answer _start_import(bool rollback, Import::Path const &bundle);

	Phone_data _phone_data { _vfs, _timer, _requests, _managed, _last, REMOVE_MS };

	Answer _start_phone_data(bool check);

	/*
	 * The running format
	 *
	 * RUNNING until the child exited or the deadline passed, REMOVING
	 * until it is gone from the state report, PROBING until the probe of
	 * the partition got its session: the sandbox drops a removed child
	 * from its report before the child's sessions are closed, so its
	 * Block session may still be open (a denied probe is retried
	 * every tick).
	 */
	struct Format_job
	{
		enum class Phase { RUNNING, REMOVING, PROBING };

		Storage::Name partition;
		unsigned      version;    /* of the child '<partition>.format' */
		uint64_t      log_start;  /* size of /report/log at the start */
		uint64_t      deadline;   /* ms, of the current phase */
		Phase         phase;
		bool          timed_out;
		int           code;
	};

	Constructible<Format_job> _format_job { };

	Answer _start_format(Storage::Name const &);
	void   _update_format(Node const &state, bool tick);
	void   _end_format();

	Request::Message _fail_reason(Format_job const &);

	/*
	 * The storage being switched to a partition
	 *
	 * SWITCH_PENDING until the answer 'running' had time to reach the
	 * client (a request; at boot there is none), PREPARING until the child
	 * 'prepare' exited or the deadline passed (then the storage is ram_fs
	 * again). To "ram": ROUTING until the runtime's state report shows
	 * default_fs_rw at ram_fs (its clients restarted), then RELEASING
	 * until 'left' is probed again.
	 */
	struct Use_job
	{
		enum class Phase { SWITCH_PENDING, PREPARING, ROUTING, RELEASING };

		Storage::Name partition;
		Storage::Name left;       /* the partition used before "ram" */
		unsigned      version;    /* of the child 'prepare' */
		uint64_t      deadline;   /* ms, of the current phase */
		Phase         phase;
		bool          requested;
	};

	Constructible<Use_job> _use_job { };

	bool _storage_chosen = false;

	uint64_t _start_ms = 0;

	void _check_boot_deadline();

	Answer _start_use(Storage::Name const &, bool requested);
	void   _switch_storage();
	void   _update_use(Node const &state, bool tick);
	void   _end_use(bool ok);
	void   _choose_storage(Node const &manager, Node const &gpt);

	/*
	 * The running index update of a provider
	 */
	struct Sync_job
	{
		Request::User  user;
		Download::Path path;      /* <user>/index/<VERSION> */
		uint64_t       deadline;  /* ms */
	};

	Constructible<Sync_job> _sync_job { };

	Answer _start_sync(Request::User const &);
	void   _update_sync();

	uint64_t         _manager_value(char const *attr, uint64_t default_value);
	Request::Message _timeout_message();
	Answer           _install_refusal();

	/* reason of a requested reboot, which waits for the storage to be left */
	using Reboot_reason = Request::Name;

	Constructible<Reboot_reason> _reboot { };

	/* the apps are being stopped for the reboot, until 'deadline' (ms) */
	bool     _reboot_stopping = false;
	uint64_t _reboot_deadline = 0;

	void _update_reboot(Node const &state, bool tick);

	Answer _start_reboot(Reboot_reason const &);
	void   _write_reboot(Reboot_reason const &);

	void _update_timer()
	{
		bool const job = _format_job.constructed() || _use_job.constructed()
		              || _sync_job.constructed() || _install.busy()
		              || _uninstall.busy() || _import.busy() || _phone_data.busy()
		              || _reboot_stopping || !_storage_chosen;
		_timer.trigger_periodic(job ? TICK_MS*1000 : 0);
	}

	uint64_t _log_size()
	{
		try { return _vfs._root.file_size("/report/log"); }
		catch (...) { return 0; }
	}

	void _handle_state(Node const &state)
	{
		_update_reboot(state, false);
		_update_format(state, false);
		_update_use(state, false);
		_import.apply_state(state, false);
		_phone_data.apply_state(state, false);
		_download.apply_runtime_state(state);
	}

	Vfs::Handler<Main> _state_handler {
		_vfs, "/report/state", *this, &Main::_handle_state };

	/**
	 * Action interface
	 */
	Answer perform(Request const &request, Node const &node) override
	{
		if (request.action == "format")
			return _start_format(request.partition);

		if (request.action == "use")
			return _start_use(request.partition, true);

		if (request.action == "sync")
			return _start_sync(request.user);

		if (request.action == "prepare" || request.action == "deploy") {
			Answer const refusal = _install_refusal();
			if (refusal.state == State::FAILED)
				return refusal;

			Answer const answer = (request.action == "prepare")
				? _install.prepare(request.pkg,
				                   _manager_value("download_timeout_s", DEFAULT_SYNC_S))
				: _install.deploy(request, node,
				                  _manager_value("deploy_timeout_s", DEFAULT_DEPLOY_S));
			_update_timer();
			return answer;
		}

		if (request.action == "uninstall" || request.action == "clean") {
			Answer const refusal = _install_refusal();
			if (refusal.state == State::FAILED)
				return refusal;

			uint64_t const timeout_s = _manager_value("remove_timeout_s", DEFAULT_REMOVE_S);
			Answer const answer = (request.action == "uninstall")
				? _uninstall.uninstall(request, timeout_s)
				: _uninstall.clean(timeout_s, _install.prepared());
			_update_timer();
			return answer;
		}

		if (request.action == "import")
			return _start_import(false, Import::Path(request.name));

		if (request.action == "proprietary_rollback")
			return _start_import(true, Import::Path());

		if (request.action == "phone_data_import")
			return _start_phone_data(false);

		if (request.action == "phone_data_check")
			return _start_phone_data(true);

		if (request.action == "reboot")
			return _start_reboot(request.name);

		if (request.action == "app_start") {
			using Result = Apps::Start_result;
			switch (_apps.start(Apps::Name(request.name))) {
			case Result::OK:            return { State::DONE, { "started ", request.name } };
			case Result::NOT_INSTALLED: return { State::FAILED, { "no app ", request.name } };
			case Result::TOO_MANY:      return { State::FAILED, "too many apps started by lf" };
			}
		}

		if (request.action == "app_stop")
			return _apps.stop(Apps::Name(request.name))
			     ? Answer { State::DONE,   { "stopped ", request.name } }
			     : Answer { State::FAILED, { request.name, " was not started by lf" } };

		Answer setting { };
		if (_settings.perform_setting(request, setting))
			return setting;

		return { State::FAILED, { "unknown action: ", request.action } };
	}

	/**
	 * Managed_option::Children interface
	 */
	void gen_children(Generator &g) const override
	{
		/*
		 * As in Sculpt, ram_fs is a storage for the depot: downloads and
		 * uninstalls run on it, only the proprietary import and the phone
		 * data need a partition
		 */
		bool const storage_ready = !_use_job.constructed();

		_download.gen_children(g, storage_ready);

		if (storage_ready)
			_uninstall.gen_children(g);

		if (storage_ready && _storage.used() != "ram") {
			_import.gen_children(g);
			_phone_data.gen_children(g);
		}
	}

	/**
	 * Download::Action interface
	 */
	void download_changed() override
	{
		_managed.update();
		_update_sync();
		_install.download_changed();
		_update_timer();
	}

	Main(Env &env) : _env(env)
	{
		_managed.update();

		/*
		 * A request present at the start was written before a restart of
		 * Chacheli and is not performed. '_root' is the Directory of
		 * sculpt_manager's 'Vfs' (an internal member, 'vfs.h'), the
		 * handler's first notification comes as signal after this.
		 */
		try {
			File_content const content { _heap, _vfs._root, "/model/request",
			                             File_content::Limit { 4096 } };
			content.node([&] (Node const &node) { _requests.ignore(node); });
		}
		catch (...) { }

		_timer.sigh(_timer_handler);

		if (_adopted != "ram") {
			log("storage: taking over '", _adopted, "' (its file system runs)");
			_storage.adopt(_adopted);
			_storage_chosen = true;
		}
		_start_ms = _timer.elapsed_ms();
		_update_timer();
	}
};


void Chacheli::Main::_handle_manager(Node const &manager)
{
	Apps::Path const apps_report = manager.attribute_value("apps_report",
		Apps::Path("channel/apps"));
	_apps.report_path(apps_report);

	/* the channel of the shell's report of the apps, if it is one */
	char const * const channel_prefix = "channel/";
	size_t const prefix_len = strlen(channel_prefix);
	_install.shell_rom(manager.attribute_value("shell_rom", Install::Name()),
	                   strcmp(apps_report.string(), channel_prefix, prefix_len) == 0
	                   ? Install::Name(apps_report.string() + prefix_len)
	                   : Install::Name());

	Storage::Name const server =
		manager.attribute_value("block_server", Storage::Name("part_block"));

	if (server != _block_server) {
		_block_server = server;
		_managed.block_server(server);
		_store_handler.construct(_vfs, Sculpt::Path("/report/", server, "/partitions"),
		                         *this, &Main::_handle_store);
	}

	_with_store_report([&] (Node const &report) {
		_storage.apply(manager, report);
		_choose_storage(manager, report); });
}


void Chacheli::Main::_handle_store(Node const &report)
{
	_manager_handler.with_node([&] (Node const &manager) {
		_storage.apply(manager, report);
		_choose_storage(manager, report); });
}


/**
 * Choose the storage at boot, once, as soon as both inputs are there
 * ('apply' has probed the partitions)
 */
void Chacheli::Main::_choose_storage(Node const &manager, Node const &gpt)
{
	if (_storage_chosen || !manager.has_type("config") || !gpt.has_type("partitions"))
		return;

	/* how long the partition table took, against 'boot_use_timeout_s' */
	uint64_t const after_ms = _timer.elapsed_ms() - _start_ms;

	Storage::Name const candidate = _storage.boot_candidate();
	if (candidate.valid()) {
		log("storage: using '", candidate, "' (ext4 \"MUESLI\"), ",
		    after_ms, " ms after the start");
		Answer const answer = _start_use(candidate, false);
		if (answer.state != State::FAILED)
			return;
		warning("storage: not using '", candidate, "': ", answer.message);
	}
	else
		log("storage: no ext4 volume \"MUESLI\", using ram_fs, ",
		    after_ms, " ms after the start");

	_storage_chosen = true;
	_update_timer();
}


/**
 * Stay on ram_fs for this boot if the inputs of the choice are not in by
 * the deadline (no disk, no GPT, no driver)
 */
void Chacheli::Main::_check_boot_deadline()
{
	if (_storage_chosen)
		return;

	uint64_t timeout_s = DEFAULT_BOOT_S;
	_manager_handler.with_node([&] (Node const &manager) {
		timeout_s = manager.attribute_value("boot_use_timeout_s", timeout_s); });

	if (_timer.elapsed_ms() < _start_ms + timeout_s*1000)
		return;

	log("storage: no partition table after ", timeout_s, " s, using ram_fs");
	_storage_chosen = true;
	_update_timer();
}


/**
 * The partition a predecessor used, if its child 'P.fs' still runs
 *
 * Read from the alias default_fs_rw of /model/option/managed and the
 * state report; "ram" otherwise.
 */
Chacheli::Storage::Name Chacheli::Main::_adopted_storage()
{
	using Name = Storage::Name;

	Name fs_child { };
	try {
		File_content const content { _heap, _vfs._root, "/model/option/managed",
		                             File_content::Limit { 64*1024 } };
		content.node([&] (Node const &option) {
			option.for_each_sub_node("alias", [&] (Node const &alias) {
				if (alias.attribute_value("name", Name()) == "default_fs_rw")
					fs_child = alias.attribute_value("child", Name()); }); });
	}
	catch (...) { }

	size_t const len = fs_child.length() - 1, suffix = strlen(".fs");
	if (!fs_child.valid() || len <= suffix || strcmp(fs_child.string() + len - suffix, ".fs"))
		return "ram";

	bool running = false;
	try {
		File_content const content { _heap, _vfs._root, "/report/state",
		                             File_content::Limit { 1024*1024 } };
		content.node([&] (Node const &state) {
			Sculpt::Child_exit_state const child { state, fs_child };
			running = child.exists && !child.exited; });
	}
	catch (...) { }

	return running ? Name(Cstring(fs_child.string(), len - suffix)) : Name("ram");
}


/**
 * Fit the deploy that 'prepare' restored from the storage to the image
 *
 * config/<VERSION>/ is the same for the image and its dev image
 * (SCULPT=mueslios_dev), so the saved deploy may be the other's: the
 * required options of the image's deploy (/model/orig/deploy) are added if
 * missing, options the image does not have (no /model/option/<name>) are
 * removed, as a required one of them stalls the runtime.
 */
void Chacheli::Main::_fit_deploy()
{
	using Option = String<64>;
	using Names  = String<512>;

	auto for_each_option = [&] (char const *path, auto const &fn) {
		try {
			File_content const content { _heap, _vfs._root, path,
			                             File_content::Limit { 256*1024 } };
			content.node([&] (Node const &deploy) {
				deploy.for_each_sub_node("option", [&] (Node const &option) {
					fn(option.attribute_value("name", Option()),
					   option.attribute_value("required", false)); }); });
		}
		catch (...) { }
	};

	auto in_deploy = [&] (Option const &name) {
		bool found = false;
		for_each_option("/model/deploy", [&] (Option const &n, bool) {
			if (n == name) found = true; });
		return found;
	};

	Names added { }, removed { };

	for_each_option("/model/orig/deploy", [&] (Option const &name, bool required) {
		if (!required || in_deploy(name))
			return;
		_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
			edit.append("deploy", [&] (Generator &g) {
				g.node("option", [&] {
					g.attribute("name", name);
					g.attribute("required", "yes"); }); }); });
		added = Names(added, " ", name);
	});

	/* the deploy is read before, edited only after each removal */
	for_each_option("/model/deploy", [&] (Option const &name, bool) {
		if (_vfs._root.file_exists(Sculpt::Path("/model/option/", name)))
			return;
		_vfs.edit("/model/deploy", [&] (Hid_edit &edit) {
			edit.remove({ "deploy | : option ", name }); });
		removed = Names(removed, " ", name);
	});

	if (added.length() > 1 || removed.length() > 1)
		log("storage: the saved deploy fitted to the image, options added:",
		    added.length() > 1 ? added : Names(" -"), ", removed:",
		    removed.length() > 1 ? removed : Names(" -"));
}


/**
 * Highest version of a format, prepare, fs_tool or depot_remove child in
 * the option and the state report
 *
 * A new child must have a higher one, also after a restart of Chacheli:
 * an exited child the runtime did not remove yet must never be taken for
 * the new one.
 */
unsigned Chacheli::Main::_last_version()
{
	unsigned last = 0;

	auto scan = [&] (char const *path) {
		try {
			File_content const content { _heap, _vfs._root, path,
			                             File_content::Limit { 1024*1024 } };
			content.node([&] (Node const &node) {
				node.for_each_sub_node("child", [&] (Node const &child) {
					using Name = Managed_option::Name;
					Name const name = child.attribute_value("name", Name());
					size_t const len = strlen(name.string()), suffix = strlen(".format");
					if ((len > suffix && !strcmp(name.string() + len - suffix, ".format"))
					 || name == "prepare" || name == "fs_tool" || name == "depot_remove"
					 || name == "import.copy")
						last = max(last, child.attribute_value("version", 0u)); }); });
		}
		catch (...) { }
	};

	scan("/model/option/managed");
	scan("/report/state");
	return last;
}


Chacheli::Request::Answer Chacheli::Main::_start_format(Storage::Name const &name)
{
	if (_use_job.constructed())
		return { State::FAILED, "chacheli busy" };

	Storage::Message const refusal = _storage.start_format(name);
	if (refusal.valid())
		return { State::FAILED, refusal };

	uint64_t timeout_s = DEFAULT_TIMEOUT_S;
	_manager_handler.with_node([&] (Node const &manager) {
		timeout_s = manager.attribute_value("format_timeout_s", timeout_s); });

	uint64_t const log_start = _log_size();
	unsigned const version   = _managed.format(name);

	_format_job.construct(Format_job {
		.partition = name,
		.version   = version,
		.log_start = log_start,
		.deadline  = _timer.elapsed_ms() + max(timeout_s, uint64_t(1))*1000,
		.phase     = Format_job::Phase::RUNNING,
		.timed_out = false,
		.code      = 0 });

	_update_timer();

	return { State::RUNNING, { "formatting ", name } };
}


void Chacheli::Main::_handle_timer()
{
	_check_boot_deadline();

	_state_handler.with_node([&] (Node const &state) {
		_update_reboot(state, true);
		_update_format(state, true);
		_update_use(state, true);
		_import.apply_state(state, true);
		_phone_data.apply_state(state, true); });

	_update_sync();

	if (_install.busy())
		_install.tick(_timeout_message());
	_uninstall.tick();
	_update_timer();
}


/**
 * Use partition 'name' as storage
 *
 * \param requested  false at boot, where no client waits for the answer
 */
Chacheli::Request::Answer Chacheli::Main::_start_use(Storage::Name const &name,
                                                     bool requested)
{
	if (_storage.used() == name)
		return { State::DONE, { "using ", name } };

	if (_use_job.constructed() || _format_job.constructed())
		return { State::FAILED, "chacheli busy" };

	bool const to_ram = (name == "ram");

	Storage::Message const refusal = to_ram ? Storage::Message()
	                                        : _storage.start_use(name);
	if (refusal.valid())
		return { State::FAILED, refusal };

	_storage_chosen = true;

	_use_job.construct(Use_job {
		.partition = name,
		.left      = to_ram ? _storage.used() : Storage::Name(),
		.version   = 0,
		.deadline  = _timer.elapsed_ms() + (requested ? uint64_t(SWITCH_MS) : 0),
		.phase     = Use_job::Phase::SWITCH_PENDING,
		.requested = requested });

	if (!requested)
		_switch_storage();

	_update_timer();

	return { State::RUNNING, "accepted, switching storage" };
}


void Chacheli::Main::_switch_storage()
{
	Use_job &job = *_use_job;

	if (job.left.valid()) {
		_managed.leave(job.left);
		job.phase    = Use_job::Phase::ROUTING;
		job.deadline = _timer.elapsed_ms() + REMOVE_MS;
		return;
	}

	job.version  = _managed.storage(job.partition, true);
	job.phase    = Use_job::Phase::PREPARING;
	job.deadline = _timer.elapsed_ms() + PREPARE_MS;
}


void Chacheli::Main::_update_use(Node const &state, bool tick)
{
	if (!_use_job.constructed())
		return;

	Use_job &job = *_use_job;
	uint64_t const now = _timer.elapsed_ms();

	if (job.phase == Use_job::Phase::SWITCH_PENDING) {
		if (tick && now >= job.deadline)
			_switch_storage();
		return;
	}

	if (job.phase == Use_job::Phase::ROUTING) {

		bool routed = false;
		state.for_each_sub_node("alias", [&] (Node const &alias) {
			if (alias.attribute_value("name",  Storage::Name()) == "default_fs_rw"
			 && alias.attribute_value("child", Storage::Name()) == "ram_fs")
				routed = true; });

		if (!routed && now < job.deadline)
			return;

		if (!routed)
			warning("storage: default_fs_rw not at ram_fs after ", (unsigned)REMOVE_MS, " ms");

		_managed.left();
		_storage.end_use(job.left, false);
		job.phase    = Use_job::Phase::RELEASING;
		job.deadline = now + REMOVE_MS + PROBE_MS;
		return;
	}

	if (job.phase == Use_job::Phase::RELEASING) {

		/* a denied probe is retried on the timer only, as after a format */
		Sculpt::Child_exit_state const fs { state, { job.left, ".fs" } };
		if (fs.exists && now < job.deadline)
			return;
		if (tick && (_storage.probe(job.left) || now >= job.deadline)) {
			if (now >= job.deadline)
				warning("storage: '", job.left, "' not probed again after leaving it");
			_end_use(true);
		}
		return;
	}

	Sculpt::Child_exit_state const prepare { state, "prepare" };

	if (prepare.exists && prepare.exited
	 && prepare.version == Sculpt::Child_exit_state::Version(job.version)) {
		_managed.prepare_done();
		_fit_deploy();
		_end_use(true);
		return;
	}

	if (now >= job.deadline) {
		warning("storage: 'prepare' of '", job.partition, "' did not exit, using ram_fs");
		_managed.storage("ram", false);
		_end_use(false);
	}
}


void Chacheli::Main::_end_use(bool ok)
{
	Use_job const job = *_use_job;
	_use_job.destruct();
	_update_timer();

	_storage.end_use(job.partition, ok);

	/* the children of the downloads need the storage */
	_managed.update();

	if (!job.requested)
		return;

	if (_reboot.constructed()) {
		Reboot_reason const reason = *_reboot;
		_reboot.destruct();
		_requests.finish({ State::DONE, "rebooting" });
		_write_reboot(reason);
		return;
	}

	if (ok)
		_requests.finish({ State::DONE, { "using ", job.partition } });
	else
		_requests.finish({ State::FAILED, "prepare timed out, storage: ram" });
}


void Chacheli::Main::_update_format(Node const &state, bool tick)
{
	if (!_format_job.constructed())
		return;

	using Phase = Format_job::Phase;

	Format_job &job = *_format_job;
	uint64_t const now = _timer.elapsed_ms();

	Sculpt::Child_exit_state const child { state, { job.partition, ".format" } };

	if (job.phase == Phase::RUNNING) {
		if (child.exists && child.exited
		 && child.version == Sculpt::Child_exit_state::Version(job.version))
			job.code = child.code;
		else if (now >= job.deadline)
			job.timed_out = true;
		else
			return;

		_managed.format_done();
		job.phase    = Phase::REMOVING;
		job.deadline = now + REMOVE_MS;
		return;
	}

	if (job.phase == Phase::REMOVING) {
		if (child.exists && now < job.deadline)
			return;

		job.phase    = Phase::PROBING;
		job.deadline = now + PROBE_MS;
		if (_storage.end_format(job.partition))
			_end_format();
		return;
	}

	/* PROBING: retry a denied probe on the timer only */
	if (tick && (_storage.probe(job.partition) || now >= job.deadline))
		_end_format();
}


void Chacheli::Main::_end_format()
{
	Format_job const job = *_format_job;
	_format_job.destruct();
	_update_timer();

	if (job.timed_out)
		_requests.finish({ State::FAILED, "format timed out" });
	else if (job.code == 0)
		_requests.finish({ State::DONE, { "formatted ", job.partition } });
	else
		_requests.finish({ State::FAILED, _fail_reason(job) });
}


/**
 * Reason of a failed format: mke2fs's last error 'mkfs.ext4: <reason>'
 *
 * Looked up in the system log /report/log since the start of the format,
 * at most its last 'TAIL' bytes. Without such a line: the exit value.
 */
Chacheli::Request::Message Chacheli::Main::_fail_reason(Format_job const &job)
{
	Request::Message reason { "mke2fs exited with ", job.code, " (see lf log)" };

	enum : size_t { TAIL = 32*1024 };
	static char buf[TAIL];

	char   const * const pattern = "mkfs.ext4: ";
	size_t const         plen    = strlen(pattern);

	uint64_t const size = _log_size();
	uint64_t const from = max(job.log_start, size > TAIL ? size - TAIL : 0);
	if (from >= size)
		return reason;

	size_t n = 0;
	try {
		Readonly_file const file { _vfs._root, "/report/log" };
		n = file.read(Readonly_file::At { .pos = from }, { buf, size_t(size - from) });
	}
	catch (...) { return reason; }

	for (size_t line = 0; line < n; ) {

		size_t end = line;
		while (end < n && buf[end] != '\n')
			end++;

		for (size_t i = line; i + plen <= end; i++) {
			if (strcmp(buf + i, pattern, plen) != 0)
				continue;

			size_t const start = i + plen;
			size_t       stop  = end;
			if (stop > start && buf[stop - 1] == '\r') stop--;
			reason = Request::Message(Cstring(buf + start, stop - start));
			break;
		}
		line = end + 1;
	}
	return reason;
}


/**
 * Download the index of depot user 'user' anew
 */
Chacheli::Request::Answer Chacheli::Main::_start_sync(Request::User const &user)
{
	if (!user.valid())
		return { State::FAILED, "sync needs a user" };

	bool valid = (user.string()[0] != '.');
	for (char const *s = user.string(); *s; s++)
		if (*s == '/')
			valid = false;
	if (!valid)
		return { State::FAILED, { "invalid user: ", user } };

	uint64_t const timeout_s = _manager_value("download_timeout_s", DEFAULT_SYNC_S);

	Download::Path const path { user, "/index/", _sculpt_version };

	_download.update_index(path);

	/* constructed after 'update_index', whose notification finds no job */
	_sync_job.construct(Sync_job {
		.user     = user,
		.path     = path,
		.deadline = _timer.elapsed_ms() + max(timeout_s, uint64_t(1))*1000 });

	_update_timer();

	return { State::RUNNING, { "syncing ", user } };
}


void Chacheli::Main::_update_sync()
{
	if (!_sync_job.constructed())
		return;

	using Result = Download::Result;

	Sync_job const job = *_sync_job;

	Download::State state { };
	Result const result = _download.index_result(job.path, state);

	bool const fs_tool_hung = (result == Result::RUNNING)
	                       && _download.fs_tool_timed_out();
	bool const timed_out    = (result == Result::RUNNING)
	                       && (_timer.elapsed_ms() >= job.deadline);

	if (result == Result::RUNNING && !timed_out && !fs_tool_hung)
		return;

	_sync_job.destruct();
	_update_timer();

	if (fs_tool_hung || timed_out) {

		Request::Message const message =
			fs_tool_hung ? Request::Message("file operation timed out (fs_tool)")
			             : _timeout_message();
		_download.abort();
		warning("sync: ", job.path, ": ", message);
		_requests.finish({ State::FAILED, message });
		return;
	}

	_download.release();

	if (result == Result::DONE) {
		log("sync: ", job.path, " done");
		_requests.finish({ State::DONE, { "synced ", job.user } });
		return;
	}

	Request::Message const message = Download::failure_message(state);
	warning("sync: ", job.path, ": ", message);
	_requests.finish({ State::FAILED, message });
}


Genode::uint64_t Chacheli::Main::_manager_value(char const *attr, uint64_t value)
{
	_manager_handler.with_node([&] (Node const &manager) {
		value = manager.attribute_value(attr, value); });
	return value;
}


/**
 * Message for a download that timed out: why the update child did not run,
 * if it did not
 */
Chacheli::Request::Message Chacheli::Main::_timeout_message()
{
	if (!_download.network_ready())
		return "download timed out (no network)";
	if (_use_job.constructed())
		return "download timed out (storage switch in progress)";
	return "download timed out";
}


/**
 * Refusal of 'prepare', 'deploy', 'uninstall' and 'clean', RUNNING if none
 */
Chacheli::Request::Answer Chacheli::Main::_install_refusal()
{
	if (_use_job.constructed() || _format_job.constructed())
		return { State::FAILED, "chacheli busy" };

	return { State::RUNNING, { } };
}


/**
 * Reboot the device, after leaving the partition in use
 */
Chacheli::Request::Answer Chacheli::Main::_start_reboot(Reboot_reason const &reason)
{
	if (reason.length() > 1 && reason != "bootloader")
		return { State::FAILED, { "unknown reboot reason: ", reason } };

	if (_use_job.constructed() || _format_job.constructed())
		return { State::FAILED, "chacheli busy" };

	if (_storage.used() == "ram") {
		_write_reboot(reason);
		return { State::DONE, "rebooting" };
	}

	_apps.stop_all();
	_reboot.construct(reason);
	_reboot_stopping = true;
	_reboot_deadline = _timer.elapsed_ms() + REMOVE_MS;
	_update_timer();
	return { State::RUNNING, "accepted, stopping the apps, then leaving the storage" };
}


/**
 * Leave the storage for the reboot once the apps are gone
 */
void Chacheli::Main::_update_reboot(Node const &state, bool tick)
{
	if (!_reboot_stopping)
		return;

	bool const timeout = tick && _timer.elapsed_ms() >= _reboot_deadline;
	if (_apps.running(state) && !timeout)
		return;

	if (timeout)
		warning("reboot: apps still running after ", (unsigned)REMOVE_MS, " ms");

	_reboot_stopping = false;

	Answer const answer = _start_use("ram", true);
	if (answer.state == State::RUNNING)
		return;

	/* the storage could not be left: reboot all the same */
	Reboot_reason const reason = *_reboot;
	_reboot.destruct();
	_requests.finish({ State::DONE, "rebooting" });
	_write_reboot(reason);
}


void Chacheli::Main::_write_reboot(Reboot_reason const &reason)
{
	log("reboot", reason.length() > 1 ? Reboot_reason(" (", reason, ")") : Reboot_reason());

	try {
		New_file file { _vfs._root, "/model/system", { } };

		Request::Message const content {
			"system | managed: yes | state: reset",
			reason.length() > 1 ? Request::Message(" | reason: ", reason) : Request::Message(),
			"\n-\n" };

		if (file.append(content.string(), content.length() - 1) != New_file::Append_result::OK)
			warning("reboot: write error on /model/system");
	}
	catch (...) { warning("reboot: cannot write /model/system"); }
}


/**
 * Copy the proprietary files into the storage in use ('import.h')
 */
Chacheli::Request::Answer Chacheli::Main::_start_import(bool rollback,
                                                       Import::Path const &bundle)
{
	Answer const refusal = _install_refusal();
	if (refusal.state == State::FAILED)
		return refusal;

	Answer answer { State::FAILED, "no /model/manager" };
	_manager_handler.with_node([&] (Node const &manager) {
		answer = _import.start(rollback, bundle, manager); });

	_update_timer();
	return answer;
}


/**
 * Copy the data of this phone into the storage in use, or compare it
 * ('phone_data.h')
 */
Chacheli::Request::Answer Chacheli::Main::_start_phone_data(bool check)
{
	Answer const refusal = _install_refusal();
	if (refusal.state == State::FAILED)
		return refusal;

	Answer const answer = _phone_data.start(check);
	_update_timer();
	return answer;
}


/*
 * Defined by sculpt_manager's main.cc for its graph, used by
 * 'Runtime_config::update_from_node' for the selected child only. Chacheli
 * selects no child.
 */
bool Sculpt::Runtime_config::hidden_from_graph(Start_name const &) { return false; }


void Component::construct(Genode::Env &env)
{
	static Chacheli::Main main(env);
}
