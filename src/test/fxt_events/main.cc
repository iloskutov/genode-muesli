/*
 * \brief  Events with debug info for the fxt_trace test
 * \author Ivan Loskutov
 * \date   2026-12-08
 *
 * Twenty times, 100 ms apart: a checkpoint "vcpu exit" with arguments in
 * its text and in 'data' and 'addr', and the text "plain, count: 3" of
 * 'Genode::trace'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/component.h>
#include <base/log.h>
#include <base/trace/events.h>
#include <timer_session/connection.h>

void Component::construct(Genode::Env &env)
{
	using namespace Genode;

	static Timer::Connection timer { env };

	for (unsigned i = 0; i < 20; i++) {
		Trace::Checkpoint("vcpu exit, ec: 22, ip: 0x4000, mode: el1", 7,
		                  (void *)0x1000);
		trace("plain, count: ", 3u);
		timer.msleep(100);
	}
	log("done");
}
