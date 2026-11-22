/*
 * \brief  'lf log': the end of the system log, '-f' follows it
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * The system log is /report/log (the report child's vfs_ram_log, the
 * runtime's children log into it). Only its last WINDOW bytes are read
 * (the ram_log keeps 1 MiB; evicted bytes read as zeros and are skipped).
 * '-f' polls the file every 200 ms and prints the whole lines appended,
 * with the resync rule of mueslios/log_follow.h when the file shrinks or
 * is replaced; it runs until the shell child ends (adb closes the stream)
 * and never reads stdin. '--file' names another file (the check).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _LOG_H_
#define _LOG_H_

/* MüesliOS includes */
#include <mueslios/log_follow.h>

/* libc includes */
#include <sys/stat.h>

/* local includes */
#include <files.h>

namespace Loeffeli::Log {

	static constexpr char const *synopsis =
		"lf log [-n <lines>] [-f] [--file <path>]";

	using namespace Mueslios::Log_follow;

	bool file_size(char const *, offset_t &);
	bool read_range(char const *, offset_t, offset_t, Buffer &);
	int  follow(char const *, unsigned long);
	int  command(Args &);
}


inline bool Loeffeli::Log::file_size(char const *path, offset_t &size)
{
	struct stat st { };
	if (stat(path, &st) != 0)
		return false;
	size = offset_t(st.st_size);
	return true;
}


/**
 * Read the bytes [from, to) of the file at 'path'
 *
 * Fewer if the file is shorter now.
 *
 * \return  false if the file is missing or cannot be read
 */
inline bool Loeffeli::Log::read_range(char const *path, offset_t from,
                                      offset_t to, Buffer &buffer)
{
	buffer.clear();

	int const fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;

	size_t const want = to > from ? size_t(to - from) : 0;
	bool ok = lseek(fd, off_t(from), SEEK_SET) == off_t(from) && buffer.reserve(want);
	while (ok && buffer.size() < want) {
		ssize_t const n = read(fd, buffer.free_space(), want - buffer.size());
		if (n < 0) ok = false;
		if (n <= 0) break;
		buffer.advance(size_t(n));
	}
	close(fd);
	return ok;
}


inline int Loeffeli::Log::follow(char const *path, unsigned long lines)
{
	Follow follow { };
	Buffer buffer { };

	/* prints a range, false if stdout is gone */
	auto print = [&] (Range const &range) {
		if (range.restarted)
			fputs(RESTARTED, stdout);
		fwrite(buffer.start() + range.start, 1, range.end - range.start, stdout);
		return fflush(stdout) == 0;
	};

	offset_t size = 0;
	if (!file_size(path, size) || !size ||
	    !read_range(path, follow.resync_from(size), size, buffer))
		return failed("no report yet: ", path);

	if (!print(follow.start(buffer.start(), buffer.size(),
	                        follow.resync_from(size), lines)))
		return OK;

	for (;;) {
		usleep(200*1000);

		if (!file_size(path, size) || !follow.changed(size))
			continue;

		offset_t from = follow.poll_from(size);
		if (!read_range(path, from, size, buffer))
			continue;

		Range range { };
		if (!follow.poll(buffer.start(), buffer.size(), from, range)) {
			if (from != follow.resync_from(size)) {
				from = follow.resync_from(size);
				if (!read_range(path, from, size, buffer))
					continue;
			}
			range = follow.resync(buffer.start(), buffer.size(), from);
		}
		if (!print(range))
			return OK;
	}
}


inline int Loeffeli::Log::command(Args &args)
{
	char const *path = "/report/log";

	char const *lines_arg = "50";
	bool const follow_flag = args.flag("-f");
	if (!args.option("-n", lines_arg) || !args.option("--file", path) || !args.empty())
		return usage(synopsis);

	char *end = nullptr;
	unsigned long const lines = strtoul(lines_arg, &end, 10);
	if (!*lines_arg || *end || lines_arg[0] == '-')
		return usage(synopsis);

	if (follow_flag)
		return follow(path, lines);

	offset_t size = 0;
	if (!file_size(path, size) || !size)
		return failed("no report yet: ", path);

	Buffer buffer { };
	offset_t const from = Follow { }.resync_from(size);
	if (!read_range(path, from, size, buffer) || !buffer.size())
		return failed("no report yet: ", path);

	char const * const start = buffer.start();
	size_t const       n     = buffer.size();

	size_t const valid = valid_start(start, n, from > 0);
	size_t const pos   = tail(start, valid, n, lines);

	fwrite(start + pos, 1, n - pos, stdout);
	if (pos < n && start[n - 1] != '\n')
		fputc('\n', stdout);

	return OK;
}

#endif /* _LOG_H_ */
