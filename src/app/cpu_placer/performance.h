/*
 * \brief  Decisions of the policy "performance"
 * \author Ivan Loskutov
 * \date   2026-10-17
 *
 * A pure function over plain data, so it can be tested without a system.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PERFORMANCE_H_
#define _PERFORMANCE_H_

namespace Cpu_placer { namespace Performance {

	enum { MAX_CLASSES = 8, MAX_CPUS = 64 };

	struct Params;
	struct Core_class;
	struct Platform;
	struct Thread;

	inline unsigned decide(Params const &, Platform &, Thread *, unsigned);
	inline unsigned estimate(unsigned, unsigned, bool);
} }


struct Cpu_placer::Performance::Params
{
	unsigned up_percent        { 80 };  /* of the current class's capacity */
	unsigned down_percent      { 30 };  /* of the next smaller class's capacity */
	unsigned saturated_percent { 95 };  /* busy share that counts as above up */
	unsigned hold_periods      {  1 };  /* periods a moved thread stays */
	unsigned max_moves         {  2 };  /* per period */

	/*
	 * Distance of a target's limits from the overload (hysteresis): a down
	 * or within-class target must stay below 'up_percent - up_margin' of
	 * its capacity and below 'saturated_percent - saturated_margin' busy
	 */
	unsigned up_margin         { 10 };
	unsigned saturated_margin  {  5 };

	/*
	 * Probe of a bigger class for a chain (see 'decide'): from a chain
	 * load of 'probe_percent' of the class's capacity, kept if the chain's
	 * load rose by 'probe_gain_percent' after 'probe_periods', else back
	 * and no probe for 'probe_backoff' periods
	 */
	unsigned probe_percent      { 60 };
	unsigned probe_gain_percent { 10 };
	unsigned probe_periods      {  3 };
	unsigned probe_backoff      { 50 };
};


struct Cpu_placer::Performance::Core_class
{
	unsigned capacity;     /* at the maximum clock */
	unsigned first, last;  /* CPUs */

	/*
	 * Highest clock allowed now, e.g. by a thermal cap, in permille of the
	 * maximum; 0 for the maximum
	 */
	unsigned ceiling;

	/**
	 * Capacity at the highest clock allowed now
	 */
	unsigned effective() const
	{
		return (ceiling && ceiling < 1000) ? capacity*ceiling/1000 : capacity;
	}
};


struct Cpu_placer::Performance::Platform
{
	unsigned   num_classes { 0 };
	Core_class classes[MAX_CLASSES] { };

	/* clock-independent load of all threads per CPU, capacity units */
	unsigned   cpu_load[MAX_CPUS] { };

	/* share of the CPU's time used by all threads, permille */
	unsigned   cpu_busy[MAX_CPUS] { };

	/* current clock per CPU in permille of the class's maximum, 0: maximum */
	unsigned   clock[MAX_CPUS] { };

	unsigned class_of(unsigned cpu) const
	{
		for (unsigned i = 0; i < num_classes; i++)
			if (cpu >= classes[i].first && cpu <= classes[i].last)
				return i;

		return num_classes;
	}

	/**
	 * Capacity of class 'k' at the highest clock allowed now
	 */
	unsigned capacity(unsigned k) const {
		return k < num_classes ? classes[k].effective() : 0; }

	/**
	 * Busy share in permille that a clock-independent 'load' takes on 'cpu'
	 */
	unsigned busy_of(unsigned cpu, unsigned load) const
	{
		unsigned const k = class_of(cpu);
		if (k >= num_classes || cpu >= MAX_CPUS)
			return 1000;

		unsigned long const c = (clock[cpu] && clock[cpu] < 1000) ? clock[cpu] : 1000;
		return unsigned((unsigned long)load*1000*1000 / (classes[k].capacity*c));
	}

	/**
	 * True if 'cpu' is overloaded: busy share at least 'saturated_percent'
	 * or load above 'up_percent' of the capacity
	 */
	bool overloaded(unsigned cpu, unsigned load, unsigned busy,
	                Params const &params) const
	{
		unsigned const k = class_of(cpu);
		if (k >= num_classes)
			return false;

		return busy >= params.saturated_percent*10
		    || load*100 > params.up_percent*capacity(k);
	}

