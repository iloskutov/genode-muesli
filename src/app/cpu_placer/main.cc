/*
 * \brief  Places threads on the CPUs of a system with core classes and
 *         sets the clocks of the CPU clusters
 * \author Ivan Loskutov
 * \date   2026-11-14
 *
 * Each period ('period_ms'), the placer reads the execution time of every
 * thread through its TRACE session. From the busy share of each CPU it
 * sets the clock of each cluster named in the config (governor.h): the
 * margin, the jump to the ceiling when nearly full, the hold before a lower
 * clock, and the thermal cap from the temperature in the driver's
 * 'cpufreq' report. It requests the clocks as report 'cpufreq_request'.
 *
 * Every 'placement_periods' periods, it computes the clock-independent load
 * of each thread from the capacity and the clock of its CPU (classes.h),
 * decides the moves of the threads of the policy "performance"
 * (performance.h), pins the threads of the policy "pin", and moves them
 * through the TRACE session. A class's capacity is the one at its thermal
 * cap, and the cluster a thread moves to is raised in the same period to
 * the clock the thread needs there. A cluster runs at its ceiling while a
 * thread of a 'boost' node was busy in the last placement window: the work
 * of a driver or a vCPU waits on each hop of a request, its busy share stays
 * low at any clock (Linux boosts for I/O wait). No session of another
 * component goes through the placer. Optionally it reports the load of
 * each CPU and its busiest threads per placement ('cpu_load'). With
 * 'sched_trace: yes' it reads the kernel's context switches (base-hw's
 * ROM "sched_trace") each period and gives each thread the partner it
 * hands work to across CPUs most often, at least 'partner_per_s' (1000)
 * times per second (handoffs.h, performance.h).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/semaphore.h>
#include <base/thread.h>
#include <os/reporter.h>
#include <timer_session/connection.h>
#include <cpu_control_session/cpu_stats.h>

#include "governor.h"
#include "handoffs.h"
#include "performance.h"
#include "threads.h"

namespace Cpu_placer {
	struct Sampler;
	struct Idle_view;
	struct Handoff_view;
	struct Main;
}


/**
 * Handoffs across CPUs from the kernel's context switches, counted until
 * 'counts.clear()'
 */
struct Cpu_placer::Handoff_view : Noncopyable
{
	using Header = Cpu_control::Sched_trace::Header;
	using Ring   = Cpu_control::Sched_trace::Ring;

	enum { MAX_CPUS = Handoff_detector::MAX_CPUS, MAX_NEW = 8192 };

	Attached_rom_dataspace _rom;
	Allocator             &_alloc;

	Header const *_header = nullptr;
	Sched_record *_copy   = nullptr;    /* MAX_NEW records */
	uint64_t      _tail[MAX_CPUS] { };

	Handoff_detector _detector { 0 };

	Handoff_counts counts { };
	uint64_t       lost   { 0 };       /* records not read in time */

	Ring const &_ring(unsigned cpu) const {
		return *(Ring const *)((char const *)_header + _header->rings_offset
		                       + cpu*_header->ring_size); }

	Handoff_view(Handoff_view const &) = delete;
	Handoff_view &operator = (Handoff_view const &) = delete;

	Handoff_view(Env &env, Allocator &alloc) : _rom(env, "sched_trace"), _alloc(alloc)
	{
		Header const &h = *_rom.local_addr<Header>();
		if (h.magic != Cpu_control::Sched_trace::MAGIC || h.version < 1
		 || !h.records || !h.cpus || h.cpus > MAX_CPUS || !h.counter_hz
		 || h.keys_offset  + sizeof(uint64_t)*h.max_ids > _rom.size()
		 || h.rings_offset + h.ring_size*h.cpus         > _rom.size()) {
			warning("ROM 'sched_trace' not usable, no partners");
			return;
		}
		_header = &h;
		_copy   = (Sched_record *)alloc.alloc(sizeof(Sched_record)*MAX_NEW);
		_detector.window = h.counter_hz/50000;   /* 20 us */

		for (unsigned cpu = 0; cpu < h.cpus; cpu++)
			_tail[cpu] = _ring(cpu).head;
	}

	~Handoff_view()
	{
		if (_copy)
			_alloc.free(_copy, sizeof(Sched_record)*MAX_NEW);
	}

	bool valid() const { return _header != nullptr; }

	/**
	 * Key of the thread of id 'id' (see 'Sched_trace::key'), 0 if none
	 */
	uint64_t key(uint16_t id) const
	{
		if (!_header || id >= _header->max_ids)
			return 0;
		return ((uint64_t const *)((char const *)_header + _header->keys_offset))[id];
	}

	/**
	 * Count the handoffs of the records since the last call
	 */
	void update()
	{
		if (!_header)
			return;

		unsigned const cpus  = _header->cpus;
		uint64_t const n_max = _header->records;
		uint64_t const share = min(n_max, uint64_t(MAX_NEW/cpus));

		Sched_record const *segment[MAX_CPUS] { };
		unsigned            n      [MAX_CPUS] { };
		Sched_record       *dst = _copy;

		for (unsigned cpu = 0; cpu < cpus; cpu++) {
			Ring const &ring = _ring(cpu);
			uint64_t   &tail = _tail[cpu];

			uint64_t const head = ring.head;
			__atomic_thread_fence(__ATOMIC_ACQUIRE);

			if (head - tail > share) {
				lost += head - tail - share;
				tail  = head - share;
			}
			uint64_t const count = head - tail;
			for (uint64_t i = 0; i < count; i++)
				dst[i] = ring.records[(tail + i) % n_max];

			/* records the kernel wrote over while copied, at the start */
			__atomic_thread_fence(__ATOMIC_ACQUIRE);
			uint64_t const head_after = ring.head;
			uint64_t skip = 0;
			while (skip < count && tail + skip + n_max <= head_after)
				skip++;

			segment[cpu] = dst + skip;
			n[cpu]       = unsigned(count - skip);
			dst  += count;
			tail  = head;
		}

		for_each_merged(segment, n, cpus, [&] (unsigned cpu, Sched_record const &r) {
			_detector.record(cpu, r, counts); });
	}
};


