/*
 * \brief  Test of the decisions of cpu_placer's policy "performance"
 * \author Ivan Loskutov
 * \date   2026-10-17
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/component.h>
#include <base/log.h>

/* cpu_placer includes */
#include <performance.h>
#include <classes.h>
#include <handoffs.h>

using Genode::log;
using Genode::error;
using namespace Cpu_placer::Performance;


enum { LITTLE = 1u << 0, MID = 1u << 1, BIG = 1u << 2, ALL = ~0u };

static unsigned failed = 0;


static void check(bool ok, char const *name)
{
	if (ok)
		log("[ok] ", name);
	else {
		error("[failed] ", name);
		failed++;
	}
}


/**
 * Two classes: little 0-1 (capacity 400), big 2-3 (capacity 1024)
 */
static Platform two_classes()
{
	Platform p { };
	p.num_classes = 2;
	p.classes[0]  = { 400, 0, 1, 0 };
	p.classes[1]  = { 1024, 2, 3, 0 };
	return p;
}


/**
 * Pixel-like: little 0-3 (400), mid 4-5 (770), big 6-7 (1024)
 */
static Platform three_classes()
{
	Platform p { };
	p.num_classes = 3;
	p.classes[0]  = { 400, 0, 3, 0 };
	p.classes[1]  = { 770, 4, 5, 0 };
	p.classes[2]  = { 1024, 6, 7, 0 };
	return p;
}


static Thread thread(unsigned cpu, unsigned load, unsigned busy,
                     unsigned allowed = ALL, unsigned last_cpu = 7)
{
	return Thread { .cpu = cpu, .load = load, .busy = busy,
	                .allowed_classes = allowed, .cpu_first = 0,
	                .cpu_last = last_cpu, .hold = 0, .moved = false, .to = 0 };
}


/* place the loads of the threads on their CPUs */
static void place(Platform &p, Thread const *t, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		p.cpu_load[t[i].cpu] += t[i].load;
}


static void busy_little_rises_to_big()
{
	Params   params { };
	Platform p = two_classes();
	Thread   t[] { thread(0, 400, 1000, ALL, 3) };
	place(p, t, 1);

	decide(params, p, t, 1);
	check(t[0].moved && (t[0].to == 2 || t[0].to == 3),
	      "busy thread on little rises to big");
}


static void light_big_sinks_to_little()
{
	Params   params { };
	Platform p = two_classes();
	Thread   t[] { thread(2, 50, 49, ALL, 3) };
	place(p, t, 1);

	decide(params, p, t, 1);
	check(t[0].moved && t[0].to <= 1, "light thread on big sinks to little");
}


static void background_stays_little()
{
	Params   params { };
	Platform p = two_classes();
	Thread   t[] { thread(0, 400, 1000, LITTLE, 3) };
	place(p, t, 1);

	bool moved = false;
	for (unsigned period = 0; period < 10; period++) {
		decide(params, p, t, 1);
		moved |= t[0].moved;
	}
	check(!moved, "background thread never leaves little");

	/* a background thread found on big goes to little */
	Platform q = two_classes();
	Thread   u[] { thread(3, 100, 100, LITTLE, 3) };
	place(q, u, 1);
	decide(params, q, u, 1);
	check(u[0].moved && u[0].to <= 1, "background thread on big goes to little");
}


static void saturated_at_low_clock_rises()
{
	/* 100 % busy on little at half the clock: load 200 of 400 */
	Params   params { };
	Platform p = two_classes();
	Thread   t[] { thread(1, 200, 1000, ALL, 3) };
	place(p, t, 1);

	decide(params, p, t, 1);
	check(t[0].moved && (t[0].to == 2 || t[0].to == 3),
	      "saturated thread on little at half clock rises");
}


static void threshold_does_not_ping_pong()
{
	Params params { };

	/* at the up threshold of mid (616 of 770), +-2 % */
	{
		Platform p = three_classes();
		Thread   t[] { thread(4, 631, 819) };

		unsigned moves = 0, last_move = 0;
		bool     too_early = false;

		for (unsigned period = 1; period <= 12; period++) {

			unsigned const load = (period % 2) ? 631 : 600;
			t[0].load = load;
			t[0].busy = load * 1000 / p.classes[p.class_of(t[0].cpu)].capacity;

			for (unsigned &l : p.cpu_load) l = 0;
			place(p, t, 1);

			decide(params, p, t, 1);
			if (t[0].moved) {
				if (moves && period - last_move <= params.hold_periods)
					too_early = true;
				moves++;
				last_move = period;
				t[0].cpu  = t[0].to;
			}
		}
		check(moves <= 1 && !too_early, "thread at the threshold +-2 % moves at most once");
	}

	/* load jumping between above up and below down every period */
	{
		Platform p = two_classes();
		Thread   t[] { thread(0, 330, 825, ALL, 3) };

		unsigned last_move = 0, moves = 0;
		bool     too_early = false;

		for (unsigned period = 1; period <= 12; period++) {

			unsigned const load = (period % 2) ? 330 : 110;
			unsigned const cap  = p.classes[p.class_of(t[0].cpu)].capacity;
			t[0].load = load;
			t[0].busy = load * 1000 / cap;

			for (unsigned &l : p.cpu_load) l = 0;
			place(p, t, 1);

			decide(params, p, t, 1);
			if (t[0].moved) {
				if (moves && period - last_move <= params.hold_periods)
					too_early = true;
				moves++;
				last_move = period;
				t[0].cpu  = t[0].to;
			}
		}
		check(moves >= 2 && !too_early,
		      "a moved thread stays hold_periods periods");
	}
}


