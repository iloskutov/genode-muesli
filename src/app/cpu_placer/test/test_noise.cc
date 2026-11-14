/*
 * \brief  Host simulation of the policy "performance" with measurement noise
 * \author Ivan Loskutov
 * \date   2026-11-14
 *
 * Random thread sets on the core classes of the Pixel 7 (little 0-3, mid
 * 4-5, big 6-7, capacities measured on the device). Each thread wants a
 * fixed amount of work per period; a CPU shares its supply (capacity x
 * clock) among its threads in proportion to what they want. The measured
 * busy share of each thread carries uniform noise; its load goes through
 * 'estimate' as in the placer. Every period goes through 'decide' and its
 * moves are applied. Clocks below the maximum are held there, as by a
 * thermal cap: they are also the classes' ceilings.
 *
 * A case "still moves" if any thread moves in the last 50 of 150 periods,
 * it "returns" if in these periods a thread moves back to a CPU it left
 * within 10 periods (lasting ping-pong). The checks bound both, per
 * scenario. Returns while the placement settles are printed, not checked.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>

#include "../performance.h"

using namespace Cpu_placer::Performance;

namespace {

struct Rng
{
	uint64_t s;

	uint32_t next()
	{
		s ^= s << 13; s ^= s >> 7; s ^= s << 17;
		return uint32_t(s);
	}

	unsigned range(unsigned lo, unsigned hi) { return lo + next() % (hi - lo + 1); }

	double unit() { return (next() & 0xffffff) / double(0x1000000); }
};


enum { CPUS = 8, PERIODS = 150, TAIL = 50, RETURN_WINDOW = 10 };

struct Cluster { unsigned capacity, first, last, max_khz; };

Cluster const clusters[] = {
	{ 367,  0, 3, 1803000 },
	{ 846,  4, 5, 2348000 },
	{ 1024, 6, 7, 2850000 } };

struct Sim_thread
{
	unsigned want;   /* work per period, capacity units at the maximum clock */
	unsigned cpu;
	unsigned hold;
	unsigned estimate    = 0;
	int      left_cpu    = -1;
	int      left_period = -1000;
};

struct Result { bool still_moving; bool returned; bool returned_early; unsigned moves; };


unsigned class_of(unsigned cpu)
{
	for (unsigned k = 0; k < 3; k++)
		if (cpu >= clusters[k].first && cpu <= clusters[k].last)
			return k;
	return 0;
}


/**
 * One case
 *
 * \param noise   relative noise of a measured busy share, e.g. 0.03
 * \param clocks  clock per CPU in permille of its class's maximum
 */
