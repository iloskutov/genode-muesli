/*
 * \brief  Core classes of the platform, their capacity and clock
 * \author Ivan Loskutov
 * \date   2026-10-17
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/log.h>

#include "classes.h"

using namespace Genode;


void Cpu_placer::Classes::apply(Node const &config, unsigned const num_cpus)
{
	_count = 0;

	config.for_each_sub_node("class", [&] (Node const &node) {

		if (_count == MAX_CLASSES) {
			warning("more than ", unsigned(MAX_CLASSES), " classes, ignored");
			return;
		}

		using Cpus = String<16>;
		Cpus const cpus = node.attribute_value("cpus", Cpus());

		/* "<first>-<last>" or "<cpu>" */
		Core_class c { };
		char const *str = cpus.string();
		size_t const len = ascii_to(str, c.first);
		c.last = c.first;
		if (len && str[len] == '-')
			ascii_to(str + len + 1, c.last);

		if (!len || c.last < c.first || c.last >= MAX_CPUS) {
			warning("class '", node.attribute_value("name", Name()),
			        "' with invalid cpus '", cpus, "', ignored");
			return;
		}

		c.name     = node.attribute_value("name", Name());
		c.capacity = node.attribute_value("capacity", 1024U);
		c.max_khz  = node.attribute_value("max_khz", 0U);

		_classes[_count++] = c;
	});

	if (!_count) {
		_classes[0] = Core_class { };
		_count      = 1;
	}

	for (unsigned cpu = 0; cpu < num_cpus; cpu++)
		if (class_of(cpu) == _count)
			warning("CPU ", cpu, " belongs to no class");

	/* all classes allowed by default */
	for (unsigned &mask : _allowed)
		mask = ~0U;

	config.for_each_sub_node("group", [&] (Node const &node) {

		using Group_name = String<16>;
		Group_name const group = node.attribute_value("name", Group_name());

		unsigned index = NUM_GROUPS;
		for (unsigned i = 0; i < NUM_GROUPS; i++)
			if (group == group_name(Group(i)))
				index = i;

		if (index == NUM_GROUPS) {
			warning("unknown group '", group, "', ignored");
			return;
		}

		using Names = String<128>;
		Names const names = node.attribute_value("classes", Names());

		unsigned mask = 0;
		char const *str = names.string();
		while (*str) {
			while (*str == ' ') str++;

			size_t len = 0;
			while (str[len] && str[len] != ' ') len++;

			if (!len)
				break;

			Name const class_name(Cstring(str, len));

			bool found = false;
			for (unsigned i = 0; i < _count; i++)
				if (_classes[i].name == class_name) {
					mask |= 1U << i;
					found = true;
				}

			if (!found)
				warning("group '", group, "': unknown class '", class_name, "'");

			str += len;
		}

		_allowed[index] = mask;
	});
}


void Cpu_placer::Classes::update_clocks(Node const &cpufreq)
{
	for (unsigned &khz : _khz)
		khz = 0;

	/* a ceiling set by 'ceiling_khz(cpu, khz)' stays unless the report has one */
	cpufreq.for_each_sub_node("cpu", [&] (Node const &node) {
		unsigned const cpu = node.attribute_value("xpos", ~0U);
		if (cpu < MAX_CPUS) {
			_khz[cpu] = node.attribute_value("khz", 0U);
			if (node.has_attribute("ceiling_khz"))
				_ceiling_khz[cpu] = node.attribute_value("ceiling_khz", 0U);
		}
	});
}


unsigned Cpu_placer::Classes::load(unsigned const cpu, unsigned const busy) const
{
	unsigned const index = class_of(cpu);
	if (index == _count)
		return unsigned(uint64_t(busy) * 1024 / 1000);

	Core_class const &c = _classes[index];

	uint64_t const khz = cpu < MAX_CPUS ? _khz[cpu] : 0;

	if (!khz || !c.max_khz)
		return unsigned(uint64_t(busy) * c.capacity / 1000);

	return unsigned(uint64_t(busy) * c.capacity * min(khz, uint64_t(c.max_khz))
	                / (1000ULL * c.max_khz));
}
