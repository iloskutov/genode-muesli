/*
 * \brief  Record a trace of the system as an FXT file, for Perfetto
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * Traces the threads of the 'processes' (all if empty; not core's, the
 * kernel's and its own) with the trace policy 'fxt', which
 * writes FXT events (RPCs, signals, checkpoints) into each thread's trace
 * buffer. Events that a thread wrote over before they were copied appear
 * as an instant event "lost events" on that thread. Text of
 * 'Genode::trace' becomes an instant event too, with the arguments of
 * its "name, key: value, ..." (include/fxt/text.h), as the policy makes
 * them of a checkpoint's name.
 * Every 'period_ms' it copies the events of all buffers into the file
 * /trace/<n>.fxt, the names of events, counters and arguments as indices
 * into the file's string table, and samples the execution time of every thread, also of
 * core's and the kernel's, as counters: the load of each CPU, of each
 * component, and (with 'threads: yes') of each thread of the 'processes',
 * in percent of one CPU. With the ROM "cpufreq" of gs201_platform, also the frequency and
 * the temperature of each cluster. Processes are the session labels,
 * threads their threads.
 *
 * With 'memory: yes' and the ROM "state" of the runtime's init (with
 * 'child_ram' and 'child_caps'), each component of the runtime has the
 * counters ram (used_mib, quota_mib) and caps (used, quota), written
 * whenever the report changes. 'runtime' is the session label of that
 * init, the prefix of its children's labels.
 *
 * With 'sched: yes' and the kernel's ROM "sched_trace" (base-hw), the trace
 * has the context switches of all threads of all CPUs, for Perfetto's CPU
 * tracks. A record names a thread by the key of its session label and
 * name, which a trace subject of the same label and name resolves. Two
 * threads of the same name in one component appear as one, threads without
 * a subject (e.g. vCPUs) as "unknown". Records that the kernel wrote over
 * before they were copied are counted in the log. With the ROM's version
 * 2, also the counters of the kernel per CPU and second, as counters
 * "cpu<n> kernel" (syscalls, irqs, exceptions, vm_exits, time_calls,
 * ipc_calls, ipc_calls_remote, ipc_helping, lock_acquired, lock_contended,
 * lock_wait_us, cache_calls, cache_bytes), and the 'Kernel::time()' calls
 * of each thread per second (time_calls).
 *
 *   config | period_ms: 100 | buffer: 64K | trace_ram: 32M | arg_buffer: 128K
 *          | processes: | max_size: 256M | keep: 5 | threads: yes
 *          | events: yes | cpufreq: no | sched: no
 *          | memory: no | runtime: init -> runtime
 *          | flight: 0 | dump: 0
 *     + vfs | + fs
 *
 * 'processes' is a comma-separated list of components, each by its name
 * or with its parents, e.g. "ladybird, store.fs, faenschterli -> keyboard".
 * An entry selects the components whose session label contains its
 * elements in a row, and their children.
 *
 * With 'flight: <size>' (e.g. 32M), fxt_trace is a flight recorder: it
 * keeps the output of the last periods in RAM, up to 'size', and writes
 * nothing until 'dump' changes in its config. Then it writes them as a
 * new file, names of all processes and threads first, 1 MiB per period,
 * and records on meanwhile; the chunks not yet written stay in the RAM.
 * The heap needs RAM for 'size' beyond the other needs.
 *
 * Otherwise the file is complete when it reaches 'max_size' (the phone
 * writes about 1.2 MB/s, 256M last 3.5 minutes), then tracing stops;
 * <n> is one more than the highest number in /trace, and only the 'keep'
 * newest files remain. Open it in Perfetto (ui.perfetto.dev).
 *
 * A thread's buffer has two halves: when a thread fills one half within a
 * period while the other is not yet read, it overwrites its events. With
 * 64K and 100 ms, that is beyond 320 KB/s, where busy threads of the
 * phone write up to 80 KB/s. The trace RAM holds a buffer for each traced
 * thread (32M: about 490 threads).
 *
 * The TRACE session needs global reach (an empty label at the top init).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <dataspace/client.h>
#include <fxt/record.h>
#include <fxt/text.h>
#include <hash/fnv.h>
#include <os/vfs.h>
#include <rom_session/connection.h>
#include <timer_session/connection.h>
#include <trace_session/connection.h>
#include <util/fifo.h>
#include <util/list.h>

/* context switches of base-hw's kernel, see target.mk */
#ifdef FXT_TRACE_SCHED
#include <cpu_control_session/sched_trace.h>
#endif

namespace Fxt_trace {
	using namespace Genode;
	struct Main;
}


