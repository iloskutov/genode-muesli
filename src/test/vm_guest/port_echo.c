/*
 * \brief  Test guest 'port_echo': a named port of a virtio console
 * \author Ivan Loskutov
 * \date   2026-12-27
 *
 * The device is a virtio console with the feature MULTIPORT, its port
 * 'echo' leads to a server that starts with "session <n>\n" and returns
 * what it gets (src/test/terminal_echo). The guest
 *
 * - takes the port's name from the control queue and opens the port,
 * - sends 12000 bytes at once, before the session exists and without a
 *   buffer posted for the answer, then reads all of it back in order,
 * - closes the port, sends to the closed port, opens it again, and gets
 *   the greeting of the next session and nothing of the first one.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

enum { RX, TX, CTRL_RX, CTRL_TX };

enum { MULTIPORT = 1 << 1 };

enum { DEVICE_READY = 0, PORT_ADD = 1, PORT_READY = 3, PORT_OPEN = 6, PORT_NAME = 7 };

enum { SLOTS = 4, RX_SIZE = 700, CHUNK = 1000, CHUNKS = 12 };

struct control { u32 id; u16 event; u16 value; };

static struct virtio_dev con;
static struct virtq      q[4];

static char rx_buf[SLOTS][RX_SIZE], ctrl_buf[SLOTS][64], tx_buf[CHUNKS][CHUNK];

static u64 now(void)  { u64 v; __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(v)); return v; }
static u64 freq(void) { u64 v; __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(v)); return v; }

static void post(unsigned i, unsigned slot, void *buf, u32 len, int write)
{
	q[i].desc[slot] = (struct virtq_desc){ (u64)buf, len, write ? 2 : 0, 0 };
	q[i].avail.ring[q[i].avail_idx % QUEUE_SIZE] = (u16)slot;
	barrier();
	q[i].avail_idx++;
	q[i].avail.idx = q[i].avail_idx;
	barrier();
	wr32(con.base + 0x50, i);
}

/* the next used buffer of queue 'i', 0 after 5 s without one */
static int used(unsigned i, struct virtq_used_elem *e)
{
	u64 const deadline = now() + 5 * freq();
	while (now() < deadline) {
		barrier();
		if (*(volatile u16 *)&q[i].used.idx == q[i].last_used) continue;
		*e = q[i].used.ring[q[i].last_used++ % QUEUE_SIZE];
		wr32(con.base + 0x64, rd32(con.base + 0x60));
		return 1;
	}
	return 0;
}

static int control(u16 event, u16 value)
{
	static struct control c;
	struct virtq_used_elem e;
	c = (struct control){ 0, event, value };
	post(CTRL_TX, 0, &c, sizeof(c), 0);
	return used(CTRL_TX, &e);
}

/* wait for the control message 'event', its text after the header in 'text' */
static int expect(u16 event, char *text, unsigned max)
{
	struct virtq_used_elem e;
	while (used(CTRL_RX, &e)) {
		struct control const c = *(struct control *)ctrl_buf[e.id];
		unsigned n = 0;
		for (; text && n + 1 < max && n + sizeof(c) < e.len; n++)
			text[n] = ctrl_buf[e.id][sizeof(c) + n];
		if (text) text[n] = 0;
		post(CTRL_RX, e.id, ctrl_buf[e.id], sizeof(ctrl_buf[0]), 1);
		if (c.event == event) return 1;
	}
	return 0;
}

static int equal(char const *a, char const *b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

static char pattern(unsigned i) { return (char)('!' + (i * 7 + i / 251) % 90); }

/* the next byte of the port, -1 after 5 s without data */
static int next(void)
{
	static struct virtq_used_elem e;
	static u32 pos;
	if (pos == e.len) {
		if (e.len) post(RX, e.id, rx_buf[e.id], RX_SIZE, 1);
		e.len = pos = 0;
		if (!used(RX, &e)) return -1;
	}
	return (u8)rx_buf[e.id][pos++];
}

static int greeting(char const *text)
{
	for (; *text; text++)
		if (next() != *text) return 0;
	return 1;
}

#define FAIL(what) return result("port_echo", 0, what)

int test_main(void const *dtb)
{
	struct virtq_used_elem e;
	char name[32];

	if (!virtio_find(dtb, VIRTIO_ID_CONSOLE, &con)) FAIL("no virtio console");
	if (virtio_init(&con, MULTIPORT)) FAIL("device setup");
	for (unsigned i = 0; i < 4; i++)
		if (virtio_queue(&con, i, &q[i])) FAIL("queue setup");
	virtio_ready(&con);

	for (unsigned s = 0; s < SLOTS; s++)
		post(CTRL_RX, s, ctrl_buf[s], sizeof(ctrl_buf[0]), 1);

	if (!control(DEVICE_READY, 1) || !expect(PORT_ADD, 0, 0)) FAIL("no port");
	if (!control(PORT_READY, 1) || !expect(PORT_NAME, name, sizeof(name))) FAIL("no name");
	if (!equal(name, "echo")) FAIL("wrong name");
	if (!expect(PORT_OPEN, 0, 0)) FAIL("host side not open");

	/* 12000 bytes while the session is on its way, no buffer posted */
	for (unsigned i = 0; i < CHUNKS * CHUNK; i++) tx_buf[i / CHUNK][i % CHUNK] = pattern(i);
	if (!control(PORT_OPEN, 1)) FAIL("open");
	for (unsigned c = 0; c < CHUNKS; c++) post(TX, c, tx_buf[c], CHUNK, 0);
	for (unsigned c = 0; c < CHUNKS; c++) if (!used(TX, &e)) FAIL("data not taken");

	for (unsigned s = 0; s < SLOTS; s++) post(RX, s, rx_buf[s], RX_SIZE, 1);
	if (!greeting("session 1\n")) FAIL("first session");
	for (unsigned i = 0; i < CHUNKS * CHUNK; i++)
		if (next() != (u8)pattern(i)) {
			puts("vm_guest port_echo: byte "); put_dec(i); puts("\n");
			FAIL("echo differs");
		}
	puts("vm_guest port_echo: 12000 bytes echoed\n");

	/* what is sent to the closed port is gone */
	if (!control(PORT_OPEN, 0)) FAIL("close");
	post(TX, 0, tx_buf[0], CHUNK, 0);
	if (!used(TX, &e)) FAIL("closed port blocks");

	if (!control(PORT_OPEN, 1)) FAIL("reopen");
	post(TX, 0, "again\n", 6, 0);
	if (!used(TX, &e)) FAIL("data not taken after reopen");
	if (!greeting("session 2\nagain\n")) FAIL("second session");

	return result("port_echo", 1, "");
}
