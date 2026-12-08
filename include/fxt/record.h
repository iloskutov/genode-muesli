/*
 * \brief  Records of the Fuchsia trace format (FXT)
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * The subset of FXT that fxt_trace and the trace policy 'fxt' write, as
 * Perfetto reads it: the magic number, the tick rate, kernel objects that
 * name processes and threads, events (instant, duration begin and end,
 * counters) with inline threads and 64-bit arguments, and context
 * switches. Names are inline strings, or indices into the string table
 * (string records) where a name has an index argument other than 0.
 * Free of library code (Genode's memcpy is inline), so that a trace
 * policy can use it.
 *
 * Format: docs/reference/tracing/trace-format.md of Fuchsia.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__FXT__RECORD_H_
#define _INCLUDE__FXT__RECORD_H_

#include <base/stdint.h>
#include <util/string.h>

namespace Fxt {

	using Genode::uint64_t;
	using Genode::size_t;

	enum : uint64_t {
		MAGIC = 0x0016547846040010ULL,

		RECORD_INIT          = 1,
		RECORD_STRING        = 2,
		RECORD_EVENT         = 4,
		RECORD_KERNEL_OBJECT = 7,
		RECORD_SCHEDULING    = 8,

		SCHED_CONTEXT_SWITCH = 1,

		/* state of the thread a context switch leaves */
		THREAD_RUNNING = 1,   /* preempted, still runnable */
		THREAD_BLOCKED = 3,
		THREAD_DEAD    = 5,

		EVENT_INSTANT = 0,
		EVENT_COUNTER = 1,
		EVENT_BEGIN   = 2,
		EVENT_END     = 3,

		ARG_INT32  = 1,
		ARG_UINT64 = 4,
		ARG_DOUBLE = 5,
		ARG_STRING = 6,
		ARG_KOID   = 8,

		OBJ_PROCESS = 1,
		OBJ_THREAD  = 2,

		MAX_STRING = 0x7fff,
		MAX_STRING_INDEX = 0x7fff,
	};

	/* offset of the process and thread koid words in an event record */
	enum { EVENT_PID_OFFSET = 16, EVENT_TID_OFFSET = 24 };

	struct Writer;

	static inline size_t length(char const *s, size_t max)
	{
		size_t n = 0;
		while (n < max && s[n]) n++;
		return n;
	}

	static inline uint64_t words(size_t len) { return (len + 7) / 8; }

	static inline uint64_t inline_ref(size_t len) { return len ? (0x8000 | len) : 0; }

	/* string ref of an index into the string table, or of an inline string */
	static inline uint64_t string_ref(uint64_t index, size_t len) {
		return index ? index : inline_ref(len); }

	static inline uint64_t ticks()
	{
#if defined(__aarch64__)
		uint64_t t;
		asm volatile ("isb; mrs %0, cntvct_el0" : "=r"(t));
		return t;
#else
		return 0;
#endif
	}

	static inline uint64_t ticks_per_second()
	{
#if defined(__aarch64__)
		uint64_t hz;
		asm volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
		return hz;
#else
		return 1000000000;
#endif
	}
}


/*
 * 'dst' needs no alignment: words are written byte by byte. The caller
 * makes sure that 'dst' has room for the record.
 */
struct Fxt::Writer
{
	char  *dst;
	size_t pos = 0;

	void word(uint64_t v) {
		for (unsigned i = 0; i < 8; i++) dst[pos++] = char(v >> (8*i)); }

	/* string stream, padded with zeros to 8 bytes */
	void string(char const *s, size_t len)
	{
		Genode::memcpy(dst + pos, s, len);
		pos += len;
		while (pos % 8) dst[pos++] = 0;
	}

	struct Arg
	{
		char const *name;
		uint64_t    type;    /* ARG_UINT64, ARG_DOUBLE, ARG_KOID, ARG_STRING */
		uint64_t    value;   /* bits of the double for ARG_DOUBLE */
		uint64_t    name_index = 0;   /* in place of 'name' */

		/* inline value of ARG_STRING, 'name' of 'name_len' bytes */
		char const *str      = nullptr;
		size_t      str_len  = 0;
		size_t      name_len = 0;
	};

	static size_t arg_name_len(Arg const &a)
	{
		if (a.name_index) return 0;
		return a.name_len ? a.name_len : length(a.name, 32);
	}

	static uint64_t arg_words(Arg const &a)
	{
		uint64_t const value = (a.type == ARG_STRING) ? words(a.str_len) : 1;
		return 1 + words(arg_name_len(a)) + value;
	}

	void arg(Arg const &a)
	{
		size_t const len = arg_name_len(a);
		bool   const str = (a.type == ARG_STRING);
		word(a.type | arg_words(a) << 4 | string_ref(a.name_index, len) << 16
		     | (str ? inline_ref(a.str_len) << 32 : 0));
		string(a.name, len);
		if (str) string(a.str, a.str_len);
		else     word(a.value);
	}

