/*
 * \brief  Test of a guest's SIMD & FP registers across exits
 * \author Ivan Loskutov
 * \date   2026-12-08
 *
 * A guest fills q0-q31 with a pattern of its round and sets FPCR, then
 * exits by HVC: the VMM checks the registers in its vCPU state and adds
 * 0x80 to each. The guest checks that it sees the VMM's values, sets a
 * pattern of its own that only the registers hold, spins a while, while
 * other threads use the CPU and their FP registers, and checks it. A mismatch the guest finds ends in
 * HVC #1. Passes after a number of rounds.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_ram_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/log.h>
#include <timer_session/connection.h>
#include <vm_session/connection.h>
#include <vm_session/handler.h>
#include <cpu/vcpu_state_virtualization.h>

using namespace Genode;

extern "C" char guest_code_start[], guest_code_end[];

/*
 * The guest, position independent, at EL1 with MMU and interrupts off.
 * Pattern of a round: x2 = round << 8, q<i> holds x2 + i in both halves.
 */
asm(R"(
	.pushsection .rodata
	.balign 4
	.global guest_code_start, guest_code_end
guest_code_start:
	mov  x0, #(3 << 20)
	msr  cpacr_el1, x0
	isb
	mov  x0, #(3 << 22)          /* round towards zero */
	msr  fpcr, x0
	mov  x1, #1
1:
	lsl  x2, x1, #8
	bl   5f
	hvc  #0                      /* the VMM checks and adds 0x80 */
	add  x2, x2, #0x80
	bl   3f
	add  x2, x2, #0x40           /* a pattern only the registers hold */
	bl   5f
	mov  x4, #0x40000            /* hold the registers a while */
2:	subs x4, x4, #1
	b.ne 2b
	bl   3f
	add  x1, x1, #1
	b    1b

5:	/* fill q<i> with x2 + i */
	.irp i, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	add  x3, x2, #\i
	dup  v\i\().2d, x3
	.endr
	ret

3:	/* check q<i> and FPCR against x2 */
	.irp i, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	add  x3, x2, #\i
	fmov x5, d\i
	cmp  x5, x3
	b.ne 4f
	mov  x5, v\i\().d[1]
	cmp  x5, x3
	b.ne 4f
	.endr
	mrs  x5, fpcr
	cmp  x5, #(3 << 22)
	b.ne 4f
	ret
4:	hvc  #1
	b    4b
guest_code_end:
	.popsection
)");


struct Guest
{
	enum : addr_t { RAM = 0x40000000 };
	enum { ROUNDS = 1000, EC_HVC = 0x16 };

	Env        &_env;
	Entrypoint &_ep;
	Heap       &_heap;

	Vm_connection          _vm  { _env };
	Attached_ram_dataspace _ram { _env.ram(), _env.rm(), 4096 };

	bool     volatile vcpu_ready = false;
	bool     volatile started    = false;
	bool     volatile done       = false;
	bool     volatile failed     = false;
	unsigned volatile rounds     = 0;

	bool _fail(auto &&... args)
	{
		error("test-vcpu_fpu: ", args...);
		failed = true;
		return false;
	}

	bool _check(Vcpu_state &state)
	{
		unsigned const ec  = unsigned(state.esr_el2 >> 26) & 0x3f;
		unsigned const imm = unsigned(state.esr_el2) & 0xffff;

		if (ec != EC_HVC)
			return _fail("unexpected exit ", Hex(state.exception_type),
			             " esr_el2 ", Hex(state.esr_el2));
		if (imm != 0)
			return _fail("guest found its registers changed, round ",
			             state.r[1]);

		uint64_t const base = state.r[2];
		if (base != uint64_t(rounds + 1) << 8)
			return _fail("guest in round ", state.r[1], " instead of ", rounds + 1);

		for (unsigned i = 0; i < 32; i++) {
			uint64_t const *q = (uint64_t const *)&state.q[i];
			if (q[0] != base + i || q[1] != base + i)
				return _fail("q", i, " in the vCPU state is ", Hex(q[1]), ":",
				             Hex(q[0]), ", not ", Hex(base + i));
		}
		if (state.fpcr != 3u << 22)
			return _fail("fpcr in the vCPU state is ", Hex(state.fpcr));

		for (unsigned i = 0; i < 32; i++) {
			uint64_t *q = (uint64_t *)&state.q[i];
			q[0] = q[1] = base + 0x80 + i;
		}
		rounds = rounds + 1;
		if (rounds == ROUNDS) {
			done = true;
			return false;
		}
		return true;
	}

	void _handle_exit()
	{
		/* the startup exit may come before the main thread has the vCPU */
		while (!vcpu_ready) { }

		_vcpu->with_state([&] (Vcpu_state &state) {
			if (done || failed)
				return false;
			if (!started) {
				state.ip     = RAM;
				state.pstate = 0b1111000101; /* EL1h, interrupts masked */
				started = true;
				return true;
			}
			return _check(state);
		});
	}

	Vcpu_handler<Guest>                _handler { _ep, *this, &Guest::_handle_exit };
	Constructible<Vm_connection::Vcpu> _vcpu    { };

	Guest(Env &env, Entrypoint &ep, Heap &heap)
	:
		_env(env), _ep(ep), _heap(heap)
	{
		memcpy(_ram.local_addr<char>(), guest_code_start,
		       size_t(guest_code_end - guest_code_start));

		_vm.attach(_ram.cap(), RAM, { .offset = 0, .size = 4096,
		                              .executable = true, .writeable = true })
			.with_result([] (auto) { },
			             [] (auto) { error("test-vcpu_fpu: guest RAM not attached"); });

		_vcpu.construct(_vm, _heap, _handler, Vm_connection::Exit_config { });
		vcpu_ready = true;
	}
};


void Component::construct(Env &env)
{
	static Heap              heap  { env.ram(), env.rm() };
	static Timer::Connection timer { env };

	/* the vCPU runs on the CPU of its handler's entrypoint */
	static Entrypoint ep { env, 16*1024, "vcpu", Affinity::Location(1, 0) };

	static Guest guest { env, ep, heap };

	while (!guest.done && !guest.failed)
		timer.msleep(10);

	if (guest.failed)
		log("test-vcpu_fpu: FAIL after ", unsigned(guest.rounds), " rounds");
	else
		log("test-vcpu_fpu: PASS, ", unsigned(guest.rounds), " rounds");
}
