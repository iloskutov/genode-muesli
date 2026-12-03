/*
 * \brief  Downloads from depot providers with Sculpt's download chain
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Chacheli downloads as sculpt_manager does, with its GUI-free parts (by
 * include path and vpath): the queues 'Download_queue',
 * 'Index_update_queue' and 'File_operation_queue' (model/) and the
 * children 'update' (depot_download_manager in a nested init, config ROM
 * depot_download.config), 'depot_rw' and 'public_rw' (chroots of
 * default_fs_rw to /depot and /public) and 'fs_tool' (runtime/), all
 * in Chacheli's option /model/option/managed ('gen_children').
 *
 * /model/install is Sculpt's managed config of the download manager.
 * Chacheli writes it whole each time the downloads change:
 *
 *   install | managed: yes | arch: arm_v8a
 *   + index | path: mueslitest/index/26.05
 *
 * unless its top node says 'managed: no': then the file is left alone and
 * the update child runs whenever it can (Sculpt's '_update_needed').
 *
 * The update child runs (Sculpt's '_update_running') while the storage is
 * used and prepared, the network is up (an uplink domain of the router,
 * 'wifi' or 'mobile' of /report/network/state, has an IPv4 address, see
 * app/uplinks) and a download is in
 * flight. An index update first removes the index and its quarantined
 * copies in /public with fs_tool, then downloads it. The download
 * manager's report /report/update/state tells done, failed, unavailable
 * or corrupted per path. The report stays on the storage of the report
 * child when the update child is gone: its content when the downloads
 * are queued is stale. A report counts once its content changed, or once
 * the update child of these downloads was seen in /report/state (any
 * report written after that is the new manager's, also one with the same
 * content as the stale one, e.g. 'done' again for the same index whose
 * progress reports were missed).
 *
 * fs_tool has a deadline ('FS_TOOL_MS'): a hung one would keep its file
 * operations in progress and block every later index update.
 *
 * An archive that left the depot (uninstall, clean) loses its downloaded
 * copy in /public too ('remove_downloaded', with fs_tool and the chroots
 * depot_rw and public_rw, also without a download): a later install
 * downloads it anew, also an archive published again in the same version
 * with another content, whose old copy would fail the signature check.
 *
 * A pkg is downloaded with its archives as Sculpt's 'trigger_pkg_download'
 * does ('download', '+ archive | path | source: no' in /model/install).
 * The manager reports the state of each archive while it works and only
 * the requested paths at the end, so the state of a failed archive
 * (corrupted, unavailable) is remembered from the reports until the next
 * download is queued ('failure').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _DOWNLOAD_H_
#define _DOWNLOAD_H_

/* Genode includes */
#include <base/attached_rom_dataspace.h>
#include <timer_session/connection.h>

/* sculpt_manager includes */
#include <vfs.h>
#include <runtime.h>
#include <model/build_info.h>
#include <model/child_exit_state.h>
#include <model/index_update_queue.h>

namespace Chacheli {

	using namespace Genode;

	class Download;
}


class Chacheli::Download : Noncopyable
{
	public:

		using Path  = Sculpt::Path;
		using State = String<16>;

		struct Action : Interface
		{
			/**
			 * The children or /model/install changed
			 */
			virtual void download_changed() = 0;
		};

		enum class Result { RUNNING, DONE, FAILED };

		enum : uint64_t { FS_TOOL_MS = 30*1000 };

	private:

		Allocator         &_alloc;
		Sculpt::Vfs       &_vfs;
		Timer::Connection &_timer;
		Action            &_action;

		Sculpt::Build_info const _build_info;

		Sculpt::Download_queue       _download_queue  { _alloc };
		Sculpt::File_operation_queue _file_operations { _alloc };
		Sculpt::Fs_tool_version      _fs_tool_version;

		Sculpt::Index_update_queue _index_updates {
			_alloc, _file_operations, _download_queue };