static void clock_change_does_not_move()
{
	Params params { };

	/*
	 * Thread on mid (capacity 770) with a clock-independent load of 300:
	 * 39 % busy at full clock, 78 % at half clock - not saturated either way
	 */
	Platform p = three_classes();
	Thread   t[] { thread(4, 300, 390) };
	place(p, t, 1);

	decide(params, p, t, 1);
	bool const before = t[0].moved;

	/* clock of mid halves: busy doubles, the clock-independent load stays */
	t[0].busy = 780;
	decide(params, p, t, 1);

	check(!before && !t[0].moved, "clock change alone does not move a thread");
}


static void max_moves_per_period()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(0, 400, 1000), thread(1, 400, 1000),
	               thread(2, 400, 1000), thread(3, 400, 1000),
	               thread(3, 200,  500) };
	place(p, t, 5);

	unsigned const moves = decide(params, p, t, 5);

	unsigned moved = 0;
	for (Thread const &x : t)
		if (x.moved) moved++;

	check(moves == params.max_moves && moved == params.max_moves,
	      "with 5 busy threads only max_moves move per period");
}


static void balance_within_class()
{
	Params   params { };
	Platform p = two_classes();
	Thread   t[] { thread(2, 512, 500, ALL, 3), thread(2, 512, 500, ALL, 3) };
	place(p, t, 2);

	decide(params, p, t, 2);
	check((t[0].moved != t[1].moved) && ((t[0].moved ? t[0].to : t[1].to) == 3),
	      "two threads sharing a big CPU: one moves to the idle big CPU");
}


static void cpu_range_respected()
{
	Params   params { };
	Platform p = three_classes();

	/* may use CPUs 0-4 only: rises to mid CPU 4, never to big */
	Thread t[] { thread(0, 400, 1000, ALL, 4) };
	place(p, t, 1);

	decide(params, p, t, 1);
	check(t[0].moved && t[0].to == 4, "thread stays within its CPUs");
}


/**
 * Little only: CPUs 0-1 (capacity 400)
 */
static Platform little_only()
{
	Platform p { };
	p.num_classes = 1;
	p.classes[0]  = { 400, 0, 1, 0 };
	return p;
}


static void saturated_cpu_spreads()
{
	/*
	 * Ten threads on CPU 0 of the little-only platform at half clock, each
	 * wants 25 % of a CPU: CPU 0 is saturated, CPU 1 idle. Each period the
	 * busy shares and loads are measured anew.
	 */
	Params   params { };
	Platform p { };
	Thread   t[10] { };
	for (Thread &x : t)
		x = thread(0, 0, 0, ALL, 1);

	unsigned moved = 0, first_to = ~0u;
	for (unsigned period = 0; period < 8; period++) {

		p = little_only();
		p.clock[0] = p.clock[1] = 500;
		unsigned count[2] { };
		for (Thread const &x : t) count[x.cpu]++;
		for (unsigned cpu = 0; cpu < 2; cpu++) {
			unsigned const want = 250*count[cpu];
			p.cpu_busy[cpu] = want < 1000 ? want : 1000;
		}
		for (Thread &x : t) {
			x.busy = p.cpu_busy[x.cpu]/count[x.cpu];
			x.load = x.busy*400/1000/2;
			p.cpu_load[x.cpu] += x.load;
		}

		decide(params, p, t, 10);
		for (Thread &x : t)
			if (x.moved) {
				if (first_to == ~0u) first_to = x.to;
				moved++;
				x.cpu = x.to;
			}
	}

	unsigned on_cpu1 = 0;
	for (Thread const &x : t) if (x.cpu == 1) on_cpu1++;

	check(moved >= 2 && first_to == 1 && on_cpu1 >= 3 && on_cpu1 <= 6,
	      "saturated CPU with small threads spreads to the idle CPU of its class");
}


