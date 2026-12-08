/*
 * \brief  Pairs of threads that hand work to each other across CPUs
 * \author Ivan Loskutov
 * \date   2026-12-08
 *
 * From the kernel's context switches (ROM "sched_trace" of base-hw): when a
 * thread comes in on one CPU at most 'window' ticks after another thread
 * blocked on another CPU, and no thread blocked later in between, the
 * blocked one most likely woke it: an RPC call, its reply, or a signal.
 * A thread that comes in on the CPU where the other one just blocked is a
 * local handoff and does not count. Pure, for the unit test.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _HANDOFFS_H_
#define _HANDOFFS_H_

#include <cpu_control_session/sched_trace.h>

namespace Cpu_placer {

	using Sched_record = Genode::Cpu_control::Sched_trace::Record;

	struct Handoff_counts;
	struct Handoff_detector;

	/**
	 * Call 'fn(cpu, record)' for the records of all CPUs in time order
	 *
	 * \param records  per CPU, its records in time order
	 * \param counts   per CPU, the number of its records
	 */
	template <typename FN>
	static inline void for_each_merged(Sched_record const * const *records,
	                                   unsigned const *counts, unsigned cpus,
	                                   FN const &fn)
	{
		enum { MAX_CPUS = 16 };
		unsigned pos[MAX_CPUS] { };
		if (cpus > MAX_CPUS) cpus = MAX_CPUS;

		for (;;) {
			unsigned next = cpus;
			for (unsigned cpu = 0; cpu < cpus; cpu++)
				if (pos[cpu] < counts[cpu]
				 && (next == cpus || records[cpu][pos[cpu]].time
				                   < records[next][pos[next]].time))
					next = cpu;

			if (next == cpus)
				return;

			fn(next, records[next][pos[next]++]);
		}
	}
}


/**
 * The most frequent pairs, counted with 'space saving': a new pair replaces
 * the rarest one and takes its count plus one, so a frequent pair is never
 * lost and its count is at most over-estimated by the rarest count
 */
struct Cpu_placer::Handoff_counts
{
	enum { MAX_PAIRS = 64 };

	struct Pair { Genode::uint16_t a, b; unsigned count; };

	Pair     pairs[MAX_PAIRS] { };
	unsigned num { 0 };

	void clear() { num = 0; }

	void add(Genode::uint16_t a, Genode::uint16_t b)
	{
		if (a > b) { Genode::uint16_t const t = a; a = b; b = t; }

		for (unsigned i = 0; i < num; i++)
			if (pairs[i].a == a && pairs[i].b == b) {
				pairs[i].count++;
				return;
			}

		if (num < MAX_PAIRS) {
			pairs[num++] = { a, b, 1 };
			return;
		}

		unsigned rarest = 0;
		for (unsigned i = 1; i < num; i++)
			if (pairs[i].count < pairs[rarest].count)
				rarest = i;

		pairs[rarest] = { a, b, pairs[rarest].count + 1 };
	}

	/**
	 * Count of the pair of 'a' and 'b', 0 if not among the pairs
	 */
	unsigned count(Genode::uint16_t a, Genode::uint16_t b) const
	{
		if (a > b) { Genode::uint16_t const t = a; a = b; b = t; }
		for (unsigned i = 0; i < num; i++)
			if (pairs[i].a == a && pairs[i].b == b)
				return pairs[i].count;
		return 0;
	}
};


struct Cpu_placer::Handoff_detector
{
	enum { MAX_CPUS = 16 };

	struct Block { Genode::uint64_t time; Genode::uint16_t id; unsigned cpu; bool valid; };

	Genode::uint64_t window;    /* ticks */

	/* the latest block of any CPU, as the records come in time order */
	Block last { };

	Handoff_detector(Genode::uint64_t window) : window(window) { }

	static bool thread(Genode::uint16_t id)
	{
		using namespace Genode::Cpu_control::Sched_trace;
		return id != ID_IDLE && id != ID_UNKNOWN;
	}

	/**
	 * Take the next record of all CPUs in time order
	 */
	void record(unsigned cpu, Sched_record const &r, Handoff_counts &counts)
	{
		using namespace Genode::Cpu_control::Sched_trace;

		if (cpu >= MAX_CPUS)
			return;

		bool const blocked_here = (r.out_state == BLOCKED) && thread(r.out_id);

		if (thread(r.in_id) && !blocked_here && last.valid && last.cpu != cpu
		 && last.time <= r.time && r.time - last.time <= window && last.id != r.in_id)
			counts.add(last.id, r.in_id);

		if (blocked_here)
			last = { r.time, r.out_id, cpu, true };
	}
};

#endif /* _HANDOFFS_H_ */
