/*
 * \brief  Import of the phone's proprietary files
 * \author Ivan Loskutov
 * \date   2026-10-27
 *
 * The request 'import' with 'name: <bundle>' copies a proprietary bundle,
 * made on the PC by tool/proprietary_bundle and pushed into /data, into
 * /data/proprietary on
 * the storage in use. 'name' is the bundle's path below /data. The request
 * 'proprietary_rollback' swaps /data/proprietary with the former import
 * (/data/proprietary.old). The phone's model comes from /model/manager:
 *
 *   + import | device: panther | timeout_s: 600
 *
 * For the run, the option /model/option/managed gets 'import.copy'
 * (proprietary_import, a new 'version' per run) with default_fs_rw at
 * /data. The request runs until import.copy exited (or 'timeout_s'
 * passed), then the child is removed and the answer is the copier's last
 * line in the log: 'done | imported <n> files (<m> MiB), <k> files kept'
 * or 'failed | <reason>'. Refused while the storage is ram_fs.
 *
 * A child that reads the proprietary files only at its start does not see
 * the new ones, and on a new store it started before there were any (e.g.
 * the GPU's firmware, whose file system was denied). The import node names
 * such children with their option file, which a successful import or
 * rollback starts anew, as 'lf components restart' does (their 'version'
 * bumped):
 *
 *   + import | device: panther | timeout_s: 600
 *     + restart gpu_firmware | option: board
 *     + restart panthor_gpu  | option: board
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _IMPORT_H_
#define _IMPORT_H_

/* sculpt_manager includes */
#include <vfs.h>
#include <model/child_exit_state.h>

/* local includes */
#include <request.h>
#include <managed_option.h>

namespace Chacheli {

	using namespace Genode;

	class Import;
}


class Chacheli::Import : Noncopyable
{
	public:

		using Answer  = Request::Answer;
		using Message = Request::Message;
		using Name    = String<64>;
		using Path    = String<80>;

	private:

		using State = Request::State;

		Allocator         &_alloc;
		Sculpt::Vfs       &_vfs;
		Timer::Connection &_timer;
		Requests          &_requests;
		Managed_option    &_managed;
		uint64_t const     _remove_ms;  /* for the children to leave the state */

		enum { DEFAULT_TIMEOUT_S = 600, MAX_RESTARTS = 8 };

		struct Restart { Name child; Name option; };

		struct Job
		{
			enum class Phase { RUNNING, REMOVING };

			Phase    phase;
			unsigned version;      /* of the child 'import.copy' */
			uint64_t deadline;     /* ms, of the phase */
			uint64_t log_start;    /* size of /report/log at the start */
			bool     timed_out;
			int      code;
			bool     rollback;
			Path     bundle;       /* below /data */
			Name     device;
			Restart  restart[MAX_RESTARTS];  /* after the run */
			unsigned restarts;
		};

		Constructible<Job> _job { };

		unsigned _version;

		uint64_t _log_size()
		{
			try { return _vfs._root.file_size("/report/log"); }
			catch (...) { return 0; }
		}

		/**
		 * The copier's last result line in the log since the start
		 */
		Message _result(Message const &fallback)
		{
			enum : size_t { TAIL = 32*1024 };
			static char buf[TAIL];

			uint64_t const size = _log_size();
			uint64_t const from = max(_job->log_start, size > TAIL ? size - TAIL : 0);
			if (from >= size)
				return fallback;

			size_t n = 0;
			try {
				Readonly_file const file { _vfs._root, "/report/log" };
				n = file.read(Readonly_file::At { .pos = from }, { buf, size_t(size - from) });
			}
			catch (...) { return fallback; }

			Message result = fallback;
			bool untested = false;
			char const * const patterns[] = { "proprietary_import: ", "imported " };

			for (size_t line = 0; line < n; ) {
				size_t end = line;
				while (end < n && buf[end] != '\n') end++;

				/* only the lines of the copier ('[... import.copy] ...') */
				bool ours = false;
				for (size_t i = line; i + 12 <= end; i++)
					if (!strcmp(buf + i, "import.copy]", 12)) { ours = true; break; }
				if (!ours) { line = end + 1; continue; }

				for (char const *pattern : patterns) {
					size_t const plen = strlen(pattern);
					for (size_t i = line; i + plen <= end; i++) {
						if (strcmp(buf + i, pattern, plen) != 0)
							continue;
						size_t const start = (pattern == patterns[0]) ? i + plen : i;
						size_t stop = end;
						if (stop > start && buf[stop - 1] == '\r') stop--;
						result = Message(Cstring(buf + start, stop - start));
						break;
					}
				}
				for (size_t i = line; i + 9 <= end; i++)
					if (!strcmp(buf + i, "warning: ", 9)) untested = true;

				line = end + 1;
			}
			return untested ? Message(result, " (untested build)") : result;
		}