static void spread_to_bigger_class()
{
	/* both little CPUs saturated, the big ones idle */
	Params   params { };
	Platform p = two_classes();
	Thread   t[] { thread(0, 20, 300, ALL, 3), thread(0, 20, 300, ALL, 3),
	               thread(1, 20, 300, ALL, 3), thread(1, 20, 300, ALL, 3) };
	place(p, t, 4);
	p.cpu_busy[0] = p.cpu_busy[1] = 1000;

	/* busy 300 with a load of 20 of 400: the clock is at 1/6 */
	p.clock[0] = p.clock[1] = 167;

	decide(params, p, t, 4);

	bool ok = true;
	unsigned moved = 0;
	for (Thread const &x : t)
		if (x.moved) { moved++; ok &= (x.to >= 2); }
	check(moved > 0 && ok, "saturated little CPUs spread to the idle big class");

	/*
	 * All little CPUs at full clock saturated by two threads of 50 % each,
	 * mid and big idle and clocked down by the governor
	 */
	Platform q = three_classes();
	q.classes[0].capacity = 367;
	q.classes[1].capacity = 846;
	q.clock[4] = q.clock[5] = 170;
	q.clock[6] = q.clock[7] = 175;
	Thread u[8] { };
	for (unsigned i = 0; i < 8; i++)
		u[i] = thread(i/2, 183, 500);
	place(q, u, 8);
	for (unsigned cpu = 0; cpu < 4; cpu++) q.cpu_busy[cpu] = 1000;

	decide(params, q, u, 8);

	ok = true; moved = 0;
	for (Thread const &x : u)
		if (x.moved) { moved++; ok &= (x.to >= 4); }
	check(moved > 0 && ok, "saturated little CPUs spread to the idle, clocked-down mid class");
}


static void equal_cpus_do_not_spread()
{
	Params params { };

	/* both CPUs saturated */
	{
		Platform p = little_only();
		Thread   t[] { thread(0, 20, 300, ALL, 1), thread(0, 20, 300, ALL, 1),
		               thread(1, 20, 300, ALL, 1), thread(1, 20, 300, ALL, 1) };
		place(p, t, 4);
		p.cpu_busy[0] = p.cpu_busy[1] = 1000;

		check(decide(params, p, t, 4) == 0, "two saturated CPUs: no move");
	}

	/* both CPUs at 60 % */
	{
		Platform p = little_only();
		Thread   t[] { thread(0, 40, 300, ALL, 1), thread(0, 40, 300, ALL, 1),
		               thread(1, 40, 300, ALL, 1), thread(1, 40, 300, ALL, 1) };
		place(p, t, 4);
		p.cpu_busy[0] = p.cpu_busy[1] = 600;

		check(decide(params, p, t, 4) == 0, "two equally loaded CPUs: no move");
	}
}


/**
 * Pixel-like system measured anew each period
 *
 * Each thread wants a clock-independent load ('want', capacity units); a
 * CPU whose demand exceeds its capacity at the current clock shares it in
 * proportion. Pinned load is not in the thread list.
 */
struct Remeasured
{
	enum { CPUS = 8, MAX_THREADS = 32 };

	Params   params { };
	Platform platform { };

	unsigned clock [CPUS] { 1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000 };
	unsigned pinned[CPUS] { };

	/* highest clock allowed per CPU (thermal cap), 0 for the maximum */
	unsigned ceiling[CPUS] { };

	unsigned count = 0;
	Thread   threads[MAX_THREADS] { };
	unsigned want   [MAX_THREADS] { };

	bool moved_to_cpu0 = false;

	/* deterministic noise of each thread's demand per period, permille */
	unsigned noise = 0;
	unsigned seed  = 1;

	unsigned _random()
	{
		seed = seed*1103515245u + 12345u;
		return (seed >> 16) & 0x7fff;
	}

	/* CPUs a thread left during the last periods, and returns to them */
	bool     track   = false;
	unsigned left[MAX_THREADS] { };  /* bit mask of CPUs */
	unsigned returns = 0;

	void add(unsigned cpu, unsigned w)
	{
		if (count == MAX_THREADS) return;
		threads[count] = thread(cpu, 0, 0);
		want[count++]  = w;
	}

	/* one period: measure, decide, apply; returns the moves */
	unsigned period()
	{
		/* the measured capacities of the Pixel 7 */
		platform = three_classes();
		platform.classes[0].capacity = 367;
		platform.classes[1].capacity = 846;
		for (unsigned k = 0; k < platform.num_classes; k++)
			platform.classes[k].ceiling = ceiling[platform.classes[k].first];

		unsigned demand[CPUS] { }, effective[CPUS] { };
		for (unsigned c = 0; c < CPUS; c++) {
			platform.clock[c] = clock[c];
			effective[c] = platform.classes[platform.class_of(c)].capacity*clock[c]/1000;
			demand[c]    = pinned[c];
		}
		unsigned wanted[MAX_THREADS] { };
		for (unsigned i = 0; i < count; i++) {
			wanted[i] = want[i];
			if (noise)
				wanted[i] = want[i]*(1000 - noise + _random() % (2*noise + 1))/1000;
			demand[threads[i].cpu] += wanted[i];
		}

		for (unsigned i = 0; i < count; i++) {
			unsigned const c = threads[i].cpu;
			unsigned load = wanted[i];
			if (demand[c] > effective[c])
				load = load*effective[c]/demand[c];
			threads[i].load = load;
			threads[i].busy = load*1000/effective[c];
		}
		for (unsigned c = 0; c < CPUS; c++) {
			unsigned const used = demand[c] < effective[c] ? demand[c] : effective[c];
			platform.cpu_load[c] = used;
			platform.cpu_busy[c] = used*1000/effective[c];
		}

		unsigned const moves = decide(params, platform, threads, count);

		for (unsigned i = 0; i < count; i++)
			if (threads[i].moved) {
				if (threads[i].to == 0) moved_to_cpu0 = true;
				if (track) {
					if (left[i] & (1u << threads[i].to)) returns++;
					left[i] |= 1u << threads[i].cpu;
				}
				threads[i].cpu = threads[i].to;
			}

		return moves;
	}

