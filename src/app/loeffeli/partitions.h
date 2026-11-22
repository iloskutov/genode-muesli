/*
 * \brief  'lf partitions': the known partitions and what they hold
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Prints Chacheli's report /report/chacheli/storage (chacheli/storage.h),
 * one line per partition and the storage in use:
 *
 *   store    #1  40.0G  ext4 "MUESLI"  idle
 *   nosuch   -  -  unknown  missing
 *   storage: ram
 *
 * Columns: name (padded), GPT entry, size, file system with the volume
 * label if it has one, state. A partition the GPT does not have shows
 * '-' for entry and size.
 *
 * 'lf partitions use <P>' asks Chacheli to use the ext4 volume "MUESLI" of
 * P as storage (request 'use', default_fs_rw: /data of the adb shells,
 * the depot, config/<VERSION>/ restored into /model). It returns once
 * Chacheli accepted: the switch restarts tcp_adb, the shell lf runs in.
 * 'lf partitions use ram' leaves the partition in use (storage ram_fs),
 * the way to format it.
 *
 * 'lf partitions format <P> [--yes]' asks Chacheli to make an ext4 volume
 * "MUESLI" on P (request 'format') and waits until it is done. Without
 * '--yes' it asks on a terminal first and refuses without one
 * ('prompt.h').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _PARTITIONS_H_
#define _PARTITIONS_H_

/* local includes */
#include <components.h>
#include <prompt.h>
#include <request.h>

namespace Loeffeli::Partitions {

	static constexpr char const *synopsis =
		"lf partitions [format <name> [--yes] | use <name>|ram]";

	static constexpr char const *storage_path = "/report/chacheli/storage";

	/* a format wipes and reads back the whole partition */
	static constexpr unsigned FORMAT_TIMEOUT_S = 900;

	using Name = Genode::String<64>;

	int command(Args &);
	int list();
	int format(char const *name, bool yes);
	int use(char const *name);

	/**
	 * Size of partition 'name' as 'lf partitions' prints it, '-' if unknown
	 */
	static inline void size_of(char const *name, char (&size)[16])
	{
		snprintf(size, sizeof(size), "-");

		Buffer buffer { };
		if (!read_file(storage_path, buffer))
			return;

		Node(buffer.span()).for_each_sub_node("partition", [&] (Node const &p) {
			if (p.attribute_value("name", Name()) == name && p.has_attribute("number"))
				Components::Entry::format_bytes(size,
					size_t(p.attribute_value("blocks", 0ull)
					     * p.attribute_value("block_size", 0ull))); });
	}
}


inline int Loeffeli::Partitions::command(Args &args)
{
	bool        const yes = args.flag("--yes");
	char const *const sub = args.take();
	if (!sub)
		return yes ? usage(synopsis) : list();

	if (strcmp(sub, "format") == 0) {
		char const * const name = args.take();
		if (!name || !args.empty())
			return usage(synopsis);
		return format(name, yes);
	}

	if (strcmp(sub, "use") == 0) {
		char const * const name = args.take();
		if (!name || yes || !args.empty())
			return usage(synopsis);
		return use(name);
	}

	return usage(synopsis);
}


inline int Loeffeli::Partitions::use(char const *name)
{
	Text message { };
	bool running = false;
	if (lf_request("use", { "partition", name }, 60, message, &running) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	if (running)
		printf("adb may reconnect\n");
	return OK;
}


inline int Loeffeli::Partitions::format(char const *name, bool yes)
{
	if (!yes) {
		if (!terminal())
			return failed("refusing to format without --yes");

		char size[16];
		size_of(name, size);
		if (!confirmed(Text("format ", name, " (", (char const *)size,
		                    ")? all data on it is lost").string()))
			return failed("not formatted");
	}

	Text message { };
	if (lf_request("format", { "partition", name }, FORMAT_TIMEOUT_S, message) != OK)
		return failed(message.string());

	printf("%s\n", message.string());
	return OK;
}


inline int Loeffeli::Partitions::list()
{
	Buffer buffer { };
	if (!read_file(storage_path, buffer))
		return failed("no report yet: ", storage_path);

	using Text = Genode::String<32>;

	Node const storage { buffer.span() };

	/* width of the name column */
	int width = 0;
	storage.for_each_sub_node("partition", [&] (Node const &p) {
		width = Genode::max(width, int(p.attribute_value("name", Name()).length()) - 1); });

	storage.for_each_sub_node("partition", [&] (Node const &p) {

		char number[16] = "-", size[16] = "-";
		if (p.has_attribute("number")) {
			snprintf(number, sizeof(number), "#%u", p.attribute_value("number", 0u));
			Components::Entry::format_bytes(size,
				size_t(p.attribute_value("blocks", 0ull)
				     * p.attribute_value("block_size", 0ull)));
		}

		Text const label = p.attribute_value("label", Text());

		printf("%-*s  %s  %s  %s%s%s%s  %s\n", width,
		       p.attribute_value("name", Name()).string(), number, size,
		       p.attribute_value("fs", Text("unknown")).string(),
		       label.length() > 1 ? " \"" : "", label.string(),
		       label.length() > 1 ? "\"" : "",
		       p.attribute_value("state", Text()).string());
	});

	printf("storage: %s\n", storage.attribute_value("used", Text("ram")).string());
	return OK;
}

#endif /* _PARTITIONS_H_ */
