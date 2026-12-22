/*
 * \brief  Clock decisions per cluster: load, hold, jump, thermal cap
 * \author Ivan Loskutov
 * \date   2026-10-03
 *
 * Pure functions over plain data, without Genode dependencies, so they can
 * be tested on the host. Taken from the WIP governor (cpufreq/types.h,
 * cpufreq/governor.h of genode-pixel).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _GOVERNOR_H_
#define _GOVERNOR_H_

namespace Cpufreq {

	enum { MAX_CLUSTERS = 3, MAX_STEPS = 32 };

	struct Steps;
	struct Cluster;
}


/**
 * Rates a cluster can be set to, in kHz, ascending
 */
struct Cpufreq::Steps
{
	unsigned count = 0;
	unsigned khz[MAX_STEPS] { };

	/**
	 * Add a rate, keeping the order; false if the table is full or the
	 * rate is 0 or already present
	 */
	bool add(unsigned rate)
	{
		if (!rate || count >= MAX_STEPS)
			return false;

		unsigned pos = 0;
		while (pos < count && khz[pos] < rate) pos++;

		if (pos < count && khz[pos] == rate)
			return false;

		for (unsigned i = count; i > pos; i--)
			khz[i] = khz[i - 1];

		khz[pos] = rate;
		count++;
		return true;
	}

	bool valid() const { return count > 0; }

	unsigned lowest()  const { return count ? khz[0]         : 0; }
	unsigned highest() const { return count ? khz[count - 1] : 0; }

	/* lowest step that is >= rate, the highest step if there is none */
	unsigned at_least(unsigned rate) const
	{
		for (unsigned i = 0; i < count; i++)
			if (khz[i] >= rate)
				return khz[i];
		return highest();
	}

	/* highest step that is <= rate, the lowest step if there is none */
	unsigned at_most(unsigned rate) const
	{
		for (unsigned i = count; i > 0; i--)
			if (khz[i - 1] <= rate)
				return khz[i - 1];
		return lowest();
	}
};


struct Cpufreq::Cluster
{
	unsigned id      = 0;   /* DVFS domain id (2, 3, 4) */
	unsigned khz     = 0;   /* current rate */
	unsigned min_khz = 0;   /* hardware limits */
	unsigned max_khz = 0;
	Steps    steps { };

	bool usable() const { return steps.valid() && max_khz && khz; }
};


namespace Cpufreq {

	struct Tuning   { unsigned margin_percent = 125; unsigned down_hold_ms = 50;
	                  unsigned jump_percent   = 95;  /* 0: no jump */ };
	struct Limits   { unsigned floor_khz = 0; unsigned ceiling_khz = 0; };
	struct Decision { bool request = false; unsigned khz = 0; };

	/* per-cluster memory of the governor */
	struct Hold { bool below = false; unsigned long long since_ms = 0; };

	/**
	 * Rate to request for a cluster
	 *
	 * \param load_permille  load of the cluster's busiest CPU, relative to
	 *                       the current rate
	 */
	inline Decision decide(Hold &hold, Cluster const &cluster,
	                       unsigned load_permille, Limits const &limits,
	                       Tuning const &tuning, unsigned long long now_ms)
	{
		if (!cluster.usable())
			return { };

		if (load_permille > 1000)
			load_permille = 1000;

		/* utilisation relative to the maximum rate, in permille */
		unsigned long long const util =
			(unsigned long long)load_permille * cluster.khz / cluster.max_khz;

		unsigned long long target =
			(unsigned long long)cluster.max_khz * util / 1000
			* tuning.margin_percent / 100;

		unsigned const floor   = limits.floor_khz;
		unsigned const ceiling = limits.ceiling_khz ? limits.ceiling_khz
		                                            : cluster.max_khz;
		/*
		 * Nearly full: the ceiling at once, the margin alone takes about
		 * eight periods from the lowest rate to the highest
		 */
		if (tuning.jump_percent && load_permille >= tuning.jump_percent*10)
			target = ceiling;

		if (target < floor)   target = floor;
		if (target > ceiling) target = ceiling;

		unsigned step = cluster.steps.at_least((unsigned)target);
		if (step > ceiling)
			step = cluster.steps.at_most(ceiling);

		if (step >= cluster.khz) {
			hold.below = false;
			return { true, step };
		}

		/* lower: only after the step stayed below for the hold time */
		if (!hold.below) {
			hold.below    = true;
			hold.since_ms = now_ms;
		}

		if (now_ms - hold.since_ms < tuning.down_hold_ms) {

			/* the hold keeps the rate, but never above the ceiling */
			unsigned const top = cluster.steps.at_most(ceiling);
			return { true, cluster.khz > top ? top : cluster.khz };
		}

		hold.below = false;
		return { true, step };
	}

	/**
	 * Where a rate lies within the steps of its domain, in permille
	 */
	inline unsigned share_permille(Steps const &steps, unsigned khz)
	{
		unsigned const lo = steps.lowest(), hi = steps.highest();
		if (hi <= lo || khz <= lo)
			return 0;
		if (khz >= hi)
			return 1000;
		return unsigned((unsigned long long)(khz - lo)*1000/(hi - lo));
	}

