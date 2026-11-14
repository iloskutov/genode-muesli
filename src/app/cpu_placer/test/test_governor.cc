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

	std::printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
