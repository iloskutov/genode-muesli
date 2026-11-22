/*
 * \brief  Command-line arguments and exit codes of Löffeli
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * A command takes its words, flags and options from 'Args' in any order;
 * what it takes is removed, so arguments left over at the end are a usage
 * error.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _ARGS_H_
#define _ARGS_H_

/* libc includes */
#include <stdio.h>
#include <string.h>

namespace Loeffeli {

	enum Exit { OK = 0, FAILED = 1, USAGE = 2 };

	class Args;

	/**
	 * Print the usage of a command on stderr
	 *
	 * \return  'USAGE', the exit code of a usage error
	 */
	static inline int usage(char const *synopsis)
	{
		fprintf(stderr, "usage: %s\n", synopsis);
		return USAGE;
	}

	/**
	 * Print a failure message on stderr
	 *
	 * \return  'FAILED'
	 */
	static inline int failed(char const *msg, char const *arg = "")
	{
		fprintf(stderr, "%s%s\n", msg, arg);
		return FAILED;
	}
}


class Loeffeli::Args
{
	private:

		enum { MAX = 32 };

		char const *_arg[MAX] { };

		unsigned _count = 0;

		bool _overflow = false;

		void _remove(unsigned i)
		{
			for (; i + 1 < _count; i++)
				_arg[i] = _arg[i + 1];
			_count--;
		}

	public:

		/**
		 * Constructor
		 *
		 * \param first  index of the first argument to take
		 */
		Args(int argc, char **argv, int first)
		{
			for (int i = first; i < argc; i++)
				if (_count < MAX) _arg[_count++] = argv[i];
				else              _overflow = true;
		}

		/**
		 * Take the next word, nullptr if none is left
		 */
		char const *take()
		{
			if (!_count) return nullptr;
			char const *arg = _arg[0];
			_remove(0);
			return arg;
		}

		/**
		 * Take every occurrence of 'flag', return true if there was one
		 */
		bool flag(char const *flag)
		{
			bool found = false;
			for (unsigned i = 0; i < _count; )
				if (strcmp(_arg[i], flag) == 0) { _remove(i); found = true; }
				else i++;
			return found;
		}

		/**
		 * Take 'option' and its value
		 *
		 * \param value  the value if the option is given, else unchanged
		 * \return       false if the option lacks its value
		 */
		bool option(char const *option, char const *&value)
		{
			for (unsigned i = 0; i < _count; i++) {
				if (strcmp(_arg[i], option) != 0)
					continue;
				if (i + 1 >= _count)
					return false;
				value = _arg[i + 1];
				_remove(i);
				_remove(i);
				return true;
			}
			return true;
		}

		/**
		 * Return true if no argument is left (or there were too many)
		 */
		bool empty() const { return _count == 0 && !_overflow; }
};

#endif /* _ARGS_H_ */
