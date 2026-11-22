/*
 * \brief  Test guest 'gpu_2d': the 2D commands of virtio-gpu
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * GET_DISPLAY_INFO, RESOURCE_CREATE_2D (B8G8R8X8), RESOURCE_ATTACH_BACKING,
 * SET_SCANOUT, TRANSFER_TO_HOST_2D, RESOURCE_FLUSH: a test pattern on scanout
 * 0, a dark grey background with four squares of 64x64 at the top left
 * (x 16, 96, 176, 256, y 16): red, green, blue, white. Passes if every command
 * is answered OK, then prints "vm_guest gpu_2d: shown" and keeps the pattern
 * for 5 s, so that the screen can be checked from outside
 * (tool/vm_guest_screen).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

enum {
	GET_DISPLAY_INFO = 0x0100, RESOURCE_CREATE_2D, RESOURCE_UNREF, SET_SCANOUT,
	RESOURCE_FLUSH, TRANSFER_TO_HOST_2D, RESOURCE_ATTACH_BACKING,
	OK_NODATA = 0x1100, OK_DISPLAY_INFO = 0x1101,
	FORMAT_B8G8R8X8 = 2,
	RESOURCE = 1,
};

struct hdr  { u32 type, flags; u64 fence_id; u32 ctx_id; u8 ring_idx, pad[3]; };
struct rect { u32 x, y, w, h; };

struct display_info { struct hdr hdr; struct { struct rect r; u32 enabled, flags; } pmodes[16]; };
struct create_2d    { struct hdr hdr; u32 resource_id, format, width, height; };
struct attach       { struct hdr hdr; u32 resource_id, nr_entries; };
struct mem_entry    { u64 addr; u32 length, pad; };
struct set_scanout  { struct hdr hdr; struct rect r; u32 scanout_id, resource_id; };
struct flush        { struct hdr hdr; struct rect r; u32 resource_id, pad; };
struct transfer     { struct hdr hdr; struct rect r; u64 offset; u32 resource_id, pad; };

static struct virtq q;

enum { MAX_W = 1920, MAX_H = 1200 };
static u32 * const fb = (u32 *)SCRATCH_RAM;

static struct virtio_dev gpu;

static int command(char const *name, void *cmd, u32 len, void *extra, u32 extra_len)
{
	static struct hdr resp;
	struct buf bufs[3];
	unsigned n = 0;
	memset(&resp, 0, sizeof(resp));
	bufs[n++] = (struct buf){ cmd, len, 0 };
	if (extra) bufs[n++] = (struct buf){ extra, extra_len, 0 };
	bufs[n++] = (struct buf){ &resp, sizeof(resp), BUF_WRITE };
	if (virtq_send(&gpu, &q, 0, bufs, n) < 0) {
		puts("vm_guest gpu_2d: no answer to "); puts(name); puts("\n");
		return -1;
	}
	if (resp.type != OK_NODATA) {
		puts("vm_guest gpu_2d: "); puts(name); puts(" answered ");
		put_hex(resp.type); puts("\n");
		return -1;
	}
	return 0;
}

static void square(u32 w, u32 x0, u32 y0, u32 color)
{
	for (u32 y = y0; y < y0 + 64; y++)
		for (u32 x = x0; x < x0 + 64; x++)
			fb[y * w + x] = color;
}

int test_main(void const *dtb)
{
	if (!virtio_find(dtb, VIRTIO_ID_GPU, &gpu))
		return result("gpu_2d", 0, "no virtio-gpu");
	if (virtio_init(&gpu, 0) || virtio_queue(&gpu, 0, &q))
		return result("gpu_2d", 0, "device setup");
	virtio_ready(&gpu);

	/* the size of scanout 0 */
	static struct hdr get;
	static struct display_info info;
	memset(&get, 0, sizeof(get));
	get.type = GET_DISPLAY_INFO;
	struct buf bufs[2] = { { &get, sizeof(get), 0 }, { &info, sizeof(info), BUF_WRITE } };
	if (virtq_send(&gpu, &q, 0, bufs, 2) < 0 || info.hdr.type != OK_DISPLAY_INFO)
		return result("gpu_2d", 0, "GET_DISPLAY_INFO");

	u32 w = info.pmodes[0].r.w, h = info.pmodes[0].r.h;
	puts("vm_guest gpu_2d: scanout 0 "); put_dec(w); puts("x"); put_dec(h);
	puts(info.pmodes[0].enabled ? " enabled\n" : " disabled\n");
	if (!w || !h || w > MAX_W || h > MAX_H || w < 320 || h < 80)
		return result("gpu_2d", 0, "display size");

	for (u32 i = 0; i < w * h; i++) fb[i] = 0x00202020;
	square(w,  16, 16, 0x00ff0000);
	square(w,  96, 16, 0x0000ff00);
	square(w, 176, 16, 0x000000ff);
	square(w, 256, 16, 0x00ffffff);

	static struct create_2d c;
	memset(&c, 0, sizeof(c));
	c.hdr.type = RESOURCE_CREATE_2D; c.resource_id = RESOURCE;
	c.format = FORMAT_B8G8R8X8; c.width = w; c.height = h;
	if (command("RESOURCE_CREATE_2D", &c, sizeof(c), 0, 0))
		return result("gpu_2d", 0, "RESOURCE_CREATE_2D");

	static struct attach a;
	static struct mem_entry e;
	memset(&a, 0, sizeof(a));
	a.hdr.type = RESOURCE_ATTACH_BACKING; a.resource_id = RESOURCE; a.nr_entries = 1;
	e.addr = (u64)fb; e.length = w * h * 4; e.pad = 0;
	if (command("RESOURCE_ATTACH_BACKING", &a, sizeof(a), &e, sizeof(e)))
		return result("gpu_2d", 0, "RESOURCE_ATTACH_BACKING");

	struct rect const full = { 0, 0, w, h };

	static struct set_scanout s;
	memset(&s, 0, sizeof(s));
	s.hdr.type = SET_SCANOUT; s.r = full; s.scanout_id = 0; s.resource_id = RESOURCE;
	if (command("SET_SCANOUT", &s, sizeof(s), 0, 0))
		return result("gpu_2d", 0, "SET_SCANOUT");

	static struct transfer t;
	memset(&t, 0, sizeof(t));
	t.hdr.type = TRANSFER_TO_HOST_2D; t.r = full; t.offset = 0; t.resource_id = RESOURCE;
	if (command("TRANSFER_TO_HOST_2D", &t, sizeof(t), 0, 0))
		return result("gpu_2d", 0, "TRANSFER_TO_HOST_2D");

	static struct flush f;
	memset(&f, 0, sizeof(f));
	f.hdr.type = RESOURCE_FLUSH; f.r = full; f.resource_id = RESOURCE;
	if (command("RESOURCE_FLUSH", &f, sizeof(f), 0, 0))
		return result("gpu_2d", 0, "RESOURCE_FLUSH");

	int ret = result("gpu_2d", 1, "");
	puts("vm_guest gpu_2d: shown\n");
	delay_ms(5000);
	return ret;
}