struct Fxt_trace::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Node const _node = _config.node();

	using Label = String<Session_label::capacity()>;

	unsigned const _period_ms  = max(_node.attribute_value("period_ms", 100u), 10u);
	size_t   const _buffer     = _node.attribute_value("buffer",     Number_of_bytes(64*1024));
	size_t   const _trace_ram  = _node.attribute_value("trace_ram",  Number_of_bytes(32*1024*1024));
	size_t   const _arg_buffer = _node.attribute_value("arg_buffer", Number_of_bytes(128*1024));
	size_t   const _max_size   = _node.attribute_value("max_size",   Number_of_bytes(256*1024*1024));
	unsigned const _keep       = max(_node.attribute_value("keep", 5u), 1u);
	bool     const _threads    = _node.attribute_value("threads", true);
	bool     const _events     = _node.attribute_value("events",  true);
	size_t   const _flight     = _node.attribute_value("flight",     Number_of_bytes(0));
	unsigned       _dump       = _node.attribute_value("dump", 0u);
	using Processes = String<512>;
	Processes const _selection = _node.attribute_value("processes", Processes());

	/*
	 * Call 'fn(start, len)' for each element of 's', separated by 'sep',
	 * without the spaces around it
	 */
	static void _for_each_element(char const *s, char const *sep, auto const &fn)
	{
		size_t const sep_len = strlen(sep);
		while (*s) {
			char const *end = s;
			while (*end && strcmp(end, sep, sep_len) != 0) end++;

			char const *b = s, *e = end;
			while (b < e && *b == ' ') b++;
			while (e > b && e[-1] == ' ') e--;
			if (e > b) fn(b, size_t(e - b));

			s = *end ? end + sep_len : end;
		}
	}

	/* whether the label contains the elements of 'entry' in a row */
	static bool _contains(Label const &label, char const *entry, size_t len)
	{
		enum { MAX = 16 };
		struct Span { char const *s; size_t n; };
		Span l[MAX], e[MAX];
		unsigned nl = 0, ne = 0;

		_for_each_element(label.string(), " -> ", [&] (char const *s, size_t n) {
			if (nl < MAX) l[nl++] = { s, n }; });

		String<128> const entry_str(Cstring(entry, len));
		_for_each_element(entry_str.string(), "->", [&] (char const *s, size_t n) {
			if (ne < MAX) e[ne++] = { s, n }; });

		for (unsigned i = 0; ne && i + ne <= nl; i++) {
			bool match = true;
			for (unsigned j = 0; j < ne && match; j++)
				match = (l[i + j].n == e[j].n && !strcmp(l[i + j].s, e[j].s, e[j].n));
			if (match)
				return true;
		}
		return false;
	}

	bool _selected(Label const &label) const
	{
		/* its own threads would trace their own writing of the trace */
		if (Session_label(label).last_element() == "fxt_trace")
			return false;

		bool all = true, found = false;
		_for_each_element(_selection.string(), ",", [&] (char const *s, size_t n) {
			all = false;
			if (_contains(label, s, n))
				found = true; });
		return all || found;
	}

	Root_directory _root = _node.with_sub_node("vfs",
		[&] (Node const &vfs) -> Root_directory { return { _env, _heap, vfs }; },
		[&] ()                -> Root_directory { return { _env, _heap }; });

	Vfs::Timestamp const _ts { 0 };

	using Path = Directory::Path;

	/*
	 * The file: /trace/<n>.fxt
	 */
	static Path _file_path(unsigned n) { return Path("/trace/", n, ".fxt"); }

	/* removes the oldest files, so that the new one is the 'keep'th */
	Path _next_file()
	{
		_root.create_sub_directory("/trace", _ts);

		enum { MAX_FILES = 64 };
		unsigned numbers[MAX_FILES] { }, count = 0;
		Directory { _root, "/trace" }.for_each_entry([&] (Directory::Entry const &e) {
			unsigned n = 0;
			size_t const len = ascii_to(e.name().string(), n);
			if (len && count < MAX_FILES
			 && e.name() == String<32>(n, ".fxt"))
				numbers[count++] = n;
		});
		for (unsigned i = 1; i < count; i++)
			for (unsigned j = i; j > 0 && numbers[j - 1] > numbers[j]; j--) {
				unsigned const t = numbers[j]; numbers[j] = numbers[j - 1]; numbers[j - 1] = t; }

		unsigned first = 0;
		for (; count - first >= _keep; first++) {
			_root.unlink(_file_path(numbers[first]));
			log("removed ", _file_path(numbers[first]));
		}
		return _file_path(count ? numbers[count - 1] + 1 : 1);
	}

	Path _file = _flight ? Path() : _next_file();

	/*
	 * Output, written to the file every period
	 */
	enum { OUT_SIZE = 512*1024 };
	char   _out[OUT_SIZE];
	size_t _out_len = 0;
	size_t _written = 0;
	bool   _done    = false;
	bool   _dumping = false;   /* writing a flight-recorder file */

	void _append(char const *src, size_t len)
	{
		try {
			Append_file file { _root, _file, _ts };
			if (file.append(src, len) != Append_file::Append_result::OK)
				warning("write to ", _file, " failed");
		}
		catch (...) { warning("cannot open ", _file); }
		_written += len;
	}

	void _flush()
	{
		if (!_out_len)
			return;
		if (_flight && !_dumping)
			_keep_chunk(_out, _out_len);
		else
			_append(_out, _out_len);
		_out_len = 0;
	}

	/*
	 * Flight recorder: the output of the periods in RAM, oldest first
	 */
	struct Chunk
	{
		size_t   const len;
		uint64_t const time;   /* ticks when it was kept */
		Chunk         *next = nullptr;

		char *data() { return (char *)(this + 1); }

		Chunk(size_t len, uint64_t time) : len(len), time(time) { }
	};

	/*
	 * Oldest first. A dump writes from '_cursor' up to '_dump_last', so
	 * only the chunks before '_cursor' may be dropped meanwhile.
	 */
	Chunk *_head = nullptr, *_tail = nullptr;
	Chunk *_cursor = nullptr, *_dump_last = nullptr;
	size_t _chunks_size = 0;
	size_t _chunks_lost = 0;   /* bytes, while a dump holds the RAM */

	void _drop_oldest_chunk()
	{
		Chunk &c = *_head;
		_head = c.next;
		if (!_head) _tail = nullptr;
		_chunks_size -= c.len;
		_heap.free(&c, sizeof(Chunk) + c.len);
	}

	void _keep_chunk(char const *src, size_t len)
	{
		while (_head && _head != _cursor && _chunks_size + len > _flight)
			_drop_oldest_chunk();

		if (_chunks_size + len > _flight) {
			_chunks_lost += len;
			return;
		}

		_heap.try_alloc(sizeof(Chunk) + len).with_result(
			[&] (Allocator::Allocation &a) {
				a.deallocate = false;
				Chunk &c = *construct_at<Chunk>(a.ptr, len, Fxt::ticks());
				memcpy(c.data(), src, len);
				if (_tail) _tail->next = &c; else _head = &c;
				_tail = &c;
				_chunks_size += len; },
			[&] (Alloc_error) {
				warning("flight recorder: out of RAM, dropped ", len, " bytes"); });
	}

	/* writer for a record of up to 'size' bytes */
	Fxt::Writer _writer(size_t size)
	{
		if (_out_len + size > OUT_SIZE)
			_flush();
		return { _out + _out_len };
	}

	void _commit(Fxt::Writer const &w) { _out_len += w.pos; }

	/*
	 * Processes (session labels) and threads (trace subjects)
	 */
	enum : uint64_t { CPUS_KOID = 1, THREAD_KOID_BASE = 0x100000 };

	struct Process : List<Process>::Element
	{
		Label    const label;
		uint64_t const koid;
		bool     const selected;   /* by 'processes' */
		uint64_t       used = 0;

		Process(Label const &label, uint64_t koid, bool selected)
		: label(label), koid(koid), selected(selected) { }
	};

	List<Process> _processes { };
	uint64_t      _next_process_koid = CPUS_KOID + 1;

	struct Thread : List<Thread>::Element
	{
		Trace::Subject_id  const id;
		Process                 &process;
		Trace::Thread_name const name;
		uint64_t           const koid = THREAD_KOID_BASE + id.id;
#ifdef FXT_TRACE_SCHED
		uint64_t           const key  = Cpu_control::Sched_trace::key(process.label.string(),
		                                                               name.string());
#endif

		Constructible<Attached_dataspace> ds { };

		Trace::Buffer *buffer = nullptr;

		Trace::Buffer::Entry cursor = Trace::Buffer::Entry::invalid();

		unsigned long long lost = 0;   /* lost entries counted so far */

		uint64_t last_time = 0;        /* of its last event copied */

		uint64_t total = 0, used = 0;
		unsigned cpu   = 0;
		bool     fresh = true, seen = true, dead = false;

		bool idle() const { return process.label == "kernel" && name == "idle"; }

		Thread(Thread const &) = delete;
		Thread &operator = (Thread const &) = delete;

		Thread(Trace::Subject_id id, Process &process, Trace::Thread_name const &name)
		: id(id), process(process), name(name) { }
	};

	List<Thread> _threads_list { };

	enum { MAX_CPUS = 16 };

	uint64_t _idle_koid[MAX_CPUS] { };   /* idle thread of each CPU */

	void _kernel_object(uint64_t koid, char const *name, bool thread, uint64_t process)
	{
		size_t const len = Fxt::length(name, 200);
		Fxt::Writer w = _writer(Fxt::Writer::kernel_object_size(len, thread));
		w.kernel_object(koid, name, len, thread, process);
		_commit(w);
	}

	Process &_process(Label const &label)
	{
		for (Process *p = _processes.first(); p; p = p->next())
			if (p->label == label)
				return *p;

		Process &p = *new (_heap) Process(label, _next_process_koid++, _selected(label));
		_processes.insert(&p);
		_kernel_object(p.koid, label.string(), false, 0);
		return p;
	}

	Thread *_lookup(Trace::Subject_id id)
	{
		for (Thread *t = _threads_list.first(); t; t = t->next())
			if (t->id == id)
				return t;
		return nullptr;
	}

	/*
	 * Trace session and policy
	 */
	Trace::Connection _trace { _env, _trace_ram, _arg_buffer };

	Rom_connection                 _policy_rom  { _env, "fxt" };
	Rom_dataspace_capability const _policy_ds   { _policy_rom.dataspace() };
	size_t                   const _policy_size { Dataspace_client(_policy_ds).size() };

	Trace::Connection::Alloc_policy_result const _policy_id {
		_trace.alloc_policy({ _policy_size }) };

	bool _traceable(Process const &p) const {
		return _events && p.selected && p.label != "core" && p.label != "kernel"; }

	bool _out_of_quota = false;

	void _start_tracing(Thread &t)
	{
		_policy_id.with_result([&] (Trace::Policy_id policy) {
			if (_trace.trace(t.id, policy, Trace::Buffer_size { _buffer }).failed()) {
				if (!_out_of_quota)
					warning("trace RAM exhausted, not all threads are traced");
				_out_of_quota = true;
				return;
			}
			t.ds.construct(_env.rm(), _trace.buffer(t.id));
			t.buffer = t.ds->local_addr<Trace::Buffer>();
		}, [&] (auto) { });
	}

	bool _truncated = false;

	void _sample_subjects()
	{
		for (Thread *t = _threads_list.first(); t; t = t->next())
			t->seen = false;

		auto const n = _trace.for_each_subject_info([&] (Trace::Subject_id id,
		                                                  Trace::Subject_info const &info) {
			Thread *t = _lookup(id);
			if (!t) {
				if (info.state() == Trace::Subject_info::DEAD)
					return;
				Label const label = info.session_label();
				Process &p = _process(label);
				t = new (_heap) Thread(id, p, info.thread_name());
				_threads_list.insert(t);
				_kernel_object(t->koid, t->name.string(), true, p.koid);
				if (_traceable(p))
					_start_tracing(*t);
			}

			Trace::Execution_time const et = info.execution_time();
			uint64_t const total = et.thread_context ? et.thread_context
			                                         : et.scheduling_context;
			t->used  = (t->fresh || total < t->total) ? 0 : total - t->total;
			t->total = total;
			t->fresh = false;
			t->cpu   = unsigned(info.affinity().xpos());
			t->dead  = info.state() == Trace::Subject_info::DEAD;
			t->seen  = true;

			if (t->idle() && t->cpu < MAX_CPUS)
				_idle_koid[t->cpu] = t->koid;
		});

		if (n.count == n.limit && !_truncated) {
			warning("more subjects than the arg_buffer holds, some are missing");
			_truncated = true;
		}
	}

	/* events lost in this period, for the log */
	unsigned long long _lost = 0;
	unsigned           _lost_threads = 0;

	void _lost_event(Thread &t, unsigned long long count)
	{
		static char const name[] = "lost events";
		Fxt::Writer::Arg const a { "count", Fxt::ARG_UINT64, count };
		Fxt::Writer w = _writer(Fxt::Writer::event_size(sizeof(name) - 1, &a, false));
		w.event(Fxt::EVENT_INSTANT, Fxt::ticks(), t.process.koid, t.koid,
		        name, sizeof(name) - 1, &a);
		_commit(w);
		_lost += count;
		_lost_threads++;
	}

	/*
	 * String table: each name gets an index at its first use, defined by a
	 * string record written before that use. A flight-recorder file gets
	 * the whole table first. Names beyond its size stay inline.
	 */
	enum { STRINGS = 4096, STRING_SLOTS = 2*STRINGS, MAX_STRING_LEN = 120 };

	struct String_entry { char const *s; size_t len; };

	String_entry * const _strings      = new (_heap) String_entry[STRINGS] { };
	uint16_t     * const _string_slots = new (_heap) uint16_t[STRING_SLOTS] { };
	unsigned             _string_count = 0;

	void _write_string(unsigned index)
	{
		String_entry const &e = _strings[index];
		Fxt::Writer w = _writer(Fxt::Writer::string_record_size(e.len));
		w.string_record(index, e.s, e.len);
		_commit(w);
	}

	/* index of a name, 0 if it stays inline; may write a string record */
	uint64_t _string(char const *s, size_t len)
	{
		if (!len || len > MAX_STRING_LEN)
			return 0;

		uint32_t const hash = Hash::fnv1a_32(s, len);

		for (unsigned i = 0; i < STRING_SLOTS; i++) {
			uint16_t &slot = _string_slots[(hash + i) % STRING_SLOTS];
			if (slot) {
				String_entry const &e = _strings[slot];
				if (e.len == len && memcmp(e.s, s, len) == 0)
					return slot;
				continue;
			}
			if (_string_count + 1 >= STRINGS)
				return 0;

			char * const copy = new (_heap) char[len];
			memcpy(copy, s, len);
			slot = uint16_t(++_string_count);
			_strings[slot] = { copy, len };
			_write_string(slot);
			return slot;
		}
		return 0;
	}

	/* an event record of the policy, which fills 'len' exactly */
	static bool _valid(char const *src, size_t len)
	{
		uint64_t header = 0;
		for (unsigned i = 0; i < 8; i++)
			header |= uint64_t((unsigned char)src[i]) << (8*i);
		return len >= 32 && len % 8 == 0 && (header & 0xf) == Fxt::RECORD_EVENT
		    && ((header >> 4) & 0xfff) * 8 == len;
	}

	void _copy_events(Thread &t)
	{
		Trace::Buffer &b = *t.buffer;
		if (!b.initialized())
			return;

		if (b.lost_entries() != t.lost) {
			_lost_event(t, b.lost_entries() - t.lost);
			t.lost = b.lost_entries();
		}

		/* as Trace_buffer::for_each_new_entry of the os repository */
		Trace::Buffer::Entry e = t.cursor;
		for (; !e.head(); e = b.next(e)) {
			if (e.last())
				e = b.first();
			if (e.empty())
				continue;

			size_t const len = e.length();
			char const * const src = e.data();
			if (_valid(src, len))
				_copy_event(t, src, len);
			else
				_text_event(t, src, len);
		}
		t.cursor = e;
	}

	/*
	 * Text of 'Genode::trace', which the thread writes into its buffer
	 * without the policy, as an instant event with the arguments of the
	 * text (include/fxt/text.h). The text begins with 'Trace::timestamp()',
	 * the CPU's cycle counter on arm64, of no use as a time: it becomes the
	 * argument 'timestamp', and the event takes the time of the thread's
	 * event before, or the current one.
	 */
	void _text_event(Thread &t, char const *src, size_t len)
	{
		size_t digits = 0;
		while (digits < len && src[digits] >= '0' && src[digits] <= '9')
			digits++;
		uint64_t timestamp = 0;
		bool const stamped = digits && digits + 2 <= len && src[digits] == ':'
		                  && src[digits + 1] == ' '
		                  && Fxt::text_number(src, digits, timestamp);
		if (stamped) {
			src += digits + 2;
			len -= digits + 2;
		}

		while (len && (src[len - 1] == '\n' || src[len - 1] == 0))
			len--;
		if (!len || len > Fxt::MAX_TEXT)
			return;
		for (size_t i = 0; i < len; i++)
			if ((unsigned char)src[i] < 0x20 && src[i] != '\t')
				return;

		Fxt::Writer::Arg args[15] { };
		size_t name_len = 0;
		unsigned n = Fxt::text_args(src, len, name_len, args, 14);
		if (stamped)
			args[n++] = { "timestamp", Fxt::ARG_UINT64, timestamp };

		uint64_t const name_index = _string(src, name_len);
		size_t   const inline_len = name_index ? 0 : name_len;
		uint64_t const time       = t.last_time ? t.last_time : Fxt::ticks();

		Fxt::Writer w = _writer(Fxt::Writer::event_size(inline_len, args, false, n));
		w.event(Fxt::EVENT_INSTANT, time, t.process.koid, t.koid, src,
		        inline_len, args, 0, name_index, n);
		_commit(w);
	}

	/*
	 * Copy of an event record of the policy, with the koids of the thread
	 * and its process, and its inline names replaced by indices
	 */
	void _copy_event(Thread &t, char const *src, size_t len)
	{
		using Fxt::words;

		auto word_at = [&] (size_t pos) {
			uint64_t v = 0;
			for (unsigned i = 0; i < 8; i++)
				v |= uint64_t((unsigned char)src[pos + i]) << (8*i);
			return v; };

		auto verbatim = [&] {
			Fxt::Writer w = _writer(len);
			for (size_t i = 0; i < len; i++)
				w.dst[i] = src[i];
			w.pos = Fxt::EVENT_PID_OFFSET;
			w.word(t.process.koid);
			w.word(t.koid);
			w.pos = len;
			_commit(w); };

		uint64_t const header   = word_at(0);
		uint64_t const name_ref = (header >> 48) & 0xffff;
		t.last_time = word_at(8);
		unsigned const nargs    = (header >> 20) & 0xf;
		if (!(name_ref & 0x8000))
			return verbatim();

		size_t const name_len = name_ref & Fxt::MAX_STRING;
		size_t pos = 32 + 8*words(name_len);
		if (pos > len)
			return verbatim();

		struct Arg { uint64_t header; size_t pos, words, name_words; uint64_t index; };
		Arg args[15] { };

		/* first the indices, whose string records precede the event */
		for (unsigned i = 0; i < nargs; i++) {
			if (pos + 8 > len)
				return verbatim();
			uint64_t const h = word_at(pos);
			size_t   const n = (h >> 4) & 0xfff;
			uint64_t const ref = (h >> 16) & 0xffff;
			size_t   const name_words = (ref & 0x8000) ? words(ref & Fxt::MAX_STRING) : 0;
			if (!n || pos + 8*n > len || 1 + name_words > n)
				return verbatim();
			args[i] = { h, pos, n, name_words, 0 };
			pos += 8*n;
		}
		size_t const rest = len - pos;   /* e.g. the counter id */

		uint64_t const name_index = _string(src + 32, name_len);
		size_t new_len = 32 + (name_index ? 0 : 8*words(name_len)) + rest;
		for (unsigned i = 0; i < nargs; i++) {
			Arg &a = args[i];
			if (a.name_words)
				a.index = _string(src + a.pos + 8, ((a.header >> 16) & Fxt::MAX_STRING));
			new_len += 8*(a.index ? a.words - a.name_words : a.words);
		}

		Fxt::Writer w = _writer(new_len);
		auto copy = [&] (size_t from, size_t n) {
			for (size_t i = 0; i < n; i++) w.dst[w.pos++] = src[from + i]; };

		uint64_t const keep = ~((0xfffULL << 4) | (0xffffULL << 48));
		w.word((header & keep) | uint64_t(new_len / 8) << 4
		       | Fxt::string_ref(name_index, name_len) << 48);
		w.word(word_at(8));
		w.word(t.process.koid);
		w.word(t.koid);
		if (!name_index)
			copy(32, 8*words(name_len));

		for (unsigned i = 0; i < nargs; i++) {
			Arg const &a = args[i];
			if (!a.index) {
				copy(a.pos, 8*a.words);
				continue;
			}
			uint64_t const arg_keep = ~((0xfffULL << 4) | (0xffffULL << 16));
			w.word((a.header & arg_keep) | uint64_t(a.words - a.name_words) << 4
			       | a.index << 16);
			copy(a.pos + 8 + 8*a.name_words, 8*(a.words - 1 - a.name_words));
		}
		copy(pos, rest);
		_commit(w);
	}

	void _copy_events()
	{
		for (Thread *t = _threads_list.first(); t; t = t->next())
			if (t->buffer)
				_copy_events(*t);
	}

	void _counter(uint64_t koid, uint64_t tid, char const *name, char const *arg,
	              double value, uint64_t id, uint64_t time)
	{
		size_t   const len        = Fxt::length(name, 64);
		uint64_t const name_index = _string(name, len);
		uint64_t const arg_index  = _string(arg, Fxt::length(arg, 32));

		uint64_t bits = 0;
		memcpy(&bits, &value, sizeof(bits));

		size_t const inline_len = name_index ? 0 : len;
		Fxt::Writer::Arg const a { arg, Fxt::ARG_DOUBLE, bits, arg_index };
		Fxt::Writer w = _writer(Fxt::Writer::event_size(inline_len, &a, true));
		w.event(Fxt::EVENT_COUNTER, time, koid, tid, name, inline_len, &a, id, name_index);
		_commit(w);
	}

	void _write_counters()
	{
		uint64_t const now = Fxt::ticks();

		uint64_t cpu_total[MAX_CPUS] { }, cpu_idle[MAX_CPUS] { };
		uint64_t total = 0;
		unsigned cpus  = 0;

		for (Process *p = _processes.first(); p; p = p->next())
			p->used = 0;

		for (Thread *t = _threads_list.first(); t; t = t->next()) {
			if (!t->seen || t->cpu >= MAX_CPUS)
				continue;
			cpu_total[t->cpu] += t->used;
			total             += t->used;
			if (t->idle()) {
				cpu_idle[t->cpu] += t->used;
				cpus = max(cpus, t->cpu + 1);
			} else
				t->process.used += t->used;
		}

		if (!total || !cpus)
			return;

		/* time of one CPU in the period, in the unit of the execution times */
		double const one_cpu = double(total) / cpus;

		for (unsigned cpu = 0; cpu < cpus; cpu++) {
			if (!cpu_total[cpu]) continue;
			String<8> const name("cpu", cpu);
			_counter(CPUS_KOID, CPUS_KOID, name.string(), "load",
			         100.0*double(cpu_total[cpu] - cpu_idle[cpu])/double(cpu_total[cpu]), 0, now);
		}

		for (Process *p = _processes.first(); p; p = p->next())
			if (p->label != "kernel")
				_counter(p->koid, p->koid, "cpu", "load", 100.0*double(p->used)/one_cpu, 0, now);

		if (_threads)
			for (Thread *t = _threads_list.first(); t; t = t->next())
				if (t->seen && !t->idle() && t->process.selected)
					_counter(t->process.koid, t->koid, t->name.string(), "load",
					         100.0*double(t->used)/one_cpu, t->koid, now);
	}

	/*
	 * RAM and caps of the runtime's components (state report of its init)
	 */
	Label const _runtime = _node.attribute_value("runtime", Label("init -> runtime"));

	Constructible<Attached_rom_dataspace> _state { };

	Signal_handler<Main> _state_handler { _env.ep(), *this, &Main::_handle_state };

	void _handle_state()
	{
		_state->update();
		uint64_t const now = Fxt::ticks();

		auto write = [&] (Label const &label, Node const &node) {
			uint64_t const koid = _process(label).koid;
			node.with_optional_sub_node("ram", [&] (Node const &ram) {
				auto mib = [&] (char const *attr) {
					return double(ram.attribute_value(attr, Number_of_bytes(0)))
					       / (1024*1024); };
				_counter(koid, koid, "ram", "used_mib",  mib("used"),  0, now);
				_counter(koid, koid, "ram", "quota_mib", mib("quota"), 0, now); });
			node.with_optional_sub_node("caps", [&] (Node const &caps) {
				_counter(koid, koid, "caps", "used",
				         caps.attribute_value("used",  0u), 0, now);
				_counter(koid, koid, "caps", "quota",
				         caps.attribute_value("quota", 0u), 0, now); });
		};

		Node const &state = _state->node();
		write(_runtime, state);
		state.for_each_sub_node("child", [&] (Node const &child) {
			write(Label(_runtime, " -> ", child.attribute_value("name", Label())), child); });
	}

	/*
	 * Frequency and temperature of the clusters (gs201_platform)
	 */
	Constructible<Attached_rom_dataspace> _cpufreq { };

	void _write_cpufreq()
	{
		if (!_cpufreq.constructed())
			return;

		_cpufreq->update();
		uint64_t const now = Fxt::ticks();

		_cpufreq->node().for_each_sub_node("cluster", [&] (Node const &c) {
			unsigned const id = c.attribute_value("id", 0u);
			String<16> const name("cluster", id);
			_counter(CPUS_KOID, CPUS_KOID, name.string(), "mhz",
			         c.attribute_value("khz", 0u) / 1000.0, 0, now);
			if (c.has_attribute("temp_c"))
				_counter(CPUS_KOID, CPUS_KOID, name.string(), "temp_c",
				         c.attribute_value("temp_c", 0.0), 0, now);
		});
	}

	/*
	 * Context switches of the kernel (ROM "sched_trace")
	 */
