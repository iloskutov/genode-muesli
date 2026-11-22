/*
 * \brief  Questions of Löffeli on the terminal
 * \author Ivan Loskutov
 * \date   2026-10-25
 *
 * A command asks only if stdin is a terminal: isatty, and in an adb shell
 * the env ADB_PTY (the libc takes every Terminal for a tty, a one-shot
 * 'adb shell <cmd>' has no pty). Without one it refuses, every question
 * has a flag ('--yes').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PROMPT_H_
#define _PROMPT_H_

/* libc includes */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace Loeffeli {

	static inline bool terminal()
	{
		char const * const pty = getenv("ADB_PTY");
		return isatty(0) && !(pty && strcmp(pty, "no") == 0);
	}

	/**
	 * Ask '<question> [y/N]' on the terminal
	 *
	 * \return  true if the answer is 'y' or 'yes'
	 */
	static inline bool confirmed(char const *question)
	{
		printf("%s [y/N] ", question);
		fflush(stdout);

		/* a line ends with LF, or CR from a terminal in raw mode */
		char   answer[16] { };
		size_t len = 0;
		for (char c = 0; read(0, &c, 1) == 1 && c != '\n' && c != '\r'; )
			if (len + 1 < sizeof(answer))
				answer[len++] = char(tolower(c));

		return strcmp(answer, "y") == 0 || strcmp(answer, "yes") == 0;
	}
}

#endif /* _PROMPT_H_ */
