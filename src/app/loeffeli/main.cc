/*
 * \brief  Löffeli ('lf'), the command line of MüesliOS
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Bash runs it in an adb shell. It holds no state: it reads the model
 * (/model) and the reports (/report) and edits model files the way
 * sculpt_manager does. The first argument names the command group, each
 * group takes the rest ('Args'). Exit status: 0 success, 1 failure
 * (message on stderr), 2 usage error. It never reads stdin.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* local includes */
#include <args.h>
#include <components.h>
#include <log.h>
#include <adb.h>
#include <trace.h>
#include <status.h>
#include <partitions.h>
#include <configs.h>
#include <depot.h>
#include <install.h>
#include <profiles.h>
#include <wifi.h>
#include <network.h>
#include <data.h>
#include <gnss.h>
#include <cellid.h>
#include <proprietary.h>
#include <phone_data.h>
#include <lock.h>
#include <screen.h>
#include <input.h>
#include <reboot.h>
#include <apps.h>

namespace Loeffeli {

	struct Command
	{
		char const *name;
		char const *synopsis;
		char const *brief;
		int (*fn)(Args &);
	};

	static Command const commands[] = {
		{ "components", Components::synopsis,
		  "children of the runtime: state, RAM, caps, who relies on whom;\n      restart one, remove one of the deploy",
		  Components::command },
		{ "log", Log::synopsis,
		  "the last lines (default 50) of the system log, -f follows it",
		  Log::command },
		{ "adb", Adb::synopsis,
		  "adb over TCP: show, switch on or off",
		  Adb::command },
		{ "trace", Trace::synopsis,
		  "a trace of the system for Perfetto (/trace/<n>.fxt): show,\n      switch on or off, dump the flight recorder",
		  Trace::command },
		{ "status", Status::synopsis,
		  "whether Chacheli answers, the storage in use",
		  Status::command },
		{ "partitions", Partitions::synopsis,
		  "the known partitions: GPT entry, size, file system, state;\n      format one with an ext4 volume \"MUESLI\", use one as storage\n      or \"ram\" (leaves the one in use, e.g. to format it)",
		  Partitions::command },
		{ "configs", Configs::synopsis,
		  "model files that differ from the image: list them, save them\n      to the storage in use (config/<VERSION>/), copy the saved ones back",
		  Configs::command },
		{ "depot", Depot::synopsis,
		  "the depot providers: list them, add or remove one, download\n      their index anew; install a pkg with its routes, uninstall it;\n      remove the pkgs no child uses",
		  Depot::command },
		{ "profiles", Profiles::synopsis,
		  "saved deploys (Sculpt's presets): list them, save the deploy as\n      one, load one as the deploy, delete one",
		  Profiles::command },
		{ "wifi", Wifi::synopsis,
		  "the WiFi driver: switch it on or off, the access points of its\n      scan, connect to one (a saved one without passphrase), disconnect,\n      forget a saved one, the connection and IPv4 address",
		  Wifi::command },
		{ "data", Data::synopsis,
		  "mobile data: switch it on or off, its state and the network",
		  Data::command },
		{ "gnss", Gnss::synopsis,
		  "GNSS (location): switch it on or off, its fix, the satellites\n      in view",
		  Gnss::command },
		{ "cellid", Cellid::synopsis,
		  "the cell database of the location service: its cells per\n      country, import a file of OpenCellID downloaded by the user",
		  Cellid::command },
		{ "network", Network::synopsis,
		  "the wired network driver (on Qemu the second card): switch it\n      on or off, the uplink's IPv4 address",
		  Network::command },
		{ "lock", Lock::synopsis,
		  "the PIN of the lock screen: whether it is the image's, set it;\n      enter it on the PIN pad (dev image)",
		  Lock::command },
		{ "screen", Screen::synopsis,
		  "the idle timeout that turns the panel off and locks: show it,\n      set it in seconds or 'never'; a screenshot (dev image)",
		  Screen::command },
		{ "input", Input::synopsis,
		  "a tap, swipe, key or text like the user's (dev image)",
		  Input::command },
		{ "phone_data", Phone_data::synopsis,
		  "the data of this phone (NV, IMEIs, ...) in the storage: what is\n      there, list; import it from the phone's partitions, check it",
		  Phone_data::command },
		{ "proprietary", Proprietary::synopsis,
		  "the phone's proprietary files in the storage: what is there, list,\n      check; import a bundle made on the PC from a factory image",
		  Proprietary::command },
		{ "apps", Apps::synopsis,
		  "the UI apps of the launcher, running or not; start one as a tap\n      in the shell does, stop one lf started",
		  Apps::command },
		{ "reboot", Reboot::synopsis,
		  "reboot the device, into fastboot with 'bootloader' (as adb\n      reboot); leaves the storage in use first",
		  Reboot::command },
	};

	static void print_help(FILE *out)
	{
		fprintf(out, "Löffeli, the command line of MüesliOS\n\n");
		for (Command const &c : commands)
			fprintf(out, "  %s\n      %s\n", c.synopsis, c.brief);
		fprintf(out, "  lf help\n      this list\n");
	}
}


int main(int argc, char **argv)
{
	using namespace Loeffeli;

	char const * const group = argc > 1 ? argv[1] : nullptr;

	if (!group || strcmp(group, "help") == 0) {
		print_help(stdout);
		return OK;
	}

	for (Command const &c : commands) {
		if (strcmp(group, c.name) != 0)
			continue;
		Args args { argc, argv, 2 };
		return c.fn(args);
	}

	fprintf(stderr, "lf: unknown command '%s'\n\n", group);
	print_help(stderr);
	return USAGE;
}
