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
		"lf trace [on [<component>[, ...]]|off] [--deploy <path>] [--option <path>]";

	static constexpr char const *option_name = "fxt_trace";

	int command(Args &);
}


inline int Loeffeli::Trace::command(Args &args)
{
	using Name      = Genode::String<64>;
	using Processes = Genode::String<512>;

	/* '--deploy' and '--option' name other files than the model's, for tests */
	char const *deploy_path = "/model/deploy";
	char const *option_path = "/model/option/fxt_trace";
	if (!args.option("--deploy", deploy_path) || !args.option("--option", option_path))
		return usage(synopsis);

	char const * const onoff = args.take();

	bool const on  = onoff && strcmp(onoff, "on")  == 0;
	bool const off = onoff && strcmp(onoff, "off") == 0;
	if ((onoff && !on && !off) || (off && !args.empty()))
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

	if (!onoff) {
		Processes current { };
		with_node(option_path, "no option file: ", [&] (Node const &option) {
			option.for_each_sub_node("child", [&] (Node const &child) {
				child.with_optional_sub_node("config", [&] (Node const &config) {
					current = config.attribute_value("processes", Processes()); }); }); });
		printf("%s%s%s\n", enabled ? "on" : "off",
		       current.length() > 1 ? ", components: " : "",
		       current.length() > 1 ? current.string() : "");
		return OK;
	}

	if (on && enabled) {
		if (processes.length() > 1)
			return failed("tracing is on: 'lf trace off' first");
		return OK;
	}

	if (on) {
		if (!edit_hid(option_path, [&] (Hid_edit &edit) {
			edit.adjust({ "option | + child fxt_trace | + config | : processes" },
			            Processes(), [&] (Processes const &) { return processes; }); }))
			return FAILED;

		if (!edit_hid(deploy_path, [&] (Hid_edit &edit) {
			edit.append("deploy", [&] (Genode::Generator &g) {
				g.node("option", [&] { g.attribute("name", option_name); }); }); }))
			return FAILED;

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
