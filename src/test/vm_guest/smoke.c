/*
 * \brief  Test guest 'smoke': the device tree and the virtio-mmio devices
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * Lists the virtio-mmio devices of the device tree with their device IDs
 * (0 is an empty slot of Qemu) and passes if the device tree has at least
 * one.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

static void list(u64 addr, void *arg)
{
	unsigned *count = arg;
	if (rd32(addr) != 0x74726976) return;
	u32 id = rd32(addr + 8);
	if (!id) return;
	puts("vm_guest smoke: virtio "); put_hex(addr);
	puts(" version "); put_dec(rd32(addr + 4));
	puts(" id "); put_dec(id); puts("\n");
	(*count)++;
}

int test_main(void const *dtb)
{
	unsigned count = 0;
	fdt_for_each_virtio(dtb, list, &count);
	return result("smoke", count > 0, "no virtio device");
}