/**
 * Busy share of each CPU from the kernel's idle records
 *
 * Reading the records costs no call and wakes no CPU. Without them (other
 * kernels, other architectures), the busy shares come from the TRACE
 * samples.
 */
struct Cpu_placer::Idle_view
{
	enum { MAX_CPUS = Cpu_control::Cpu_stats::MAX_CPUS };

	Constructible<Attached_dataspace> _ds { };

	uint64_t _last_now { 0 };
	uint64_t _last_idle[MAX_CPUS] { };
	unsigned _busy[MAX_CPUS] { };
	unsigned _generation { ~0U };

	static uint64_t _counter()
	{
#ifdef __aarch64__
		uint64_t v;
		asm volatile ("isb; mrs %0, cntpct_el0" : "=r" (v));
		return v;
#else
		return 0;
#endif
	}

	bool valid() const { return _ds.constructed(); }

	/**
	 * Attach the records of the TRACE session of 'times' (again after a
	 * new session)
	 */
	void update_session(Env &env, Cpu_times &times)
	{
		if (_generation == times.generation())
			return;
		_generation = times.generation();

		_ds.destruct();
		_last_now = 0;

		if (!_counter())
			return;

		Dataspace_capability const cap = times.cpu_stats();
		if (cap.valid())
			_ds.construct(env.rm(), cap);
	}

	/**
	 * Busy shares since the previous call
	 */
	void sample(unsigned const num_cpus)
	{
		if (!valid())
			return;

		Cpu_control::Cpu_stats const &stats = *_ds->local_addr<Cpu_control::Cpu_stats const>();

		uint64_t const now = _counter();
		uint64_t const elapsed = now - _last_now;

		for (unsigned cpu = 0; cpu < num_cpus && cpu < MAX_CPUS; cpu++) {
			uint64_t idle = 0;
			if (!stats.idle_ticks(cpu, now, idle))
				continue;

			if (_last_now && elapsed && idle >= _last_idle[cpu]) {
				uint64_t const idle_delta = min(idle - _last_idle[cpu], elapsed);
				_busy[cpu] = unsigned(1000 - idle_delta*1000/elapsed);
			}
			_last_idle[cpu] = idle;
		}
		_last_now = now;
	}

	unsigned busy_permille(unsigned cpu) const {
		return cpu < MAX_CPUS ? _busy[cpu] : 0; }

	/**
	 * Whether the idle thread of 'cpu' runs now
	 *
	 * Its threads are all blocked then, their times accounted up to now.
	 */
	bool idle_now(unsigned const cpu) const
	{
		if (!valid() || cpu >= MAX_CPUS)
			return false;

		Cpu_control::Cpu_stats const &stats = *_ds->local_addr<Cpu_control::Cpu_stats const>();
		return stats.cpu[cpu].idle;
	}

	/**
	 * Times 'cpu' powered down when idle, and attempts that did not
	 */
	void with_power_downs(unsigned const cpu, auto const &fn) const
	{
		if (!valid() || cpu >= MAX_CPUS)
			return;

		Cpu_control::Cpu_stats const &stats = *_ds->local_addr<Cpu_control::Cpu_stats const>();
		fn(unsigned(stats.cpu[cpu].power_downs), unsigned(stats.cpu[cpu].power_down_returns));
	}
};


/**
 * Thread woken on its CPU right before each sample
 *
 * base-hw adds the time a thread ran to its execution time when the
 * scheduler of the CPU updates, not when the time is read. Running the
 * sampler makes each CPU account up to now, so a thread that keeps a CPU
 * busy shows its time of the period. CPUs whose idle thread runs are not
 * woken (kernel's idle records).
 */
struct Cpu_placer::Sampler : Thread
{
	Blockade   _wakeup { };
	Semaphore &_done;

	static Name name(unsigned cpu) { return Name("cpu_placer_", cpu); }

	Sampler(Env &env, Affinity::Location location, unsigned cpu, Semaphore &done)
	:
		Thread(env, name(cpu), Stack_size { 8*1024 }, location), _done(done)
	{ }

	void entry() override
	{
		for (;;) {
			_wakeup.block();
			_done.up();
		}
	}

	void wakeup() { _wakeup.wakeup(); }
};


struct Cpu_placer::Main
{
	enum { MAX_SAMPLERS = Cpu_times::MAX_CPUS, MAX_THREADS = 1024 };

	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Timer::Connection _timer { _env };

	Cpu_times _times   { _env, _heap };
	Idle_view _idle    { };
	Threads   _threads { _heap };
	Classes   _classes { };

	Constructible<Attached_rom_dataspace> _cpufreq       { };
	Constructible<Expanding_reporter>     _load_reporter { };
	Constructible<Handoff_view>           _handoffs      { };

	unsigned _partner_per_s { 1000 };

	Semaphore             _sampled { };
	Constructible<Sampler> _samplers[MAX_SAMPLERS] { };
	unsigned               _num_samplers { 0 };

