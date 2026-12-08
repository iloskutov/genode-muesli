/*
 * \brief  Frequent RPCs to the timer, for run/cpu_placer_partners
 * \author Ivan Loskutov
 * \date   2026-12-08
 *
 * Bursts of 'calls' RPCs (elapsed_ms) every 10 ms, forever.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <timer_session/connection.h>

void Component::construct(Genode::Env &env)
{
	static Genode::Attached_rom_dataspace config { env, "config" };
	static Timer::Connection timer { env };

	unsigned const calls = config.node().attribute_value("calls", 50U);

	for (;;) {
		for (unsigned i = 0; i < calls; i++)
			(void)timer.elapsed_ms();
		timer.msleep(10);
	}
}
