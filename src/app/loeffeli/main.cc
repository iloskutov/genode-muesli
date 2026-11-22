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

namespace Loeffeli {

	static void print_help(FILE *out)
	{
		fprintf(out, "Löffeli, the command line of MüesliOS\n\n");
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

	fprintf(stderr, "lf: unknown command '%s'\n\n", group);
	print_help(stderr);
	return USAGE;
}
