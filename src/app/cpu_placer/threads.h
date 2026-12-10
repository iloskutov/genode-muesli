/*
 * \brief  Placement policy and state of each thread
 * \author Ivan Loskutov
 * \date   2026-11-14
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _THREADS_H_
#define _THREADS_H_

#include <cpu_control_session/sched_trace.h>

#include "cpu_times.h"
#include "classes.h"
#include "performance.h"

namespace Cpu_placer {
	class Threads;

	enum class Policy { NONE, PIN, PERFORMANCE };
}


/**
 * The threads the placer may move, with their policy from the config
 *
 * A '<component>' node selects threads by the session label relative to
 * the parent of the placer: 'label' matches exactly, 'label_prefix' the
 * start. The last matching node wins. Its 'policy' is "none" (stay),
 * "pin" (to CPU 'xpos'), or "performance" (decided each period by the
 * classes, see performance.h); a '<thread>' sub node with a 'name'
 * overrides 'policy', 'xpos', 'boost', 'follow' and 'classes' for that
 * thread. 'boost' ("yes") raises the thread's cluster to its ceiling while
 * the thread is busy (main.cc). 'follow' ("yes" by default) lets a light
 * thread of the policy "performance" join the CPU of its component's
 * busiest thread (performance.h). 'classes' (names separated by spaces)
 * narrows the classes of the thread's group. Threads without a
 * matching node, the placer's own, core's, and the kernel's stay.
 */
class Cpu_placer::Threads : Noncopyable
{
	public:

		struct Entry : List<Entry>::Element, Avl_node<Entry>
		{
			Subject_id    const id;
			Session_label const label;  /* relative to the placer's parent */
			Trace::Thread_name const name;

			Cpu_placer::Policy policy     { Cpu_placer::Policy::NONE };
			unsigned pin        { 0 };
			unsigned generation { 0 };  /* of the config applied */
			unsigned hold       { 0 };  /* periods left without a move */
			bool     refused    { false };
			bool     seen       { true };
			bool     boost      { false };  /* its cluster's ceiling while busy */
			bool     follow     { true };   /* to the component's busiest thread */
			unsigned classes    { ~0U };    /* bit mask, with the group's */

			/* key of the kernel's context switches (ROM "sched_trace") */
			Genode::uint64_t const key;

			/* partner remembered, placements left (main.cc) */
			Genode::uint64_t partner_key { 0 };
			unsigned         partner_ttl { 0 };

			/* probe of a bigger class for its chain (performance.h) */
			Cpu_placer::Performance::Thread::Probe probe { };

			/* measured in the last period */
			bool     valid { false };
			Group    group { Group::DEFAULT };
			unsigned cpu   { 0 };
			unsigned busy  { 0 };       /* permille of its CPU */
			unsigned load  { 0 };       /* estimate, clock-independent, capacity units */

			Entry(Subject_id id, Session_label const &full_label,
			      Session_label const &label, Trace::Thread_name const &name)
			:
				id(id), label(label), name(name),
				key(Genode::Cpu_control::Sched_trace::key(full_label.string(),
				                                         name.string()))
			{ }

			bool higher(Entry const *e) const { return e->id.id > id.id; }
		};

	private:

		Heap         &_heap;
		List<Entry>   _entries        { };

		Subject_tree<Entry> _entry_tree { };
		unsigned      _generation     { 1 };
		unsigned      _times_gen      { 0 };
		Session_label _own            { };
		Session_label _parent_prefix  { };
		bool          _out_of_ram     { false };

		Entry *_lookup(Subject_id const id) { return _entry_tree.find(id); }

		void _flush()
		{
			while (Entry * const e = _entries.first()) {
				_entries.remove(e);
				_entry_tree.remove(*e);
				destroy(_heap, e);
			}
		}

		Session_label _relative(Session_label const &label) const;

		void _apply_config(Entry &, Node const &config, Classes const &);

	public:

		Threads(Heap &heap) : _heap(heap) { }

		~Threads() { _flush(); }

		/**
		 * Set the placer's own session label, e.g. "init -> cpu_placer"
		 */
		void own_label(Session_label const &label)
		{
			_own           = label;
			_parent_prefix = label.prefix();
		}

		bool own_label_known() const { return _own.valid(); }

		/**
		 * Apply the config to all threads in the next update
		 */
		void config_changed() { _generation++; }

		/**
		 * Take the threads and their use of the last period
		 *
		 * \param saturated  busy share in permille from which a CPU counts
		 *                   as saturated (its threads waited for it)
		 */
		void update(Cpu_times const &, Node const &config, Classes const &,
		            unsigned saturated);

		void for_each(auto const &fn)
		{
			for (Entry *e = _entries.first(); e; e = e->next())
				fn(*e);
		}
};

#endif /* _THREADS_H_ */
