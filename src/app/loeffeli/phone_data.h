/*
 * \brief  'lf phone_data': the data of this phone in the storage
 * \author Ivan Loskutov
 * \date   2026-11-21
 *
 *   lf phone_data             whether /data/device holds the phone's data:
 *                             the number of files and their size
 *   lf phone_data import [--yes]
 *                             one request 'phone_data_import' to Chacheli
 *                             (chacheli/phone_data.h): reads the NV, the CP
 *                             signature, the modem's replay region, the
 *                             IMEIs, the RF ID, the kernel command line, the
 *                             bootconfig and the modem's firmware version
 *                             from the phone's partitions and the boot
 *                             loader's device tree into /data/device; existing data is replaced
 *                             with '--yes' or after a question on a terminal
 *   lf phone_data list        every file with its size
 *   lf phone_data check       one request 'phone_data_check': the
 *                             partitions read again and compared with
 *                             /data/device
 *
 * The data belongs to this phone: lf shows paths and
 * sizes, never the content.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PHONE_DATA_H_
#define _PHONE_DATA_H_

/* libc includes */
#include <sys/stat.h>

/* local includes */
#include <request.h>
#include <prompt.h>

namespace Loeffeli::Phone_data {

	static constexpr char const *synopsis =
		"lf phone_data [import [--yes] | list | check]";

	static constexpr char const *root     = "/data/device";
	static constexpr char const *manifest = "/data/device/MANIFEST";

	static constexpr unsigned TIMEOUT_S = 600 + 60;

	using Word = Genode::String<256>;

	int command(Args &);
	int show();
	int import(bool yes);
	int list();
	int check();

	/**
	 * Call 'fn(size, path)' for each 'file <sha256> <size> <path>' line
	 */
	static inline void for_each_file(Buffer const &buffer, auto const &fn)
	{
		Span const s = buffer.span();
		char const *p = s.start, *end = s.start + s.num_bytes;
		while (p < end) {
			char const *e = p;
			while (e < end && *e != '\n') e++;

			Word words[4] { };
			unsigned n = 0;
			for (char const *w = p; w < e && n < 4; ) {
				while (w < e && *w == ' ') w++;
				char const *we = w;
				while (we < e && *we != ' ') we++;
				if (we > w) words[n++] = Word(Genode::Cstring(w, size_t(we - w)));
				w = we;
			}
			if (n == 4 && words[0] == "file")
				fn(strtoull(words[2].string(), nullptr, 10), words[3]);

			p = e + 1;
		}
	}

	static inline int _run(char const *action)
	{
		Text message { };
		if (lf_request(action, Request_attr { }, TIMEOUT_S, message) != OK)
			return failed(message.string());

		printf("%s\n", message.string());
		return OK;
	}
}


inline int Loeffeli::Phone_data::command(Args &args)
{
	char const * const sub = args.take();
	if (!sub)
		return args.empty() ? show() : usage(synopsis);

	bool const yes = args.flag("--yes");

	if (!args.empty())
		return usage(synopsis);

	if (strcmp(sub, "import") == 0) return import(yes);
	if (yes)                        return usage(synopsis);
	if (strcmp(sub, "list")   == 0) return list();
	if (strcmp(sub, "check")  == 0) return check();
	return usage(synopsis);
}


inline int Loeffeli::Phone_data::show()
{
	Buffer buffer { };
	if (!read_file(manifest, buffer)) {
		printf("no phone data: run 'lf phone_data import'\n");
		return OK;
	}
	unsigned files = 0;
	unsigned long long bytes = 0;
	for_each_file(buffer, [&] (unsigned long long size, Word const &) {
		files++; bytes += size; });

	printf("phone data: %u files (%llu KiB) in %s\n", files, (bytes + 1023)/1024, root);
	return OK;
}


inline int Loeffeli::Phone_data::import(bool yes)
{
	struct stat st { };
	if (stat(root, &st) == 0 && !yes) {
		if (!terminal())
			return failed("refusing to replace /data/device without --yes");
		if (!confirmed("replace the phone data?"))
			return failed("not imported");
	}
	return _run("phone_data_import");
}


inline int Loeffeli::Phone_data::list()
{
	Buffer buffer { };
	if (!read_file(manifest, buffer))
		return failed("no phone data: run 'lf phone_data import'");

	for_each_file(buffer, [&] (unsigned long long size, Word const &path) {
		struct stat st { };
		bool const there = stat(Word(root, "/", path).string(), &st) == 0;
		printf("%10llu  %s%s\n", size, path.string(), there ? "" : " (missing)"); });
	return OK;
}


inline int Loeffeli::Phone_data::check()
{
	Buffer buffer { };
	if (!read_file(manifest, buffer))
		return failed("no phone data: run 'lf phone_data import'");

	return _run("phone_data_check");
}

#endif /* _PHONE_DATA_H_ */