		void _gen_copy_child(Generator &g, Job const &job) const
		{
			g.node("child", [&] {
				g.attribute("name",    "import.copy");
				g.attribute("binary",  "proprietary_import");
				g.attribute("ram",     "16M");
				g.attribute("caps",    200);
				g.attribute("version", job.version);

				g.node("config", [&] {
					g.node("vfs", [&] {
						g.node("dir", [&] {
							g.attribute("name", "dev");
							g.node("log"); });
						g.node("dir", [&] {
							g.attribute("name", "data");
							g.node("fs", [&] { g.attribute("label", "data -> /"); }); });
					});
					g.node("libc", [&] {
						g.attribute("stdout", "/dev/log");
						g.attribute("stderr", "/dev/log"); });

					auto arg = [&] (auto const &value) {
						g.node("arg", [&] { g.attribute("value", value); }); };
					arg("proprietary_import");
					if (job.rollback) {
						arg("--rollback");
						arg("/data/proprietary");
					} else {
						arg(Path("/data/", job.bundle));
						arg("/data/proprietary");
						arg(job.device);
					}
				});

				g.node("connect", [&] {
					g.node("fs", [&] {
						g.attribute("name", "data");
						g.node("child", [&] { g.attribute("name", "default_fs_rw"); }); });
					g.node("rom", [&] { g.node("parent"); });
				});
			});
		}

		/**
		 * Start the children of 'restart' anew
		 */
		void _restart(Job const &job)
		{
			for (unsigned i = 0; i < job.restarts; i++) {
				Restart const &r = job.restart[i];
				Path const path { "/model/option/", r.option };
				_vfs.edit(path.string(), [&] (Hid_edit &edit) {
					edit.adjust({ "option | + child ", r.child, " | : version" }, 0u,
					            [&] (unsigned v) { return v + 1; }); });
			}
		}

		void _finish()
		{
			Job const job = *_job;

			Message const fallback = job.timed_out
				? Message("import timed out (see lf log)")
				: Message("proprietary_import exited with ", job.code, " (see lf log)");
			Message const result = _result(fallback);

			_job.destruct();

			if (!job.timed_out && job.code == 0) {
				_restart(job);
				_requests.finish({ State::DONE, result });
			} else
				_requests.finish({ State::FAILED, result });
		}

	public:

		Import(Allocator &alloc, Sculpt::Vfs &vfs, Timer::Connection &timer,
		       Requests &requests, Managed_option &managed,
		       unsigned last_version, uint64_t remove_ms)
		:
			_alloc(alloc), _vfs(vfs), _timer(timer), _requests(requests),
			_managed(managed), _remove_ms(remove_ms), _version(last_version)
		{ }

		bool busy() const { return _job.constructed(); }

		/**
		 * Start an import of 'bundle' (below /data), or the rollback
		 *
		 * \param manager  /model/manager
		 */
		Answer start(bool rollback, Path const &bundle, Node const &manager)
		{
			if (busy())
				return { State::FAILED, "chacheli busy" };

			Job job { };
			bool configured = false;
			uint64_t timeout_s = DEFAULT_TIMEOUT_S;

			manager.with_optional_sub_node("import", [&] (Node const &import) {
				configured = true;
				job.device = import.attribute_value("device", Name());
				timeout_s  = import.attribute_value("timeout_s", timeout_s);

				import.for_each_sub_node("restart", [&] (Node const &restart) {
					Restart const r { restart.attribute_value("name",   Name()),
					                  restart.attribute_value("option", Name()) };
					if (r.child.valid() && r.option.valid() && job.restarts < MAX_RESTARTS)
						job.restart[job.restarts++] = r;
				});
			});

			if (!configured || !job.device.valid())
				return { State::FAILED, "no import device in /model/manager" };

			if (!rollback) {
				if (!bundle.valid())
					return { State::FAILED, "no bundle named" };
				char const *p = bundle.string();
				bool safe = (p[0] != '/');
				for (char const *e = p; *e && safe; ) {
					char const *end = e;
					while (*end && *end != '/') end++;
					size_t const len = size_t(end - e);
					if (!len || (len == 1 && e[0] == '.') || (len == 2 && e[0] == '.' && e[1] == '.'))
						safe = false;
					e = *end ? end + 1 : end;
				}
				if (!safe)
					return { State::FAILED, Message("bad bundle path '", bundle, "'") };
			}

			job.phase     = Job::Phase::RUNNING;
			job.version   = ++_version;
			job.deadline  = _timer.elapsed_ms() + max(timeout_s, uint64_t(1))*1000;
			job.log_start = _log_size();
			job.rollback  = rollback;
			job.bundle    = bundle;

			_job.construct(job);
			_managed.update();

			return { State::RUNNING, rollback ? "rolling back" : "importing" };
		}

		/**
		 * Follow the run in the runtime's state report
		 *
		 * \param tick  called by the timer: deadlines apply
		 */
		void apply_state(Node const &state, bool tick)
		{
			if (!_job.constructed())
				return;

			Job &job = *_job;
			uint64_t const now = _timer.elapsed_ms();

			Sculpt::Child_exit_state const copy { state, "import.copy" };

			if (job.phase == Job::Phase::RUNNING) {
				if (copy.exists && copy.exited
				 && copy.version == Sculpt::Child_exit_state::Version(job.version))
					job.code = copy.code;
				else if (tick && now >= job.deadline)
					job.timed_out = true;
				else
					return;

				job.phase    = Job::Phase::REMOVING;
				job.deadline = now + _remove_ms;
				_managed.update();
				return;
			}

			/* REMOVING: until the copier left the state report */
			if (copy.exists && !(tick && now >= job.deadline))
				return;

			_finish();
		}

		/**
		 * Managed_option::Children part
		 */
		void gen_children(Generator &g) const
		{
			if (!_job.constructed() || _job->phase != Job::Phase::RUNNING)
				return;

			_gen_copy_child(g, *_job);
		}
};

#endif /* _IMPORT_H_ */
