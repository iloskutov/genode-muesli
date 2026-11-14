/*
 * \brief  Kernel scheduling group of a traced thread
 * \author Ivan Loskutov
 * \date   2026-11-14
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _GROUP_H_
#define _GROUP_H_

#include <base/trace/types.h>

namespace Cpu_placer {

	/*
	 * The four scheduling groups of base-hw, named as Sculpt's priorities.
	 * Init maps the priority of a component to one of them.
	 */
	enum class Group { DRIVER, MULTIMEDIA, DEFAULT, BACKGROUND };

	enum { NUM_GROUPS = 4 };

	/**
	 * Group of a thread from its execution time
	 *
	 * base-hw reports the group's warp time as 'quantum' and its weight as
	 * 'priority' (see 'Kernel::Scheduler'). Any other pair, e.g. of another
	 * kernel, counts as the default group.
	 */
	inline Group group(Genode::Trace::Execution_time const &t)
	{
		if (t.priority == 10 && t.quantum == 4500) return Group::DRIVER;
		if (t.priority ==  5 && t.quantum == 4000) return Group::MULTIMEDIA;
		if (t.priority ==  1 && t.quantum ==    0) return Group::BACKGROUND;
		return Group::DEFAULT;
	}

	inline char const *group_name(Group g)
	{
		switch (g) {
		case Group::DRIVER:     return "driver";
		case Group::MULTIMEDIA: return "multimedia";
		case Group::DEFAULT:    return "default";
		case Group::BACKGROUND: return "background";
		}
		return "default";
	}
}

#endif /* _GROUP_H_ */