	unsigned _period_ms         { 20 };
	unsigned _cpu_work_permille { 0 };   /* demand of the CPUs on memory */

	/*
	 * Time counted in periods: no timer call each period. A period that
	 * runs late (signals merged) makes the holds a bit longer.
	 */
	uint64_t _now_ms { 0 };
	unsigned _placement_periods { 5 };
	unsigned _tick              { 0 };
	unsigned _load_threads      { 3 };
	bool     _verbose           { false };
	bool     _log_moves         { false };
	unsigned _load_log_ms       { 0 };
	uint64_t _load_logged_ms    { 0 };
	unsigned _boost_permille    { 20 }; /* busy share that boosts */
	unsigned _moves             { 0 };  /* since the last load log */
	unsigned _requests          { 0 };  /* clock requests since then */

	/*
	 * Clocks of the clusters of the 'cpufreq' report, by its order; a
	 * cluster is governed if the config has a 'cluster' node of its id
	 */
	struct Cluster_state
	{
		unsigned               id        { ~0U };
		bool                   present   { false };
		bool                   governed  { false };
		Cpufreq::Cluster       info      { };   /* as last reported */
		bool                   temp_known { false };
		unsigned               temp_c    { 0 };
		uint64_t               cpus      { 0 };   /* bit per CPU */
		Cpufreq::Limits        limits    { };
		unsigned               blind_khz { 0 };
		Cpufreq::Hold          hold      { };
		Cpufreq::Thermal_state thermal   { };
		unsigned               requested { 0 };
		unsigned               sent      { 0 };   /* last request reported */
		unsigned               move_floor_khz { 0 };  /* this period */
		unsigned               load      { 0 };   /* busiest CPU, permille */
		bool                   boosted   { false };   /* this placement window */
	};

	Cluster_state           _clusters[Cpufreq::MAX_CLUSTERS] { };
	Cpufreq::Tuning         _tuning         { };
	Cpufreq::Thermal_tuning _thermal_tuning { };

	Constructible<Expanding_reporter> _request_reporter { };

	/*
	 * Other DVFS domains of the 'cpufreq' report ('dvfs' nodes), governed
	 * if the config has a 'dvfs' node of their name, in the config's order:
	 * with 'load: gpu' by the GPU's busy share (ROM 'gpu_load'), else as a
	 * follower of the domain 'follows' and, with 'clusters', of the CPU
	 * clusters (Cpufreq::follow_khz)
	 */
	enum { MAX_DVFS = 4 };

	using Domain_name = String<8>;

	struct Dvfs_state
	{
		Domain_name      name      { };
		bool             present   { false };
		bool             gpu_load  { false };
		Domain_name      follows   { };
		bool             clusters  { false };
		Cpufreq::Limits  limits    { };
		Cpufreq::Tuning  tuning    { };
		Cpufreq::Steps   allowed   { };   /* 'step' nodes, none: all */
		Cpufreq::Cluster info      { };   /* as last reported */
		Cpufreq::Hold    hold      { };
		unsigned         requested { 0 };
		unsigned         sent      { 0 };
	};

	Dvfs_state _dvfs[MAX_DVFS] { };
	unsigned   _num_dvfs { 0 };

	Constructible<Attached_rom_dataspace> _gpu_load { };

	unsigned _gpu_permille { 0 };
	bool     _gpu_load_changed { false };

	void _handle_gpu_load() { _gpu_load_changed = true; }

	Signal_handler<Main> _gpu_load_handler { _env.ep(), *this, &Main::_handle_gpu_load };

	Dvfs_state *_dvfs_of(Domain_name const &name)
	{
		for (unsigned i = 0; i < _num_dvfs; i++)
			if (_dvfs[i].name == name)
				return &_dvfs[i];
		return nullptr;
	}

	bool _govern_dvfs(uint64_t now_ms);

	/* index of the cluster of each CPU, MAX_CLUSTERS if none */
	unsigned _cluster_index(unsigned cpu) const
	{
		for (unsigned i = 0; i < Cpufreq::MAX_CLUSTERS; i++)
			if (_clusters[i].present && cpu < 64 && (_clusters[i].cpus & (1ULL << cpu)))
				return i;
		return Cpufreq::MAX_CLUSTERS;
	}

	/*
	 * The driver's report is parsed when it changed, not every period
	 */
	bool _cpufreq_changed { true };

	void _handle_cpufreq() { _cpufreq_changed = true; }

	Signal_handler<Main> _cpufreq_handler { _env.ep(), *this, &Main::_handle_cpufreq };

	void _parse_cpufreq();

	void _govern_clocks();
	void _log_load();
	void _raise_for_move(unsigned cpu, unsigned load);

	Performance::Params   _params   { };
	Performance::Platform _platform { };
	Performance::Thread   _perf    [MAX_THREADS] { };
	Threads::Entry       *_entries [MAX_THREADS] { };
	unsigned              _handoff_count [MAX_THREADS] { };  /* with the partner */
	bool                  _too_many { false };  /* reported once */