		bool _install_managed = true;
		bool _network_ready   = false;

		/*
		 * Update state when the downloads were queued, until a report of
		 * these downloads came
		 */
		Constructible<Buffered_node> _stale_state { };

		bool _old_update     = false;  /* update child of earlier downloads listed */
		bool _update_seen    = false;  /* update child of these downloads listed */
		bool _stale_reported = false;  /* a report was ignored as stale */
		bool _update_listed  = false;  /* update child in the last state report */

		/* state of an archive that failed since the downloads were queued */
		State _failure { };

		/**
		 * Ignore the update report as it is until one of the downloads
		 * just queued comes (see the comment at the top)
		 */
		void _arm_stale_guard()
		{
			_update_state_handler.with_node([&] (Node const &node) {
				_stale_state.construct(_alloc, node); });
			_old_update     = _update_listed;
			_update_seen    = false;
			_stale_reported = false;
			_failure        = { };
		}

		uint64_t _fs_tool_deadline = 0;  /* ms */
		unsigned _fs_tool_armed    = 0;  /* version the deadline is for */

		void _arm_fs_tool()
		{
			if (!_file_operations.any_operation_in_progress()
			 || _fs_tool_armed == _fs_tool_version.value)
				return;

			_fs_tool_armed    = _fs_tool_version.value;
			_fs_tool_deadline = _timer.elapsed_ms() + FS_TOOL_MS;
		}

		char _buf[16*1024] { };

		bool _update_running(bool storage_ready) const
		{
			return storage_ready && _network_ready
			    && (!_install_managed || _download_queue.any_active_download());
		}

		void _update_install()
		{
			if (!_install_managed)
				return;

			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, "install",
					[&] (Generator &g) {
						g.attribute("managed", "yes");
						g.attribute("arch", _build_info.arch);
						_download_queue.gen_install_entries(g); });