	/* run 'periods', return the moves of the last 'tail' periods */
	unsigned run(unsigned periods, unsigned tail, unsigned &total)
	{
		unsigned late = 0;
		total = 0;
		for (unsigned p = 0; p < periods; p++) {
			track = (p >= periods - tail);
			unsigned const m = period();
			total += m;
			if (p >= periods - tail) late += m;
		}
		return late;
	}

	unsigned on_cpu(unsigned cpu) const
	{
		unsigned n = 0;
		for (unsigned i = 0; i < count; i++)
			if (threads[i].cpu == cpu) n++;
		return n;
	}
};


static void remeasured_settles()
{
	/* little CPUs at about 82 % (4 x 75 of 367) with small threads */
	{
		Remeasured sim { };
		for (unsigned c = 0; c < 4; c++)
			for (unsigned i = 0; i < 4; i++)
				sim.add(c, 75);

		unsigned total = 0;
		unsigned const late = sim.run(40, 20, total);
		log("  little at 82 %: ", total, " moves, ", late, " in the last 20 periods");
		check(late == 0 && total <= 16, "little class at 82 % with small threads settles");
	}

	/* the same at a low little clock (574 of 1803 MHz): saturated */
	{
		Remeasured sim { };
		for (unsigned c = 0; c < 4; c++) sim.clock[c] = 318;
		for (unsigned c = 0; c < 4; c++)
			for (unsigned i = 0; i < 4; i++)
				sim.add(c, 30);

		unsigned total = 0;
		unsigned const late = sim.run(60, 30, total);
		log("  little at low clock: ", total, " moves, ", late, " in the last 30 periods");
		check(late == 0, "saturated little class at a low clock settles");
	}

	/* overloaded little CPUs spread to bigger classes, then rest */
	{
		Remeasured sim { };
		for (unsigned c = 0; c < 4; c++)
			for (unsigned i = 0; i < 5; i++)
				sim.add(c, 80);

		unsigned total = 0;
		unsigned const late = sim.run(60, 20, total);
		unsigned bigger = 0;
		for (unsigned c = 4; c < 8; c++) bigger += sim.on_cpu(c);
		log("  spread to bigger classes: ", total, " moves, ", late,
		    " in the last 20 periods, ", bigger, " threads on mid/big");
		check(bigger > 0 && late == 0, "spread to bigger classes, then no more moves");
	}
}


static void noisy_remeasured_settles()
{
	/* 3 % noise on each thread's demand, the cases of 'remeasured_settles' */
	struct Case { char const *name; unsigned little_clock, threads, want; };
	Case const cases[] {
		{ "little at 82 %",      1000, 4, 75 },
		{ "little at low clock",  318, 4, 30 },
		{ "spread to bigger",    1000, 5, 80 } };

	for (Case const &c : cases) {
		Remeasured sim { };
		sim.noise = 30;
		sim.seed  = 2964;
		for (unsigned cpu = 0; cpu < 4; cpu++) sim.clock[cpu] = c.little_clock;
		for (unsigned cpu = 0; cpu < 4; cpu++)
			for (unsigned i = 0; i < c.threads; i++)
				sim.add(cpu, c.want);

		unsigned total = 0;
		unsigned const late = sim.run(100, 50, total);
		log("  noisy ", c.name, ": ", total, " moves, ", late,
		    " in the last 50 periods, ", sim.returns, " returns");
		check(late <= 2 && sim.returns == 0,
		      "with 3 % noise the system settles, no thread returns");
	}
}


static void no_up_onto_saturated_cpu()
{
	/*
	 * X1 cores thermally capped at 574 MHz and saturated, a thread of 800
	 * on mid: moving up would not give it more, its load would collapse
	 * there, and down would bring it back
	 */
	Remeasured sim { };
	sim.clock[6] = sim.clock[7] = 318;
	sim.add(4, 800);
	sim.add(6, 950);
	sim.add(7, 950);

	unsigned total = 0;
	sim.run(30, 30, total);
	check(total == 0, "no move up onto a saturated, clocked-down CPU");
}


static void up_onto_idle_clocked_down_cpu()
{
	/*
	 * Browser thread at 99 % on little at 1803 MHz, mid and big idle and
	 * clocked down by the governor (400 of 2348, 500 of 2850 MHz): it rises
	 * (smartphone image 2026-10-22)
	 */
	Params   params { };
	Platform p = three_classes();
	p.classes[0].capacity = 367;
	p.classes[1].capacity = 846;
	p.clock[4] = p.clock[5] = 170;
	p.clock[6] = p.clock[7] = 175;
	Thread   t[] { thread(1, 364, 993) };
	place(p, t, 1);
	p.cpu_busy[1] = 993;

	decide(params, p, t, 1);
	check(t[0].moved && t[0].to >= 4, "saturated thread rises onto an idle, clocked-down CPU");
}


