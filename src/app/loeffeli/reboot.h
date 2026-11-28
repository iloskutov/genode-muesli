/*
 * \brief  'lf reboot': reboot the device
 * \author Ivan Loskutov
 * \date   2026-11-28
 *
 *   lf reboot [bootloader] [--yes]
 *
 * As 'adb reboot [bootloader]', which runs it. Asks Chacheli to reboot the
 * device (request 'reboot', with 'name:
 * bootloader' into the boot loader's fastboot). Chacheli first leaves the
 * partition in use, which restarts the adb shell lf runs in, and then
 * writes the system state the board's reset driver acts on. lf returns
 * once Chacheli accepted. Without '--yes' it asks on a terminal first and
 * refuses without one ('prompt.h'): a change to /model not saved by
 * 'lf configs save' is lost.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _REBOOT_H_
#define _REBOOT_H_

/* local includes */
#include <prompt.h>
#include <request.h>

namespace Loeffeli::Reboot {

	static constexpr char const *synopsis = "lf reboot [bootloader] [--yes]";

	int command(Args &);
}


inline int Loeffeli::Reboot::command(Args &args)
{
	bool        const yes    = args.flag("--yes");
	char const *const reason = args.take();

	if (!args.empty() || (reason && strcmp(reason, "bootloader") != 0))
		return usage(synopsis);

	if (!yes) {
		if (!terminal())
			return failed("refusing to reboot without --yes");

		if (!confirmed("reboot? changes not saved by 'lf configs save' are lost"))
			return failed("not rebooted");
	}

	Text message { };
	bool running = false;
	if (lf_request("reboot", { reason ? "name" : nullptr, reason }, 60, message, &running) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	if (running)
		printf("the device reboots once the storage is left\n");
	return OK;
}

#endif /* _RESET_H_ */