	void _find_partners(unsigned count);

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };
	Signal_handler<Main> _period_handler { _env.ep(), *this, &Main::_handle_period };

	void _handle_config();
	void _handle_period();
	void _update_boost();
	void _find_own_label();
	void _plan();
	bool _move(Threads::Entry &, unsigned cpu);

	Main(Main const &) = delete;
	Main &operator = (Main const &) = delete;

	Main(Env &env) : _env(env)
	{
		Affinity::Space const space = _env.cpu().affinity_space();
		_num_samplers = min(space.width(), unsigned(MAX_SAMPLERS));

		for (unsigned i = 0; i < _num_samplers; i++) {
			_samplers[i].construct(_env, Affinity::Location(i, 0), i, _sampled);
			_samplers[i]->start();
		}

		/* the first sample gives the number of CPUs, the config needs it */
		_times.sample(true);
		_idle.update_session(_env, _times);

		if (_idle.valid())
			log("busy shares of the CPUs from the kernel's idle records");

		if (_num_samplers < _times.num_cpus())
			warning("affinity space of ", _num_samplers, " CPUs, ",
			        _times.num_cpus(), " CPUs exist: the times of the others "
			        "may be outdated");

		_config.sigh(_config_handler);
		_timer.sigh(_period_handler);
		_handle_config();
	}
};


void Cpu_placer::Main::_handle_config()
{
	_config.update();
	Node const config = _config.node();

	_period_ms         = max(config.attribute_value("period_ms", 20U), 5U);
	_placement_periods = max(config.attribute_value("placement_periods", 5U), 1U);
	_verbose           = config.attribute_value("verbose", false);
	_log_moves         = config.attribute_value("log_moves", _verbose);
	_load_threads      = config.attribute_value("load_report_threads", 3U);
	_load_log_ms       = config.attribute_value("load_log_ms", 0U);
	_boost_permille    = config.attribute_value("boost_percent", 2U)*10;

	_handoffs.conditional(config.attribute_value("sched_trace", false), _env, _heap);
	_partner_per_s = config.attribute_value("partner_per_s", 1000U);

	_cpufreq.conditional(config.attribute_value("cpufreq", false), _env, "cpufreq");
	if (_cpufreq.constructed())
		_cpufreq->sigh(_cpufreq_handler);
	_cpufreq_changed = true;

	Cpufreq::Tuning const tuning_defaults { };
	_tuning = {
		.margin_percent = config.attribute_value("margin_percent", tuning_defaults.margin_percent),
		.down_hold_ms   = config.attribute_value("down_hold_ms",   tuning_defaults.down_hold_ms),
		.jump_percent   = config.attribute_value("jump_percent",   tuning_defaults.jump_percent) };

	Cpufreq::Thermal_tuning const thermal_defaults { };
	_thermal_tuning = {
		.throttle_c = config.attribute_value("throttle_c",      thermal_defaults.throttle_c),
		.restore_c  = config.attribute_value("restore_c",       thermal_defaults.restore_c),
		.critical_c = config.attribute_value("critical_c",      thermal_defaults.critical_c),
		.step_ms    = config.attribute_value("thermal_step_ms", thermal_defaults.step_ms) };

	bool govern = false;
	config.for_each_sub_node("cluster", [&] (Node const &) { govern = true; });

	_num_dvfs = 0;
	bool gpu_load = false;
	config.for_each_sub_node("dvfs", [&] (Node const &node) {
		if (_num_dvfs >= MAX_DVFS) {
			warning("more than ", unsigned(MAX_DVFS), " 'dvfs' nodes");
			return;
		}
		bool const by_gpu = node.attribute_value("load", Domain_name()) == "gpu";

		Dvfs_state &d = _dvfs[_num_dvfs++];
		d = Dvfs_state {
			.name      = node.attribute_value("domain", Domain_name()),
			.gpu_load  = by_gpu,
			.follows   = node.attribute_value("follows", Domain_name()),
			.clusters  = node.attribute_value("clusters", false),
			.limits    = { .floor_khz   = node.attribute_value("floor_khz",   0U),
			               .ceiling_khz = node.attribute_value("ceiling_khz", 0U) },
			.tuning    = {
				.margin_percent = node.attribute_value("margin_percent", _tuning.margin_percent),
				.down_hold_ms   = node.attribute_value("down_hold_ms",
				                                      by_gpu ? _tuning.down_hold_ms : 200U),
				.jump_percent   = _tuning.jump_percent } };
		node.for_each_sub_node("step", [&] (Node const &step) {
			d.allowed.add(step.attribute_value("khz", 0U)); });
		gpu_load |= d.gpu_load;
		govern = true;
	});

	_gpu_load.conditional(gpu_load, _env, "gpu_load");
	if (_gpu_load.constructed())
		_gpu_load->sigh(_gpu_load_handler);
	_gpu_load_changed = true;
	_gpu_permille     = 0;

	if (govern && !_cpufreq.constructed())
		warning("'cluster' and 'dvfs' nodes need cpufreq=\"yes\", clocks not set");

	_request_reporter.conditional(govern && _cpufreq.constructed(),
	                              _env, "cpufreq_request", "cpufreq_request");

	/* the clusters are taken from the report anew */
	for (Cluster_state &c : _clusters)
		c = Cluster_state { };

	_load_reporter.conditional(config.attribute_value("load_report", false),
	                           _env, "cpu_load", "cpu_load");

	Performance::Params const d { };
	_params = {
		.up_percent        = config.attribute_value("up_percent",        d.up_percent),
		.down_percent      = config.attribute_value("down_percent",      d.down_percent),
		.saturated_percent = config.attribute_value("saturated_percent", d.saturated_percent),
		.hold_periods      = config.attribute_value("hold_periods",      d.hold_periods),
		.max_moves         = config.attribute_value("max_moves",         d.max_moves),
		.up_margin         = config.attribute_value("up_margin_percent", d.up_margin),
		.saturated_margin  = config.attribute_value("saturated_margin_percent",
		                                            d.saturated_margin) };

	_classes.apply(config, _times.num_cpus());

	if (_cpufreq.constructed())
		for (unsigned i = 0; i < _classes.count(); i++)
			if (!_classes.max_khz(i))
				warning("class '", _classes.name(i), "' without max_khz: "
				        "its load does not follow the clock");

	_threads.config_changed();

	_timer.trigger_periodic(1000*_period_ms);
}