static void capped_big_class_drains()
{
	/*
	 * Both X1 cores thermally capped (175 permille of their clock) and
	 * saturated by eight small threads each, little and mid idle: the
	 * small threads go down, and the system settles. The cap is known as
	 * the ceiling: the X1 class is then smaller than mid.
	 */
	Remeasured sim { };
	sim.clock[6]   = sim.clock[7]   = 175;
	sim.ceiling[6] = sim.ceiling[7] = 175;
	for (unsigned cpu = 6; cpu <= 7; cpu++)
		for (unsigned i = 0; i < 8; i++)
			sim.add(cpu, 50);

	unsigned total = 0;
	unsigned const late = sim.run(100, 30, total);
	unsigned smaller = 0;
	for (unsigned cpu = 0; cpu < 6; cpu++) smaller += sim.on_cpu(cpu);
	log("  capped big class: ", total, " moves, ", late, " in the last 30 periods, ",
	    smaller, " threads on little/mid");
	check(smaller > 0 && late == 0 && sim.returns == 0,
	      "saturated, capped big class drains to the idle classes and settles");
}


static void collapsed_load_does_not_cycle()
{
	/*
	 * Mid and big at 318 permille, pinned load on CPU 0, two threads that
	 * saturate a mid CPU: moving both up onto one X1 would collapse their
	 * loads, down and up would follow (seed 1010 of the review)
	 */
	Remeasured sim { };
	for (unsigned cpu = 4; cpu < 8; cpu++) sim.clock[cpu] = 318;
	sim.pinned[0] = 230;
	sim.add(4, 986);
	sim.add(3, 18);
	sim.add(7, 754);
	sim.add(5, 575);

	unsigned total = 0;
	unsigned const late = sim.run(150, 50, total);
	log("  collapsed loads: ", total, " moves, ", late, " in the last 50 periods");
	check(late == 0 && sim.returns == 0, "threads with collapsed loads do not cycle");
}


static void pinned_load_does_not_ping_pong()
{
	/* CPU 0 saturated by pinned load plus six small threads */
	Remeasured sim { };
	sim.pinned[0] = 367;
	for (unsigned i = 0; i < 6; i++)
		sim.add(0, 10);

	unsigned total = 0;
	unsigned const late = sim.run(40, 20, total);
	check(sim.on_cpu(0) == 0 && !sim.moved_to_cpu0 && late == 0,
	      "CPU saturated by pinned load: small threads leave and never return");
}


static void balance_at_low_clock()
{
	/* two fully busy threads share a little CPU at 574 of 1803 MHz */
	Params   params { };
	Platform p = little_only();
	p.clock[0] = p.clock[1] = 290;
	Thread   t[] { thread(0, 58, 500, ALL, 1), thread(0, 58, 500, ALL, 1) };
	place(p, t, 2);

	decide(params, p, t, 2);
	check(t[0].moved != t[1].moved, "two threads sharing a slow little CPU: one moves");

	/* three threads of 30 % each, CPU at 90 %: load 35 each, below cap/10 */
	Platform q = little_only();
	q.clock[0] = q.clock[1] = 290;
	Thread   u[] { thread(0, 35, 300, ALL, 1), thread(0, 35, 300, ALL, 1),
	               thread(0, 35, 300, ALL, 1) };
	place(q, u, 3);
	q.cpu_busy[0] = 900;

	check(decide(params, q, u, 3) >= 1, "threads of 30 % on a slow CPU at 90 %: one moves");
}


/**
 * Clock-independent load of 'Classes': busy x khz/max_khz x capacity
 */
static void classes_load_is_clock_independent()
{
	static char const config[] =
		"config\n"
		"+ class | name: little | cpus: 0-1 | capacity: 400  | max_khz: 2000000\n"
		"+ class | name: big    | cpus: 2-3 | capacity: 1024 | max_khz: 3000000\n"
		"-\n";

	static char const full[] =
		"cpufreq\n"
		"+ cpu | xpos: 0 | khz: 2000000\n"
		"+ cpu | xpos: 2 | khz: 3000000\n"
		"-\n";

	static char const half[] =
		"cpufreq\n"
		"+ cpu | xpos: 0 | khz: 1000000\n"
		"+ cpu | xpos: 2 | khz: 1500000\n"
		"-\n";

	Cpu_placer::Classes classes { };
	classes.apply(Genode::Node(Genode::Const_byte_range_ptr(config, sizeof(config) - 1)), 4);

	/* without clock values the clock factor is 1 */
	unsigned const no_clock = classes.load(0, 500);

	classes.update_clocks(Genode::Node(Genode::Const_byte_range_ptr(full, sizeof(full) - 1)));
	unsigned const little_full = classes.load(0, 500);
	unsigned const big_full    = classes.load(2, 500);

	classes.update_clocks(Genode::Node(Genode::Const_byte_range_ptr(half, sizeof(half) - 1)));
	unsigned const little_half = classes.load(0, 1000);
	unsigned const big_half    = classes.load(2, 1000);

	log("  Classes::load: little ", no_clock, " ", little_full, " ", little_half,
	    ", big ", big_full, " ", big_half, ", clock of CPU 0 ", classes.clock_permille(0));

	check(no_clock == 200 && little_full == 200 && little_half == 200
	   && big_full == 512 && big_half == 512 && classes.clock_permille(0) == 500,
	      "half clock with double busy share gives the same load");
}


