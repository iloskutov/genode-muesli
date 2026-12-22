/*
 * \brief  Host test of the clock decisions (load of a cluster -> requested rate)
 * \author Ivan Loskutov
 * \date   2026-10-03
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "../governor.h"
#include <cstdio>
#include <initializer_list>

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

using namespace Cpufreq;

static Cluster big(unsigned cur)
{
	Cluster c;
	c.id = 4; c.khz = cur; c.min_khz = 500000; c.max_khz = 2850000;
	for (unsigned r : { 500000u, 851000u, 1106000u, 1426000u, 1826000u,
	                    2048000u, 2401000u, 2850000u })
		c.steps.add(r);
	return c;
}

int main()
{
	Tuning const tuning { 125, 500 };
	Limits const limits { 500000, 2048000 };

	/* steps: order, duplicates, lookups */
	{
		Steps s;
		CHECK(s.add(300) && s.add(100) && s.add(200));
		CHECK(!s.add(200) && !s.add(0));
		CHECK(s.count == 3 && s.khz[0] == 100 && s.khz[2] == 300);
		CHECK(s.at_least(150) == 200 && s.at_least(999) == 300);
		CHECK(s.at_most(150) == 100 && s.at_most(50) == 100);
	}

	/* full load at the boot rate: up to the ceiling at once */
	{
		Hold hold;
		Decision const d = decide(hold, big(1106000), 1000, limits, tuning, 0);
		CHECK(d.request && d.khz == 2048000);

		/* without the jump: util = 1106/2850 = 388 permille, target = 2850 * .388 * 1.25 = 1382 MHz -> 1426 */
		Tuning const no_jump { 125, 500, 0 };
		CHECK(decide(hold, big(1106000), 1000, limits, no_jump, 0).khz == 1426000);
	}

	/* below the jump: the margin, 949 permille at 1106 MHz -> 1312 MHz -> 1426 */
	{
		Hold hold;
		CHECK(decide(hold, big(1106000), 949, limits, tuning, 0).khz == 1426000);
		CHECK(decide(hold, big(1106000), 950, limits, tuning, 0).khz == 2048000);
	}

	/* full load at a high rate: clamped to the ceiling, not the maximum */
	{
		Hold hold;
		Decision const d = decide(hold, big(2048000), 1000, limits, tuning, 0);
		CHECK(d.request && d.khz == 2048000);
	}

	/* idle: down to the floor only after the hold time */
	{
		Hold hold;
		Cluster const c = big(2048000);
		CHECK(decide(hold, c, 0, limits, tuning, 1000).khz == 2048000);
		CHECK(decide(hold, c, 0, limits, tuning, 1400).khz == 2048000);
		CHECK(decide(hold, c, 0, limits, tuning, 1500).khz == 500000);
	}

	/* load returns during the hold time: the hold starts again */
	{
		Hold hold;
		Cluster const c = big(2048000);
		CHECK(decide(hold, c, 0,    limits, tuning, 1000).khz == 2048000);
		CHECK(decide(hold, c, 1000, limits, tuning, 1300).khz == 2048000);
		CHECK(decide(hold, c, 0,    limits, tuning, 1600).khz == 2048000);
		CHECK(decide(hold, c, 0,    limits, tuning, 2000).khz == 2048000);
		CHECK(decide(hold, c, 0,    limits, tuning, 2100).khz == 500000);
	}

	/* floor above the lowest step */
	{
		Hold hold;
		Limits const raised { 851000, 2048000 };
		Cluster const c = big(851000);
		CHECK(decide(hold, c, 0, raised, tuning, 0).khz == 851000);
		CHECK(decide(hold, c, 0, raised, tuning, 9999).khz == 851000);
	}

	/* current rate that is not a step (boot loader value) */
	{
		Hold hold;
		Decision const d = decide(hold, big(1197000), 900, limits, tuning, 0);
		/* util 378 permille, target 1346 MHz -> 1426 */
		CHECK(d.request && d.khz == 1426000);
	}

	/* ceiling between two steps: the step below it */
	{
		Hold hold;
		Limits const odd { 500000, 2000000 };
		CHECK(decide(hold, big(1826000), 1000, odd, tuning, 0).khz == 1826000);
	}

	/* a ceiling below the current rate is obeyed at once, no hold (thermal cap) */
	{
		Hold hold;
		Limits const capped { 500000, 2401000 };
		Decision const d = decide(hold, big(2850000), 1000, capped, tuning, 0);
		CHECK(d.request && d.khz == 2401000);

		/* also when idle: straight below the ceiling, then the hold as usual */
		Hold idle;
		CHECK(decide(idle, big(2850000), 0, capped, tuning, 0).khz   == 2401000);
		CHECK(decide(idle, big(2401000), 0, capped, tuning, 100).khz == 2401000);
		CHECK(decide(idle, big(2401000), 0, capped, tuning, 700).khz == 500000);
	}

	/* no steps, no maximum, no current rate: no request */
	{
		Hold hold;
		Cluster c = big(1106000);
		c.steps = Steps();
		CHECK(!decide(hold, c, 1000, limits, tuning, 0).request);
		c = big(1106000); c.max_khz = 0;
		CHECK(!decide(hold, c, 1000, limits, tuning, 0).request);
		c = big(0);
		CHECK(!decide(hold, c, 1000, limits, tuning, 0).request);
	}

	/* load above 1000 permille is treated as 1000 */
	{
		Hold hold;
		CHECK(decide(hold, big(2048000), 5000, limits, tuning, 0).khz == 2048000);
	}

	/* thermal cap */
	{
		Cluster const c = big(1106000);
		Thermal_tuning const t { 85, 75, 100, 250 };
		unsigned const floor = 500000, ceiling = 2850000, blind = 2048000;

		/* no temperature: the blind ceiling, whatever the time */
		{
			Thermal_state st;
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, false, 0, t, 0) == 2048000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, false, 0, t, 9999) == 2048000);
		}

		/* cool: starts at the blind ceiling, one step up per step time, up to the ceiling */
		{
			Thermal_state st;
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 40, t, 1000) == 2048000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 40, t, 1100) == 2048000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 40, t, 1250) == 2401000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 40, t, 1500) == 2850000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 40, t, 1750) == 2850000);

			/* between restore and throttle: unchanged */
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 80, t, 2000) == 2850000);

			/* hot: one step down per step time */
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 85, t, 2250) == 2401000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 90, t, 2300) == 2401000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 90, t, 2500) == 2048000);

			/* critical: the floor at once, not waiting for the step time */
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 100, t, 2510) == 500000);

			/* still hot at the floor: stays there */
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 90, t, 3000) == 500000);

			/* cooled down: up again step by step */
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 70, t, 3250) == 851000);

			/* temperature lost: blind ceiling; back: starts from the blind ceiling */
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, false, 0, t, 3300) == 2048000);
			CHECK(thermal_ceiling(st, c.steps, floor, ceiling, blind, true, 80, t, 3400) == 2048000);
		}

		/* blind ceiling of 0 or above the ceiling: the ceiling */
		{
			Thermal_state st;
			CHECK(thermal_ceiling(st, c.steps, floor, 2048000, 0, false, 0, t, 0) == 2048000);
			CHECK(thermal_ceiling(st, c.steps, floor, 1826000, 2850000, false, 0, t, 0) == 1826000);
		}

		/* floor above the lowest step: critical goes to that floor */
		{
			Thermal_state st;
			CHECK(thermal_ceiling(st, c.steps, 851000, ceiling, blind, true, 120, t, 0) == 851000);
		}

		/* no steps: 0, the caller makes no request */
		{
			Thermal_state st;
			CHECK(thermal_ceiling(st, Steps(), floor, ceiling, blind, true, 40, t, 0) == 0);
		}
	}

	/* followers, with the steps of GS201's GPU, L2, memory and bus (LOS) */
	{
		Steps g3d, l2, mif, bus;
		for (unsigned r : { 202000u, 251000u, 302000u, 351000u, 400000u, 434000u,
		                    471000u, 510000u, 572000u, 633000u, 701000u, 762000u,
		                    848000u })
			g3d.add(r);
		for (unsigned r : { 302000u, 470000u, 603000u, 750000u, 885000u, 996000u })
			l2.add(r);
		for (unsigned r : { 421000u, 546000u, 676000u, 845000u, 1014000u, 1352000u,
		                    1539000u, 1716000u, 2028000u, 2288000u, 2535000u,
		                    2730000u, 3172000u })
			mif.add(r);
		for (unsigned r : { 100000u, 155000u, 200000u, 267000u, 332000u, 400000u,
		                    465000u, 533000u })
			bus.add(r);

		CHECK(share_permille(g3d, 202000) == 0 && share_permille(g3d, 848000) == 1000);
		CHECK(share_permille(g3d, 100000) == 0 && share_permille(g3d, 999000) == 1000);
		CHECK(share_permille(Steps(), 400000) == 0);

		/* the L2 as in the GPU's table of LOS */
		CHECK(follow_khz(l2, share_permille(g3d, 202000)) == 302000);
		CHECK(follow_khz(l2, share_permille(g3d, 400000)) == 603000);
		CHECK(follow_khz(l2, share_permille(g3d, 572000)) == 750000);
		CHECK(follow_khz(l2, share_permille(g3d, 848000)) == 996000);

		/* the bus near LOS's 'mif_int_map', never below it */
		CHECK(follow_khz(bus, share_permille(mif, 421000))  == 100000);
		CHECK(follow_khz(bus, share_permille(mif, 1014000)) == 200000);
		CHECK(follow_khz(bus, share_permille(mif, 2028000)) == 400000);
		CHECK(follow_khz(bus, share_permille(mif, 3172000)) == 533000);

		/* a cluster at 1803 of 2850 MHz: memory near LOS's 2028 MHz */
		CHECK(follow_khz(mif, 1803000ULL*1000/2850000) == 2288000);
		CHECK(follow_khz(mif, 0) == 421000 && follow_khz(mif, 1500) == 3172000);

		/* a follower: up at once, down after its hold */
		Cluster m; m.id = 0; m.khz = 1014000; m.min_khz = 421000;
		m.max_khz = 3172000; m.steps = mif;
		Tuning const hold200 { 125, 200 };
		Hold hold;
		CHECK(decide(hold, m, 0, { 2028000, 0 }, hold200, 0).khz == 2028000);
		m.khz = 2028000;
		CHECK(decide(hold, m, 0, { 1014000, 0 }, hold200, 100).khz == 2028000);
		CHECK(decide(hold, m, 0, { 1014000, 0 }, hold200, 299).khz == 2028000);
		CHECK(decide(hold, m, 0, { 1014000, 0 }, hold200, 300).khz == 1014000);
	}

	/* memory follows the work of the CPUs, not their clocks */
	{
		Steps mif;
		for (unsigned r : { 421000u, 1014000u, 2028000u, 3172000u })
			mif.add(r);

		CHECK(work_permille(1803000, 1000, 2850000) == 632);
		CHECK(work_permille(1803000, 100, 2850000) == 63);
		CHECK(work_permille(2850000, 2000, 2850000) == 1000);
		CHECK(work_permille(1000000, 500, 0) == 0);
		CHECK(smooth(0, 1000, 5) == 200 && smooth(200, 0, 5) == 160);
		CHECK(smooth(7, 1000, 1) == 1000);
		CHECK(work_periods(20) == 25 && work_periods(1000) == 1);

		/* as LOS's memlat table of the little cluster at 1803 MHz */
		CHECK(work_khz(mif, work_permille(1803000, 1000, 2850000)) == 2028000);
		CHECK(work_khz(mif, 1000) == 3172000 && work_khz(mif, 0) == 421000);
		CHECK(work_khz(mif, work_permille(300000, 150, 2850000)) == 421000);

		/*
		 * Idle: the little cluster at 300 MHz and 15 % busy. Memory leaves
		 * 3172 MHz after the hold and goes to the lowest step. One period
		 * in fifty at its maximum and 95 % busy keeps it at most at 1014.
		 */
		Cluster m; m.id = 0; m.khz = 3172000; m.min_khz = 421000;
		m.max_khz = 3172000; m.steps = mif;
		Tuning const hold1s { 125, 1000 };
		Hold hold;
		unsigned avg = 0;
		auto period = [&] (unsigned w, unsigned long long ms) {
			avg = smooth(avg, w, work_periods(20));
			Decision const d = decide(hold, m, 0, { work_khz(mif, avg), 0 },
			                          hold1s, ms);
			if (d.request) m.khz = d.khz;
		};
		for (unsigned p = 0; p < 100; p++)
			period(work_permille(300000, 150, 2850000), p*20ULL);
		CHECK(m.khz == 421000);

		for (unsigned p = 100; p < 300; p++)
			period(p % 50 == 25 ? work_permille(1803000, 950, 2850000)
			                    : work_permille(300000, 150, 2850000), p*20ULL);
		CHECK(m.khz <= 1014000);

		/*
		 * GNSS on the Pixel 7 (trace of 2026-12-22): once a second 100 ms
		 * full on the little cluster at its top, else 10 % busy. The hold
		 * must not turn that into a constant 2028 MHz.
		 */
		for (unsigned p = 300; p < 600; p++) {
			period(work_permille(1803000, p % 50 < 5 ? 1000 : 100, 2850000), p*20ULL);
			CHECK(m.khz <= 1014000);
		}

		/* work that lasts gets its clock: the little cluster within 500 ms */
		for (unsigned p = 600; p < 625; p++)
			period(work_permille(1803000, 1000, 2850000), p*20ULL);
		CHECK(m.khz == 2028000);

		/* the big cluster busy at its top: the top within 500 ms */
		for (unsigned p = 625; p < 650; p++)
			period(work_permille(2850000, 1000, 2850000), p*20ULL);
		CHECK(m.khz == 3172000);
	}

	std::printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