#ifdef FXT_TRACE_SCHED
	using Sched_header = Cpu_control::Sched_trace::Header;
	using Sched_ring   = Cpu_control::Sched_trace::Ring;
	using Sched_record = Cpu_control::Sched_trace::Record;

	Constructible<Attached_rom_dataspace> _sched_rom { };

	Sched_header const *_sched = nullptr;

	uint64_t      _sched_tail[MAX_CPUS] { };
	uint64_t     *_sched_id_key  = nullptr;   /* key of an id when resolved */
	uint64_t     *_sched_id_koid = nullptr;
	Sched_record *_sched_copy    = nullptr;
	uint64_t      _sched_lost    = 0;

	/* 'Kernel::time()' calls per id since the last period (version 2) */
	uint32_t     *_sched_id_time_calls = nullptr;

	using Kernel_counters = Cpu_control::Sched_trace::Counters;

	Kernel_counters const *_kernel_counters = nullptr;   /* of CPU 0 */
	Kernel_counters        _counters_last[MAX_CPUS] { };
	uint64_t               _counters_time = 0;

	enum : uint64_t { UNKNOWN_THREAD_KOID = THREAD_KOID_BASE - 1 };

	bool _unknown_named = false;

	Sched_ring const &_sched_ring(unsigned cpu) const
	{
		return *(Sched_ring const *)((char const *)_sched + _sched->rings_offset
		                             + _sched->ring_size*cpu);
	}

	static uint64_t _physical_ticks()
	{
	#if defined(__aarch64__)
		uint64_t t;
		asm volatile ("isb; mrs %0, cntpct_el0" : "=r"(t));
		return t;
	#else
		return 0;
	#endif
	}

	void _init_sched()
	{
		if (!_node.attribute_value("sched", false))
			return;

		_sched_rom.construct(_env, "sched_trace");
		Sched_header const &h = *_sched_rom->local_addr<Sched_header>();

		if (h.magic != Cpu_control::Sched_trace::MAGIC || h.version < 1
		 || h.version > Cpu_control::Sched_trace::VERSION
		 || !h.cpus || h.cpus > MAX_CPUS || !h.records
		 || h.rings_offset + h.ring_size*h.cpus > _sched_rom->size()
		 || h.counter_hz != Fxt::ticks_per_second()) {
			warning("no usable context-switch records in ROM \"sched_trace\"");
			return;
		}
		_sched = &h;

		_sched_id_key  = new (_heap) uint64_t[h.max_ids] { };
		_sched_id_koid = new (_heap) uint64_t[h.max_ids] { };
		_sched_copy    = new (_heap) Sched_record[h.records];
		_sched_id_time_calls = new (_heap) uint32_t[h.max_ids] { };

		for (unsigned cpu = 0; cpu < h.cpus; cpu++)
			_sched_tail[cpu] = _sched_ring(cpu).head;

		if (h.version >= 2 && h.counters_offset
		 && h.counters_offset + sizeof(Kernel_counters)*h.cpus <= _sched_rom->size())
			_kernel_counters = (Kernel_counters const *)((char const *)&h + h.counters_offset);
	}

	/*
	 * The kernel's counters of each CPU, per second of the period
	 */
	void _write_kernel_counters()
	{
		if (!_kernel_counters)
			return;

		uint64_t const now = Fxt::ticks();
		double   const seconds = double(now - _counters_time)
		                       / double(Fxt::ticks_per_second());
		bool     const first = !_counters_time;
		_counters_time = now;

		struct Name { char const *name; uint64_t Kernel_counters::*value; };
		static Name const names[] = {
			{ "syscalls",         &Kernel_counters::syscalls },
			{ "irqs",             &Kernel_counters::irqs },
			{ "exceptions",       &Kernel_counters::exceptions },
			{ "vm_exits",         &Kernel_counters::vm_exits },
			{ "time_calls",       &Kernel_counters::time_calls },
			{ "ipc_calls",        &Kernel_counters::ipc_calls },
			{ "ipc_calls_remote", &Kernel_counters::ipc_calls_remote },
			{ "ipc_helping",      &Kernel_counters::ipc_helping },
			{ "lock_acquired",    &Kernel_counters::lock_acquired },
			{ "lock_contended",   &Kernel_counters::lock_contended },
			{ "cache_calls",      &Kernel_counters::cache_calls },
			{ "cache_bytes",      &Kernel_counters::cache_bytes },
		};

		for (unsigned cpu = 0; cpu < _sched->cpus; cpu++) {
			Kernel_counters const c = _kernel_counters[cpu];
			Kernel_counters &last = _counters_last[cpu];

			if (!first && seconds > 0) {
				String<16> const name("cpu", cpu, " kernel");
				for (Name const &n : names)
					_counter(CPUS_KOID, CPUS_KOID, name.string(), n.name,
					         double(c.*n.value - last.*n.value)/seconds, 0, now);

				/* microseconds waited for the lock, per second */
				_counter(CPUS_KOID, CPUS_KOID, name.string(), "lock_wait_us",
				         1e6*double(c.lock_wait_ticks - last.lock_wait_ticks)
				         / double(_sched->counter_hz)/seconds, 0, now);
			}
			last = c;
		}

		/* 'Kernel::time()' calls of each thread */
		for (unsigned id = 0; !first && seconds > 0 && id < _sched->max_ids; id++) {
			uint32_t &calls = _sched_id_time_calls[id];
			if (!calls)
				continue;
			for (Thread *t = _threads_list.first(); t; t = t->next())
				if (t->koid == _sched_id_koid[id]) {
					_counter(t->process.koid, t->koid, t->name.string(),
					         "time_calls", calls/seconds, t->koid, now);
					break;
				}
			calls = 0;
		}
	}

	uint64_t _unknown_koid()
	{
		if (!_unknown_named) {
			Process &p = _process(Label("unknown"));
			_kernel_object(UNKNOWN_THREAD_KOID, "unknown", true, p.koid);
			_unknown_named = true;
		}
		return UNKNOWN_THREAD_KOID;
	}

	/* name the thread "unknown" again, in a flight-recorder file */
	void _name_unknown()
	{
		if (_unknown_named)
			_kernel_object(UNKNOWN_THREAD_KOID, "unknown", true,
			               _process(Label("unknown")).koid);
	}

	uint64_t _sched_koid(unsigned cpu, uint16_t id, bool &idle)
	{
		idle = (id == Cpu_control::Sched_trace::ID_IDLE);
		if (idle)
			return _idle_koid[cpu] ? _idle_koid[cpu] : _unknown_koid();

		if (id >= _sched->max_ids)
			return _unknown_koid();

		uint64_t const key =
			((uint64_t const volatile *)((char const *)_sched + _sched->keys_offset))[id];
		if (!key)
			return _unknown_koid();

		/* resolve a new key of the id, again next period if unknown yet */
		if (_sched_id_key[id] != key) {
			_sched_id_koid[id] = 0;
			for (Thread *t = _threads_list.first(); t; t = t->next())
				if (t->key == key && !t->dead) {
					_sched_id_koid[id] = t->koid;
					break;
				}
			_sched_id_key[id] = _sched_id_koid[id] ? key : 0;
		}
		return _sched_id_koid[id] ? _sched_id_koid[id] : _unknown_koid();
	}

	static uint64_t _thread_state(uint8_t state)
	{
		switch (state) {
		case Cpu_control::Sched_trace::BLOCKED: return Fxt::THREAD_BLOCKED;
		case Cpu_control::Sched_trace::DEAD:    return Fxt::THREAD_DEAD;
		default:                    return Fxt::THREAD_RUNNING;
		}
	}

	/* indices of the names of the idle weights */
	Fxt::Writer::Weight_names _weight_names { 0, 0 };

	void _copy_sched()
	{
		if (!_sched)
			return;

		if (!_weight_names.outgoing)
			_weight_names = { _string("outgoing_weight", 15),
			                  _string("incoming_weight", 15) };
		bool const indexed = _weight_names.outgoing && _weight_names.incoming;

		/* the records count the physical counter, the file the virtual one */
		uint64_t const offset = Fxt::ticks() - _physical_ticks();
		uint64_t const n_max  = _sched->records;

		for (unsigned cpu = 0; cpu < _sched->cpus; cpu++) {
			Sched_ring const &ring = _sched_ring(cpu);
			uint64_t &tail = _sched_tail[cpu];

			uint64_t const head = ring.head;
			__atomic_thread_fence(__ATOMIC_ACQUIRE);

			if (head - tail > n_max) {
				_sched_lost += head - tail - n_max;
				tail = head - n_max;
			}
			uint64_t const n = head - tail;
			for (uint64_t i = 0; i < n; i++)
				_sched_copy[i] = ring.records[(tail + i) % n_max];

			/* records the kernel may have written over while copied */
			__atomic_thread_fence(__ATOMIC_ACQUIRE);
			uint64_t const head_after = ring.head;

			for (uint64_t i = 0; i < n; i++) {
				if (tail + i + n_max <= head_after) {
					_sched_lost++;
					continue;
				}
				Sched_record const &r = _sched_copy[i];
				bool out_idle = false, in_idle = false;
				uint64_t const out = _sched_koid(cpu, r.out_id, out_idle);

				if (r.out_time_calls && r.out_id < _sched->max_ids)
					_sched_id_time_calls[r.out_id] += r.out_time_calls;
				uint64_t const in  = _sched_koid(cpu, r.in_id,  in_idle);

				Fxt::Writer w = _writer(Fxt::Writer::context_switch_size(out_idle, in_idle, indexed));
				w.context_switch(cpu, _thread_state(r.out_state), r.time + offset,
				                 out, out_idle, in, in_idle, _weight_names);
				_commit(w);
			}
			tail = head;
		}
	}
