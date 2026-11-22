/*
 * \brief  Bare-metal test guests of the VMM: PL011, device tree, virtio-mmio
 * \author Ivan Loskutov
 * \date   2026-11-18
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

void *memset(void *d, int c, size_t n)
{
	u8 *p = d;
	while (n--) *p++ = (u8)c;
	return d;
}

void *memcpy(void *d, void const *s, size_t n)
{
	u8 *p = d; u8 const *q = s;
	while (n--) *p++ = *q++;
	return d;
}


/*
 * PL011: data register at 0, flag register at 0x18; the VMM's model
 * declares the data register 16 bits wide
 */

enum { UART = 0x09000000 };

void putc(char c)
{
	if (c == '\n') putc('\r');
	__asm__ volatile ("strh %w0, [%1]" :: "r"((u32)c), "r"((unsigned long)UART) : "memory");
}

void puts(char const *s) { while (*s) putc(*s++); }

void put_hex(u64 v)
{
	puts("0x");
	for (int i = 60; i >= 0; i -= 4)
		putc("0123456789abcdef"[(v >> i) & 0xf]);
}

void put_dec(u64 v)
{
	char buf[21]; int i = 20; buf[i] = 0;
	do { buf[--i] = (char)('0' + v % 10); v /= 10; } while (v);
	puts(buf + i);
}

int result(char const *name, int ok, char const *reason)
{
	puts("vm_guest "); puts(name);
	if (ok) { puts(": PASS\n"); return 0; }
	puts(": FAIL "); puts(reason); puts("\n");
	return 1;
}

void guest_exception(u64 esr, u64 elr, u64 far)
{
	puts("vm_guest: exception esr="); put_hex(esr);
	puts(" elr="); put_hex(elr);
	puts(" far="); put_hex(far); puts("\n");
	puts("vm_guest: FAIL exception\n");
	psci_system_off();
	for (;;) __asm__ volatile ("wfi");
}

static u64 counter(void)
{
	u64 v;
	__asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(v));
	return v;
}

static u64 counter_freq(void)
{
	u64 v;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(v));
	return v;
}

void delay_ms(unsigned ms)
{
	u64 const end = counter() + counter_freq() / 1000 * ms;
	while (counter() < end) ;
}

void psci_system_off(void)
{
	register u64 x0 __asm__("x0") = 0x84000008;
	__asm__ volatile ("hvc #0" : "+r"(x0) :: "memory");
}

void guest_main(void const *dtb)
{
	puts("vm_guest: started, dtb "); put_hex((u64)dtb); puts("\n");
	test_main(dtb);
	puts("vm_guest: done\n");
}


/* device tree, big endian */

static u32 be32(void const *p)
{
	u8 const *b = p;
	return ((u32)b[0] << 24) | ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3];
}

