/*
 * \brief  Test guest 'gnss_echo': an NMEA feed on a virtio console
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * Posts receive buffers on the console's rx queue and reads lines, checks
 * the checksum of each NMEA sentence, prints the first RMC sentence, and
 * passes after 3 valid RMC sentences with a fix ('A') within 10 s.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

enum { RXQ = 0, SLOTS = 4, SLOT_SIZE = 256, MAX_LINE = 128, NEEDED = 3 };

static struct virtio_dev con;
static struct virtq      rxq;
static char              rx_buf[SLOTS][SLOT_SIZE];

static u64 now(void)  { u64 v; __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(v)); return v; }
static u64 freq(void) { u64 v; __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(v)); return v; }

static void rx_post(unsigned slot)
{
	rxq.desc[slot] = (struct virtq_desc){ (u64)rx_buf[slot], SLOT_SIZE, 2 /* WRITE */, 0 };
	rxq.avail.ring[rxq.avail_idx % QUEUE_SIZE] = (u16)slot;
	barrier();
	rxq.avail_idx++;
	rxq.avail.idx = rxq.avail_idx;
	barrier();
	wr32(con.base + 0x50, RXQ);
}

static int hex(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* '$<body>*<hh>' with the XOR of the body */
static int valid(char const *l, unsigned len)
{
	if (len < 4 || l[0] != '$') return 0;
	u8 sum = 0;
	unsigned i = 1;
	for (; i < len && l[i] != '*'; i++) sum ^= (u8)l[i];
	if (i + 2 >= len) return 0;
	int const h = hex(l[i + 1]), lo = hex(l[i + 2]);
	return h >= 0 && lo >= 0 && sum == (u8)(h * 16 + lo);
}

static int is_fix(char const *l, unsigned len)
{
	/* $GxRMC,<time>,A,... */
	if (len < 7 || l[3] != 'R' || l[4] != 'M' || l[5] != 'C') return 0;
	unsigned commas = 0;
	for (unsigned i = 0; i < len; i++)
		if (l[i] == ',' && ++commas == 2) return i + 1 < len && l[i + 1] == 'A';
	return 0;
}

#define FAIL(what) return result("gnss_echo", 0, what)

int test_main(void const *dtb)
{
	if (!virtio_find(dtb, VIRTIO_ID_CONSOLE, &con)) FAIL("no virtio console");
	if (virtio_init(&con, 0) || virtio_queue(&con, RXQ, &rxq)) FAIL("device setup");
	virtio_ready(&con);

	for (unsigned s = 0; s < SLOTS; s++) rx_post(s);

	static char line[MAX_LINE];
	unsigned len = 0, fixes = 0, bad = 0;
	u64 const deadline = now() + 10 * freq();

	while (fixes < NEEDED && now() < deadline) {
		barrier();
		if (*(volatile u16 *)&rxq.used.idx == rxq.last_used) continue;

		struct virtq_used_elem const e = rxq.used.ring[rxq.last_used % QUEUE_SIZE];
		rxq.last_used++;
		wr32(con.base + 0x64, rd32(con.base + 0x60));

		for (u32 i = 0; i < e.len && e.id < SLOTS; i++) {
			char const c = rx_buf[e.id][i];
			if (c == '\r') continue;
			if (c != '\n') { if (len < MAX_LINE - 1) line[len++] = c; continue; }
			line[len] = 0;
			if (len && !valid(line, len)) bad++;
			else if (is_fix(line, len)) {
				if (!fixes) { puts("vm_guest gnss_echo: "); puts(line); puts("\n"); }
				fixes++;
			}
			len = 0;
		}
		rx_post(e.id);
	}

	puts("vm_guest gnss_echo: "); put_dec(fixes); puts(" fixes, ");
	put_dec(bad); puts(" bad sentences\n");
	if (bad) FAIL("bad checksum");
	return result("gnss_echo", fixes >= NEEDED, "no fix within 10 s");
}
