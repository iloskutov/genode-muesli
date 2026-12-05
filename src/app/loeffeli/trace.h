/*
 * \brief  'lf trace': record a trace of the system, on or off
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * Tracing is the option 'fxt_trace' of the deploy model (/model/deploy,
 * '+ option fxt_trace'), switched with the same edits as 'lf adb tcp'.
 * Each start of its child fxt_trace writes a new file /trace/<n>.fxt of
 * the store, which ends at 'off' or at its size limit. Open it in
 * Perfetto (ui.perfetto.dev).
 *
 * 'on' takes the components to trace, written to the option file
 * (/model/option/fxt_trace, the config attribute 'processes' of
 * fxt_trace): names, or names with their parents, separated by commas,
 * e.g. 'lf trace on ladybird, store.fs, faenschterli -> keyboard'.
 * Without, every component is traced.
 *
 * 'on --flight' makes fxt_trace a flight recorder ('flight' in its
 * config): it keeps the last 32 MiB of the trace in RAM, about 15 s of
 * the phone, and writes nothing until 'lf trace dump', which writes them
 * as a new file /trace/<n>.fxt (the config attribute 'dump' counts up).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _TRACE_H_
#define _TRACE_H_

/* local includes */
#include <files.h>

namespace Loeffeli::Trace {

	static constexpr char const *synopsis =
		"lf trace [on [--flight] [<component>[, ...]]|off|dump]\n"
		"         [--deploy <path>] [--option <path>]";

	/* RAM of the flight recorder, within the RAM of the option */
	static constexpr char const *flight_ram = "32M";

	static constexpr char const *option_name = "fxt_trace";

	int command(Args &);
}


inline int Loeffeli::Trace::command(Args &args)
{
	using Name      = Genode::String<64>;
	using Processes = Genode::String<512>;
	using Size      = Genode::String<16>;

	/* '--deploy' and '--option' name other files than the model's, for tests */
	char const *deploy_path = "/model/deploy";
	char const *option_path = "/model/option/fxt_trace";
	if (!args.option("--deploy", deploy_path) || !args.option("--option", option_path))
		return usage(synopsis);

	bool const flight = args.flag("--flight");

	char const * const onoff = args.take();

	bool const on   = onoff && strcmp(onoff, "on")   == 0;
	bool const off  = onoff && strcmp(onoff, "off")  == 0;
	bool const dump = onoff && strcmp(onoff, "dump") == 0;
	if ((onoff && !on && !off && !dump) || ((off || dump) && !args.empty())
	 || (flight && !on))
		return usage(synopsis);

	/* the rest of the arguments, joined with spaces */
	Processes processes { };
	while (char const *arg = args.take())
		processes = processes.length() > 1 ? Processes(processes, " ", arg)
		                                   : Processes(arg);

	bool enabled = false;
	if (!with_node(deploy_path, "no model file: ", [&] (Node const &deploy) {
		deploy.for_each_sub_node("option", [&] (Node const &option) {
			if (option.attribute_value("name", Name()) == option_name)
				enabled = true; }); }))
		return FAILED;

	Processes current { };
	Size      current_flight { };
	with_node(option_path, "no option file: ", [&] (Node const &option) {
		option.for_each_sub_node("child", [&] (Node const &child) {
			child.with_optional_sub_node("config", [&] (Node const &config) {
				current        = config.attribute_value("processes", Processes());
				current_flight = config.attribute_value("flight",    Size()); }); }); });

	bool const flight_on = current_flight.length() > 1 && current_flight != "0";

	if (!onoff) {
		printf("%s%s%s%s%s\n", enabled ? "on" : "off",
		       enabled && flight_on ? " (flight recorder, " : "",
		       enabled && flight_on ? Size(current_flight, ")").string() : "",
		       current.length() > 1 ? ", components: " : "",
		       current.length() > 1 ? current.string() : "");
		return OK;
	}

	if (dump) {
		if (!enabled || !flight_on)
			return failed("no flight recorder: 'lf trace on --flight' first");

		if (!edit_hid(option_path, [&] (Hid_edit &edit) {
			edit.adjust({ "option | + child fxt_trace | + config | : dump" },
			            0u, [&] (unsigned v) { return v + 1; }); }))
			return FAILED;

		printf("flight recorder: a new file in /trace of the store\n");
		return OK;
	}

	if (on && enabled) {
		if (processes.length() > 1 || flight != flight_on)
			return failed("tracing is on: 'lf trace off' first");
		return OK;
	}

	if (on) {
		if (!edit_hid(option_path, [&] (Hid_edit &edit) {
			edit.adjust({ "option | + child fxt_trace | + config | : processes" },
			            Processes(), [&] (Processes const &) { return processes; });
			edit.adjust({ "option | + child fxt_trace | + config | : flight" },
			            Size(), [&] (Size const &) { return Size(flight ? flight_ram : "0"); }); }))
			return FAILED;

		if (!edit_hid(deploy_path, [&] (Hid_edit &edit) {
			edit.append("deploy", [&] (Genode::Generator &g) {
				g.node("option", [&] { g.attribute("name", option_name); }); }); }))
			return FAILED;

		if (flight)
			printf("flight recorder of %s: 'lf trace dump' writes the last %s\n",
			       processes.length() > 1 ? processes.string() : "every component",
			       flight_ram);
		else
			printf("tracing %s: a new file in /trace of the store\n",
			       processes.length() > 1 ? processes.string() : "every component");
	}

	if (off && enabled) {
		if (!edit_hid(deploy_path, [&] (Hid_edit &edit) {
			edit.remove({ "deploy | : option ", option_name }); }))
			return FAILED;
	}

	return OK;
}

#endif /* _TRACE_H_ */