	/**
	 * True if 'cpu' stays below the overload, by the margins of 'params',
	 * with 'load' added
	 */
	bool stays_below(unsigned cpu, unsigned load, Params const &params) const
	{
		auto minus = [] (unsigned a, unsigned b) { return a > b ? a - b : 0; };

		Params limits = params;
		limits.up_percent        = minus(params.up_percent,        params.up_margin);
		limits.saturated_percent = minus(params.saturated_percent, params.saturated_margin);

		return cpu < MAX_CPUS
		    && !overloaded(cpu, cpu_load[cpu] + load,
		                   cpu_busy[cpu] + busy_of(cpu, load), limits);
	}
};


struct Cpu_placer::Performance::Thread
{
	/* input */
	unsigned cpu;              /* current CPU */
	unsigned load;             /* clock-independent load, capacity units */
	unsigned busy;             /* share of its CPU's time, permille */
	unsigned allowed_classes;  /* bit mask */
	unsigned cpu_first;        /* CPUs the thread may use */
	unsigned cpu_last;

	/*
	 * Index of the thread it follows, if light: the busiest thread of its
	 * component, see 'decide'
	 */
	enum : unsigned { NO_LEADER = ~0u };
	unsigned leader { NO_LEADER };

	/*
	 * Index of the thread it hands work to across CPUs most, if often
	 * (handoffs.h): the lighter of the two joins the other, see 'decide'
	 */
	unsigned partner { NO_LEADER };

	/*
	 * Load of the partner if the two are each other's partner, set by
	 * 'decide': a request and its reply, a serial chain whose sum the class
	 * of each of the two has to serve, see 'candidate'
	 */
	unsigned chain_load { 0 };

	/* CPU of that partner after the moves so far, set by 'decide' */
	unsigned chain_cpu { MAX_CPUS };

	/* state kept between periods */
	unsigned hold;             /* periods left without a move */

	/* probe of a bigger class for the thread's chain, see 'decide' */
	struct Probe
	{
		unsigned left;     /* periods until its result, 0: none running */
		unsigned base;     /* load of the chain before */
		unsigned from;     /* CPU before */
		unsigned backoff;  /* periods until the next probe */
	};
	Probe probe { };

	/* result */
	bool     moved;
	unsigned to;
};


namespace Cpu_placer { namespace Performance {

	/**
	 * Candidate move of one thread
	 */
	struct Candidate
	{
		enum Tier { NONE, DOWN, BALANCE, SPREAD, UP, FORCED };

		Tier     tier { NONE };
		unsigned gain { 0 };
		unsigned to   { 0 };

		bool better_than(Candidate const &other) const
		{
			return tier > other.tier
			   || (tier == other.tier && gain > other.gain);
		}
	};

	inline Candidate candidate(Params const &, Platform const &, Thread const &);

	/**
	 * Thread without a noticeable load, which never balances within its class
	 */
	inline bool light(Platform const &p, Thread const &t)
	{
		unsigned const cap = p.capacity(p.class_of(t.cpu));
		return t.load <= cap/10 && t.busy <= 100;
	}
} }