Result run_case(Rng &rng, double noise, unsigned const clocks[CPUS])
{
	Params params { };

	Platform platform { };
	platform.num_classes = 3;
	for (unsigned k = 0; k < 3; k++)
		platform.classes[k] = { clusters[k].capacity, clusters[k].first, clusters[k].last,
		                        clocks[clusters[k].first] };

	/* mostly small threads, a few big ones */
	std::vector<Sim_thread> threads(rng.range(2, 24));
	for (Sim_thread &t : threads) {
		t.want = (rng.range(0, 9) < 7) ? rng.range(5, 150) : rng.range(150, 1100);
		t.cpu  = rng.range(0, CPUS - 1);
		t.hold = 0;
	}

	Result result { false, false, false, 0 };

	std::vector<Thread> input(threads.size());

	for (unsigned period = 0; period < PERIODS; period++) {

		/* what each CPU supplies and what its threads want */
		double supply[CPUS], wanted[CPUS] { };
		for (unsigned cpu = 0; cpu < CPUS; cpu++) {
			unsigned const k = class_of(cpu);
			supply[cpu] = clusters[k].capacity * clocks[cpu] / 1000.0;
		}
		for (Sim_thread const &t : threads)
			wanted[t.cpu] += t.want;

		for (unsigned cpu = 0; cpu < CPUS; cpu++) {
			platform.cpu_load[cpu] = 0;
			platform.cpu_busy[cpu] = 0;
			platform.clock[cpu]    = clocks[cpu];
		}

		for (size_t i = 0; i < threads.size(); i++) {
			Sim_thread const &t = threads[i];
			unsigned const k = class_of(t.cpu);

			/* share of the CPU's period, permille */
			double busy = (wanted[t.cpu] <= supply[t.cpu])
			            ? t.want / supply[t.cpu] * 1000
			            : t.want / wanted[t.cpu] * 1000;

			busy *= 1.0 + noise*(2*rng.unit() - 1);
			if (busy < 0)    busy = 0;
			if (busy > 1000) busy = 1000;

			/* as Classes::load: busy x clock x capacity */
			unsigned const load =
				unsigned(busy * clusters[k].capacity * clocks[t.cpu] / 1000.0 / 1000.0);

			platform.cpu_busy[t.cpu] += unsigned(busy);
			platform.cpu_load[t.cpu] += load;

			/* the CPU was saturated if its threads wanted more than it had */
			threads[i].estimate = estimate(t.estimate, load, wanted[t.cpu] > supply[t.cpu]);

			input[i] = { .cpu = t.cpu, .load = threads[i].estimate, .busy = unsigned(busy),
			             .allowed_classes = ~0u, .cpu_first = 0, .cpu_last = CPUS - 1,
			             .hold = t.hold, .moved = false, .to = 0 };
		}

		for (unsigned cpu = 0; cpu < CPUS; cpu++)
			if (platform.cpu_busy[cpu] > 1000)
				platform.cpu_busy[cpu] = 1000;

		decide(params, platform, input.data(), unsigned(input.size()));

		for (size_t i = 0; i < threads.size(); i++) {
			Sim_thread &t = threads[i];
			t.hold = input[i].hold;

			if (!input[i].moved)
				continue;

			result.moves++;

			if (period >= PERIODS - TAIL)
				result.still_moving = true;

			if (int(input[i].to) == t.left_cpu
			 && int(period) - t.left_period <= RETURN_WINDOW) {
				if (period >= PERIODS - TAIL)
					result.returned = true;
				else
					result.returned_early = true;
			}

			t.left_cpu    = int(t.cpu);
			t.left_period = int(period);
			t.cpu         = input[i].to;
		}
	}
	return result;
}


struct Scenario
{
	char const *name;
	double      noise;
	bool        random_clocks;
	unsigned    max_still_moving;  /* of CASES */
	unsigned    max_returned;
};

enum { CASES = 2000 };

}


int main()
{
	/*
	 * Bounds: without noise every case settles, also with capped clocks.
	 * Before the effective capacities, the saturation latch, and the
	 * estimate, a thread moved between mid and big every 4 periods under
	 * capped clocks (case 286 of "no noise, random clocks": want 247, mid
	 * capped at 279 permille, big at 466 permille with a load of 267).
	 * With noise, a slow trickle between classes remains (WIP notes,
	 * 2026-10-17: about 1 % of the cases).
	 */
	Scenario const scenarios[] = {
		{ "no noise, maximum clock",     0.00, false, 0,          0 },
		{ "no noise, random clocks",     0.00, true,  0,          0 },
		{ "3 % noise, maximum clock",    0.03, false, CASES/50,   0 },
		{ "3 % noise, random clocks",    0.03, true,  CASES/40,   CASES/200 },
	};

	unsigned failed = 0;

	for (Scenario const &s : scenarios) {

		Rng rng { 0x9e3779b97f4a7c15ull };
		unsigned still = 0, returned = 0, early = 0, moves = 0;

		for (unsigned c = 0; c < CASES; c++) {

			unsigned clocks[CPUS];
			for (unsigned k = 0; k < 3; k++) {
				/* one clock per cluster, as on the device */
				unsigned const clock = s.random_clocks ? rng.range(170, 1000) : 1000;
				for (unsigned cpu = clusters[k].first; cpu <= clusters[k].last; cpu++)
					clocks[cpu] = clock;
			}

			Result const r = run_case(rng, s.noise, clocks);
			still    += r.still_moving;
			returned += r.returned;
			early    += r.returned_early;
			moves    += r.moves;
		}

		bool const ok = still <= s.max_still_moving && returned <= s.max_returned;
		printf("[%s] %-26s still moving %3u (max %u), returned %3u (max %u), "
		       "returned while settling %u, moves %u\n",
		       ok ? "ok" : "FAILED", s.name, still, s.max_still_moving,
		       returned, s.max_returned, early, moves);
		failed += !ok;
	}

	return failed ? 1 : 0;
}