			result.with_result(
				[&] (size_t num_bytes) {
					try {
						New_file file { _vfs._root, "/model/install", { } };
						if (file.append(_buf, num_bytes) != New_file::Append_result::OK)
							warning("download: write error on /model/install");
					}
					catch (...) { warning("download: cannot write /model/install"); }
				},
				[&] (Buffer_error) { warning("download: install buffer exceeded"); });
		}

		void _handle_install(Node const &install)
		{
			bool const managed = install.has_type("empty")
			                  || install.attribute_value("managed", false);
			if (managed == _install_managed)
				return;

			_install_managed = managed;
			_action.download_changed();
		}

		void _handle_network(Node const &state)
		{
			bool ready = false;
			state.for_each_sub_node("domain", [&] (Node const &domain) {
				using Name = String<16>;
				using Ipv4 = String<32>;
				Name const name = domain.attribute_value("name", Name());
				Ipv4 const ipv4 = domain.attribute_value("ipv4", Ipv4());
				if ((name == "wifi" || name == "mobile")
				 && ipv4.valid() && ipv4 != "0.0.0.0/32")
					ready = true; });
			if (ready == _network_ready)
				return;

			_network_ready = ready;
			_action.download_changed();
		}

		void _handle_update_state(Node const &state)
		{
			if (_stale_state.constructed()) {
				if (!_update_seen && !_stale_state->differs_from(state)) {
					_stale_reported = true;
					return;
				}
				_stale_state.destruct();
			}
			_apply_update_state(state);
		}

		void _apply_update_state(Node const &state)
		{
			state.for_each_sub_node([&] (Node const &elem) {
				State const s = elem.attribute_value("state", State());
				if (s == "corrupted" || s == "unavailable"
				 || (s == "failed" && !_failure.valid()))
					_failure = s; });

			_download_queue.apply_update_state(state);
			_download_queue.remove_completed_downloads();
			_index_updates.apply_update_state(state);
			_action.download_changed();
		}

		Sculpt::Vfs::Handler<Download> _install_handler {
			_vfs, "/model/install", *this, &Download::_handle_install };

		Sculpt::Vfs::Handler<Download> _network_handler {
			_vfs, "/report/network/state", *this, &Download::_handle_network };

		Sculpt::Vfs::Handler<Download> _update_state_handler {
			_vfs, "/report/update/state", *this, &Download::_handle_update_state };

	public:

		/**
		 * Constructor
		 *
		 * \param fs_tool_version  first version of the child 'fs_tool',
		 *                         above the highest one seen
		 */
		Download(Env &env, Allocator &alloc, Sculpt::Vfs &vfs,
		         Timer::Connection &timer, Action &action,
		         unsigned fs_tool_version)
		:
			_alloc(alloc), _vfs(vfs), _timer(timer), _action(action),
			_build_info(Sculpt::Build_info::from_node(
				Attached_rom_dataspace(env, "build_info").node())),
			_fs_tool_version { fs_tool_version }
		{ }

		/**
		 * Generate the children of the downloads into the option
		 *
		 * \param storage_ready  the storage in use (ram_fs or a partition)
		 *                       is prepared
		 */
		void gen_children(Generator &g, bool storage_ready) const
		{
			bool const update = _update_running(storage_ready);
			bool const files  = storage_ready && _file_operations.any_operation_in_progress();

			auto chroot = [&] (Sculpt::Child_name const &name, Path const &path) {
				g.node("child", [&] {
					Sculpt::gen_chroot_child_content(g, name, path,
					                                 Sculpt::WRITEABLE); }); };

			if (update || files) {
				chroot("depot_rw",  "/depot");
				chroot("public_rw", "/public");
			}

			if (files)
				g.node("child", [&] {
					Sculpt::gen_fs_tool_child_content(g, _fs_tool_version,
					                                  _file_operations); });

			if (update)
				g.node("child", [&] { Sculpt::gen_update_child_content(g); });
		}

		/**
		 * Look for the exit of the child 'fs_tool' in the runtime's state
		 *
		 * Once it removed an index, the index is downloaded (sculpt_manager's
		 * '_handle_runtime_state').
		 */
		void apply_runtime_state(Node const &state)
		{
			Sculpt::Child_exit_state const update { state, "update" };

			_update_listed = update.exists;

			/* the update child of these downloads, after the one before left */
			if (_stale_state.constructed() && !_update_seen) {
				if (_old_update && !update.exists)
					_old_update = false;
				if (!_old_update && update.exists && !update.exited) {
					_update_seen = true;
					if (_stale_reported) {
						_stale_state.destruct();
						_update_state_handler.with_node([&] (Node const &node) {
							_apply_update_state(node); });
					}
				}
			}

			Sculpt::Child_exit_state const fs_tool { state, "fs_tool" };

			if (!fs_tool.exited || fs_tool.version
			    != Sculpt::Child_exit_state::Version(_fs_tool_version.value))
				return;

			_file_operations.schedule_next_operations();
			_fs_tool_version.value++;

			unsigned const count = _index_updates.download_count;
			_index_updates.try_schedule_downloads();
			if (_index_updates.download_count != count) {
				_arm_stale_guard();
				_update_install();
			}
			_arm_fs_tool();
			_action.download_changed();
		}

		/**
		 * Download the index at 'path' anew (sculpt_manager's
		 * 'update_sculpt_index')
		 */
		void update_index(Path const &path)
		{
			_download_queue.remove_inactive_downloads();
			_index_updates.remove_inactive_updates();
			_index_updates.add(path, Sculpt::Verify { true });
			_arm_fs_tool();
			_action.download_changed();
		}

		/**
		 * Remove the downloaded copy of an archive that left the depot
		 */
		void remove_downloaded(Path const &archive)
		{
			_file_operations.remove_file(Path("/rw/public/", archive, ".tar.xz"));
			_file_operations.remove_file(Path("/rw/public/", archive, ".tar.xz.sig"));

			if (!_file_operations.any_operation_in_progress())
				_file_operations.schedule_next_operations();

			_arm_fs_tool();
			_action.download_changed();
		}

		/**
		 * True if fs_tool runs longer than 'FS_TOOL_MS'
		 */
		bool fs_tool_timed_out() const
		{
			return _file_operations.any_operation_in_progress()
			    && _timer.elapsed_ms() >= _fs_tool_deadline;
		}

		bool network_ready() const { return _network_ready; }

		Sculpt::Build_info::Value arch() const { return _build_info.arch; }

		/**
		 * Download the pkg or archive at 'path' with the archives it needs
		 * (sculpt_manager's 'trigger_pkg_download')
		 */
		void download(Path const &path)
		{
			_download_queue.remove_inactive_downloads();
			_download_queue.add(path, Sculpt::Verify { true });
			_arm_stale_guard();
			_update_install();
			_action.download_changed();
		}

		/**
		 * State of the download of 'path' ('download')
		 *
		 * A download that is done leaves the queue ('remove_completed_downloads').
		 *
		 * \param state  the state of the failed archive, 'failed' if unknown
		 */
		Result archive_result(Path const &path, State &state) const
		{
			if (_download_queue.in_progress(path))
				return Result::RUNNING;

			bool failed = false;
			_download_queue.with_download(path, [&] (auto const &download) {
				using S = Sculpt::Download_queue::Download::State;
				if (download.state == S::FAILED)
					failed = true; });

			if (!failed)
				return Result::DONE;

			state = _failure.valid() ? _failure : State("failed");
			return Result::FAILED;
		}

		/**
		 * State of an archive that failed since the downloads were queued,
		 * invalid if none
		 */
		State failure() const { return _failure; }

		/**
		 * Message for a download that ended in 'state'
		 *
		 * fetchurl's errors end as a failed verification as well.
		 */
		static String<128> failure_message(State const &state)
		{
			if (state == "corrupted")
				return "download failed (corrupted): server unreachable or signature mismatch";
			return { "download failed (", state.valid() ? state : State("failed"), ")" };
		}

		/**
		 * State of the update of the index at 'path'
		 *
		 * \param state  the state of the failed download in the report
		 */
		Result index_result(Path const &path, State &state) const
		{
			Result result = Result::FAILED;
			_index_updates.with_update(path, [&] (auto const &update) {
				using S = Sculpt::Index_update_queue::Update::State;
				result = (update.state == S::DONE)   ? Result::DONE
				       : (update.state == S::FAILED) ? Result::FAILED
				       :                               Result::RUNNING; });

			if (result == Result::FAILED)
				_update_state_handler.with_node([&] (Node const &report) {
					report.for_each_sub_node([&] (Node const &elem) {
						if (elem.attribute_value("path", Path()) == path)
							state = elem.attribute_value("state", State()); }); });
			return result;
		}

		/**
		 * Forget the downloads and updates that ended, drop them from
		 * /model/install
		 */
		void release()
		{
			_download_queue.remove_inactive_downloads();
			_index_updates.remove_inactive_updates();
			_update_install();
		}

		/**
		 * Stop every download, index update and file operation (after a
		 * deadline)
		 *
		 * fs_tool goes with its operations; the next one gets a new
		 * version. '_updates' and '_operations' are members of
		 * sculpt_manager's queues, which have no way to drop an active
		 * entry.
		 */
		void abort()
		{
			_download_queue.reset();
			_index_updates._updates.for_each([&] (auto &update) {
				destroy(_alloc, &update); });
			if (_file_operations.any_operation_in_progress())
				_fs_tool_version.value++;
			_file_operations._operations.for_each([&] (auto &operation) {
				destroy(_alloc, &operation); });
			_stale_state.destruct();
			_update_install();
			_action.download_changed();
		}
};

#endif /* _DOWNLOAD_H_ */
