/*
 * \brief  Time of the ext4 port's kernel from the generic timer's counter
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * lx_emul reads the kernel's time (ktime, jiffies, the idle task's tick
 * handling) through lx_emul_time_counter, which asks the Timer session's
 * curr_time: an RPC on every call on base-linux, the larger part of the
 * kernel's CPU time with a file system on top. The arm64 virtual counter
 * is readable in user space and runs at a constant rate: microseconds from
 * it, continuing the Timer session's time base (offset taken once).
 * lx_emul programs its timeouts relative, they are not affected.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/fixed_stdint.h>

using Genode::uint64_t;

extern "C" unsigned long long __real_lx_emul_time_counter();

static uint64_t _counter()
{
	uint64_t v;
	asm volatile("isb; mrs %0, cntvct_el0" : "=r" (v));
	return v;
}

static uint64_t _frequency()
{
	uint64_t f;
	asm volatile("mrs %0, cntfrq_el0" : "=r" (f));
	return f;
}

static uint64_t _us(uint64_t counter, uint64_t frequency)
{
	return (uint64_t)(((unsigned __int128)counter * 1000000) / frequency);
}


extern "C" unsigned long long __wrap_lx_emul_time_counter()
{
	static uint64_t const frequency = _frequency();
	static uint64_t const offset    = __real_lx_emul_time_counter()
	                                - _us(_counter(), frequency);

	return _us(_counter(), frequency) + offset;
}


/*
 * The clock event: lx_emul arms a Genode timeout for each next event of
 * the kernel (lx_kit's Timeout, a Timer RPC whenever it changes). The idle
 * task arms it on every pass: a later deadline when it stops the tick, the
 * next tick when it restarts it. This clock event keeps a timeout that is
 * armed no later than the kernel's deadline, without an RPC; when it fires
 * before the deadline, it is armed for the rest and the kernel is not
 * woken. Waking the kernel early would wake its idle task, which restarts
 * the tick: the tick would never stop (250 events per second of an idle
 * file system). An event at most SLACK_US early is delivered, the kernel
 * then finds nothing due and arms again.
 */

#include <lx_kit/env.h>

namespace {

	enum { SLACK_US = 1000 };

	struct Clock_event
	{
		Timer::One_shot_io_timeout<Clock_event> _timeout {
			Lx_kit::env().timer, *this, &Clock_event::_handle };

		bool     _wanted   = false;   /* the kernel waits for an event */
		uint64_t _deadline = 0;       /* of that event, in counter microseconds */
		bool     _armed    = false;   /* the Genode timeout is scheduled */
		uint64_t _armed_at = 0;       /* for this time */

		void _arm(uint64_t now, uint64_t at)
		{
			_armed    = true;
			_armed_at = at;
			_timeout.schedule(Genode::Microseconds(at > now ? at - now : 1));
		}

		void _handle(Genode::Duration)
		{
			_armed = false;
			if (!_wanted)
				return;

			uint64_t const now = __wrap_lx_emul_time_counter();
			if (now + SLACK_US < _deadline) {
				_arm(now, _deadline);
				return;
			}

			_wanted = false;
			Lx_kit::env().scheduler.unblock_time_handler();
			Lx_kit::env().scheduler.schedule();
		}

		void event(unsigned long us)
		{
			uint64_t const now = __wrap_lx_emul_time_counter();

			_wanted   = true;
			_deadline = now + us;

			if (_armed && now < _armed_at && _armed_at <= _deadline)
				return;

			_arm(now, _deadline);
		}

		void stop() { _wanted = false; }
	};

	Clock_event &clock_event()
	{
		static Clock_event inst;
		return inst;
	}
}


extern "C" void __wrap_lx_emul_time_event(unsigned long us) { clock_event().event(us); }

extern "C" void __wrap_lx_emul_time_stop() { clock_event().stop(); }
