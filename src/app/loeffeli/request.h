/*
 * \brief  Requests of Löffeli to Chacheli
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Löffeli writes the request to /model/request and polls Chacheli's
 * answer in /report/chacheli/request every 100 ms (protocol:
 * chacheli/request.h). A request that another client overwrote before
 * Chacheli read it gets no answer: once /model/request holds another id
 * and none came for 2 s, it counts as 'chacheli busy'.
 *
 * Ids: one above the highest id in the answers, in /model/request and in
 * the hint /tmp/lf_ids/last, claimed with an mkdir of /tmp/lf_ids/<id>
 * (atomic in the shell's VFS, the next id if it exists), so concurrent lf
 * processes never share one. The clocks give no unique value: in Genode's
 * libc CLOCK_MONOTONIC is the uptime of the component (each lf is a new
 * one) and the real time comes from a fixed RTC, a random id from them
 * repeated and lf took the answer of an earlier request. Answers repeat
 * the request's 'action', 'partition', 'user' and 'pkg' (Chacheli's
 * 'Request::Echo'); an answer counts only if they match as well.
 *
 * 'lf_request_node' sends a request whose attributes and sub nodes a
 * function generates and hands the answer node (with its payload) to
 * another one ('lf depot install').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _REQUEST_H_
#define _REQUEST_H_

/* libc includes */
#include <errno.h>
#include <sys/stat.h>
#include <time.h>

/* local includes */
#include <files.h>

namespace Loeffeli {

	using Text = Genode::String<128>;

	/**
	 * Attribute of a request besides 'id' and 'action', e.g. 'partition'
	 */
	struct Request_attr
	{
		char const *name  = nullptr;  /* none if nullptr */
		char const *value = nullptr;
	};

	int lf_request(char const *action, Request_attr attr,
	               unsigned timeout_s, Text &message,
	               bool *running = nullptr);

	int lf_request_node(char const *action, auto const &gen_fn,
	                    unsigned timeout_s, Text &message, auto const &answer_fn);
}


namespace Loeffeli::Request_detail {

	using Id = unsigned long;

	static constexpr char const *request_path = "/model/request";
	static constexpr char const *answer_path  = "/report/chacheli/request";
	static constexpr char const *ids_dir      = "/tmp/lf_ids";

	static constexpr unsigned long POLL_MS = 100, LOST_MS = 2000;

	static inline unsigned long now_ms()
	{
		timespec t { };
		clock_gettime(CLOCK_MONOTONIC, &t);
		return (unsigned long)t.tv_sec*1000 + (unsigned long)t.tv_nsec/1000000;
	}

	/**
	 * Return the id of the request in /model/request, 0 if none
	 */
	static inline Id current_request()
	{
		Buffer buffer { };
		if (!read_file(request_path, buffer))
			return 0;
		return Node(buffer.span()).attribute_value("id", Id(0));
	}

	/**
	 * Attributes of a request that its answer repeats
	 */
	struct Echo
	{
		using Value = Genode::String<256>;

		Value action, partition, user, pkg;

		static Echo from_node(Node const &node)
		{
			return { .action    = node.attribute_value("action",    Value()),
			         .partition = node.attribute_value("partition", Value()),
			         .user      = node.attribute_value("user",      Value()),
			         .pkg       = node.attribute_value("pkg",       Value()) };
		}

		/**
		 * Return true if 'answer' repeats the attributes of the request
		 */
		bool matches(Node const &answer) const
		{
			Echo const other = from_node(answer);

			auto same = [] (Value const &sent, Value const &echoed) {
				return !sent.valid() || sent == echoed; };

			return action == other.action && same(partition, other.partition)
			    && same(user, other.user) && same(pkg, other.pkg);
		}
	};

	/**
	 * Highest id in the answers and in /model/request
	 */
	static inline Id highest_seen()
	{
		Id result = current_request();

		Buffer buffer { };
		if (!read_file(answer_path, buffer))
			return result;

		auto take = [&] (Node const &node) {
			result = Genode::max(result, node.attribute_value("id", Id(0))); };

		Node const report { buffer.span() };
		take(report);
		report.for_each_sub_node("request", take);
		return result;
	}

