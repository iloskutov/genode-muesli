/*
 * \brief  Test of the SIMD & FP state of threads across kernel entries
 * \author Ivan Loskutov
 * \date   2026-12-07
 *
 * More threads than CPUs each put a pattern of their own into q0...q31 and
 * FPCR, keep it there while they spin (preempted by the timer) and compare
 * it afterwards, round after round, with sleeps between rounds (the CPU
 * idles meanwhile). Another thread creates and destroys threads all along:
 * core's kernel calls then use FP registers within the kernel. A third one
 * moves the threads from CPU to CPU, also while they run. Passes if no
 * thread ever finds its registers changed.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/component.h>
#include <base/log.h>
#include <base/thread.h>
#include <timer_session/connection.h>
#include <cpu_thread/client.h>

using namespace Genode;

struct Fp_state
{
	uint64_t q[32][2];
	uint64_t fpcr;
};


/*
 * Load 'in' into the registers, spin 'n' times, store them into 'out'
 */
static void hold(Fp_state const &in, Fp_state &out, uint64_t n)
{
	asm volatile (
		"msr  fpcr, %[fpcr_in]\n"
		"ldp  q0,  q1,  [%[a], #0]\n"   "ldp  q2,  q3,  [%[a], #32]\n"
		"ldp  q4,  q5,  [%[a], #64]\n"  "ldp  q6,  q7,  [%[a], #96]\n"
		"ldp  q8,  q9,  [%[a], #128]\n" "ldp  q10, q11, [%[a], #160]\n"
		"ldp  q12, q13, [%[a], #192]\n" "ldp  q14, q15, [%[a], #224]\n"
		"ldp  q16, q17, [%[a], #256]\n" "ldp  q18, q19, [%[a], #288]\n"
		"ldp  q20, q21, [%[a], #320]\n" "ldp  q22, q23, [%[a], #352]\n"
		"ldp  q24, q25, [%[a], #384]\n" "ldp  q26, q27, [%[a], #416]\n"
		"ldp  q28, q29, [%[a], #448]\n" "ldp  q30, q31, [%[a], #480]\n"
		"mov  x9, %[n]\n"
		"1: subs x9, x9, #1\n"
		"b.ne 1b\n"
		"stp  q0,  q1,  [%[b], #0]\n"   "stp  q2,  q3,  [%[b], #32]\n"
		"stp  q4,  q5,  [%[b], #64]\n"  "stp  q6,  q7,  [%[b], #96]\n"
		"stp  q8,  q9,  [%[b], #128]\n" "stp  q10, q11, [%[b], #160]\n"
		"stp  q12, q13, [%[b], #192]\n" "stp  q14, q15, [%[b], #224]\n"
		"stp  q16, q17, [%[b], #256]\n" "stp  q18, q19, [%[b], #288]\n"
		"stp  q20, q21, [%[b], #320]\n" "stp  q22, q23, [%[b], #352]\n"
		"stp  q24, q25, [%[b], #384]\n" "stp  q26, q27, [%[b], #416]\n"
		"stp  q28, q29, [%[b], #448]\n" "stp  q30, q31, [%[b], #480]\n"
		"mrs  x9, fpcr\n"
		"str  x9, [%[b], #512]\n"
		:
		: [a] "r" (&in), [b] "r" (&out), [n] "r" (n), [fpcr_in] "r" (in.fpcr)
		: "x9", "cc", "memory",
		  "v0",  "v1",  "v2",  "v3",  "v4",  "v5",  "v6",  "v7",
		  "v8",  "v9",  "v10", "v11", "v12", "v13", "v14", "v15",
		  "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
		  "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31");
}


struct Fp_thread : Thread
{
	enum { ROUNDS = 150, SPIN = 400000 };

	Timer::Connection &_timer;
	unsigned    const  _id;
	unsigned           errors = 0;
	bool               done   = false;

	Fp_thread(Env &env, Timer::Connection &timer, unsigned id, Affinity::Location loc)
	:
		Thread(env, Name("fp", id), Stack_size { 16*1024 }, loc),
		_timer(timer), _id(id)
	{ }

	void entry() override
	{
		for (unsigned round = 0; round < ROUNDS; round++) {
			Fp_state in { }, out { };
			for (unsigned i = 0; i < 32; i++) {
				in.q[i][0] = (uint64_t(_id) << 48) | (uint64_t(round) << 16) | i;
				in.q[i][1] = ~in.q[i][0];
			}
			/* rounding mode and flush-to-zero, per thread */
			in.fpcr = (uint64_t(_id & 3) << 22) | (uint64_t((_id >> 2) & 1) << 24);

			hold(in, out, SPIN);

			bool same = in.fpcr == out.fpcr;
			for (unsigned i = 0; i < 32; i++)
				same &= in.q[i][0] == out.q[i][0] && in.q[i][1] == out.q[i][1];

			if (!same && errors++ < 3)
				error("test-fpu_threads: thread ", _id, " round ", round,
				      ": registers changed");

			if (round % 4 == 3)
				_timer.msleep(2);
		}
		done = true;
	}
};


struct Spawner : Thread
{
	Env &_env;
	bool stop = false;
	unsigned created = 0;

	struct Short : Thread
	{
		Short(Env &env) : Thread(env, "short", Stack_size { 8*1024 }) { }
		void entry() override { }
	};

	Spawner(Env &env) : Thread(env, "spawner", Stack_size { 16*1024 }), _env(env) { }

	void entry() override
	{
		while (!stop) {
			Short t { _env };
			t.start();
			t.join();
			created++;
		}
	}
};


struct Mover : Thread
{
	Timer::Connection        &_timer;
	Constructible<Fp_thread> *_threads;
	unsigned           const  _count;
	Affinity::Space    const  _space;
	bool                      stop  = false;
	unsigned                  moves = 0;

	Mover(Mover const &) = delete;
	Mover &operator = (Mover const &) = delete;

	Mover(Env &env, Timer::Connection &timer, Constructible<Fp_thread> *threads,
	      unsigned count, Affinity::Space space)
	:
		Thread(env, "mover", Stack_size { 16*1024 }),
		_timer(timer), _threads(threads), _count(count), _space(space)
	{ }

	void entry() override
	{
		for (unsigned k = 1; !stop; k++) {
			for (unsigned i = 0; i < _count && !stop; i++) {
				Affinity::Location const to =
					_space.location_of_index((i + k) % _space.total());
				Cpu_thread_client(_threads[i]->cap()).affinity(to);
				moves++;
			}
			_timer.msleep(1);
		}
	}
};


void Component::construct(Env &env)
{
	enum { THREADS = 12 };

	static Timer::Connection timer { env };

	Affinity::Space const space = env.cpu().affinity_space();
	log("test-fpu_threads: ", unsigned(THREADS), " threads on ",
	    space.total(), " CPUs");

	static Constructible<Fp_thread> threads[THREADS];
	for (unsigned i = 0; i < THREADS; i++) {
		threads[i].construct(env, timer, i, space.location_of_index(i));
		threads[i]->start();
	}

	static Spawner spawner { env };
	spawner.start();

	static Mover mover { env, timer, threads, THREADS, space };
	mover.start();

	unsigned errors = 0;
	for (unsigned i = 0; i < THREADS; i++) {
		threads[i]->join();
		errors += threads[i]->errors;
	}
	spawner.stop = true;
	spawner.join();
	mover.stop = true;
	mover.join();

	if (errors)
		error("test-fpu_threads: FAIL, ", errors, " rounds with changed registers");
	else
		log("test-fpu_threads: PASS, ", spawner.created, " threads created, ",
		    mover.moves, " moves meanwhile");
}
