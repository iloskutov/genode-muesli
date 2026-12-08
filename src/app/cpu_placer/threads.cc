/*
 * \brief  Placement policy and state of each thread
 * \author Ivan Loskutov
 * \date   2026-11-14
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/log.h>

#include "performance.h"
#include "threads.h"

using namespace Cpu_placer;


Session_label Threads::_relative(Session_label const &label) const
{
	if (!_parent_prefix.valid())
		return label;

	/* "<parent> -> <rest>" becomes "<rest>" */
	Session_label const start(_parent_prefix, " -> ");
	size_t const n = start.length() - 1;

	if (strcmp(label.string(), start.string(), n) != 0)
		return label;

	return Session_label(Cstring(label.string() + n));
}


void Threads::_apply_config(Entry &e, Node const &config, Classes const &classes)
{
	using Label = String<Session_label::capacity()>;
	using Name  = String<16>;

	auto policy_of = [] (Name const &name, Policy const fallback) {
		if (name == "none")        return Policy::NONE;
		if (name == "pin")         return Policy::PIN;
		if (name == "performance") return Policy::PERFORMANCE;
		warning("unknown policy '", name, "'");
		return fallback;
	};

	auto selects = [&] (Node const &node) {
		if (node.has_attribute("label"))
			return node.attribute_value("label", Label()) == e.label;
		if (node.has_attribute("label_prefix")) {
			Label const prefix = node.attribute_value("label_prefix", Label());
			return strcmp(e.label.string(), prefix.string(), prefix.length() - 1) == 0;
		}
		return false;
	};

	Policy   policy = Policy::NONE;
	unsigned pin    = 0;
	bool     boost  = false;
	bool     follow = true;
	unsigned mask   = ~0U;

	config.for_each_sub_node("component", [&] (Node const &node) {

		if (!selects(node))
			return;

		policy = policy_of(node.attribute_value("policy", Name("none")), Policy::NONE);
		pin    = node.attribute_value("xpos", 0U);
		boost  = node.attribute_value("boost", false);
		follow = node.attribute_value("follow", true);
		mask   = node.has_attribute("classes")
		       ? classes.mask(node.attribute_value("classes", Classes::Names()))
		       : ~0U;

		node.for_each_sub_node("thread", [&] (Node const &thread) {
			if (thread.attribute_value("name", Trace::Thread_name()) != e.name)
				return;
			if (thread.has_attribute("policy"))
				policy = policy_of(thread.attribute_value("policy", Name()), policy);
			pin    = thread.attribute_value("xpos", pin);
			boost  = thread.attribute_value("boost", boost);
			follow = thread.attribute_value("follow", follow);
			if (thread.has_attribute("classes"))
				mask = classes.mask(thread.attribute_value("classes", Classes::Names()));
		});
	});

	if (e.policy != policy)
		e.hold = 0;

	e.policy     = policy;
	e.pin        = pin;
	e.boost      = boost;
	e.follow     = follow;
	e.classes    = mask;
	e.refused    = false;
	e.generation = _generation;
}


void Threads::update(Cpu_times const &times, Node const &config,
                     Classes const &classes, unsigned const saturated)
{
	/* new trace session: the subject IDs changed */
	if (times.generation() != _times_gen) {
		_flush();
		_times_gen = times.generation();
	}

	for (Entry *e = _entries.first(); e; e = e->next())
		e->seen = false;

	times.for_each([&] (Cpu_times::Thread_sample const &s) {

		if (!s.movable() || s.dead || (_own.valid() && s.label == _own))
			return;

		Entry *e = _lookup(s.id);
		if (!e) {
			try {
				e = new (_heap) Entry(s.id, s.label, _relative(s.label), s.name);
				_entries.insert(e);
				_entry_tree.insert(*e);
			}
			catch (...) {
				if (!_out_of_ram)
					error("out of memory for threads, some are not placed");
				_out_of_ram = true;
				return;
			}
		}

		if (e->generation != _generation)
			_apply_config(*e, config, classes);

		e->seen  = true;
		e->valid = true;
		e->group = s.group;
		e->cpu   = s.cpu;
		e->busy  = times.busy_permille(s);
		e->load  = Performance::estimate(e->load, classes.load(s.cpu, e->busy),
		                                 times.cpu_busy_permille(s.cpu) >= saturated);
	});

	/* forget the threads that are gone */
	Entry *next = nullptr;
	for (Entry *e = _entries.first(); e; e = next) {
		next = e->next();
		if (!e->seen) {
			_entries.remove(e);
			_entry_tree.remove(*e);
			destroy(_heap, e);
		}
	}

	/*
	 * The vCPUs of a component (core labels them "<component> -> ") and its
	 * entrypoints stay: base-hw pauses a vCPU only from its CPU, the VMM
	 * does so from the entrypoints that handle the vCPUs. Its other
	 * threads (e.g. the GPU renderer) are placed as any thread.
	 */
	for (Entry *v = _entries.first(); v; v = v->next()) {
		if (v->name != "vCPU")
			continue;
		for (Entry *e = _entries.first(); e; e = e->next()) {
			size_t const n = e->label.length() - 1;
			bool const handler = (e->name == "ep" || e->name == "vcpu ep")
			                  && !strcmp(v->label.string(), e->label.string(), n)
			                  && !strcmp(v->label.string() + n, " -> ");
			if (e->label == v->label || handler)
				e->policy = Policy::NONE;
		}
	}
}
