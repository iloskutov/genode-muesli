/*
 * \brief  Trace policy that writes FXT events, for fxt_trace
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * Writes each event as a complete FXT event record (include/fxt/record.h)
 * with the time of the CPU's counter: an RPC a thread calls and an RPC it
 * serves as a duration (begin at the call or dispatch, end at the return
 * or reply), signals as instant events, checkpoints of type START and END
 * as a duration, other checkpoints as instant events. The process and
 * thread words stay zero: fxt_trace fills them in when it copies the
 * events.
 *
 * The name of a checkpoint carries debug info: "name, key: value, ..."
 * (include/fxt/text.h) becomes the event "name" with an argument per
 * pair, and the checkpoint's 'data' and 'addr' are arguments too.
 *
 * Log output is not traced: the buffer has room for the text only, not
 * for a record around it, and log_ring stamps the log with the same
 * clock. Text of 'Genode::trace' bypasses the policy, fxt_trace turns it
 * into events.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <trace/policy.h>
#include <fxt/text.h>

using namespace Fxt;

enum { MAX_NAME = 120 };

static size_t event(char *dst, uint64_t type, char const *name,
                    Writer::Arg const *arg = nullptr)
{
	Writer w { dst };
	w.event(type, ticks(), 0, 0, name, length(name, MAX_NAME), arg);
	return w.pos;
}

enum { MAX_TEXT_ARGS = 13 };   /* 15 with 'data' and 'addr' */

size_t max_event_size()
{
	/*
	 * A checkpoint at most: the text's bytes once, a padding of up to 7
	 * bytes for each of its strings, a header and value word per argument
	 */
	return 8*4 + MAX_TEXT + 7*(1 + 2*MAX_TEXT_ARGS) + 16*MAX_TEXT_ARGS
	     + 2*Writer::arg_words({ "data", ARG_UINT64, 0 })*8;
}

size_t trace_eth_packet(char *, char const *, bool, char *, size_t) { return 0; }

size_t log_output(char *, char const *, size_t) { return 0; }

size_t checkpoint(char *dst, char const *text, unsigned long data, void *addr,
                  unsigned char type)
{
	uint64_t const event_type = (type == 0x1) ? EVENT_BEGIN   /* Checkpoint::START */
	                          : (type == 0x2) ? EVENT_END     /* Checkpoint::END   */
	                          :                 EVENT_INSTANT;

	/* not initialized: a cleared array would be a call of memset */
	alignas(Writer::Arg) char storage[sizeof(Writer::Arg)*(MAX_TEXT_ARGS + 2)];
	Writer::Arg * const args = (Writer::Arg *)storage;

	size_t name_len = 0;
	unsigned n = text_args(text, length(text, MAX_TEXT), name_len, args, MAX_TEXT_ARGS);

	args[n++] = { "data", ARG_UINT64, data };
	if (addr)
		args[n++] = { "addr", ARG_UINT64, uint64_t(addr) };

	Writer w { dst };
	w.event(event_type, ticks(), 0, 0, text, name_len, args, 0, 0, n);
	return w.pos;
}

size_t rpc_call(char *dst, char const *name, Genode::Msgbuf_base const &) {
	return event(dst, EVENT_BEGIN, name); }

size_t rpc_returned(char *dst, char const *name, Genode::Msgbuf_base const &) {
	return event(dst, EVENT_END, name); }

size_t rpc_dispatch(char *dst, char const *name) {
	return event(dst, EVENT_BEGIN, name); }

size_t rpc_reply(char *dst, char const *name) {
	return event(dst, EVENT_END, name); }

size_t signal_submit(char *dst, unsigned const num)
{
	Writer::Arg const arg { "count", ARG_UINT64, num };
	return event(dst, EVENT_INSTANT, "signal submit", &arg);
}

size_t signal_receive(char *dst, Genode::Signal_context const &, unsigned num)
{
	Writer::Arg const arg { "count", ARG_UINT64, num };
	return event(dst, EVENT_INSTANT, "signal received", &arg);
}
