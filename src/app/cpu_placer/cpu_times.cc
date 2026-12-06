/*
 * \brief  Execution times of all threads, per period, from the TRACE session
 * \author Ivan Loskutov
 * \date   2026-11-14
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/log.h>

#include "cpu_times.h"

using namespace Cpu_placer;


bool Cpu_times::sample(bool const end_window)
{
	for (Thread_sample *s = _samples.first(); s; s = s->next())
		s->seen = false;

	Trace::Connection::For_each_subject_info_result const n =
		_trace->for_each_subject_info([&] (Subject_id const id, Subject_info const &info) {

			Thread_sample *s = _lookup(id);
			if (!s) {
				try {
					s = new (_heap) Thread_sample(id, info);
					_samples.insert(s);
					_sample_tree.insert(*s);
				}
				catch (...) {
					if (!_out_of_ram)
						error("out of memory for threads, some are not placed");
					_out_of_ram = true;
					return;
				}
			}

			Trace::Execution_time const t = info.execution_time();
			uint64_t const total = _time(t);

			/* a thread first seen has no period yet */
			if (s->fresh || total < s->total)
				s->window_base = total;
			s->used  = (s->fresh || total < s->total) ? 0 : total - s->total;
			s->fresh = false;
			s->total = total;
			s->group = group(t);
			s->cpu   = unsigned(info.affinity().xpos());
			s->dead  = info.state() == Subject_info::DEAD;
			s->seen  = true;
		});

	/* the argument buffer was too small for all subjects: start anew */
	if (n.count == n.limit) {
		_arg_buffer *= 2;
		log("more than ", n.limit, " threads, new trace session with a "
		    "buffer of ", _arg_buffer, " bytes");
		_connect();
		return false;
	}

	for (unsigned cpu = 0; cpu < MAX_CPUS; cpu++)
		_cpu_period[cpu] = _cpu_idle[cpu] = 0;

	unsigned cpus = 0;

	Thread_sample *next = nullptr;
	for (Thread_sample *s = _samples.first(); s; s = next) {
		next = s->next();

		/* a vanished thread, or a dead one after its last period */
		if (!s->seen || (s->dead && !s->used)) {
			if (s->seen)
				_trace->free(s->id);
			_samples.remove(s);
			_sample_tree.remove(*s);
			destroy(_heap, s);
			continue;
		}

		if (s->cpu >= MAX_CPUS)
			continue;

		_cpu_period[s->cpu] += s->used;
		_win_period[s->cpu] += s->used;

		if (s->idle()) {
			_cpu_idle[s->cpu] += s->used;
			_win_idle[s->cpu] += s->used;
			cpus = max(cpus, s->cpu + 1);
		}

		if (end_window) {
			s->window_used = s->total - s->window_base;
			s->window_base = s->total;
		}
	}

	if (cpus)
		_num_cpus = cpus;

	if (end_window)
		for (unsigned cpu = 0; cpu < MAX_CPUS; cpu++) {
			_last_win_period[cpu] = _win_period[cpu];
			_last_win_idle  [cpu] = _win_idle[cpu];
			_win_period[cpu] = _win_idle[cpu] = 0;
		}

	return true;
}


void Cpu_times::load_report(Generator &g, unsigned const threads,
                            Node const &cpufreq) const
{
	enum { MAX_TOP = 8 };
	unsigned const num_top = min(threads, unsigned(MAX_TOP));

	for (unsigned cpu = 0; cpu < _num_cpus; cpu++) {

		/* the busiest threads of the CPU, in descending order */
		Thread_sample const *top[MAX_TOP] { };

		for (Thread_sample const *s = _samples.first(); s; s = s->next()) {

			if (s->cpu != cpu || s->idle() || !s->window_used)
				continue;

			unsigned pos = num_top;
			while (pos > 0 && (!top[pos - 1] || top[pos - 1]->window_used < s->window_used))
				pos--;

			if (pos == num_top)
				continue;

			for (unsigned i = num_top - 1; i > pos; i--)
				top[i] = top[i - 1];
			top[pos] = s;
		}

		g.node("cpu", [&] {
			g.attribute("xpos", cpu);
			g.attribute("load", cpu_window_busy_permille(cpu));

			cpufreq.for_each_sub_node("cpu", [&] (Node const &node) {
				if (node.attribute_value("xpos", ~0U) != cpu)
					return;
				if (node.has_attribute("khz"))
					g.attribute("khz", node.attribute_value("khz", 0U));
				if (node.has_attribute("temp_c"))
					g.attribute("temp_c", node.attribute_value("temp_c", 0U));
			});

			for (unsigned i = 0; i < num_top && top[i]; i++)
				g.node("thread", [&] {
					g.attribute("label", top[i]->label);
					g.attribute("name",  top[i]->name);
					g.attribute("load",  busy_permille(*top[i]));
				});
		});
	}
}