void Cpu_placer::Main::_find_own_label()
{
	/* the session label of the placer is the one of its first sampler */
	Trace::Thread_name const sampler = Sampler::name(0);

	unsigned found = 0;
	_times.for_each([&] (Cpu_times::Thread_sample const &s) {
		if (s.name != sampler)
			return;
		if (!found) {
			_threads.own_label(s.label);
			if (_verbose)
				log("own label: ", s.label);
		}
		found++;
	});

	if (found > 1)
		warning("several threads named '", sampler, "', the placer may "
		        "take another component's threads for its own");
}


bool Cpu_placer::Main::_move(Threads::Entry &e, unsigned const cpu)
{
	using Result = Cpu_times::Move_result;

	Result const result = _times.move(e.id, cpu);

	if (result == Result::OK) {
		if (_log_moves)
			log("move ", e.label, " ", e.name, " from CPU ", e.cpu, " to ", cpu,
			    " (busy ", e.busy, ", load ", e.load, ")");
		e.refused = false;
		_moves++;
		return true;
	}

	if (!e.refused)
		warning("move of ", e.label, " ", e.name, " to CPU ", cpu, " refused: ",
		        result == Result::INVALID_LOCATION ? "invalid CPU" : "invalid thread");
	e.refused = true;
	return false;
}


void Cpu_placer::Main::_raise_for_move(unsigned const cpu, unsigned const load)
{
	/*
	 * The clock at which the thread's load takes the margin's share of the
	 * CPU: an idle cluster runs at a low clock, where a big core is slower
	 * than a little one at its maximum
	 */
	unsigned const index = _cluster_index(cpu);
	unsigned const k     = _classes.class_of(cpu);
	if (index >= Cpufreq::MAX_CLUSTERS || k >= _classes.count())
		return;

	Classes::Core_class const &c = _classes.core_class(k);
	if (!c.max_khz || !c.capacity)
		return;

	uint64_t const khz = uint64_t(c.max_khz)*load/c.capacity
	                   * _tuning.margin_percent/100;

	Cluster_state &cluster = _clusters[index];
	cluster.move_floor_khz = max(cluster.move_floor_khz,
	                             unsigned(min(khz, uint64_t(c.max_khz))));
}


void Cpu_placer::Main::_plan()
{
	using namespace Performance;

	unsigned const num_cpus = min(_times.num_cpus(), unsigned(MAX_CPUS));

	_platform.num_classes = min(_classes.count(), unsigned(MAX_CLASSES));
	for (unsigned k = 0; k < _platform.num_classes; k++) {
		Classes::Core_class const &c = _classes.core_class(k);
		_platform.classes[k] = { .capacity = c.capacity, .first = c.first, .last = c.last,
		                         .ceiling  = _classes.ceiling_permille(c.first) };
	}

	for (unsigned cpu = 0; cpu < MAX_CPUS; cpu++) {
		unsigned const busy = _times.cpu_window_busy_permille(cpu);
		_platform.cpu_busy[cpu] = busy;
		_platform.cpu_load[cpu] = _classes.load(cpu, busy);
		_platform.clock[cpu]    = _classes.clock_permille(cpu);
	}

	unsigned count = 0;

	_threads.for_each([&] (Threads::Entry &e) {

		if (!e.valid)
			return;

		if (_verbose && e.policy != Policy::NONE)
			log("thread ", e.label, " ", e.name, " cpu=", e.cpu,
			    " group=", group_name(e.group),
			    " policy=", e.policy == Policy::PIN ? "pin" : "performance",
			    " busy=", e.busy, " load=", e.load);

		if (e.policy == Policy::PIN) {
			if (e.pin >= num_cpus) {
				if (!e.refused)
					warning("pin of ", e.label, " ", e.name, " to CPU ", e.pin,
					        " refused: only ", num_cpus, " CPUs");
				e.refused = true;
			} else if (e.cpu != e.pin && _move(e, e.pin))
				_raise_for_move(e.pin, e.load);
			return;
		}

		if (e.policy != Policy::PERFORMANCE)
			return;

		if (count == MAX_THREADS) {
			if (!_too_many)
				warning("more than ", unsigned(MAX_THREADS), " threads of the "
				        "policy 'performance', the others stay");
			_too_many = true;
			return;
		}

		unsigned allowed = 0;
		for (unsigned k = 0; k < _platform.num_classes; k++)
			if (_classes.allowed(e.group, k))
				allowed |= 1u << k;

		/* the thread's own classes narrow its group's, if they leave any */
		if (allowed & e.classes)
			allowed &= e.classes;

		_entries[count] = &e;
		_perf[count] = {
			.cpu             = e.cpu,
			.load            = e.load,
			.busy            = e.busy,
			.allowed_classes = allowed,
			.cpu_first       = 0,
			.cpu_last        = num_cpus - 1,
			.hold            = e.hold,
			.probe           = e.probe,
			.moved           = false,
			.to              = 0 };
		count++;
	});

	/* the busiest thread of each component leads its light threads */
	for (unsigned i = 0; i < count; i++) {
		unsigned leader = i;
		for (unsigned j = 0; j < count; j++)
			if (_perf[j].load > _perf[leader].load
			 && _entries[j]->label == _entries[i]->label)
				leader = j;
		_perf[i].leader = (_entries[i]->follow && leader != i)
		                ? leader : Performance::Thread::NO_LEADER;
	}

	_find_partners(count);

	decide(_params, _platform, _perf, count);

	for (unsigned i = 0; i < count; i++) {
		Threads::Entry &e = *_entries[i];
		e.hold  = _perf[i].hold;
		e.probe = _perf[i].probe;
		if (_perf[i].moved && _move(e, _perf[i].to))
			_raise_for_move(_perf[i].to, e.load);
	}
}


