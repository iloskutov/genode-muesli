/*
 * \brief  Test of opening and closing VM sessions in a row
 * \author Ivan Loskutov
 * \date   2026-12-07
 *
 * Opens and closes 300 VM sessions one after the other, more than base-hw
 * has VM IDs (256, one kept for the hypervisor): the ID of a closed session
 * must become free again.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/component.h>
#include <base/log.h>
#include <vm_session/connection.h>

void Component::construct(Genode::Env &env)
{
	using namespace Genode;

	enum { SESSIONS = 300 };

	for (unsigned i = 0; i < SESSIONS; i++) {
		/* a denied session stops the component, the last line tells where */
		if (i % 50 == 0)
			log("test-vm_sessions: session ", i + 1);

		Vm_connection vm { env };
	}
	log("test-vm_sessions: PASS, ", unsigned(SESSIONS), " sessions");
}
