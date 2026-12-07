/*
 * \brief  Test guest 'smc': an SMC of the guest stays in the hypervisor
 * \author Ivan Loskutov
 * \date   2026-12-07
 *
 * Issues an SMC with PSCI_VERSION and passes if it returns SMCCC's
 * NOT_SUPPORTED (-1): base-hw traps a guest's SMC instead of letting it
 * reach the secure monitor. Not for Qemu's '-kernel': without EL3 the SMC
 * is undefined there and the guest fails with an exception.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

int test_main(void const *dtb)
{
	(void)dtb;

	u64 ret;
	{
		/* bound to x0 only for the asm: calls may reuse x0 afterwards */
		register u64 x0 __asm__("x0") = 0x84000000; /* PSCI_VERSION */
		__asm__ volatile ("smc #0" : "+r"(x0) :: "x1", "x2", "x3", "memory");
		ret = x0;
	}

	puts("vm_guest smc: x0 "); put_hex(ret); puts("\n");
	return result("smc", ret == ~0ULL, "SMC not answered with NOT_SUPPORTED");
}
