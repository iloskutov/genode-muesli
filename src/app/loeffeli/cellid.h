/*
 * \brief  'lf cellid': the cell database from the user's download of
 *         OpenCellID
 * \date   2026-12-19
 *
 *   lf cellid [status]         the cells of the database per country (MCC)
 *                              and the last import, from the channel
 *                              /report/channel/cell_db of cellid_import
 *                              (pkg cellid)
 *   lf cellid import <file>    a file of OpenCellID (e.g. /data/228.csv.gz,
 *                              pushed with adb) into the database: copied
 *                              into the import directory /data/location/
 *                              import, which cellid_import watches; waits
 *                              until it took the file, prints its outcome
 *
 * OpenCellID's files need the user's own key: the user downloads them on
 * the PC, MüesliOS never ships them. A file again, a newer country file or
 * a daily diff updates the database.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _CELLID_H_
#define _CELLID_H_

/* libc includes */
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* local includes */
#include <files.h>

namespace Loeffeli::Cellid {

	static constexpr char const *synopsis   = "lf cellid [status | import <file>]";
	static constexpr char const *state_path = "/report/channel/cell_db";
	static constexpr char const *import_dir = "/data/location/import";

	static constexpr unsigned IMPORT_TIMEOUT_S = 1800;

	using Value = Genode::String<160>;

	int command(Args &);
	int status();
	int import(char const *file);
}


inline int Loeffeli::Cellid::command(Args &args)
{
	char const * const sub = args.take();

	if (!sub || strcmp(sub, "status") == 0) {
		if (!args.empty()) return usage(synopsis);
		return status();
	}
	if (strcmp(sub, "import") == 0) {
		char const * const file = args.take();
		if (!file || !args.empty()) return usage(synopsis);
		return import(file);
	}
	return usage(synopsis);
}


inline int Loeffeli::Cellid::status()
{
	Buffer buffer { };
	if (!read_file(state_path, buffer))
		return failed("no cell database service (install the pkg cellid), no ", state_path);

	Node const db { buffer.span() };
	printf("cells: %llu\n", db.attribute_value("cells", 0ULL));
	db.for_each_sub_node("country", [&] (Node const &c) {
		printf("  mcc %u: %llu cells\n", c.attribute_value("mcc", 0U),
		       c.attribute_value("cells", 0ULL)); });

	db.with_optional_sub_node("import", [&] (Node const &i) {
		printf("last import: %s, %s",
		       i.attribute_value("file",  Value()).string(),
		       i.attribute_value("state", Value()).string());
		Value const error = i.attribute_value("error", Value());
		if (error.valid())
			printf(" (%s)", error.string());
		printf(", %u rows, %u added, %u changed, %u skipped\n",
		       i.attribute_value("rows",    0U), i.attribute_value("added",   0U),
		       i.attribute_value("changed", 0U), i.attribute_value("skipped", 0U));
	});

	db.with_optional_sub_node("attribution", [&] (Node const &a) {
		printf("%s\n", a.attribute_value("text", Value()).string()); });
	return OK;
}


inline int Loeffeli::Cellid::import(char const *file)
{
	struct stat st { };
	if (stat(file, &st) != 0 || !S_ISREG(st.st_mode))
		return failed("no such file: ", file);
	if (stat(import_dir, &st) != 0)
		return failed("no import directory (install the pkg cellid), no ", import_dir);

	char const *slash = strrchr(file, '/');
	char const *base  = slash ? slash + 1 : file;
	if (base[0] == '.')
		return failed("a hidden file is not imported: ", base);

	/* the seq of the state before, to tell the import's report from older ones */
	unsigned seq_before = 0;
	{
		Buffer buffer { };
		if (read_file(state_path, buffer))
			seq_before = Node(buffer.span()).attribute_value("seq", 0U);
	}

	/* copied under a hidden name, which cellid_import skips, then renamed */
	Value const part { import_dir, "/.", base };
	Value const dest { import_dir, "/", base };
	{
		int const in  = open(file, O_RDONLY);
		int const out = open(part.string(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
		bool ok = in >= 0 && out >= 0;
		static char buf[64*1024];
		for (ssize_t n; ok && (n = read(in, buf, sizeof(buf))) > 0; )
			ok = write(out, buf, size_t(n)) == n;
		if (in  >= 0) close(in);
		if (out >= 0) close(out);
		if (!ok || rename(part.string(), dest.string()) != 0) {
			unlink(part.string());
			return failed("cannot copy the file to ", import_dir);
		}
	}
	printf("importing %s ...\n", base);

	/* cellid_import removes the file once it took it, then reports */
	for (unsigned i = 0; i < IMPORT_TIMEOUT_S*2; i++) {
		usleep(500*1000);
		if (stat(dest.string(), &st) == 0)
			continue;

		Buffer buffer { };
		if (!read_file(state_path, buffer))
			continue;
		Node const db { buffer.span() };
		if (db.attribute_value("seq", 0U) == seq_before)
			continue;

		int result = OK;
		db.with_optional_sub_node("import", [&] (Node const &imp) {
			if (imp.attribute_value("state", Value()) == "failed")
				result = failed("import failed: ",
				                imp.attribute_value("error", Value()).string());
		});
		if (result != OK)
			return result;
		return status();
	}
	return failed("no answer of cellid_import, the file stays in ", import_dir);
}

#endif /* _CELLID_H_ */