static int str_eq(char const *a, char const *b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

/* 'compatible' is a list of strings */
static int has_compatible(char const *list, u32 len, char const *name)
{
	char const *end = list + len;
	while (list < end) {
		if (str_eq(list, name)) return 1;
		while (list < end && *list) list++;
		list++;
	}
	return 0;
}

enum { FDT_BEGIN_NODE = 1, FDT_END_NODE = 2, FDT_PROP = 3, FDT_NOP = 4, FDT_END = 9 };

/* nodes on the first level below the root, '#address-cells' 2 assumed */
void fdt_for_each_virtio(void const *dtb, void (*fn)(u64, void *), void *arg)
{
	u8 const *b = dtb;
	if (be32(b) != 0xd00dfeed) { puts("vm_guest: no device tree\n"); return; }

	u8   const *p       = b + be32(b + 8);
	char const *strings = (char const *)(b + be32(b + 12));

	int depth = 0, virtio = 0;
	u64 reg = 0;

	for (;;) {
		u32 tok = be32(p); p += 4;
		if (tok == FDT_BEGIN_NODE) {
			depth++;
			virtio = 0; reg = 0;
			while (*p) p++;
			p = (u8 const *)(((unsigned long)p + 4) & ~3UL);
		} else if (tok == FDT_END_NODE) {
			if (depth == 2 && virtio) fn(reg, arg);
			virtio = 0;
			depth--;
		} else if (tok == FDT_PROP) {
			u32 len = be32(p), name = be32(p + 4);
			u8 const *val = p + 8;
			if (depth == 2) {
				if (str_eq(strings + name, "compatible"))
					virtio = has_compatible((char const *)val, len, "virtio,mmio");
				if (str_eq(strings + name, "reg") && len >= 8)
					reg = ((u64)be32(val) << 32) | be32(val + 4);
			}
			p = (u8 const *)(((unsigned long)(val + len) + 3) & ~3UL);
		} else if (tok == FDT_NOP) {
		} else
			break;
	}
}


/* virtio-mmio registers */

enum {
	MAGIC = 0x000, VERSION = 0x004, DEVICE_ID = 0x008,
	DEV_FEATURES = 0x010, DEV_FEATURES_SEL = 0x014,
	DRV_FEATURES = 0x020, DRV_FEATURES_SEL = 0x024,
	QUEUE_SEL = 0x030, QUEUE_NUM_MAX = 0x034, QUEUE_NUM = 0x038,
	QUEUE_READY = 0x044, QUEUE_NOTIFY = 0x050,
	INT_STATUS = 0x060, INT_ACK = 0x064, STATUS = 0x070,
	QUEUE_DESC = 0x080, QUEUE_DRIVER = 0x090, QUEUE_DEVICE = 0x0a0,
	CONFIG = 0x100,
};

enum { ACK = 1, DRIVER = 2, DRIVER_OK = 4, FEATURES_OK = 8 };

struct find_arg { u32 id; struct virtio_dev *dev; int found; };

static void find_fn(u64 addr, void *a)
{
	struct find_arg *arg = a;
	if (arg->found) return;
	if (rd32(addr + MAGIC) != 0x74726976) return;
	u32 id = rd32(addr + DEVICE_ID);
	if (id != arg->id) return;
	arg->dev->base = addr;
	arg->dev->id   = id;
	arg->found     = 1;
}

int virtio_find(void const *dtb, u32 id, struct virtio_dev *dev)
{
	struct find_arg arg = { id, dev, 0 };
	fdt_for_each_virtio(dtb, find_fn, &arg);
	return arg.found;
}

int virtio_init(struct virtio_dev *d, u32 features)
{
	if (rd32(d->base + VERSION) != 2) {
		puts("vm_guest: virtio-mmio version "); put_dec(rd32(d->base + VERSION));
		puts(", 2 needed (Qemu: -global virtio-mmio.force-legacy=false)\n");
		return -1;
	}
	wr32(d->base + STATUS, 0);
	wr32(d->base + STATUS, ACK);
	wr32(d->base + STATUS, ACK | DRIVER);

	wr32(d->base + DEV_FEATURES_SEL, 1);
	if (!(rd32(d->base + DEV_FEATURES) & 1)) return -1;   /* VERSION_1 */
	wr32(d->base + DEV_FEATURES_SEL, 0);
	u32 offered = rd32(d->base + DEV_FEATURES);

	wr32(d->base + DRV_FEATURES_SEL, 0);
	wr32(d->base + DRV_FEATURES, offered & features);
	wr32(d->base + DRV_FEATURES_SEL, 1);
	wr32(d->base + DRV_FEATURES, 1);

	wr32(d->base + STATUS, ACK | DRIVER | FEATURES_OK);
	if (!(rd32(d->base + STATUS) & FEATURES_OK)) return -1;
	return 0;
}

static void wr64(unsigned long a, u64 v)
{
	wr32(a, (u32)v); wr32(a + 4, (u32)(v >> 32));
}

int virtio_queue(struct virtio_dev *d, unsigned index, struct virtq *q)
{
	memset(q, 0, sizeof(*q));
	wr32(d->base + QUEUE_SEL, index);
	if (rd32(d->base + QUEUE_NUM_MAX) < QUEUE_SIZE) return -1;
	wr32(d->base + QUEUE_NUM, QUEUE_SIZE);
	wr64(d->base + QUEUE_DESC,   (u64)q->desc);
	wr64(d->base + QUEUE_DRIVER, (u64)&q->avail);
	wr64(d->base + QUEUE_DEVICE, (u64)&q->used);
	wr32(d->base + QUEUE_READY, 1);
	return 0;
}

void virtio_ready(struct virtio_dev *d)
{
	wr32(d->base + STATUS, ACK | DRIVER | FEATURES_OK | DRIVER_OK);
}

u32 virtio_config32(struct virtio_dev *d, unsigned offset)
{
	return rd32(d->base + CONFIG + offset);
}

enum { DESC_NEXT = 1, DESC_WRITE = 2 };

long virtq_send(struct virtio_dev *d, struct virtq *q, unsigned index,
                struct buf const *bufs, unsigned n)
{
	if (n > QUEUE_SIZE) return -1;

	/* one chain at a time: descriptors 0..n-1 */
	for (unsigned i = 0; i < n; i++) {
		q->desc[i].addr  = (u64)bufs[i].addr;
		q->desc[i].len   = bufs[i].len;
		q->desc[i].flags = (u16)((i + 1 < n ? DESC_NEXT : 0)
		                       | (bufs[i].flags & BUF_WRITE ? DESC_WRITE : 0));
		q->desc[i].next  = (u16)(i + 1);
	}
	q->avail.ring[q->avail_idx % QUEUE_SIZE] = 0;
	barrier();
	q->avail_idx++;
	q->avail.idx = q->avail_idx;
	barrier();
	wr32(d->base + QUEUE_NOTIFY, index);

	/* up to 2 min: the first command may wait for the device's start */
	u64 const deadline = counter() + counter_freq() * 120;
	while (counter() < deadline) {
		barrier();
		if (*(volatile u16 *)&q->used.idx != q->last_used) {
			u32 len = q->used.ring[q->last_used % QUEUE_SIZE].len;
			q->last_used++;
			wr32(d->base + INT_ACK, rd32(d->base + INT_STATUS));
			return len;
		}
	}
	return -1;
}