void Cpu_placer::Main::_parse_cpufreq()
{
	_cpufreq->update();

	Node const cpufreq = _cpufreq->node();
	Node const config  = _config.node();

	_classes.update_clocks(cpufreq);

	for (Cluster_state &state : _clusters) {
		state.present = false;
		state.cpus    = 0;
	}

	unsigned index = 0;
	cpufreq.for_each_sub_node("cluster", [&] (Node const &node) {

		if (index >= Cpufreq::MAX_CLUSTERS)
			return;

		Cluster_state &state = _clusters[index++];

		Cpufreq::Cluster cluster { };
		cluster.id      = node.attribute_value("id",      0U);
		cluster.khz     = node.attribute_value("khz",     0U);
		cluster.min_khz = node.attribute_value("min_khz", 0U);
		cluster.max_khz = node.attribute_value("max_khz", 0U);
		node.for_each_sub_node("step", [&] (Node const &step) {
			cluster.steps.add(step.attribute_value("khz", 0U)); });

		/* the config of the cluster, once per config */
		if (state.id != cluster.id) {
			state.id = cluster.id;
			config.for_each_sub_node("cluster", [&] (Node const &c) {
				if (c.attribute_value("id", ~0U) != cluster.id)
					return;
				state.governed           = true;
				state.limits.floor_khz   = c.attribute_value("floor_khz",   0U);
				state.limits.ceiling_khz = c.attribute_value("ceiling_khz", 0U);
				state.blind_khz          = c.attribute_value("blind_ceiling_khz", 0U);
			});
		}

		state.info       = cluster;
		state.present    = true;
		state.temp_known = node.has_attribute("temp_c");
		state.temp_c     = node.attribute_value("temp_c", 0U);
	});

	for (unsigned i = 0; i < _num_dvfs; i++)
		_dvfs[i].present = false;

	cpufreq.for_each_sub_node("dvfs", [&] (Node const &node) {
		Dvfs_state *d = _dvfs_of(node.attribute_value("domain", Domain_name()));
		if (!d)
			return;
		Cpufreq::Cluster domain { };
		domain.id      = node.attribute_value("id",      0U);
		domain.khz     = node.attribute_value("khz",     0U);
		domain.min_khz = node.attribute_value("min_khz", 0U);
		domain.max_khz = node.attribute_value("max_khz", 0U);
		node.for_each_sub_node("step", [&] (Node const &step) {
			unsigned const khz = step.attribute_value("khz", 0U);
			bool allowed = !d->allowed.valid();
			for (unsigned i = 0; i < d->allowed.count; i++)
				allowed |= d->allowed.khz[i] == khz;
			if (allowed)
				domain.steps.add(khz); });
		d->info    = domain;
		d->present = true;
	});

	cpufreq.for_each_sub_node("cpu", [&] (Node const &cpu) {
		unsigned const id   = cpu.attribute_value("cluster", ~0U);
		unsigned const xpos = cpu.attribute_value("xpos", ~0U);
		for (Cluster_state &state : _clusters)
			if (state.present && state.id == id && xpos < 64)
				state.cpus |= 1ULL << xpos;
	});
}


void Cpu_placer::Main::_update_boost()
{
	for (Cluster_state &state : _clusters)
		state.boosted = false;

	_threads.for_each([&] (Threads::Entry const &e) {
		if (!e.boost || !e.valid || e.busy < _boost_permille)
			return;
		unsigned const index = _cluster_index(e.cpu);
		if (index < Cpufreq::MAX_CLUSTERS)
			_clusters[index].boosted = true;
	});
}


