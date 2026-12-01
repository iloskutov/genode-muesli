/*
 * \brief  'lf apps': the UI apps of the launcher, start and stop one
 * \author Ivan Loskutov
 * \date   2026-11-28
 *
 *   lf apps [start <name> | stop <name>]
 *
 * Without arguments the apps of the catalog (/model/catalog) with their
 * title, 'running' if /model/option/apps has their child. 'start' runs an
 * app as a tap in the shell does, by Chacheli (request 'app_start',
 * chacheli/apps.h), 'stop' ends an app that lf started (request
 * 'app_stop'); an app the shell started is closed in the shell.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _APPS_H_
#define _APPS_H_

/* local includes */
#include <files.h>
#include <request.h>

namespace Loeffeli::Apps {

	static constexpr char const *synopsis = "lf apps [start <name> | stop <name>]";

	int command(Args &);
}


inline int Loeffeli::Apps::command(Args &args)
{
	using Name = Genode::String<64>;

	char const * const action = args.take();
	char const * const name   = action ? args.take() : nullptr;

	if (!args.empty() || (action && !name)
	 || (action && strcmp(action, "start") && strcmp(action, "stop")))
		return usage(synopsis);

	if (action) {
		Text message { };
		if (lf_request(!strcmp(action, "start") ? "app_start" : "app_stop",
		               { "name", name }, 10, message) != OK)
			return failed(message.string());
		printf("%s\n", message.string());
		return OK;
	}

	Buffer catalog { }, option { };
	if (!read_file("/model/catalog", catalog))
		return failed("cannot read /model/catalog");
	bool const has_option = read_file("/model/option/apps", option);

	Node(catalog.span()).for_each_sub_node("app", [&] (Node const &app) {
		Name const app_name = app.attribute_value("name", Name());
		bool running = false;
		if (has_option)
			Node(option.span()).for_each_sub_node("child", [&] (Node const &child) {
				if (child.attribute_value("name", Name()) == app_name)
					running = true; });
		printf("%-20s %-24s %s\n", app_name.string(),
		       app.attribute_value("title", Name()).string(),
		       running ? "running" : "");
	});
	return OK;
}

#endif /* _APPS_H_ */
