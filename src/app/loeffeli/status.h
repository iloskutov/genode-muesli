/*
 * \brief  'lf status': is Chacheli up, which storage is in use
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Chacheli is up if it answers a 'ping' request. The storage in use is
 * the 'used' attribute of Chacheli's report /report/chacheli/storage,
 * 'ram' without the report.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _STATUS_H_
#define _STATUS_H_

/* local includes */
#include <request.h>

namespace Loeffeli::Status {

	static constexpr char const *synopsis = "lf status [--timeout <seconds>]";

	int command(Args &);
}


inline int Loeffeli::Status::command(Args &args)
{
	char const *timeout_arg = "60";
	if (!args.option("--timeout", timeout_arg) || !args.empty())
		return usage(synopsis);

	char *end = nullptr;
	unsigned long const timeout_s = strtoul(timeout_arg, &end, 10);
	if (!*timeout_arg || *end || timeout_arg[0] == '-' || !timeout_s
	 || timeout_s > 3600)
		return usage(synopsis);

	Text message { };
	if (lf_request("ping", { }, unsigned(timeout_s), message) != OK)
		return failed(message.string());

	Text used { "ram" };
	Buffer buffer { };
	if (read_file("/report/chacheli/storage", buffer))
		used = Node(buffer.span()).attribute_value("used", used);

	printf("chacheli: running\nstorage: %s\n", used.string());
	return OK;
}

#endif /* _STATUS_H_ */