/**
 * Best move of a thread, if any
 *
 * - A thread on a class its group may not use goes to the smallest allowed
 *   class it fits, else to the largest allowed one.
 * - A thread above 'up_percent' of its class's capacity, or saturated
 *   (busy share of at least 'saturated_percent', whatever the clock), goes
 *   to the next bigger allowed class with room and a CPU that stays below
 *   saturation with the thread's current load.
 * - A thread on an overloaded CPU (busy share of all its threads at least
 *   'saturated_percent', or their load above 'up_percent' of the class's
 *   capacity) goes, whatever its own load, to the least utilized allowed
 *   CPU of its class, else of a bigger class, whose utilization with the
 *   thread stays clearly (10 points) below the one of its own CPU.
 * - A thread below 'down_percent' of the next smaller allowed class's
 *   capacity goes to the smallest allowed class it fits, to a CPU that
 *   stays below the overload with it, unless its CPU is saturated (its
 *   load is then a lower bound of what it wants).
 * - Otherwise, if its load is above 10 % of the class's capacity or it
 *   uses more than 10 % of its CPU, it goes to a CPU of its class whose
 *   load stays clearly below the load of its own CPU and below the
 *   overload.
 *
 * No tier picks a target that the spread tier would classify as
 * overloaded with the thread: down and within-class targets stay below the
 * overload by the margins of 'Params', spread targets stay clearly below the
 * own CPU, and a move up goes only to a CPU that is not saturated with the
 * thread's current load (the thread may still saturate it with what it
 * wants beyond that).
 *
 * The class decisions (up, down and the class a thread fits) take the load
 * of a chain: the thread's own plus that of its mutual partner, whose
 * requests and replies run one after the other. E.g., a VMM's GPU thread
 * at 55 % of a big core and the GPU driver's entrypoint at 17 % fit a mid
 * core each, but each frame waits for both. The CPU's room and limits
 * take the thread's own load.
 *
 * Within a class, the target is the least-loaded CPU the thread may use.
 * All capacities are those at the highest clock allowed now (a thermal
 * cap makes a class smaller), see 'Core_class::effective'.
 */
