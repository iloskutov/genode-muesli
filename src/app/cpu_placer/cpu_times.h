/*
 * \brief  Execution times of all threads, per period, from the TRACE session
 * \author Ivan Loskutov
 * \date   2026-11-14
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _CPU_TIMES_H_
#define _CPU_TIMES_H_

#include <base/heap.h>
#include <base/node.h>
#include <trace_session/connection.h>
#include <cpu_control_session/connection.h>
#include <util/avl_tree.h>
#include <util/list.h>
#include <util/reconstructible.h>

#include "group.h"

namespace Cpu_placer {
	class Cpu_times;
	template <typename> struct Subject_tree;

	using namespace Genode;
	using Genode::Trace::Subject_id;
	using Genode::Trace::Subject_info;
}


/**
 * Objects of the TRACE subjects, found by subject id
 *
 * A placement looks up each of hundreds of threads: a list search per
 * thread made it quadratic. 'T' is an 'Avl_node<T>' with a member 'id'.
 */
template <typename T>
struct Cpu_placer::Subject_tree
{
	Avl_tree<T> _tree { };

	void insert(T &t) { _tree.insert(&t); }
	void remove(T &t) { _tree.remove(&t); }

	T *find(Subject_id const id)
	{
		T *t = _tree.first();
		while (t && !(t->id == id))
			t = t->child(id.id > t->id.id);
		return t;
	}
};


/**
 * What each thread used of its CPU, per sample and per window of samples
 *
 * Every subject of the TRACE session is a thread. The idle thread of each
 * CPU (label "kernel", name "idle") gives the number of CPUs and their idle
 * time. A CPU's period is the sum of what all its threads used, idle
 * included, so shares do not depend on when the sample was taken.
 * Locations are physical, CPUs are x positions (height 1).
 *
 * The busy share of each CPU is known per sample (for the frequency of its
 * cluster). The use of each thread is known per window, a number of
 * samples that ends with 'sample(true)' (for the placement).
 */
class Cpu_placer::Cpu_times : Noncopyable
{
	public:

		enum { MAX_CPUS = 64 };

		struct Thread_sample : List<Thread_sample>::Element, Avl_node<Thread_sample>
		{
			Subject_id    const id;
			Session_label const label;
			Trace::Thread_name const name;

			Group    group  { Group::DEFAULT };
			unsigned cpu    { 0 };
			uint64_t total  { 0 };    /* execution time up to the sample */
			uint64_t used   { 0 };    /* since the previous sample */
			uint64_t window_base { 0 }; /* total at the start of the window */
			uint64_t window_used { 0 }; /* in the last complete window */
			bool     fresh  { true }; /* no previous sample */
			bool     seen   { true };
			bool     dead   { false };

			Thread_sample(Subject_id id, Subject_info const &info)
			: id(id), label(info.session_label()), name(info.thread_name()) { }

			bool idle() const { return label == "kernel" && name == "idle"; }

			bool higher(Thread_sample const *s) const { return s->id.id > id.id; }

			/* threads of core and the kernel cannot be moved */
			bool movable() const { return label != "kernel" && label != "core"; }
		};

	private:

		Env  &_env;
		Heap &_heap;

		size_t _arg_buffer { 32*1024 };

		Constructible<Trace::Connection> _trace { };

		/* moves the threads, hands out the kernel's CPU idle records */
		Cpu_control::Connection _cpu_control { _env };

		List<Thread_sample> _samples { };

		Subject_tree<Thread_sample> _sample_tree { };

		/* last sample */
		uint64_t _cpu_period[MAX_CPUS] { };
		uint64_t _cpu_idle  [MAX_CPUS] { };

		/* current window, and the last complete one */
		uint64_t _win_period[MAX_CPUS] { };
		uint64_t _win_idle  [MAX_CPUS] { };
		uint64_t _last_win_period[MAX_CPUS] { };
		uint64_t _last_win_idle  [MAX_CPUS] { };
		unsigned _num_cpus   { 1 };
		unsigned _generation { 0 };
		bool     _out_of_ram { false };  /* reported once */

