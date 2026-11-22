/*
 * \brief  Test guest 'rtc': the PL031 of Qemu's virt machine
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * The clock at 0x09010000: its PrimeCell ID, a date after 2026-01-01 (the
 * VMM's from its Rtc session, Qemu's from the host), and 2 s later a time 1
 * to 3 s on. A write of RTCLR sets the clock.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

enum { RTC = 0x09010000, RTCDR = 0x00, RTCLR = 0x08, PCELLID0 = 0xff0 };

enum : u32 { Y2026 = 1767225600 };

int test_main(void const *dtb)
{
	(void)dtb;

	u32 id = 0;
	for (unsigned i = 0; i < 4; i++)
		id |= (rd32(RTC + PCELLID0 + 4*i) & 0xff) << (8*i);
	if (id != 0xb105f00d)
		return result("rtc", 0, "no PrimeCell ID");

	u32 const t0 = rd32(RTC + RTCDR);
	puts("vm_guest rtc: "); put_dec(t0); puts(" s since 1970\n");
	if (t0 < Y2026)
		return result("rtc", 0, "date before 2026");

	delay_ms(2000);
	u32 const t1 = rd32(RTC + RTCDR);
	if (t1 - t0 < 1 || t1 - t0 > 3)
		return result("rtc", 0, "no 2 s passed");

	wr32(RTC + RTCLR, Y2026 + 100);
	u32 const t2 = rd32(RTC + RTCDR);
	if (t2 < Y2026 + 100 || t2 > Y2026 + 101)
		return result("rtc", 0, "RTCLR");

	return result("rtc", 1, "");
}