/**
 * Load estimate: up at once, a quarter of the difference down per period,
 * no decay after a period on a saturated CPU
 */
static void estimate_rises_at_once_and_decays()
{
	unsigned e = estimate(100, 400, false);
	bool const up = (e == 400);

	e = estimate(e, 0, false);
	bool const quarter = (e == 300);

	bool const latched = (estimate(300, 100, true) == 300);

	unsigned periods = 0;
	for (e = 400; e > 0 && periods < 100; periods++)
		e = estimate(e, 0, false);

	log("  estimate: up ", up, ", quarter ", quarter, ", latched ", latched,
	    ", 400 -> 0 in ", periods, " periods");

	check(up && quarter && latched && e == 0 && periods <= 25,
	      "estimate rises at once, decays by a quarter, not on a saturated CPU");
}


/**
 * A thread on a saturated CPU does not move down, although its measured
 * load would fit a smaller class
 */
static void no_down_from_saturated_cpu()
{
	Params const params { };
	Platform p = three_classes();

	/* thread with load 200 on big CPU 6, which others saturate */
	Thread t[1] = { thread(6, 200, 300) };
	place(p, t, 1);
	p.cpu_load[6] += 700;
	p.cpu_busy[6]  = 1000;

	decide(params, p, t, 1);
	check(!t[0].moved || t[0].to >= 6,
	      "thread on a saturated CPU does not move to a smaller class");
}


/**
 * A thermal cap makes a class smaller: a thread that saturates little goes
 * to mid, not to a big class capped below mid
 */
static void capped_class_is_smaller()
{
	Params const params { };
	Platform p = three_classes();
	p.classes[2].ceiling = 300;  /* big at 30 %: 307 < mid 770 */

	Thread t[1] = { thread(0, 380, 1000) };
	place(p, t, 1);
	p.cpu_busy[0] = 1000;

	decide(params, p, t, 1);
	log("  capped big: moved ", t[0].moved, " to CPU ", t[0].to);
	check(t[0].moved && t[0].to >= 4 && t[0].to <= 5,
	      "saturated little thread goes to mid, not to the capped big class");
}


/*
 * A driver's entrypoint on a mid CPU, its light worker thread on little
 * CPU 0 (exynos_fb, panthor_gpu on the phone 2026-12-08): the worker joins
 * the entrypoint once and stays there over periods
 */
static void light_thread_follows_leader()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 300, 500), thread(0, 20, 50) };
	t[1].leader = 0;

	unsigned moves = 0;
	for (unsigned period = 0; period < 20; period++) {
		for (unsigned cpu = 0; cpu < MAX_CPUS; cpu++)
			p.cpu_load[cpu] = p.cpu_busy[cpu] = 0;
		place(p, t, 2);
		p.cpu_busy[4] = 550;

		decide(params, p, t, 2);
		for (Thread &x : t)
			if (x.moved) { x.cpu = x.to; if (&x == &t[1]) moves++; }
	}
	check(t[1].cpu == 4 && moves == 1, "light thread joins its leader's CPU and stays");
}


static void follower_keeps_its_classes()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 300, 500), thread(0, 20, 50, LITTLE) };
	t[1].leader = 0;
	place(p, t, 2);

	decide(params, p, t, 2);
	check(!t[1].moved, "light thread does not follow onto a class it may not use");
}


static void busy_thread_does_not_follow()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 300, 500), thread(1, 30, 150) };
	t[1].leader = 0;
	place(p, t, 2);

	decide(params, p, t, 2);
	check(!t[1].moved, "thread with a noticeable load does not follow");
}


static void no_follow_onto_full_cpu()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 740, 960), thread(0, 20, 50) };
	t[1].leader = 0;
	place(p, t, 2);
	p.cpu_busy[4] = 960;

	decide(params, p, t, 2);
	check(!t[1].moved || t[1].to != 4, "light thread does not follow onto a full CPU");
}


/*
 * Context switches of three CPUs, window 20 ticks: A on CPU 0 calls B on
 * CPU 1 and B replies (two handoffs), C hands to D on its own CPU 2
 * (local), E blocks and F comes in too late, G comes in after the idle
 * thread only
 */