		void _connect()
		{
			while (Thread_sample * const s = _samples.first()) {
				_samples.remove(s);
				_sample_tree.remove(*s);
				destroy(_heap, s);
			}
			_trace.construct(_env, _arg_buffer + 16*1024, _arg_buffer);
			_generation++;
		}

		Thread_sample *_lookup(Subject_id const id) { return _sample_tree.find(id); }

		static uint64_t _time(Trace::Execution_time const &t) {
			return t.thread_context ? t.thread_context : t.scheduling_context; }

	public:

		Cpu_times(Env &env, Heap &heap) : _env(env), _heap(heap) { _connect(); }

		/**
		 * Read the execution times of all threads
		 *
		 * \param end_window  the sample completes a window
		 *
		 * \return false if the subject IDs changed (new session), the
		 *         period is then incomplete
		 */
		bool sample(bool end_window);

		/**
		 * Incremented whenever the subject IDs become invalid
		 */
		unsigned generation() const { return _generation; }

		unsigned num_cpus() const { return _num_cpus; }

		/**
		 * The kernel's idle records of the CPUs, invalid if there are none
		 * (see 'Cpu_control::Cpu_stats')
		 */
		Dataspace_capability cpu_stats() { return _cpu_control.cpu_stats(); }

		void for_each(auto const &fn) const
		{
			for (Thread_sample const *s = _samples.first(); s; s = s->next())
				fn(*s);
		}

		/**
		 * Share of its CPU's last complete window a thread used, permille
		 */
		unsigned busy_permille(Thread_sample const &s) const
		{
			if (s.cpu >= MAX_CPUS || !_last_win_period[s.cpu])
				return 0;
			uint64_t const period = _last_win_period[s.cpu];
			return unsigned(min(s.window_used, period)*1000/period);
		}

		static unsigned _busy(uint64_t period, uint64_t idle)
		{
			if (!period)
				return 0;
			return unsigned((period - min(idle, period))*1000/period);
		}

		/**
		 * Share of the CPU's last sample not spent in its idle thread
		 */
		unsigned cpu_busy_permille(unsigned const cpu) const {
			return cpu < MAX_CPUS ? _busy(_cpu_period[cpu], _cpu_idle[cpu]) : 0; }

		/**
		 * Share of the CPU's last complete window not spent in its idle thread
		 */
		unsigned cpu_window_busy_permille(unsigned const cpu) const {
			return cpu < MAX_CPUS ? _busy(_last_win_period[cpu], _last_win_idle[cpu]) : 0; }

		using Move_result = Cpu_control::Session::Affinity_result;

		/**
		 * Move a thread to another CPU
		 *
		 * Core's Cpu_control service names the thread by the label of its
		 * CPU session and its name, as the TRACE session reports them.
		 */
		Move_result move(Subject_id const id, unsigned const cpu)
		{
			Thread_sample const * const s = _lookup(id);
			if (!s)
				return Move_result::INVALID_THREAD;

			return _cpu_control.affinity(s->label, s->name,
			                             Affinity::Location(int(cpu), 0, 1, 1));
		}

		/**
		 * Busiest thread of a CPU in the last complete window, or nullptr
		 */
		Thread_sample const *busiest(unsigned const cpu) const
		{
			Thread_sample const *result = nullptr;
			for (Thread_sample const *s = _samples.first(); s; s = s->next())
				if (s->cpu == cpu && !s->idle() && s->window_used
				 && (!result || s->window_used > result->window_used))
					result = s;
			return result;
		}

		/**
		 * Report per CPU of the last complete window: busy share, clock and
		 * temperature (from the 'cpufreq' report of the frequency driver),
		 * and the busiest threads
		 */
		void load_report(Generator &, unsigned threads, Node const &cpufreq) const;
};

#endif /* _CPU_TIMES_H_ */