Cpu_placer::Performance::Candidate
Cpu_placer::Performance::candidate(Params const &params, Platform const &platform,
                            Thread const &t)
{
	Candidate result { };

	unsigned const c = platform.class_of(t.cpu);
	if (c >= platform.num_classes || t.cpu >= MAX_CPUS)
		return result;

	/* the capacity at the highest clock allowed now, see 'Core_class' */
	auto capacity = [&] (unsigned k) { return platform.capacity(k); };

	/* least-loaded CPU of class 'k' the thread may use, MAX_CPUS if none */
	auto least_loaded = [&] (unsigned k, unsigned exclude) {
		unsigned best = MAX_CPUS;
		Core_class const &cc = platform.classes[k];
		for (unsigned cpu = cc.first; cpu <= cc.last && cpu < MAX_CPUS; cpu++) {
			if (cpu < t.cpu_first || cpu > t.cpu_last || cpu == exclude)
				continue;
			if (best == MAX_CPUS || platform.cpu_load[cpu] < platform.cpu_load[best])
				best = cpu;
		}
		return best;
	};

	/* capacity of class 'k' minus the load placed there, CPUs of the thread */
	auto room = [&] (unsigned k) {
		unsigned total = 0, used = 0;
		Core_class const &cc = platform.classes[k];
		for (unsigned cpu = cc.first; cpu <= cc.last && cpu < MAX_CPUS; cpu++) {
			if (cpu < t.cpu_first || cpu > t.cpu_last)
				continue;
			total += cc.effective();
			used  += platform.cpu_load[cpu];
		}
		return total > used ? total - used : 0;
	};

	auto allowed = [&] (unsigned k) {
		return (t.allowed_classes & (1u << k)) && least_loaded(k, MAX_CPUS) < MAX_CPUS; };

	/* load the class has to serve, of the chain, see above */
	unsigned const demand = t.load + t.chain_load;

	auto fits = [&] (unsigned k) {
		return demand*100 <= params.up_percent*capacity(k) && room(k) >= t.load; };

	/*
	 * Least-loaded CPU of class 'k' that stays below the overload with the
	 * thread (no tier may pick a target that the spread tier would empty
	 * again), MAX_CPUS if none
	 */
	auto below = [&] (unsigned k) {
		unsigned best = MAX_CPUS;
		Core_class const &cc = platform.classes[k];
		for (unsigned cpu = cc.first; cpu <= cc.last && cpu < MAX_CPUS; cpu++) {
			if (cpu < t.cpu_first || cpu > t.cpu_last || cpu == t.cpu
			 || !platform.stays_below(cpu, t.load, params))
				continue;
			if (best == MAX_CPUS || platform.cpu_load[cpu] < platform.cpu_load[best])
				best = cpu;
		}
		return best;
	};

	auto propose = [&] (Candidate::Tier tier, unsigned gain, unsigned k) {
		unsigned const to = least_loaded(k, MAX_CPUS);
		if (to < MAX_CPUS && to != t.cpu)
			result = { .tier = tier, .gain = gain, .to = to };
	};

	/* smallest allowed class with a capacity in [min, max) that matches 'cond' */
	auto smallest = [&] (unsigned min, unsigned max, auto const &cond) {
		unsigned best = platform.num_classes;
		for (unsigned k = 0; k < platform.num_classes; k++)
			if (allowed(k) && capacity(k) >= min && capacity(k) < max && cond(k)
			 && (best == platform.num_classes || capacity(k) < capacity(best)))
				best = k;
		return best;
	};

	unsigned const none = platform.num_classes;
	unsigned const cap  = capacity(c);

	/* class not allowed for the thread's group */
	if (!(t.allowed_classes & (1u << c))) {

		unsigned k = smallest(0, ~0u, fits);

		/* else the largest allowed class */
		if (k == none)
			for (unsigned i = 0; i < platform.num_classes; i++)
				if (allowed(i) && (k == none || capacity(i) > capacity(k)))
					k = i;

		if (k != none)
			propose(Candidate::FORCED, t.load + 1, k);

		return result;
	}

	bool const saturated = t.busy >= params.saturated_percent*10;

	/*
	 * Least-loaded CPU of class 'k' that gives the thread more than it has
	 * now: not saturated with the thread's current load added, MAX_CPUS if
	 * none. The thread's share there is taken at the class's maximum clock:
	 * the governor clocks an idle CPU down and raises it once the thread
	 * runs there. A CPU kept at a low clock while busy, e.g. by the thermal
	 * cap, is excluded by its own busy share.
	 */
	auto unsaturated = [&] (unsigned k) {
		unsigned best = MAX_CPUS;
		Core_class const &cc = platform.classes[k];
		for (unsigned cpu = cc.first; cpu <= cc.last && cpu < MAX_CPUS; cpu++) {
			if (cpu < t.cpu_first || cpu > t.cpu_last || cpu == t.cpu
			 || platform.cpu_busy[cpu] + t.load*1000/cc.effective()
			    >= params.saturated_percent*10)
				continue;
			if (best == MAX_CPUS || platform.cpu_load[cpu] < platform.cpu_load[best])
				best = cpu;
		}
		return best;
	};

	/* up */
	if (saturated || demand*100 > params.up_percent*cap) {

		/*
		 * Up for the chain only: to the partner's CPU if it is on a bigger
		 * class and stays below the overload with the thread, so that
		 * the requests and replies of the two need no other CPU
		 */
		unsigned const p = t.chain_cpu;
		if (!saturated && t.load*100 <= params.up_percent*cap && p < MAX_CPUS
		 && p >= t.cpu_first && p <= t.cpu_last) {
			unsigned const k = platform.class_of(p);
			if (k < platform.num_classes && allowed(k) && capacity(k) > cap
			 && platform.stays_below(p, t.load, params)) {
				result = { .tier = Candidate::UP,
				           .gain = (capacity(k) - cap)*t.busy/1000 + 1, .to = p };
				return result;
			}
		}

		unsigned const k = smallest(cap + 1, ~0u, [&] (unsigned k) {
			return room(k) >= t.load && unsaturated(k) < MAX_CPUS; });

		if (k != none) {
			result = { .tier = Candidate::UP,
			           .gain = (capacity(k) - cap)*t.busy/1000 + 1,
			           .to   = unsaturated(k) };
			return result;
		}
	}

	/* spread an overloaded CPU */
	{
		unsigned const own_load = platform.cpu_load[t.cpu];
		bool const overloaded = platform.overloaded(t.cpu, own_load,
		                                            platform.cpu_busy[t.cpu], params);

		/*
		 * Utilization of a CPU in permille: the larger of its load per
		 * capacity and its busy share (a CPU at a low clock may be busy
		 * with a small clock-independent load)
		 */
		auto util = [&] (unsigned cpu, unsigned load, unsigned busy) {
			unsigned const u = load*1000/capacity(platform.class_of(cpu));
			return u > busy ? u : busy; };

		unsigned const own_util = util(t.cpu, own_load, platform.cpu_busy[t.cpu]);

		/*
		 * Least utilized CPU of class 'k' that stays clearly below. On a
		 * bigger class the thread's share is taken at the maximum clock, as
		 * for a move up.
		 */
		auto target = [&] (unsigned k) {
			unsigned best = MAX_CPUS, best_util = ~0u;
			Core_class const &cc = platform.classes[k];

			for (unsigned cpu = cc.first; cpu <= cc.last && cpu < MAX_CPUS; cpu++) {
				if (cpu < t.cpu_first || cpu > t.cpu_last || cpu == t.cpu
				 || platform.cpu_busy[cpu] >= params.saturated_percent*10)
					continue;

				/* the thread's busy share there, by capacity and clock */
				unsigned const busy = (k == c) ? platform.busy_of(cpu, t.load)
				                               : t.load*1000/cc.effective();
				unsigned const u = util(cpu, platform.cpu_load[cpu] + t.load,
				                        platform.cpu_busy[cpu] + busy);
				if (u + 100 < own_util && u < best_util) {
					best      = cpu;
					best_util = u;
				}
			}
			return best;
		};

		if (overloaded) {
			unsigned to = target(c);

			/* else the smallest bigger allowed class with a target */
			if (to == MAX_CPUS) {
				unsigned bigger = none;
				for (unsigned k = 0; k < platform.num_classes; k++)
					if (allowed(k) && capacity(k) > cap && target(k) < MAX_CPUS
					 && (bigger == none || capacity(k) < capacity(bigger)))
						bigger = k;
				if (bigger != none)
					to = target(bigger);
			}

			if (to < MAX_CPUS) {
				result = { .tier = Candidate::SPREAD, .gain = t.load + 1, .to = to };
				return result;
			}
		}
	}

	/*
	 * Down, not from a saturated CPU: there the thread waited for the CPU
	 * and its load is a lower bound of what it wants
	 */
	bool const cpu_saturated = platform.cpu_busy[t.cpu] >= params.saturated_percent*10;

	if (!(saturated || cpu_saturated || demand*100 > params.up_percent*cap)) {
		/* next smaller allowed class */
		unsigned s = none;
		for (unsigned k = 0; k < platform.num_classes; k++)
			if (allowed(k) && capacity(k) < cap
			 && (s == none || capacity(k) > capacity(s)))
				s = k;

		if (s != none && demand*100 < params.down_percent*capacity(s)) {

			unsigned const k = smallest(0, cap, [&] (unsigned k) {
				return fits(k) && below(k) < MAX_CPUS; });

			if (k != none) {
				result = { .tier = Candidate::DOWN, .gain = cap - capacity(k),
				           .to   = below(k) };
				return result;
			}
		}
	}

	/* within the class, for threads with a noticeable load */
	unsigned const other = least_loaded(c, t.cpu);
	if (other < MAX_CPUS && (t.load > cap/10 || t.busy > 100)) {
		unsigned const own    = platform.cpu_load[t.cpu];
		unsigned const target = platform.cpu_load[other] + t.load + cap/10;
		if (target < own && platform.stays_below(other, t.load, params))
			result = { .tier = Candidate::BALANCE, .gain = own - target, .to = other };
	}

	return result;
}


