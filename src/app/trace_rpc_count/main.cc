/*
 * \brief  Count the RPCs of traced threads, by name and by component
 * \author Ivan Loskutov
 * \date   2026-11-15
 *
 * Traces every thread whose session label starts with 'label_prefix'
 * (also threads that appear later) with the trace policy 'rpc_name', which
 * writes the name of each RPC a thread calls, at the call and at the
 * return, into the thread's trace buffer. Every 'period_ms' it counts the
 * names of all buffers and logs the 'top' names and components, e.g.
 *
 *   rpc count | 2000 ms | 5320 calls | Pd_session::alloc 1200 | ...
 *   rpc count | by component | init -> ril-daemon 3100 | ...
 *
 * A call is counted once (its entries come in pairs). With
 * 'label_prefix' empty, every thread except core's and the kernel's.
 * The TRACE session needs global reach (an empty label at the top init).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/log.h>
#include <rom_session/connection.h>
#include <dataspace/client.h>
#include <timer_session/connection.h>
#include <trace/trace_buffer.h>
#include <trace_session/connection.h>
#include <util/list.h>

namespace Rpc_count {
	using namespace Genode;
	struct Main;
}


struct Rpc_count::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	using Label = String<Session_label::capacity()>;

	Label    const _prefix    = _config.node().attribute_value("label_prefix", Label());
	unsigned const _period_ms = _config.node().attribute_value("period_ms", 2000U);
	unsigned const _top       = _config.node().attribute_value("top", 12U);
	size_t   const _buffer    = _config.node().attribute_value("buffer", Number_of_bytes(16*1024));

	Timer::Connection _timer { _env };

	Trace::Connection _trace { _env, _config.node().attribute_value("trace_ram", Number_of_bytes(8*1024*1024)), 64*1024 };

	/* the trace policy */
	Rom_connection                 _policy_rom  { _env, "rpc_name" };
	Rom_dataspace_capability const _policy_ds   { _policy_rom.dataspace() };
	size_t                   const _policy_size { Dataspace_client(_policy_ds).size() };

	Trace::Connection::Alloc_policy_result const _policy_id {
		_trace.alloc_policy({ _policy_size }) };

	struct Traced : List<Traced>::Element
	{
		Trace::Subject_id const id;
		Label             const label;
		Attached_dataspace      ds;
		Trace_buffer            buffer;
		bool                    seen = true;

		Traced(Env &env, Trace::Connection &trace, Trace::Subject_id id, Label const &label)
		:
			id(id), label(label), ds(env.rm(), trace.buffer(id)),
			buffer(*ds.local_addr<Trace::Buffer>())
		{ }
	};

	List<Traced> _traced { };

	/* counts of one period, by name and by component */
	enum { MAX_NAMES = 128, MAX_LABELS = 64 };

	struct Count { String<64> name; unsigned value; };

	Count    _names [MAX_NAMES]  { };
	Count    _labels[MAX_LABELS] { };
	unsigned _num_names = 0, _num_labels = 0;

	static void _add(Count *table, unsigned &num, unsigned max, String<64> const &name)
	{
		for (unsigned i = 0; i < num; i++)
			if (table[i].name == name) { table[i].value++; return; }
		if (num < max)
			table[num++] = { name, 1 };
	}

	void _trace_new_subjects()
	{
		for (Traced *t = _traced.first(); t; t = t->next())
			t->seen = false;

		_trace.for_each_subject_info([&] (Trace::Subject_id id, Trace::Subject_info const &info) {

			Label const label = info.session_label();
			if (label == "core" || label == "kernel"
			 || strcmp(label.string(), _prefix.string(), _prefix.length() - 1) != 0)
				return;

			for (Traced *t = _traced.first(); t; t = t->next())
				if (t->id == id) { t->seen = true; return; }

			if (info.state() == Trace::Subject_info::DEAD)
				return;

			_policy_id.with_result([&] (Trace::Policy_id policy) {
				if (_trace.trace(id, policy, Trace::Buffer_size { _buffer }).failed())
					return;
				try { _traced.insert(new (_heap) Traced(_env, _trace, id, label)); }
				catch (...) { warning("out of memory, ", label, " not traced"); }
			}, [&] (auto) { });
		});
	}

	void _handle_timer()
	{
		_trace_new_subjects();

		unsigned entries = 0;
		_num_names = _num_labels = 0;

		for (Traced *t = _traced.first(); t; t = t->next())
			t->buffer.for_each_new_entry([&] (Trace::Buffer::Entry entry) {
				size_t const len = min(entry.length(), size_t(63));
				if (!len)
					return true;
				String<64> const name(Cstring(entry.data(), len));
				_add(_names, _num_names, MAX_NAMES, name);
				_add(_labels, _num_labels, MAX_LABELS, String<64>(t->label));
				entries++;
				return true;
			});

		/* the top entries, each call counted once */
		auto top = [&] (Count *table, unsigned num, Output &out) {
			bool used[MAX_NAMES] { };
			for (unsigned n = 0; n < _top && n < num; n++) {
				unsigned best = num;
				for (unsigned i = 0; i < num; i++)
					if (!used[i] && (best == num || table[i].value > table[best].value))
						best = i;
				used[best] = true;
				Genode::print(out, " | ", table[best].name, " ", (table[best].value + 1)/2);
			}
		};

		struct Line
		{
			char const *what; unsigned period, calls; Count *table; unsigned num;
			decltype(top) &fn;
			void print(Output &out) const {
				Genode::print(out, "rpc count | ", what, " | ", period, " ms | ", calls, " calls");
				fn(table, num, out); }
		};

		if (entries) {
			log(Line { "by name",      _period_ms, (entries + 1)/2, _names,  _num_names,  top });
			log(Line { "by component", _period_ms, (entries + 1)/2, _labels, _num_labels, top });
		}
	}

	Signal_handler<Main> _timer_handler { _env.ep(), *this, &Main::_handle_timer };

	Main(Env &env) : _env(env)
	{
		_policy_id.with_result([&] (Trace::Policy_id id) {
			Dataspace_capability const dst = _trace.policy(id);
			Attached_dataspace d { _env.rm(), dst }, s { _env.rm(), _policy_ds };
			memcpy(d.local_addr<void>(), s.local_addr<void>(), _policy_size);
		}, [&] (auto) { error("no policy buffer"); });

		log("rpc count of threads labeled '", _prefix, "*', every ", _period_ms, " ms");

		_timer.sigh(_timer_handler);
		_timer.trigger_periodic(1000*_period_ms);
	}
};


void Component::construct(Genode::Env &env) { static Rpc_count::Main main(env); }