void Cpu_placer::Main::_govern_clocks()
{
	if (!_cpufreq.constructed() || !_request_reporter.constructed())
		return;

	uint64_t const now_ms = _now_ms;

	bool changed = false;

	for (Cluster_state &state : _clusters) {

		unsigned const move_floor = state.move_floor_khz;
		state.move_floor_khz = 0;

		if (!state.present || !state.governed)
			continue;

		Cpufreq::Cluster const &cluster = state.info;

		Cpufreq::Limits limits = state.limits;
		if (!limits.ceiling_khz)
			limits.ceiling_khz = cluster.max_khz;

		/* the temperature lowers the ceiling, its absence too */
		unsigned const thermal_khz = Cpufreq::thermal_ceiling(
			state.thermal, cluster.steps, limits.floor_khz, limits.ceiling_khz,
			state.blind_khz, state.temp_known, state.temp_c, _thermal_tuning, now_ms);

		if (thermal_khz)
			limits.ceiling_khz = thermal_khz;

		/* load of the cluster's busiest CPU in the last period */
		unsigned load = 0;
		for (unsigned cpu = 0; cpu < 64; cpu++) {
			if (!(state.cpus & (1ULL << cpu)))
				continue;
			load = max(load, _idle.valid() ? _idle.busy_permille(cpu)
			                               : _times.cpu_busy_permille(cpu));

			/* the cap makes the class smaller for the placement */
			_classes.ceiling_khz(cpu, limits.ceiling_khz);
		}

		state.load = load;

		/* a thread just moved here needs its clock now */
		if (move_floor > limits.floor_khz)
			limits.floor_khz = min(move_floor, limits.ceiling_khz);

		/* a boosted thread was busy here: the ceiling (the thermal cap) */
		if (state.boosted)
			limits.floor_khz = limits.ceiling_khz;

		Cpufreq::Decision const d =
			Cpufreq::decide(state.hold, cluster, load, limits, _tuning, now_ms);

		if (d.request)
			state.requested = d.khz;

		/*
		 * Request only what differs from the last request: the driver may
		 * keep another rate, e.g. cluster 2 for what the others require
		 */
		if (state.requested && state.requested != state.sent)
			changed = true;
	}

	if (_govern_dvfs(now_ms))
		changed = true;

	if (!changed)
		return;

	_requests++;
	_request_reporter->generate([&] (Generator &g) {
		for (Cluster_state &state : _clusters)
			if (state.present && state.governed && state.requested) {
				state.sent = state.requested;
				g.node("cluster", [&] {
					g.attribute("id",  state.id);
					g.attribute("khz", state.requested); });
			}
		for (unsigned i = 0; i < _num_dvfs; i++) {
			Dvfs_state &d = _dvfs[i];
			if (d.present && d.requested) {
				d.sent = d.requested;
				g.node("dvfs", [&] {
					g.attribute("domain", d.name);
					g.attribute("khz",    d.requested); });
			}
		} });
}


/**
 * Rates of the other DVFS domains, after the clusters' of this period
 *
 * \return true if a request differs from the last one sent
 */
bool Cpu_placer::Main::_govern_dvfs(uint64_t const now_ms)
{
	if (_gpu_load.constructed() && _gpu_load_changed) {
		_gpu_load_changed = false;
		_gpu_load->update();
		_gpu_permille = _gpu_load->node().attribute_value("permille", 0U);
	}

	/*
	 * Demand of the CPUs: the work of the busiest cluster (its clock times
	 * the load of its busiest CPU) of the largest maximum, averaged over
	 * WORK_AVERAGE_MS. The clock alone kept memory at its top: the little
	 * cluster reaches its maximum for single busy periods and a boosted
	 * cluster runs at its ceiling while its threads mostly wait.
	 */
	unsigned largest_khz = 0;
	for (Cluster_state const &c : _clusters)
		if (c.present)
			largest_khz = max(largest_khz, c.info.max_khz);

	unsigned work = 0;
	for (Cluster_state const &c : _clusters)
		if (c.present && c.governed)
			work = max(work, Cpufreq::work_permille(c.info.khz, c.load, largest_khz));

	_cpu_work_permille = Cpufreq::smooth(_cpu_work_permille, work,
	                                     Cpufreq::work_periods(_period_ms));
	unsigned const cpu_share = _cpu_work_permille;

	bool changed = false;

	for (unsigned i = 0; i < _num_dvfs; i++) {

		Dvfs_state &d = _dvfs[i];
		if (!d.present || !d.info.usable())
			continue;

		Cpufreq::Limits limits = d.limits;
		if (!limits.ceiling_khz)
			limits.ceiling_khz = d.info.max_khz;

		Cpufreq::Decision decision { };

		if (d.gpu_load)
			decision = Cpufreq::decide(d.hold, d.info, _gpu_permille, limits,
			                           d.tuning, now_ms);
		else {
			unsigned share = 0;

			if (Dvfs_state const *s = _dvfs_of(d.follows))
				if (s->present)
					share = Cpufreq::share_permille(s->info.steps,
						s->requested ? s->requested : s->info.khz);

			/* the demand is the floor, load 0 lowers only after the hold */
			unsigned demand = Cpufreq::follow_khz(d.info.steps, share);
			if (d.clusters)
				demand = max(demand, Cpufreq::work_khz(d.info.steps, cpu_share));
			limits.floor_khz = min(max(limits.floor_khz, demand), limits.ceiling_khz);

			decision = Cpufreq::decide(d.hold, d.info, 0, limits, d.tuning, now_ms);
		}

		if (decision.request)
			d.requested = decision.khz;

		if (d.requested && d.requested != d.sent)
			changed = true;
	}
	return changed;
}