static void handoffs_across_cpus()
{
	using namespace Cpu_placer;
	using Genode::Cpu_control::Sched_trace::BLOCKED;
	using Genode::Cpu_control::Sched_trace::PREEMPTED;

	enum : Genode::uint16_t { IDLE = 0, A = 1, B = 2, C = 3, D = 4, E = 5, F = 6, G = 7 };

	Sched_record const cpu0[] {
		{ 1000, A, IDLE, BLOCKED, 0, 0 },     /* A calls */
		{ 2003, IDLE, A, PREEMPTED, 0, 0 },   /* A gets the reply */
		{ 4000, E, IDLE, BLOCKED, 0, 0 } };
	Sched_record const cpu1[] {
		{ 1005, IDLE, B, PREEMPTED, 0, 0 },   /* B serves */
		{ 2000, B, IDLE, BLOCKED, 0, 0 },     /* B replies */
		{ 4100, IDLE, F, PREEMPTED, 0, 0 } }; /* too late */
	Sched_record const cpu2[] {
		{ 3000, C, D, BLOCKED, 0, 0 },        /* local */
		{ 5000, IDLE, G, PREEMPTED, 0, 0 } };

	Sched_record const *records[] { cpu0, cpu1, cpu2 };
	unsigned const      counts [] { 3, 3, 2 };

	Handoff_counts   pairs { };
	Handoff_detector detector { 20 };
	for_each_merged(records, counts, 3, [&] (unsigned cpu, Sched_record const &r) {
		detector.record(cpu, r, pairs); });

	check(pairs.count(A, B) == 2 && pairs.count(C, D) == 0 && pairs.count(E, F) == 0
	      && pairs.num == 1, "handoffs across CPUs counted, local and late ones not");
}


static void frequent_pair_kept()
{
	using namespace Cpu_placer;

	Handoff_counts pairs { };
	for (unsigned i = 0; i < 1000; i++) {
		pairs.add(Genode::uint16_t(100 + i), Genode::uint16_t(2000 + i));  /* once each */
		if (i % 4 == 0)
			pairs.add(7, 3);
	}
	check(pairs.count(3, 7) >= 250 && pairs.num == Handoff_counts::MAX_PAIRS,
	      "the frequent pair survives many rare ones");
}


/*
 * The VMM's GPU thread on a mid CPU, the GPU driver's entrypoint, its
 * partner, on little (phone 2026-12-08): the lighter entrypoint joins and
 * stays over periods
 */
static void partner_joins_and_stays()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 300, 400), thread(2, 90, 240) };
	t[0].partner = 1;
	t[1].partner = 0;

	unsigned moves = 0;
	for (unsigned period = 0; period < 20; period++) {
		for (unsigned cpu = 0; cpu < MAX_CPUS; cpu++)
			p.cpu_load[cpu] = p.cpu_busy[cpu] = 0;
		place(p, t, 2);
		for (Thread const &x : t)
			p.cpu_busy[x.cpu] += x.busy;

		decide(params, p, t, 2);
		for (Thread &x : t)
			if (x.moved) { x.cpu = x.to; moves++; }
	}
	check(t[0].cpu == 4 && t[1].cpu == 4 && moves == 1,
	      "the lighter partner joins the other's CPU once and stays");
}


/*
 * The full partner on big, where it cannot rise (on mid, it would rise and
 * leave its CPU to the other); the light one rises for the chain, but not
 * onto the full CPU
 */
static void no_partner_onto_full_cpu()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(6, 700, 950), thread(2, 90, 240) };
	t[0].partner = 1;
	t[1].partner = 0;
	place(p, t, 2);
	p.cpu_busy[6] = 950;
	p.cpu_busy[2] = 240;

	decide(params, p, t, 2);
	unsigned const full = t[0].moved ? t[0].to : t[0].cpu;
	check(!(t[1].moved && t[1].to == full) && !(t[0].moved && t[0].to == 2),
	      "partners do not join onto a full CPU");
}


/*
 * Run 'periods' placements of threads with fixed loads, the busy shares
 * from the loads at the maximum clock; returns the number of moves
 */
static unsigned settle(Params const &params, Platform &p, Thread *t,
                       unsigned n, unsigned periods)
{
	unsigned moves = 0;
	for (unsigned period = 0; period < periods; period++) {
		for (unsigned cpu = 0; cpu < MAX_CPUS; cpu++)
			p.cpu_load[cpu] = p.cpu_busy[cpu] = 0;
		for (unsigned i = 0; i < n; i++) {
			unsigned const cap = p.classes[p.class_of(t[i].cpu)].capacity;
			t[i].busy = t[i].load*1000/cap;
			p.cpu_load[t[i].cpu] += t[i].load;
			p.cpu_busy[t[i].cpu] += t[i].busy;
		}
		decide(params, p, t, n);
		for (unsigned i = 0; i < n; i++)
			if (t[i].moved) { t[i].cpu = t[i].to; moves++; }
	}
	return moves;
}


/*
 * The VMM's GPU thread and the GPU driver's entrypoint hand work to each
 * other 12k times per second (phone 2026-12-10, glmark2): 55 % and 17 % of
 * a big core. Each fits a mid core alone, the chain does not: both rise to
 * big and stay. Without load, both sink to little.
 */
