/*
 * \brief  Test of revoking a vCPU's exit handler while the vCPU runs
 * \author Ivan Loskutov
 * \date   2026-12-07
 *
 * A guest spins in an endless loop on CPU 1, its VMM on CPU 0 dissolves the
 * vCPU's exit handler meanwhile: core then revokes the signal context and
 * drops the vCPU's kernel object, as when a VMM goes away. The kernel must
 * destroy the vCPU on the CPU that runs it. Round after round, with a new
 * VM session each time; passes if all rounds end.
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


struct Guest
{
	enum : addr_t { RAM = 0x40000000 };

	Env        &_env;
	Entrypoint &_ep;
	Heap       &_heap;

	Vm_connection           _vm  { _env };
	Attached_ram_dataspace  _ram { _env.ram(), _env.rm(), 4096 };

	bool volatile running    = false;
	bool volatile vcpu_ready = false;

	void _handle_exit()
	{
		/* the startup exit may come before the main thread has the vCPU */
		while (!vcpu_ready) { }

		_vcpu->with_state([&] (Vcpu_state &state) {
			if (running)
				return false;
			state.ip     = RAM;
			state.pstate = 0b1111000101; /* EL1h, interrupts masked */
			running = true;
			return true;
		});
	}

	Constructible<Vcpu_handler<Guest>>  handler { };
	Constructible<Vm_connection::Vcpu>  _vcpu   { };

	Guest(Env &env, Entrypoint &ep, Heap &heap)
	:
		_env(env), _ep(ep), _heap(heap)
	{
		*_ram.local_addr<uint32_t>() = 0x14000000; /* b . */

		_vm.attach(_ram.cap(), RAM, { .offset = 0, .size = 4096,
		                              .executable = true, .writeable = true })
			.with_result([] (auto) { },
			             [] (auto) { error("test-vm_revoke: guest RAM not attached"); });

		handler.construct(_ep, *this, &Guest::_handle_exit);
		_vcpu.construct(_vm, _heap, *handler, Vm_connection::Exit_config { });
		vcpu_ready = true;
	}
};


void Component::construct(Env &env)
{
	enum { ROUNDS = 20 };

	static Heap             heap  { env.ram(), env.rm() };
	static Timer::Connection timer { env };

	/* the vCPU runs on the CPU of its handler's entrypoint */
	static Entrypoint ep { env, 16*1024, "vcpu", Affinity::Location(1, 0) };

	for (unsigned i = 0; i < ROUNDS; i++) {

		Guest guest { env, ep, heap };

		while (!guest.running)
			timer.msleep(1);

		/* the guest spins, the exit handler goes away */
		timer.msleep(5);
		guest.handler.destruct();
	}
	log("test-vm_revoke: PASS, ", unsigned(ROUNDS), " rounds");
}