void Cpu_placer::Main::_log_load()
{
	uint64_t const now_ms = _now_ms;
	if (!_load_log_ms || now_ms - _load_logged_ms < _load_log_ms)
		return;
	_load_logged_ms = now_ms;

	struct Line
	{
		Cpu_times const &times;
		Idle_view const &idle;
		Node      const &cpufreq;
		unsigned  const  moves;
		unsigned  const  requests;
		int       const  gpu_permille;   /* -1: none */

		void print(Output &out) const
		{
			Genode::print(out, "cpu load | moves ", moves, " | requests ", requests);

			if (gpu_permille >= 0)
				Genode::print(out, " | gpu ", gpu_permille/10, ".", gpu_permille%10, "%");

			cpufreq.for_each_sub_node("dvfs", [&] (Node const &node) {
				Genode::print(out, " | ", node.attribute_value("domain", Domain_name()),
				              " ", node.attribute_value("khz", 0U)/1000, " MHz"); });

			for (unsigned cpu = 0; cpu < times.num_cpus(); cpu++) {

				unsigned const busy = times.cpu_window_busy_permille(cpu);
				Genode::print(out, " | ", cpu, ": ", busy/10, ".", busy%10, "%");

				/* since boot: power-downs when idle, attempts that returned */
				idle.with_power_downs(cpu, [&] (unsigned downs, unsigned returns) {
					if (downs || returns)
						Genode::print(out, " pd ", downs, "/", returns); });

				cpufreq.for_each_sub_node("cpu", [&] (Node const &node) {
					if (node.attribute_value("xpos", ~0U) != cpu)
						return;
					if (node.has_attribute("khz"))
						Genode::print(out, " ", node.attribute_value("khz", 0U)/1000, " MHz");
					if (node.has_attribute("temp_c"))
						Genode::print(out, " ", node.attribute_value("temp_c", 0U), " C");
				});

				if (Cpu_times::Thread_sample const *s = times.busiest(cpu))
					Genode::print(out, " ", s->label, " ", s->name, " ",
					              times.busy_permille(*s)/10, "%");
			}
		}
	};

	log(Line { _times, _idle, _cpufreq.constructed() ? _cpufreq->node() : Node(), _moves, _requests,
	           _gpu_load.constructed() ? int(_gpu_permille) : -1 });
	_moves = 0;
	_requests = 0;
}


/*
 * Partner of each thread: the one it handed work to across CPUs most often
 * in the placement window, at least 'partner_per_s' times per second
 *
 * Partners on one CPU hand work to each other there, by helping, which
 * the context switches do not show. So a partner is remembered: as long
 * as the two share a CPU and one of them is busy at least 10 % of it, else
 * for 2 s.
 */
void Cpu_placer::Main::_find_partners(unsigned const count)
{
	for (unsigned i = 0; i < count; i++) {
		_perf[i].partner  = Performance::Thread::NO_LEADER;
		_handoff_count[i] = 0;
	}

	if (!_handoffs.constructed() || !_handoffs->valid())
		return;

	uint64_t const window_ms = uint64_t(_placement_periods)*_period_ms;
	unsigned const min_count = max(1U, unsigned(uint64_t(_partner_per_s)*window_ms/1000));

	auto index_of = [&] (uint16_t id) {
		uint64_t const key = _handoffs->key(id);
		for (unsigned i = 0; key && i < count; i++)
			if (_entries[i]->key == key)
				return i;
		return count;
	};

	Handoff_counts const &counts = _handoffs->counts;
	for (unsigned p = 0; p < counts.num; p++) {

		Handoff_counts::Pair const &pair = counts.pairs[p];
		if (pair.count < min_count)
			continue;

		unsigned const a = index_of(pair.a), b = index_of(pair.b);
		if (a == count || b == count || a == b)
			continue;

		auto take = [&] (unsigned i, unsigned other) {
			if (pair.count > _handoff_count[i]) {
				_perf[i].partner  = other;
				_handoff_count[i] = pair.count;
			}
		};
		take(a, b);
		take(b, a);
	}

	_handoffs->counts.clear();

	unsigned const ttl = max(1U, unsigned(2000/max(window_ms, uint64_t(1))));

	for (unsigned i = 0; i < count; i++) {
		Threads::Entry &e = *_entries[i];
		Performance::Thread &t = _perf[i];

		if (t.partner < count) {
			e.partner_key = _entries[t.partner]->key;
			e.partner_ttl = ttl;
			continue;
		}
		if (!e.partner_ttl)
			continue;

		unsigned p = count;
		for (unsigned j = 0; j < count && p == count; j++)
			if (j != i && _entries[j]->key == e.partner_key)
				p = j;

		if (p == count) {
			e.partner_ttl = 0;
			continue;
		}

		t.partner = p;
		bool const active = max(t.busy, _perf[p].busy) >= 100;
		if (t.cpu == _perf[p].cpu && active)
			e.partner_ttl = ttl;
		else
			e.partner_ttl--;
	}
}


void Cpu_placer::Main::_handle_period()
{
	bool const placement = (++_tick % _placement_periods) == 0;

	_now_ms += _period_ms;

	/*
	 * The threads' times through TRACE for each placement, for every
	 * period only without the kernel's idle records
	 */
	if (placement || !_idle.valid()) {

		/*
		 * Let every busy CPU account its time up to now, an idle one has
		 * done so when it became idle: waking it would cost its sleep
		 */
		unsigned woken = 0;
		for (unsigned i = 0; i < _num_samplers; i++)
			if (!_idle.idle_now(i)) {
				_samplers[i]->wakeup();
				woken++;
			}
		for (unsigned i = 0; i < woken; i++)
			_sampled.down();

		if (!_times.sample(placement))
			return;

		_idle.update_session(_env, _times);
	}

	_idle.sample(_times.num_cpus());

	if (_handoffs.constructed())
		_handoffs->update();

	if (!_threads.own_label_known())
		_find_own_label();

	if (_cpufreq.constructed() && _cpufreq_changed) {
		_cpufreq_changed = false;
		_parse_cpufreq();
	}

	if (placement) {
		_threads.update(_times, _config.node(), _classes, _params.saturated_percent*10);
		_plan();
		_update_boost();
	}

	_govern_clocks();

	if (placement)
		_log_load();

	if (placement && _load_reporter.constructed())
		_load_reporter->generate([&] (Generator &g) {
			g.attribute("period_ms", _period_ms*_placement_periods);
			_times.load_report(g, _load_threads,
			                   _cpufreq.constructed() ? _cpufreq->node() : Node());
		});
}


void Component::construct(Genode::Env &env)
{
	static Cpu_placer::Main main(env);
}
