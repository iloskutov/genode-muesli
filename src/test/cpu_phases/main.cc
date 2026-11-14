/*
 * \brief  Test load in phases: one thread busy for 'busy_ms', then asleep
 *         for 'idle_ms', in turn, starting after 'delay_ms' ('idle_ms' 0:
 *         busy all the time)
 * \author Ivan Loskutov
 * \date   2026-11-15
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/log.h>
#include <base/thread.h>
#include <trace/timestamp.h>
#include <timer_session/connection.h>

namespace Test {
	using namespace Genode;
	struct Phases;
}


struct Test::Phases : Thread
{
	Env &_env;

	Timer::Connection _timer { _env };

	uint64_t const _busy_ms, _idle_ms, _delay_ms;

	Phases(Env &env, uint64_t busy_ms, uint64_t idle_ms, uint64_t delay_ms)
	:
		Thread(env, "phases", Stack_size { 8*1024 }), _env(env),
		_busy_ms(busy_ms), _idle_ms(idle_ms), _delay_ms(delay_ms)
	{ }

	void entry() override
	{
		/*
		 * Spin on the CPU's counter: the time of the timer is an RPC, which
		 * on Qemu takes a good part of the CPU. Ticks per millisecond are
		 * measured once against the timer.
		 */
		Trace::Timestamp const t0 = Trace::timestamp();
		_timer.msleep(200);
		Trace::Timestamp const ticks_per_ms = (Trace::timestamp() - t0)/200;

		if (_delay_ms)
			_timer.msleep(_delay_ms);

		log("phases: busy ", _busy_ms, " ms, idle ", _idle_ms, " ms");

		for (;;) {
			Trace::Timestamp const end = Trace::timestamp() + _busy_ms*ticks_per_ms;
			while (Trace::timestamp() < end) { }

			if (_idle_ms)
				_timer.msleep(_idle_ms);
		}
	}
};


void Component::construct(Genode::Env &env)
{
	static Genode::Attached_rom_dataspace config { env, "config" };

	static Test::Phases phases { env,
		config.node().attribute_value("busy_ms", 6000UL),
		config.node().attribute_value("idle_ms", 8000UL),
		config.node().attribute_value("delay_ms", 0UL) };

	phases.start();
}
