/*
 * \brief  Import and check of the data of this phone
 * \author Ivan Loskutov
 * \date   2026-11-21
 *
 * The requests 'phone_data_import' and 'phone_data_check' run the child
 * 'phone_data' (phone_data_import), which reads the phone's
 * partitions efs and modem_userdata (f2fs) and persist (ext4) read-only,
 * the boot loader's device tree and bootconfig (ROMs 'boot_dtb' and
 * 'boot_config' of core), and writes /data/device or
 * compares it with them. The board option's part_block serves the
 * partitions to 'phone_data -> <name>'.
 *
 * As the proprietary import ('import.h'): the child is part of the option
 * /model/option/managed for the run, with a new 'version' each time; the
 * request runs until the child exited (or 600 s passed), then it is
 * removed and the answer is its last line in the log
 * ('phone_data_import: <message>'), done or failed by its exit code.
 * Refused while the storage is ram_fs.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PHONE_DATA_H_
#define _PHONE_DATA_H_

/* sculpt_manager includes */
#include <vfs.h>
#include <model/child_exit_state.h>

/* local includes */
#include <request.h>
#include <managed_option.h>

namespace Chacheli {

	using namespace Genode;

	class Phone_data;
}


class Chacheli::Phone_data : Noncopyable
{
	public:

		using Answer  = Request::Answer;
		using Message = Request::Message;

	private:

		using State = Request::State;

		Sculpt::Vfs       &_vfs;
		Timer::Connection &_timer;
		Requests          &_requests;
		Managed_option    &_managed;
		uint64_t const     _remove_ms;  /* for the child to leave the state */

		enum { TIMEOUT_S = 600 };

		struct Job
		{
			enum class Phase { RUNNING, REMOVING };

			Phase    phase;
			unsigned version;      /* of the child 'phone_data' */
			uint64_t deadline;     /* ms, of the phase */
			uint64_t log_start;    /* size of /report/log at the start */
			bool     timed_out;
			int      code;
			bool     check;
		};

		Constructible<Job> _job { };

		unsigned _version;

		uint64_t _log_size()
		{
			try { return _vfs._root.file_size("/report/log"); }
			catch (...) { return 0; }
		}

		/**
		 * The child's last result line in the log since the start
		 */
		Message _result(Message const &fallback)
		{
			enum : size_t { TAIL = 16*1024 };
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
			char   const pattern[] = "phone_data_import: ";
			size_t const plen      = sizeof(pattern) - 1;

			for (size_t line = 0; line < n; ) {
				size_t end = line;
				while (end < n && buf[end] != '\n') end++;

				/* only the lines of the child ('[... phone_data] ...') */
				bool ours = false;
				for (size_t i = line; i + 11 <= end; i++)
					if (!strcmp(buf + i, "phone_data]", 11)) { ours = true; break; }

				for (size_t i = line; ours && i + plen <= end; i++) {
					if (strcmp(buf + i, pattern, plen) != 0)
						continue;
					size_t stop = end;
					if (stop > i + plen && buf[stop - 1] == '\r') stop--;
					result = Message(Cstring(buf + i + plen, stop - i - plen));
					break;
				}
				line = end + 1;
			}
			return result;
		}

		void _gen_child(Generator &g, Job const &job) const
		{
			g.node("child", [&] {
				g.attribute("name",    "phone_data");
				g.attribute("binary",  "phone_data_import");
				g.attribute("ram",     "128M");
				g.attribute("caps",    1000);
				g.attribute("version", job.version);

				auto dir = [&] (char const *name, auto const &fn) {
					g.node("dir", [&] { g.attribute("name", name); fn(); }); };

				auto fs = [&] (char const *name, char const *type) {
					dir(name, [&] {
						g.node(type, [&] {
							g.attribute("block", String<32>("/dev/", name)); }); }); };

				auto block = [&] (char const *name) {
					g.node("block", [&] {
						g.attribute("name",  name);
						g.attribute("label", name); }); };

				g.node("config", [&] {
					g.node("vfs", [&] {
						dir("dev", [&] {
							g.node("log");
							block("efs");
							block("modem_userdata"); });
						dir("src", [&] {
							g.node("rom", [&] { g.attribute("name", "boot_dtb"); });
							g.node("rom", [&] { g.attribute("name", "boot_config"); });
							fs("efs",            "f2fs");
							fs("modem_userdata", "f2fs");
							dir("persist", [&] {
								g.node("lx_ext4", [&] {
									g.attribute("label", "persist"); }); });
						});
						dir("data", [&] {
							g.node("fs", [&] { g.attribute("label", "data -> /"); }); });
					});
					g.node("libc", [&] {
						g.attribute("stdout", "/dev/log");
						g.attribute("stderr", "/dev/log"); });

					auto arg = [&] (auto const &value) {
						g.node("arg", [&] { g.attribute("value", value); }); };
					arg("phone_data_import");
					arg(job.check ? "check" : "import");
					arg("/src");
					arg("/data/device");
				});

				g.node("connect", [&] {
					g.node("fs", [&] {
						g.attribute("name", "data");
						g.node("child", [&] { g.attribute("name", "default_fs_rw"); }); });
					static char const * const partitions[] {
						"efs", "modem_userdata", "persist" };
					for (char const *name : partitions)
						g.node("block", [&] {
							g.attribute("name", name);
							g.node("child", [&] { g.attribute("name", "part_block"); }); });
					g.node("rom", [&] { g.node("parent"); });
				});
			});
		}

		void _finish()
		{
			Job const job = *_job;

			Message const fallback = job.timed_out
				? Message("phone data timed out (see lf log)")
				: Message("phone_data_import exited with ", job.code, " (see lf log)");
			Message const result = _result(fallback);

			_job.destruct();

			_requests.finish({ (!job.timed_out && job.code == 0) ? State::DONE
			                                                     : State::FAILED,
			                   result });
		}

	public:

		Phone_data(Sculpt::Vfs &vfs, Timer::Connection &timer, Requests &requests,
		           Managed_option &managed, unsigned last_version, uint64_t remove_ms)
		:
			_vfs(vfs), _timer(timer), _requests(requests), _managed(managed),
			_remove_ms(remove_ms), _version(last_version)
		{ }

		bool busy() const { return _job.constructed(); }

		Answer start(bool check)
		{
			if (busy())
				return { State::FAILED, "chacheli busy" };

			_job.construct(Job { .phase     = Job::Phase::RUNNING,
			                     .version   = ++_version,
			                     .deadline  = _timer.elapsed_ms() + TIMEOUT_S*1000,
			                     .log_start = _log_size(),
			                     .timed_out = false,
			                     .code      = 0,
			                     .check     = check });
			_managed.update();

			return { State::RUNNING, check ? "checking" : "importing" };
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

			Sculpt::Child_exit_state const child { state, "phone_data" };

			if (job.phase == Job::Phase::RUNNING) {
				if (child.exists && child.exited
				 && child.version == Sculpt::Child_exit_state::Version(job.version))
					job.code = child.code;
				else if (tick && now >= job.deadline)
					job.timed_out = true;
				else
					return;

				job.phase    = Job::Phase::REMOVING;
				job.deadline = now + _remove_ms;
				_managed.update();
				return;
			}

			/* REMOVING: until the child left the state report */
			if (child.exists && !(tick && now >= job.deadline))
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

			_gen_child(g, *_job);
		}
};

#endif /* _PHONE_DATA_H_ */
