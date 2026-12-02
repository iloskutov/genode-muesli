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
 * the kernel, which reads the Timer session's time (an RPC on base-linux).
 * The idle task re-arms it on every pass, mostly for the same deadline. A
 * timeout that is armed and fires no later than the new deadline stays:
 * an early event only makes the kernel find nothing due and arm again.
 */

extern "C" void __real_lx_emul_time_event(unsigned long us);
extern "C" void __real_lx_emul_time_stop();

static bool     _armed    = false;
static uint64_t _deadline = 0;   /* in counter microseconds */

extern "C" void __wrap_lx_emul_time_event(unsigned long us)
{
	uint64_t const now      = __wrap_lx_emul_time_counter();
	uint64_t const deadline = now + us;

	if (_armed && now < _deadline && _deadline <= deadline)
		return;

	_armed    = true;
	_deadline = deadline;
	__real_lx_emul_time_event(us);
}

extern "C" void __wrap_lx_emul_time_stop()
{
	_armed = false;
	__real_lx_emul_time_stop();
}