#else
	bool     const _sched      = false;
	uint64_t       _sched_lost = 0;

	void _init_sched()
	{
		if (_node.attribute_value("sched", false))
			warning("no context switches: built without the hw kernel's records");
	}

	void _copy_sched() { }
	void _name_unknown() { }
	void _write_kernel_counters() { }
#endif

	/*
	 * Threads that vanished, named again in a flight-recorder file as long
	 * as the RAM may hold their records
	 */
	struct Retired : Fifo<Retired>::Element
	{
		uint64_t           const koid, process_koid, time;
		Trace::Thread_name const name;

		Retired(uint64_t koid, uint64_t process_koid, uint64_t time,
		        Trace::Thread_name const &name)
		: koid(koid), process_koid(process_koid), time(time), name(name) { }
	};

	Fifo<Retired> _retired { };

	void _prune_retired()
	{
		uint64_t const oldest = _head ? _head->time : ~0ULL;

		for (bool done = false; !done; ) {
			done = true;
			_retired.head([&] (Retired const &r) { done = (r.time >= oldest); });
			if (!done)
				_retired.dequeue([&] (Retired &r) { destroy(_heap, &r); });
		}
	}

	uint64_t _dump_ms = 0;            /* time the file covers */
	size_t   _dump_written_before = 0;

	void _start_dump()
	{
		if (_cursor) {
			warning("flight recorder: still writing ", _file, ", no new file");
			return;
		}
		_flush();   /* into the RAM */
		if (!_head)
			return;

		_dump_ms = (_tail->time - _head->time) / (Fxt::ticks_per_second() / 1000)
		         + _period_ms;

		/* the chunks up to now, new ones go to the RAM meanwhile */
		_cursor    = _head;
		_dump_last = _tail;

		_file    = _next_file();
		_dumping = true;
		_dump_written_before = _written;

		Fxt::Writer w = _writer(24);
		w.magic();
		w.init(Fxt::ticks_per_second());
		_commit(w);
		_kernel_object(CPUS_KOID, "CPUs", false, 0);
		for (Process *p = _processes.first(); p; p = p->next())
			_kernel_object(p->koid, p->label.string(), false, 0);
		for (Thread *t = _threads_list.first(); t; t = t->next())
			_kernel_object(t->koid, t->name.string(), true, t->process.koid);
		_retired.for_each([&] (Retired const &r) {
			_kernel_object(r.koid, r.name.string(), true, r.process_koid); });
		_name_unknown();
		for (unsigned i = 1; i <= _string_count; i++)
			_write_string(i);
		_flush();
		_dumping = false;

		_continue_dump();
	}

	/*
	 * Write up to 1 MiB of the dump, a period's share: on the phone about
	 * half a period, so that the next period finds it done
	 */
	void _continue_dump()
	{
		size_t step = 0;
		while (_cursor && step < 1024*1024) {
			_append(_cursor->data(), _cursor->len);
			step += _cursor->len;
			_cursor = (_cursor == _dump_last) ? nullptr : _cursor->next;
			if (!_cursor)
				log("flight recorder: ", _file, " (", (_written - _dump_written_before) / 1024,
				    " KiB, the last ", _dump_ms, " ms)");
		}
	}

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };

	void _handle_config()
	{
		_config.update();
		unsigned const dump = _config.node().attribute_value("dump", 0u);
		if (dump == _dump)
			return;
		_dump = dump;

		if (_flight)
			_start_dump();
		else
			warning("'dump' needs a flight recorder ('flight')");
	}

	void _remove_vanished()
	{
		Thread *next = nullptr;
		for (Thread *t = _threads_list.first(); t; t = next) {
			next = t->next();
			if (t->seen && !t->dead)
				continue;
			if (_flight)
				_retired.enqueue(*new (_heap)
					Retired(t->koid, t->process.koid, Fxt::ticks(), t->name));
			if (t->buffer) {
				t->buffer = nullptr;
				t->ds.destruct();
			}
			if (t->seen)
				_trace.free(t->id);
			_threads_list.remove(t);
			destroy(_heap, t);
		}
	}

	void _stop()
	{
		for (Thread *t = _threads_list.first(); t; t = t->next())
			if (t->buffer) {
				_trace.pause(t->id);
				t->buffer = nullptr;
				t->ds.destruct();
				_trace.free(t->id);
			}
		_done = true;
		log("trace complete: ", _file, " (", _written / 1024, " KiB)");
	}

	Timer::Connection _timer { _env };

	unsigned _periods_since_lost_log = 0;

	void _handle_period()
	{
		if (_done)
			return;

		_sample_subjects();
		_copy_events();
		_copy_sched();
		_write_kernel_counters();
		_write_counters();
		_write_cpufreq();
		_remove_vanished();
		_continue_dump();
		_flush();
		if (_flight)
			_prune_retired();

		if (_chunks_lost) {
			warning("flight recorder: no RAM while writing ", _file, ", lost ",
			        _chunks_lost / 1024, " KiB");
			_chunks_lost = 0;
		}

		/* the losses, at most every 10 s */
		if (_lost && (_periods_since_lost_log += 1)*_period_ms >= 10000) {
			warning("lost ", _lost, " events of ", _lost_threads, " threads (in the "
			        "trace as \"lost events\"), a larger 'buffer' or shorter "
			        "'period_ms' helps");
			_lost = 0; _lost_threads = 0; _periods_since_lost_log = 0;
		}
		if (_sched_lost && _periods_since_lost_log == 0) {
			warning("lost ", _sched_lost, " context switches, a shorter "
			        "'period_ms' helps");
			_sched_lost = 0;
		}

		if (!_flight && _written >= _max_size) {
			_timer.trigger_periodic(0);
			_stop();
		}
	}

	Signal_handler<Main> _period_handler { _env.ep(), *this, &Main::_handle_period };

	Main(Main const &) = delete;
	Main &operator = (Main const &) = delete;

	Main(Env &env) : _env(env)
	{
		_policy_id.with_result([&] (Trace::Policy_id id) {
			Dataspace_capability const dst = _trace.policy(id);
			Attached_dataspace d { _env.rm(), dst }, s { _env.rm(), _policy_ds };
			memcpy(d.local_addr<void>(), s.local_addr<void>(), _policy_size);
		}, [&] (auto) { error("no policy buffer"); });

		if (_node.attribute_value("cpufreq", false))
			_cpufreq.construct(_env, "cpufreq");

		_init_sched();

		/* a flight-recorder file gets its header at the dump */
		if (!_flight) {
			Fxt::Writer w = _writer(24);
			w.magic();
			w.init(Fxt::ticks_per_second());
			_commit(w);
		}
		_kernel_object(CPUS_KOID, "CPUs", false, 0);

		if (_node.attribute_value("memory", false)) {
			_state.construct(_env, "state");
			_state->sigh(_state_handler);
			_handle_state();
		}

		if (_flight)
			log("flight recorder of ", _selection.length() > 1 ? _selection.string()
			                                                   : "all processes",
			    _sched ? " with context switches" : "", ", the last ",
			    _flight / 1024, " KiB in RAM, every ", _period_ms, " ms");
		else
			log("trace of ", _selection.length() > 1 ? _selection.string() : "all processes",
			    _sched ? " with context switches" : "", " in ", _file,
			    ", every ", _period_ms, " ms");

		_config.sigh(_config_handler);

		_timer.sigh(_period_handler);
		_timer.trigger_periodic(1000*_period_ms);
	}
};


void Component::construct(Genode::Env &env) { static Fxt_trace::Main main(env); }