/**
 * Decide the moves of one period
 *
 * At most 'max_moves' moves, the best first: forced moves, then moves up,
 * within a class, and down. A thread moved stays 'hold_periods' periods.
 * Updates 'cpu_load' of the platform and 'hold', 'moved', 'to' of the
 * threads.
 *
 * Then at most 'max_moves' threads join the CPU of their partner, the
 * thread they hand work to across CPUs most often, if they are the lighter
 * of the two; and at most 'max_moves' light threads join the CPU of their
 * leader, the busiest thread of their component. Each only if its group may
 * use the class and the CPU stays below the limits: the RPCs and signals
 * between the threads then need no other CPU and run by helping. A thread
 * on its partner's CPU, or a light one on its leader's, does not move down
 * or within its class, except for a move down of a chain (mutual
 * partners), decided by the load of the two.
 *
 * A chain's load does not show what it wants if the chain is a closed
 * loop, e.g. a frame that waits for the CPU and the GPU in turn: on a
 * slower core, it renders fewer frames and its load drops with them. So
 * the heavier thread of a chain with a load of at least 'probe_percent'
 * of its class's capacity tries the next bigger class (one probe per
 * period). If the chain's load (work per second, as it is independent of
 * the clock) rose by 'probe_gain_percent' after 'probe_periods', the
 * chain was bound by the CPU and the thread stays, else it goes back and
 * waits 'probe_backoff' periods for the next probe.
 *
 * \return number of moves
 */