static void chain_rises_and_sinks()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 563, 0), thread(2, 174, 0) };
	t[0].partner = 1;
	t[1].partner = 0;

	unsigned const up = settle(params, p, t, 2, 20);
	unsigned const late = settle(params, p, t, 2, 20);
	check(t[0].cpu >= 6 && t[1].cpu >= 6 && up <= 4 && late == 0,
	      "a chain of partners that a mid core cannot serve rises to big and stays");

	t[0].load = 20;
	t[1].load = 10;
	settle(params, p, t, 2, 20);
	check(t[0].cpu <= 3 && t[1].cpu <= 3, "the idle chain sinks to little");

	/* not mutual: the thread's own load decides */
	Thread u[] { thread(4, 563, 0), thread(2, 174, 0), thread(3, 100, 0) };
	u[0].partner = 1;
	u[1].partner = 2;
	u[2].partner = 1;
	settle(params, p, u, 3, 20);
	check(u[0].cpu == 4 || u[0].cpu == 5, "a one-sided partner adds no load");
}


/*
 * Like 'settle', with the loads of a chain from 'model(t)' before each
 * period, e.g. a closed loop whose work per second depends on the class of
 * its GPU thread
 */
static unsigned settle_model(Params const &params, Platform &p, Thread *t,
                             unsigned n, unsigned periods, auto const &model)
{
	unsigned moves = 0;
	for (unsigned period = 0; period < periods; period++) {
		model(t);
		moves += settle(params, p, t, n, 1);
	}
	return moves;
}


/*
 * The VMM's GPU thread and the GPU driver's entrypoint share a mid CPU
 * (phone 2026-12-10, untraced glmark2): the frames wait for the CPU, so the
 * chain renders fewer of them and its load (431 + 140) stays below the
 * limit of mid. On big it does more work per second (563 + 174): the probe
 * keeps it there.
 */
static void cpu_bound_chain_probes_up()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 0, 0), thread(4, 0, 0) };
	t[0].partner = 1;
	t[1].partner = 0;

	auto glmark2 = [&] (Thread *x) {
		bool const big = x[0].cpu >= 6;
		x[0].load = big ? 563 : 431;
		x[1].load = big ? 174 : 140;
	};

	unsigned const moves = settle_model(params, p, t, 2, 20, glmark2);
	unsigned const late  = settle_model(params, p, t, 2, 100, glmark2);
	check(t[0].cpu >= 6 && moves <= 4 && late == 0,
	      "a chain bound by the CPU probes the bigger class and stays");
}


/*
 * The same chain bound by the display (vsync): its load does not change
 * with the class, the probe returns and waits for the next one
 */
static void vsync_bound_chain_returns()
{
	Params   params { };
	Platform p = three_classes();
	Thread   t[] { thread(4, 0, 0), thread(4, 0, 0) };
	t[0].partner = 1;
	t[1].partner = 0;

	auto scroll = [&] (Thread *x) { x[0].load = 400; x[1].load = 120; };

	unsigned on_big = 0, moves = 0;
	for (unsigned period = 0; period < 200; period++) {
		moves += settle_model(params, p, t, 2, 1, scroll);
		if (t[0].cpu >= 6) on_big++;
	}
	/* per probe, the partner may join it and join back */
	unsigned const probes = 200/(params.probe_backoff + params.probe_periods) + 1;
	log("vsync-bound chain: moves ", moves, ", periods on big ", on_big, ", probes <= ", probes);
	check(t[0].cpu <= 5 && moves <= 4*probes && on_big <= probes*params.probe_periods,
	      "a chain whose load does not rise returns from the probe and waits");

	/* without load, no probe */
	Thread u[] { thread(4, 20, 0), thread(4, 10, 0) };
	u[0].partner = 1;
	u[1].partner = 0;
	settle(params, p, u, 2, 100);
	check(u[0].cpu <= 3 && u[1].cpu <= 3, "an idle chain on one CPU sinks, no probe");
}


void Component::construct(Genode::Env &)
{
	log("--- cpu_placer_policy test started ---");

	classes_load_is_clock_independent();
	estimate_rises_at_once_and_decays();
	no_down_from_saturated_cpu();
	capped_class_is_smaller();
	busy_little_rises_to_big();
	light_big_sinks_to_little();
	background_stays_little();
	saturated_at_low_clock_rises();
	threshold_does_not_ping_pong();
	clock_change_does_not_move();
	max_moves_per_period();
	balance_within_class();
	cpu_range_respected();
	saturated_cpu_spreads();
	spread_to_bigger_class();
	equal_cpus_do_not_spread();
	pinned_load_does_not_ping_pong();
	remeasured_settles();
	noisy_remeasured_settles();
	no_up_onto_saturated_cpu();
	up_onto_idle_clocked_down_cpu();
	capped_big_class_drains();
	collapsed_load_does_not_cycle();
	balance_at_low_clock();
	light_thread_follows_leader();
	follower_keeps_its_classes();
	busy_thread_does_not_follow();
	no_follow_onto_full_cpu();
	handoffs_across_cpus();
	frequent_pair_kept();
	partner_joins_and_stays();
	no_partner_onto_full_cpu();
	chain_rises_and_sinks();
	cpu_bound_chain_probes_up();
	vsync_bound_chain_returns();

	if (failed)
		error("--- cpu_placer_policy: ", failed, " tests failed ---");
	else
		log("--- cpu_placer_policy: all tests passed ---");
}
