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
 * events. Log output is not traced, log_ring stamps it with the same clock.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <trace/policy.h>
#include <fxt/record.h>

using namespace Fxt;

enum { MAX_NAME = 120 };

static size_t event(char *dst, uint64_t type, char const *name,
                    Writer::Arg const *arg = nullptr)
{
	Writer w { dst };
	w.event(type, ticks(), 0, 0, name, length(name, MAX_NAME), arg);
	return w.pos;
}

size_t max_event_size()
{
	return Writer::event_size(MAX_NAME, nullptr, false) + 8*(2 + 1);
}

size_t trace_eth_packet(char *, char const *, bool, char *, size_t) { return 0; }

size_t log_output(char *, char const *, size_t) { return 0; }

size_t checkpoint(char *dst, char const *name, unsigned long data, void *, unsigned char type)
{
	if (type == 0x1) return event(dst, EVENT_BEGIN, name);   /* Checkpoint::START */
	if (type == 0x2) return event(dst, EVENT_END,   name);   /* Checkpoint::END   */

	Writer::Arg const arg { "data", ARG_UINT64, data };
	return event(dst, EVENT_INSTANT, name, &arg);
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
