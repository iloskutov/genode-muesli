/*
 * \brief  Core classes of the platform, their capacity and clock
 * \author Ivan Loskutov
 * \date   2026-10-17
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _CLASSES_H_
#define _CLASSES_H_

#include <base/node.h>

#include "group.h"

namespace Cpu_placer {
	class Classes;

	using Genode::Node;
}


/**
 * Core classes of the platform with their capacity and clock
 *
 * Without '<class>' nodes in the config, all CPUs form one class of
 * capacity 1024. CPU numbers are x positions in the affinity space of the
 * placer.
 */
class Cpu_placer::Classes
{
	public:

		enum { MAX_CLASSES = 8, MAX_CPUS = 64 };

		using Name = Genode::String<16>;

		struct Core_class
		{
			Name     name     { "all" };
			unsigned first    { 0 };              /* first and last CPU */
			unsigned last     { MAX_CPUS - 1 };
			unsigned capacity { 1024 };           /* at the maximum clock */
			unsigned max_khz  { 0 };              /* 0 if unknown */
		};

	private:

		Core_class _classes[MAX_CLASSES] { };
		unsigned   _count { 1 };

		/* bit mask of the classes a group may use */
		unsigned _allowed[NUM_GROUPS] { ~0U, ~0U, ~0U, ~0U };

		/* current clock per CPU, 0 if unknown */
		unsigned _khz[MAX_CPUS] { };

		/* highest clock allowed now per CPU, 0 if not limited */
		unsigned _ceiling_khz[MAX_CPUS] { };

		static unsigned _index(Group group) { return unsigned(group); }

	public:

		void apply(Node const &config, unsigned num_cpus);

		/**
		 * Take the current clock and the highest allowed clock of each CPU
		 * from the cpufreq report ('khz', 'ceiling_khz' of 'cpu' nodes)
		 */
		void update_clocks(Node const &cpufreq);

		/**
		 * Index of the class of CPU 'cpu', 'count()' if none
		 */
		unsigned class_of(unsigned cpu) const
		{
			for (unsigned i = 0; i < _count; i++)
				if (cpu >= _classes[i].first && cpu <= _classes[i].last)
					return i;

			return _count;
		}

		unsigned count() const { return _count; }

		Name name(unsigned index) const {
			return index < _count ? _classes[index].name : Name("-"); }

		unsigned max_khz(unsigned index) const {
			return index < _count ? _classes[index].max_khz : 0; }

		Core_class const &core_class(unsigned index) const {
			return _classes[index < _count ? index : 0]; }

		/**
		 * Current clock of 'cpu' in permille of its class's maximum, 0 if
		 * unknown
		 */
		unsigned clock_permille(unsigned cpu) const
		{
			unsigned const index = class_of(cpu);
			if (index == _count || cpu >= MAX_CPUS || !_classes[index].max_khz)
				return 0;

			return unsigned(Genode::uint64_t(_khz[cpu])*1000 / _classes[index].max_khz);
		}

		/**
		 * Set the highest clock allowed now for 'cpu', e.g. a thermal cap
		 */
		void ceiling_khz(unsigned cpu, unsigned khz)
		{
			if (cpu < MAX_CPUS)
				_ceiling_khz[cpu] = khz;
		}

		/**
		 * Highest clock allowed now for 'cpu' in permille of its class's
		 * maximum, 0 if not limited or unknown
		 */
		unsigned ceiling_permille(unsigned cpu) const
		{
			unsigned const index = class_of(cpu);
			if (index == _count || cpu >= MAX_CPUS || !_classes[index].max_khz
			 || !_ceiling_khz[cpu] || _ceiling_khz[cpu] >= _classes[index].max_khz)
				return 0;

			return unsigned(Genode::uint64_t(_ceiling_khz[cpu])*1000 / _classes[index].max_khz);
		}

		bool allowed(Group group, unsigned index) const {
			return index < _count && (_allowed[_index(group)] & (1U << index)); }

		using Names = Genode::String<128>;

		/**
		 * Bit mask of the classes named in 'names', separated by spaces
		 */
		unsigned mask(Names const &names) const;

		/**
		 * Clock-independent load of a thread
		 *
		 * \param cpu   CPU the thread ran on
		 * \param busy  share of the CPU's time the thread used, in permille
		 *
		 * \return busy share x current clock / maximum clock of the class x
		 *         capacity of the class; without clock values, the clock
		 *         factor is 1
		 */
		unsigned load(unsigned cpu, unsigned busy) const;
};

#endif /* _CLASSES_H_ */