	/**
	 * A new request id, distinct from those of other lf processes
	 */
	static inline Id new_id()
	{
		using Path = Genode::String<64>;

		/* claims older than this are removed, nobody counts from them */
		static constexpr Id KEEP = 64, TRIES = 1000;

		Path const hint_path(ids_dir, "/last");

		Id base = highest_seen();

		Buffer hint { };
		if (read_file(hint_path.string(), hint)) {
			char num[24] { };
			memcpy(num, hint.start(), Genode::min(hint.size(), sizeof(num) - 1));
			base = Genode::max(base, Id(strtoul(num, nullptr, 10)));
		}

		mkdir(ids_dir, 0755);

		for (Id id = base + 1; id <= base + TRIES; id++) {

			if (mkdir(Path(ids_dir, "/", id).string(), 0755) != 0) {
				if (errno == EEXIST)
					continue;
				break;  /* no /tmp: unique against the ids seen only */
			}

			char num[24] { };
			int const n = snprintf(num, sizeof(num), "%lu\n", id);
			write_file(hint_path.string(), { num, size_t(n) });

			if (id > KEEP)
				rmdir(Path(ids_dir, "/", id - KEEP).string());
			return id;
		}
		return base + 1;
	}

	/**
	 * Look up the answer for 'id' in /report/chacheli/request, call
	 * 'fn(node)' with it
	 *
	 * \param echo  attributes the answer must repeat
	 * \return      false if there is none (yet)
	 */
	static inline bool answer(Id id, Echo const &echo, auto const &fn)
	{
		Buffer buffer { };
		if (!read_file(answer_path, buffer))
			return false;

		bool found = false;
		auto check = [&] (Node const &node) {
			if (found || node.attribute_value("id", Id(0)) != id || !echo.matches(node))
				return;
			found = true;
			fn(node);
		};

		Node const report { buffer.span() };
		check(report);
		report.for_each_sub_node("request", check);
		return found;
	}

	/**
	 * Send the request and wait for its answer
	 *
	 * \param gen_fn     generates the attributes and sub nodes besides 'id'
	 *                   and 'action'
	 * \param answer_fn  called with the answer node at 'done'
	 */
	static inline int send(char const *action, auto const &gen_fn,
	                       unsigned timeout_s, Text &message, bool *running,
	                       auto const &answer_fn)
	{
		Id const id = new_id();

		char buf[4096];
		Genode::Generator::Result const result =
			Genode::Generator::generate({ buf, sizeof(buf) }, "request",
				[&] (Genode::Generator &g) {
					g.attribute("id",     id);
					g.attribute("action", action);
					gen_fn(g); });

		size_t const len = result.convert<size_t>(
			[&] (size_t n)             { return n; },
			[&] (Genode::Buffer_error) { return size_t(0); });

		if (!len || !write_file(request_path, { buf, len })) {
			message = Text("cannot write ", request_path);
			return FAILED;
		}

		Echo const echo = Echo::from_node(Node(Span { buf, len }));

		unsigned long const end_ms  = now_ms() + timeout_s*1000ul;
		unsigned long       lost_ms = 0;  /* when the overwrite was seen */

		while (now_ms() < end_ms) {

			Text state { };
			bool const found = answer(id, echo, [&] (Node const &node) {
				state   = node.attribute_value("state",   Text());
				message = node.attribute_value("message", Text());
				if (state == "done")
					answer_fn(node); });

			if (found) {
				if (state == "done")   return OK;
				if (state == "failed") return FAILED;
				if (state == "running" && running) {
					*running = true;
					return OK;
				}
			}
			else if (current_request() != id) {
				/* overwritten by another client before Chacheli read it */
				if (!lost_ms)
					lost_ms = now_ms();
				else if (now_ms() - lost_ms >= LOST_MS) {
					message = "chacheli busy";
					return FAILED;
				}
			}

			usleep(POLL_MS*1000);
		}

		message = "chacheli did not answer";
		return FAILED;
	}
}


/**
 * Send a request to Chacheli and wait for its answer
 *
 * \param attr       further attribute of the request ('partition',
 *                   'user'), if any
 * \param message    Chacheli's message, or why there is no answer
 * \param running    if not nullptr: return at 'running' already (the
 *                   request is accepted) and tell whether it was that
 * \return           0 if Chacheli answered 'done' (or 'running' if
 *                   accepted), 1 otherwise
 */
inline int Loeffeli::lf_request(char const *action, Request_attr attr,
                                unsigned timeout_s, Text &message,
                                bool *running)
{
	return Request_detail::send(action,
		[&] (Genode::Generator &g) {
			if (attr.name && attr.value)
				g.attribute(attr.name, attr.value); },
		timeout_s, message, running, [] (Node const &) { });
}


/**
 * Send a request to Chacheli and wait for its answer
 *
 * \param gen_fn     generates the attributes and sub nodes of the request
 *                   besides 'id' and 'action'
 * \param answer_fn  called with the answer node if it is 'done'
 * \return           0 if Chacheli answered 'done', 1 otherwise
 */
inline int Loeffeli::lf_request_node(char const *action, auto const &gen_fn,
                                     unsigned timeout_s, Text &message,
                                     auto const &answer_fn)
{
	return Request_detail::send(action, gen_fn, timeout_s, message, nullptr, answer_fn);
}

#endif /* _REQUEST_H_ */
