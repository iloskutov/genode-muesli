/*
 * \brief  Bare-metal test guests of the VMM: PL011, device tree, virtio-mmio
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * The same image runs on Qemu's virt machine and in Genode's VMM, each test
 * prints "vm_guest <test>: PASS" or "vm_guest <test>: FAIL <reason>" on the
 * PL011. The virtio devices are found in the device tree, their queues are
 * polled (no interrupts).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _VM_GUEST_H_
#define _VM_GUEST_H_

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef unsigned long      size_t;

#define barrier() __asm__ volatile ("dsb sy" ::: "memory")

/*
 * MMIO with plain LDR/STR, as Linux's readl/writel: a load or store with
 * writeback (as the compiler may emit for a volatile access in a loop) has
 * no syndrome for the hypervisor to emulate (ESR ISV = 0)
 */
static inline u32 rd32(unsigned long a)
{
	u32 v;
	__asm__ volatile ("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
	return v;
}

static inline void wr32(unsigned long a, u32 v)
{
	__asm__ volatile ("str %w0, [%1]" :: "r"(v), "r"(a) : "memory");
}

/*
 * RAM from 16 MiB to the end of a guest of 64 MiB is free for the tests:
 * the VMM puts the DTB at the next 2 MiB after the image, Qemu at the end of
 * its RAM (128 MiB with -m 256)
 */
#define SCRATCH_RAM 0x41000000UL

void *memset(void *, int, size_t);
void *memcpy(void *, void const *, size_t);


/* PL011 at 0x09000000 */

void putc(char);
void puts(char const *);
void put_hex(u64);
void put_dec(u64);

/* "vm_guest <name>: PASS" or "... FAIL <reason>", returns 0 on PASS */
int  result(char const *name, int ok, char const *reason);


/* device tree */

/* call 'fn' with the MMIO address of each 'virtio,mmio' node */
void fdt_for_each_virtio(void const *dtb, void (*fn)(u64 addr, void *), void *);


/* virtio-mmio, version 2 */

enum { VIRTIO_ID_NET = 1, VIRTIO_ID_BLOCK = 2, VIRTIO_ID_CONSOLE = 3,
       VIRTIO_ID_GPU = 16, VIRTIO_ID_INPUT = 18, VIRTIO_ID_SOUND = 25 };

enum { QUEUE_SIZE = 16 };

struct virtq_desc  { u64 addr; u32 len; u16 flags; u16 next; };
struct virtq_avail { u16 flags; u16 idx; u16 ring[QUEUE_SIZE]; u16 event; };
struct virtq_used_elem { u32 id; u32 len; };
struct virtq_used  { u16 flags; u16 idx; struct virtq_used_elem ring[QUEUE_SIZE]; u16 event; };

struct virtq
{
	struct virtq_desc  desc[QUEUE_SIZE] __attribute__((aligned(16)));
	struct virtq_avail avail            __attribute__((aligned(2)));
	struct virtq_used  used             __attribute__((aligned(4)));
	u16 last_used;
	u16 avail_idx;
};

struct virtio_dev
{
	unsigned long base;
	u32           id;
};

/* first device of 'id' in the device tree, 0 if none */
int  virtio_find(void const *dtb, u32 id, struct virtio_dev *);

/* reset, negotiate VERSION_1 (and 'features' of the first word), 0 on success */
int  virtio_init(struct virtio_dev *, u32 features);
int  virtio_queue(struct virtio_dev *, unsigned index, struct virtq *);
void virtio_ready(struct virtio_dev *);

/* config space at 0x100 */
u32  virtio_config32(struct virtio_dev *, unsigned offset);

enum { BUF_WRITE = 1 };

struct buf { void *addr; u32 len; u32 flags; };

/*
 * Send one chain of 'n' buffers on queue 'index' and wait for the device
 * to use it (up to 2 min), returns the used length or -1 on a timeout
 */
long virtq_send(struct virtio_dev *, struct virtq *, unsigned index,
                struct buf const *bufs, unsigned n);


/* wait with the generic timer */
void delay_ms(unsigned);

/* PSCI over HVC */

void psci_system_off(void);

/* the test of an image */
int test_main(void const *dtb);

#endif /* _VM_GUEST_H_ */
