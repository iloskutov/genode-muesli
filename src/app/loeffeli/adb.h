/*
 * \brief  'lf adb tcp': adb over TCP on or off
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * adb over TCP is the option 'adb_tcp' of the deploy model
 * (/model/deploy, '+ option adb_tcp'). It is switched with the edits
 * sculpt_manager uses for options ('enable_option', 'disable_option' in
 * gems/src/app/sculpt_manager/main.cc). Switching it off from a shell that
 * runs over TCP (env ADB_TRANSPORT=tcp, set by the adb engine) cuts that
 * shell's connection, so it needs '--yes'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _ADB_H_
#define _ADB_H_

/* local includes */
#include <files.h>

namespace Loeffeli::Adb {

	static constexpr char const *synopsis =
		"lf adb tcp [on|off [--yes]] [--deploy <path>]";

	static constexpr char const *option_name = "adb_tcp";

	int command(Args &);
}


inline int Loeffeli::Adb::command(Args &args)
{
	using Name = Genode::String<64>;

	/* '--deploy' names another file than the model's, for tests */
	char const *deploy_path = "/model/deploy";
	if (!args.option("--deploy", deploy_path))
		return usage(synopsis);

	bool const yes = args.flag("--yes");

	char const * const what  = args.take();
	char const * const onoff = args.take();

	if (!what || strcmp(what, "tcp") != 0 || !args.empty())
		return usage(synopsis);

	bool const on  = onoff && strcmp(onoff, "on")  == 0;
	bool const off = onoff && strcmp(onoff, "off") == 0;
	if ((onoff && !on && !off) || (yes && !off))
		return usage(synopsis);

	bool enabled = false;
	if (!with_node(deploy_path, "no model file: ", [&] (Node const &deploy) {
		deploy.for_each_sub_node("option", [&] (Node const &option) {
			if (option.attribute_value("name", Name()) == option_name)
				enabled = true; }); }))
		return FAILED;

	if (!onoff) {
		printf("%s\n", enabled ? "on" : "off");
		return OK;
	}

	if (on && !enabled) {
		if (!edit_hid(deploy_path, [&] (Hid_edit &edit) {
			edit.append("deploy", [&] (Genode::Generator &g) {
				g.node("option", [&] { g.attribute("name", option_name); }); }); }))
			return FAILED;
	}

	if (off && enabled) {
		char const * const transport = getenv("ADB_TRANSPORT");
		if (!yes && transport && strcmp(transport, "tcp") == 0)
			return failed("this session runs over TCP; 'lf adb tcp off --yes' cuts it");

		if (!edit_hid(deploy_path, [&] (Hid_edit &edit) {
			edit.remove({ "deploy | : option ", option_name }); }))
			return FAILED;
	}

	return OK;
}

#endif /* _ADB_H_ */