unsigned Cpu_placer::Performance::decide(Params const &params, Platform &platform,
                                  Thread *threads, unsigned const count)
{
	for (unsigned i = 0; i < count; i++) {
		Thread &t = threads[i];
		t.moved = false;

		bool const mutual = t.partner < count && t.partner != i
		                 && threads[t.partner].partner == i;
		t.chain_load = mutual ? threads[t.partner].load : 0;
	}

	/* CPU of the leader of 't', after its move of this period */
	auto leader_cpu = [&] (Thread const &t, unsigned &cpu) {
		if (t.leader >= count || &threads[t.leader] == &t)
			return false;
		Thread const &l = threads[t.leader];
		cpu = l.moved ? l.to : l.cpu;
		return true;
	};

	/* CPU of the partner of 't', after its move of this period */
	auto partner_cpu = [&] (Thread const &t, unsigned &cpu) {
		if (t.partner >= count || &threads[t.partner] == &t)
			return false;
		Thread const &p = threads[t.partner];
		cpu = p.moved ? p.to : p.cpu;
		return true;
	};

	auto with_leader = [&] (Thread const &t) {
		unsigned cpu = 0;
		return (leader_cpu(t, cpu) && cpu == t.cpu && light(platform, t))
		    || (partner_cpu(t, cpu) && cpu == t.cpu);
	};

	auto may_join = [&] (Thread const &t, unsigned to) {
		unsigned const k = platform.class_of(to);
		return to >= t.cpu_first && to <= t.cpu_last && k < platform.num_classes
		    && (t.allowed_classes & (1u << k)) && platform.stays_below(to, t.load, params);
	};

	auto move = [&] (Thread &t, unsigned to) {

		unsigned &from = platform.cpu_load[t.cpu];
		from -= (from < t.load) ? from : t.load;
		platform.cpu_load[to] += t.load;

		unsigned &from_busy = platform.cpu_busy[t.cpu];
		from_busy -= (from_busy < t.busy) ? from_busy : t.busy;
		platform.cpu_busy[to] += platform.busy_of(to, t.load);

		t.moved = true;
		t.to    = to;
		t.hold  = params.hold_periods + 1; /* counted down below */
	};

	unsigned moves = 0;

	/* results of the probes, see above */
	for (unsigned i = 0; i < count; i++) {

		Thread &t = threads[i];
		if (!t.probe.left || --t.probe.left)
			continue;

		unsigned const demand = t.load + t.chain_load;
		if (demand*100 >= t.probe.base*(100 + params.probe_gain_percent))
			continue;

		t.probe.backoff = params.probe_backoff;
		if (t.probe.from != t.cpu && may_join(t, t.probe.from)) {
			move(t, t.probe.from);
			moves++;
		}
	}
	unsigned const probe_results = moves;

	for (; moves < probe_results + params.max_moves; moves++) {

		Candidate best   { };
		unsigned  chosen = count;

		for (unsigned i = 0; i < count; i++) {

			if (threads[i].hold || threads[i].moved)
				continue;

			unsigned cpu = MAX_CPUS;
			threads[i].chain_cpu = (threads[i].chain_load && partner_cpu(threads[i], cpu))
			                     ? cpu : unsigned(MAX_CPUS);

			Candidate const c = candidate(params, platform, threads[i]);
			if (c.tier == Candidate::NONE || !c.better_than(best))
				continue;

			/*
			 * A chain moves down by its own load: its two threads on one
			 * CPU would else hold each other there
			 */
			bool const chain_down = c.tier == Candidate::DOWN && threads[i].chain_load;
			if (c.tier <= Candidate::BALANCE && with_leader(threads[i]) && !chain_down)
				continue;

			best   = c;
			chosen = i;
		}

		if (chosen == count)
			break;

		move(threads[chosen], best.to);
	}

	/* one probe per period, see above */
	for (unsigned i = 0; i < count; i++) {

		Thread &t = threads[i];
		if (t.hold || t.moved || t.probe.left || t.probe.backoff || !t.chain_load)
			continue;

		/* the heavier one probes, of equal ones the first */
		Thread const &p = threads[t.partner];
		if (t.load < p.load || (t.load == p.load && t.partner < i))
			continue;

		unsigned const c = platform.class_of(t.cpu);
		if (c >= platform.num_classes)
			continue;

		unsigned const cap    = platform.capacity(c);
		unsigned const demand = t.load + t.chain_load;
		if (demand*100 < params.probe_percent*cap)
			continue;

		/* smallest bigger class the thread may use */
		unsigned k = platform.num_classes;
		for (unsigned j = 0; j < platform.num_classes; j++)
			if ((t.allowed_classes & (1u << j)) && platform.capacity(j) > cap
			 && (k == platform.num_classes || platform.capacity(j) < platform.capacity(k)))
				k = j;
		if (k == platform.num_classes)
			continue;

		/* its least-loaded CPU that the thread's load does not saturate */
		Core_class const &cc = platform.classes[k];
		unsigned to = MAX_CPUS;
		for (unsigned cpu = cc.first; cpu <= cc.last && cpu < MAX_CPUS; cpu++) {
			if (cpu < t.cpu_first || cpu > t.cpu_last
			 || platform.cpu_busy[cpu] + t.load*1000/cc.effective()
			    >= params.saturated_percent*10)
				continue;
			if (to == MAX_CPUS || platform.cpu_load[cpu] < platform.cpu_load[to])
				to = cpu;
		}
		if (to == MAX_CPUS)
			continue;

		t.probe = { .left = params.probe_periods, .base = demand,
		            .from = t.cpu, .backoff = 0 };
		move(t, to);
		moves++;
		break;
	}

	for (unsigned i = 0, joins = 0; i < count && joins < params.max_moves; i++) {

		Thread &t  = threads[i];
		unsigned to = 0;

		if (t.hold || t.moved || !partner_cpu(t, to) || to == t.cpu)
			continue;

		/* the lighter one moves, of equal ones the first */
		Thread const &p = threads[t.partner];
		if (t.load > p.load || (t.load == p.load && t.partner < i))
			continue;

		if (!may_join(t, to))
			continue;

		move(t, to);
		moves++;
		joins++;
	}

	for (unsigned i = 0, follows = 0; i < count && follows < params.max_moves; i++) {

		Thread &t  = threads[i];
		unsigned to = 0;

		if (t.hold || t.moved || !leader_cpu(t, to) || to == t.cpu || !light(platform, t))
			continue;

		if (!may_join(t, to))
			continue;

		move(t, to);
		moves++;
		follows++;
	}

	for (unsigned i = 0; i < count; i++) {
		if (threads[i].hold)
			threads[i].hold--;
		if (threads[i].probe.backoff)
			threads[i].probe.backoff--;
	}

	return moves;
}

/**
 * Load estimate of a thread for the next period
 *
 * It rises to a higher measured load at once and decays by a quarter of
 * the difference per period, but not after a period in which the
 * thread's CPU was saturated: there the thread waited for the CPU, and
 * its measured load is a lower bound of what it wants.
 *
 * \param previous   estimate of the last period
 * \param measured   clock-independent load measured now
 * \param saturated  the thread's CPU was saturated in the period
 */
unsigned Cpu_placer::Performance::estimate(unsigned const previous,
                                           unsigned const measured,
                                           bool     const saturated)
{
	if (measured >= previous)
		return measured;

	if (saturated)
		return previous;

	return previous - (previous - measured + 3)/4;
}

#endif /* _PERFORMANCE_H_ */