	/**
	 * Demand of a CPU cluster on memory: its work, the clock times the busy
	 * share of its busiest CPU, relative to the largest maximum of the
	 * clusters, in permille
	 *
	 * Linux raises the memory clock from a CPU's clock only while that CPU
	 * stalls on memory (memlat monitors). Without stall counters, the work
	 * is the proxy: a cluster that runs at its top clock for one busy burst
	 * or for a boosted thread that mostly waits is little work.
	 */
	inline unsigned work_permille(unsigned khz, unsigned load_permille,
	                              unsigned largest_khz)
	{
		if (!largest_khz)
			return 0;
		if (load_permille > 1000)
			load_permille = 1000;
		return unsigned((unsigned long long)khz*load_permille/largest_khz);
	}

	/**
	 * Step for a work share: the share of the domain's top rate, from 0 as
	 * the memlat tables of Linux (the little cluster busy at its maximum,
	 * 632 permille, needs 2028 of 3172 MHz), not from the lowest step
	 */
	inline unsigned work_khz(Steps const &steps, unsigned share_permille)
	{
		if (share_permille > 1000)
			share_permille = 1000;
		return steps.at_least(unsigned((unsigned long long)steps.highest()
		                               *share_permille/1000));
	}

	/**
	 * Moving average over about 'n' periods, so that a single busy period
	 * does not restart the hold of a follower
	 */
	inline unsigned smooth(unsigned average, unsigned value, unsigned n)
	{
		if (n < 2)
			return value;
		return unsigned(((unsigned long long)average*(n - 1) + value)/n);
	}

	/**
	 * Periods the CPUs' work is averaged over
	 *
	 * Long enough that work once a second (a GNSS fix, about 100 ms of a
	 * full CPU) does not raise memory: its down_hold_ms of 1 s would keep it
	 * up all the time.
	 */
	enum { WORK_AVERAGE_MS = 500 };

	inline unsigned work_periods(unsigned period_ms)
	{
		return period_ms < WORK_AVERAGE_MS ? WORK_AVERAGE_MS/period_ms : 1;
	}

	/**
	 * Step of a domain that follows others (memory and bus follow the GPU
	 * and the CPUs, the GPU's L2 the GPU): the same share of its range as
	 * the most demanding source has of its own
	 */
	inline unsigned follow_khz(Steps const &steps, unsigned share_permille)
	{
		unsigned const lo = steps.lowest(), hi = steps.highest();
		if (share_permille > 1000)
			share_permille = 1000;
		return steps.at_least(lo + unsigned((unsigned long long)(hi - lo)
		                                    *share_permille/1000));
	}

	struct Thermal_tuning
	{
		unsigned throttle_c = 85;    /* at or above: the cap goes down */
		unsigned restore_c  = 75;    /* at or below: the cap goes up   */
		unsigned critical_c = 100;   /* at or above: floor at once     */
		unsigned step_ms    = 250;   /* one step of the cap per period */
	};

	/* per-cluster memory of the thermal cap */
	struct Thermal_state
	{
		bool               active  = false;
		unsigned           cap_khz = 0;
		unsigned long long last_ms = 0;
	};

	/**
	 * Highest rate a cluster may be asked for at its temperature
	 *
	 * Without a temperature the result is the blind ceiling (the ceiling if
	 * that is lower or the blind ceiling is 0). With one, a cap moves a
	 * step of the table down while the cluster is hot and up while it is
	 * cool, starting from the blind ceiling.
	 *
	 * \return 0 if the cluster has no steps
	 */
	inline unsigned thermal_ceiling(Thermal_state &state, Steps const &steps,
	                                unsigned floor_khz, unsigned ceiling_khz,
	                                unsigned blind_ceiling_khz,
	                                bool temp_known, unsigned temp_c,
	                                Thermal_tuning const &tuning,
	                                unsigned long long now_ms)
	{
		if (!steps.valid())
			return 0;

		unsigned const top    = steps.at_most(ceiling_khz);
		unsigned const bottom = steps.at_least(floor_khz) < top
		                      ? steps.at_least(floor_khz) : top;

		unsigned blind = top;
		if (blind_ceiling_khz && blind_ceiling_khz < ceiling_khz)
			blind = steps.at_most(blind_ceiling_khz);
		if (blind < bottom)
			blind = bottom;

		if (!temp_known) {
			state.active = false;
			return blind;
		}

		if (!state.active) {
			state.active  = true;
			state.cap_khz = blind;
			state.last_ms = now_ms;
		}

		if (temp_c >= tuning.critical_c) {
			state.cap_khz = bottom;
			state.last_ms = now_ms;
			return state.cap_khz;
		}

		if (now_ms - state.last_ms < tuning.step_ms)
			return state.cap_khz;

		state.last_ms = now_ms;

		if (temp_c >= tuning.throttle_c && state.cap_khz > bottom) {
			state.cap_khz = steps.at_most(state.cap_khz - 1);
			if (state.cap_khz < bottom)
				state.cap_khz = bottom;
		}
		else if (temp_c <= tuning.restore_c && state.cap_khz < top) {
			state.cap_khz = steps.at_least(state.cap_khz + 1);
			if (state.cap_khz > top)
				state.cap_khz = top;
		}

		return state.cap_khz;
	}
}

#endif /* _GOVERNOR_H_ */