	static size_t event_size(size_t name_len, Arg const *a, bool counter,
	                         unsigned nargs = 1)
	{
		uint64_t n = 0;
		for (unsigned i = 0; a && i < nargs; i++) n += arg_words(a[i]);
		return 8*(4 + words(name_len) + n + (counter ? 1 : 0));
	}

	/**
	 * Event with an inline thread, no category, a name, and 'nargs'
	 * arguments 'a' (at most 15); with 'name_index', 'name_len' is 0
	 */
	void event(uint64_t type, uint64_t time, uint64_t pid, uint64_t tid,
	           char const *name, size_t name_len, Arg const *a = nullptr,
	           uint64_t counter_id = 0, uint64_t name_index = 0,
	           unsigned nargs = 1)
	{
		bool     const counter = (type == EVENT_COUNTER);
		unsigned const n       = a ? (nargs > 15 ? 15 : nargs) : 0;
		word(RECORD_EVENT | (event_size(name_len, a, counter, n) / 8) << 4
		     | type << 16 | uint64_t(n) << 20
		     | string_ref(name_index, name_len) << 48);
		word(time);
		word(pid);
		word(tid);
		string(name, name_len);
		for (unsigned i = 0; i < n; i++) arg(a[i]);
		if (counter) word(counter_id);
	}

	static size_t kernel_object_size(size_t name_len, bool thread) {
		return 8*(2 + words(name_len) + (thread ? 2 + words(7) : 0)); }

	/**
	 * Name of a process, or of a thread and its process
	 */
	void kernel_object(uint64_t koid, char const *name, size_t name_len,
	                   bool thread, uint64_t process_koid)
	{
		word(RECORD_KERNEL_OBJECT | (kernel_object_size(name_len, thread) / 8) << 4
		     | (thread ? OBJ_THREAD : OBJ_PROCESS) << 16
		     | inline_ref(name_len) << 24 | uint64_t(thread ? 1 : 0) << 40);
		word(koid);
		string(name, name_len);
		if (thread) arg({ "process", ARG_KOID, process_koid });
	}

	/* argument of type ARG_INT32, the value in its header word */
	void arg_int32(char const *name, Genode::int32_t value, uint64_t name_index = 0)
	{
		size_t const len = name_index ? 0 : length(name, 32);
		word(ARG_INT32 | (1 + words(len)) << 4 | string_ref(name_index, len) << 16
		     | uint64_t(Genode::uint32_t(value)) << 32);
		string(name, len);
	}

	/* Perfetto takes a thread of this weight for the idle thread */
	enum : Genode::int32_t { IDLE_WEIGHT = -0x7fffffff - 1 };

	/* 'indexed': the names of the weights are in the string table */
	static size_t context_switch_size(bool out_idle, bool in_idle, bool indexed = false)
	{
		unsigned const side = indexed ? 1 : 3;
		return 8*(4 + (out_idle ? side : 0) + (in_idle ? side : 0));
	}

	struct Weight_names { uint64_t outgoing, incoming; };   /* indices */

	/**
	 * Context switch on 'cpu' from thread 'out', left in 'out_state', to
	 * 'in'; an idle side carries the weight IDLE_WEIGHT
	 */
	void context_switch(unsigned cpu, uint64_t out_state, uint64_t time,
	                    uint64_t out, bool out_idle, uint64_t in, bool in_idle,
	                    Weight_names names = { 0, 0 })
	{
		bool const indexed = names.outgoing && names.incoming;
		uint64_t const args = (out_idle ? 1 : 0) + (in_idle ? 1 : 0);
		word(RECORD_SCHEDULING | (context_switch_size(out_idle, in_idle, indexed) / 8) << 4
		     | args << 16 | uint64_t(cpu & 0xffff) << 20 | (out_state & 0xf) << 36
		     | uint64_t(SCHED_CONTEXT_SWITCH) << 60);
		word(time);
		word(out);
		word(in);
		if (out_idle) arg_int32("outgoing_weight", IDLE_WEIGHT, indexed ? names.outgoing : 0);
		if (in_idle)  arg_int32("incoming_weight", IDLE_WEIGHT, indexed ? names.incoming : 0);
	}

	static size_t string_record_size(size_t len) { return 8*(1 + words(len)); }

	/* entry 'index' (1 to MAX_STRING_INDEX) of the string table */
	void string_record(uint64_t index, char const *s, size_t len)
	{
		word(RECORD_STRING | (string_record_size(len) / 8) << 4
		     | (index & MAX_STRING_INDEX) << 16 | uint64_t(len & MAX_STRING) << 32);
		string(s, len);
	}

	void magic() { word(MAGIC); }

	void init(uint64_t ticks_per_second)
	{
		word(RECORD_INIT | 2 << 4);
		word(ticks_per_second);
	}
};

#endif /* _INCLUDE__FXT__RECORD_H_ */
