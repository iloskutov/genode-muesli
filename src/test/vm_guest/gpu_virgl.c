/*
 * \brief  Test guest 'gpu_virgl': the 3D commands of virtio-gpu (virgl)
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * Negotiates VIRTIO_GPU_F_VIRGL, reads the capset VIRGL2, creates a context
 * and a render target of the display's size, submits a command stream as
 * Mesa's virgl driver would (a surface, the framebuffer state, a clear to red
 * 1.0, green 0.0, blue 0.5) with a fence, reads the target back into guest
 * memory and checks the colour, and shows it on scanout 0. Passes if all
 * commands are answered OK, the fence is echoed and the colour is right,
 * then prints "vm_guest gpu_virgl: shown" and keeps the screen for 5 s
 * (tool/vm_guest_screen --color ff0080).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

enum {
	GET_DISPLAY_INFO = 0x0100, RESOURCE_CREATE_2D, RESOURCE_UNREF, SET_SCANOUT,
	RESOURCE_FLUSH, TRANSFER_TO_HOST_2D, RESOURCE_ATTACH_BACKING,
	RESOURCE_DETACH_BACKING, GET_CAPSET_INFO, GET_CAPSET,
	CTX_CREATE = 0x0200, CTX_DESTROY, CTX_ATTACH_RESOURCE, CTX_DETACH_RESOURCE,
	RESOURCE_CREATE_3D, TRANSFER_TO_HOST_3D, TRANSFER_FROM_HOST_3D, SUBMIT_3D,
	OK_NODATA = 0x1100, OK_DISPLAY_INFO, OK_CAPSET_INFO, OK_CAPSET,

	F_VIRGL = 1, FLAG_FENCE = 1, CAPSET_VIRGL2 = 2,
	FORMAT_B8G8R8X8 = 2, PIPE_TEXTURE_2D = 2, BIND_RENDER_TARGET = 1 << 1,
	CTX = 1, RESOURCE = 1, SURFACE = 2, FENCE = 42,

	/* virgl protocol (virgl_protocol.h of virglrenderer) */
	CCMD_CREATE_OBJECT = 1, CCMD_SET_FRAMEBUFFER_STATE = 5, CCMD_CLEAR = 7,
	OBJECT_SURFACE = 8, PIPE_CLEAR_COLOR0 = 1 << 2,
};

#define CMD0(cmd, obj, len) ((u32)(cmd) | ((u32)(obj) << 8) | ((u32)(len) << 16))

struct hdr  { u32 type, flags; u64 fence_id; u32 ctx_id; u8 ring_idx, pad[3]; };
struct rect { u32 x, y, w, h; };
struct box  { u32 x, y, z, w, h, d; };

struct display_info { struct hdr hdr; struct { struct rect r; u32 enabled, flags; } pmodes[16]; };
struct capset_info  { struct hdr hdr; u32 capset_index, pad; };
struct capset_info_resp { struct hdr hdr; u32 capset_id, max_version, max_size, pad; };
struct capset       { struct hdr hdr; u32 capset_id, capset_version; };
struct ctx_create   { struct hdr hdr; u32 nlen, context_init; char name[64]; };
struct ctx_resource { struct hdr hdr; u32 resource_id, pad; };
struct create_3d    { struct hdr hdr; u32 resource_id, target, format, bind, width, height,
                      depth, array_size, last_level, nr_samples, flags, pad; };
struct attach       { struct hdr hdr; u32 resource_id, nr_entries; };
struct mem_entry    { u64 addr; u32 length, pad; };
struct submit       { struct hdr hdr; u32 size, pad; };
struct transfer_3d  { struct hdr hdr; struct box box; u64 offset; u32 resource_id, level,
                      stride, layer_stride; };
struct set_scanout  { struct hdr hdr; struct rect r; u32 scanout_id, resource_id; };
struct flush        { struct hdr hdr; struct rect r; u32 resource_id, pad; };

static struct virtq      q;
static struct virtio_dev gpu;
static struct hdr        resp;

static u32 * const fb = (u32 *)SCRATCH_RAM;
enum { MAX_W = 1920, MAX_H = 1200 };

/* IEEE 754 single precision: 1.0, 0.5, 0.0 (the guest is built without FP) */
enum : u32 { F1_0 = 0x3f800000, F0_5 = 0x3f000000, F0_0 = 0 };

/* send a command (with optional extra data), the answer into 'out' */
static int send(void *cmd, u32 len, void *extra, u32 extra_len, void *out, u32 out_len)
{
	struct buf bufs[3];
	unsigned n = 0;
	memset(out, 0, out_len);
	bufs[n++] = (struct buf){ cmd, len, 0 };
	if (extra) bufs[n++] = (struct buf){ extra, extra_len, 0 };
	bufs[n++] = (struct buf){ out, out_len, BUF_WRITE };
	return virtq_send(&gpu, &q, 0, bufs, n) < 0 ? -1 : 0;
}

static int command(char const *name, void *cmd, u32 len, void *extra, u32 extra_len)
{
	if (send(cmd, len, extra, extra_len, &resp, sizeof(resp)) || resp.type != OK_NODATA) {
		puts("vm_guest gpu_virgl: "); puts(name); puts(" answered ");
		put_hex(resp.type); puts("\n");
		return -1;
	}
	return 0;
}

#define FAIL(what) return result("gpu_virgl", 0, what)

int test_main(void const *dtb)
{
	if (!virtio_find(dtb, VIRTIO_ID_GPU, &gpu)) FAIL("no virtio-gpu");
	if (virtio_init(&gpu, F_VIRGL) || virtio_queue(&gpu, 0, &q)) FAIL("device setup");

	/* the feature is negotiated if the device offered it */
	wr32(gpu.base + 0x14, 0);
	if (!(rd32(gpu.base + 0x10) & F_VIRGL)) FAIL("no VIRTIO_GPU_F_VIRGL");
	virtio_ready(&gpu);

	u32 const num_capsets = virtio_config32(&gpu, 12);
	puts("vm_guest gpu_virgl: "); put_dec(num_capsets); puts(" capsets\n");

	static struct hdr get;
	static struct display_info info;
	memset(&get, 0, sizeof(get));
	get.type = GET_DISPLAY_INFO;
	if (send(&get, sizeof(get), 0, 0, &info, sizeof(info)) || info.hdr.type != OK_DISPLAY_INFO)
		FAIL("GET_DISPLAY_INFO");
	u32 const w = info.pmodes[0].r.w, h = info.pmodes[0].r.h;
	puts("vm_guest gpu_virgl: scanout 0 "); put_dec(w); puts("x"); put_dec(h); puts("\n");
	if (!w || !h || w > MAX_W || h > MAX_H) FAIL("display size");

	/* the capset VIRGL2 */
	u32 caps_version = 0, caps_size = 0;
	for (u32 i = 0; i < num_capsets; i++) {
		static struct capset_info ci;
		static struct capset_info_resp cr;
		memset(&ci, 0, sizeof(ci));
		ci.hdr.type = GET_CAPSET_INFO; ci.capset_index = i;
		if (send(&ci, sizeof(ci), 0, 0, &cr, sizeof(cr)) || cr.hdr.type != OK_CAPSET_INFO)
			FAIL("GET_CAPSET_INFO");
		puts("vm_guest gpu_virgl: capset "); put_dec(cr.capset_id);
		puts(" version "); put_dec(cr.max_version);
		puts(" size "); put_dec(cr.max_size); puts("\n");
		if (cr.capset_id == CAPSET_VIRGL2) { caps_version = cr.max_version; caps_size = cr.max_size; }
	}
	if (!caps_size || caps_size > 4096) FAIL("no capset VIRGL2");

	static struct capset cs;
	static u8 caps[sizeof(struct hdr) + 4096];
	memset(&cs, 0, sizeof(cs));
	cs.hdr.type = GET_CAPSET; cs.capset_id = CAPSET_VIRGL2; cs.capset_version = caps_version;
	if (send(&cs, sizeof(cs), 0, 0, caps, sizeof(struct hdr) + caps_size)
	 || ((struct hdr *)caps)->type != OK_CAPSET)
		FAIL("GET_CAPSET");
	/* virgl_caps_v1: max_version, sampler bits (4), glsl_level at 5*4 + ... */
	puts("vm_guest gpu_virgl: caps max_version "); put_dec(*(u32 *)(caps + sizeof(struct hdr)));
	puts("\n");

	static struct ctx_create cc;
	memset(&cc, 0, sizeof(cc));
	cc.hdr.type = CTX_CREATE; cc.hdr.ctx_id = CTX; cc.nlen = 4;
	memcpy(cc.name, "test", 4);
	if (command("CTX_CREATE", &cc, sizeof(cc), 0, 0)) FAIL("CTX_CREATE");

	static struct create_3d c3;
	memset(&c3, 0, sizeof(c3));
	c3.hdr.type = RESOURCE_CREATE_3D; c3.resource_id = RESOURCE; c3.target = PIPE_TEXTURE_2D;
	c3.format = FORMAT_B8G8R8X8; c3.bind = BIND_RENDER_TARGET; c3.width = w; c3.height = h;
	c3.depth = 1; c3.array_size = 1;
	if (command("RESOURCE_CREATE_3D", &c3, sizeof(c3), 0, 0)) FAIL("RESOURCE_CREATE_3D");

	static struct attach a;
	static struct mem_entry e;
	memset(&a, 0, sizeof(a));
	a.hdr.type = RESOURCE_ATTACH_BACKING; a.resource_id = RESOURCE; a.nr_entries = 1;
	e.addr = (u64)fb; e.length = w * h * 4; e.pad = 0;
	if (command("RESOURCE_ATTACH_BACKING", &a, sizeof(a), &e, sizeof(e)))
		FAIL("RESOURCE_ATTACH_BACKING");

	static struct ctx_resource cr;
	memset(&cr, 0, sizeof(cr));
	cr.hdr.type = CTX_ATTACH_RESOURCE; cr.hdr.ctx_id = CTX; cr.resource_id = RESOURCE;
	if (command("CTX_ATTACH_RESOURCE", &cr, sizeof(cr), 0, 0)) FAIL("CTX_ATTACH_RESOURCE");

	/* the commands as Mesa's virgl driver encodes them */
	static u32 stream[] = {
		CMD0(CCMD_CREATE_OBJECT, OBJECT_SURFACE, 5),
		SURFACE, RESOURCE, FORMAT_B8G8R8X8, 0, 0,
		CMD0(CCMD_SET_FRAMEBUFFER_STATE, 0, 3),
		1, 0, SURFACE,
		CMD0(CCMD_CLEAR, 0, 8),
		PIPE_CLEAR_COLOR0, F1_0, F0_0, F0_5, F1_0, 0, 0, 0,
	};

	static struct submit s;
	memset(&s, 0, sizeof(s));
	s.hdr.type = SUBMIT_3D; s.hdr.ctx_id = CTX; s.size = sizeof(stream);
	s.hdr.flags = FLAG_FENCE; s.hdr.fence_id = FENCE;
	if (command("SUBMIT_3D", &s, sizeof(s), stream, sizeof(stream))) FAIL("SUBMIT_3D");
	if (!(resp.flags & FLAG_FENCE) || resp.fence_id != FENCE) FAIL("fence not echoed");

	/* read the target back into guest memory */
	for (u32 i = 0; i < w * h; i++) fb[i] = 0;
	static struct transfer_3d t;
	memset(&t, 0, sizeof(t));
	t.hdr.type = TRANSFER_FROM_HOST_3D; t.hdr.ctx_id = CTX;
	t.box = (struct box){ 0, 0, 0, w, h, 1 }; t.resource_id = RESOURCE; t.stride = w * 4;
	if (command("TRANSFER_FROM_HOST_3D", &t, sizeof(t), 0, 0)) FAIL("TRANSFER_FROM_HOST_3D");

	u32 const px = fb[(h / 2) * w + w / 2] & 0xffffff;
	puts("vm_guest gpu_virgl: pixel "); put_hex(px); puts("\n");
	u32 const b = px & 0xff;
	if ((px & 0xffff00) != 0xff0000 || (b != 0x7f && b != 0x80)) FAIL("cleared colour");

	static struct set_scanout so;
	memset(&so, 0, sizeof(so));
	so.hdr.type = SET_SCANOUT; so.r = (struct rect){ 0, 0, w, h }; so.resource_id = RESOURCE;
	if (command("SET_SCANOUT", &so, sizeof(so), 0, 0)) FAIL("SET_SCANOUT");

	static struct flush f;
	memset(&f, 0, sizeof(f));
	f.hdr.type = RESOURCE_FLUSH; f.r = (struct rect){ 0, 0, w, h }; f.resource_id = RESOURCE;
	if (command("RESOURCE_FLUSH", &f, sizeof(f), 0, 0)) FAIL("RESOURCE_FLUSH");

	int const ret = result("gpu_virgl", 1, "");
	puts("vm_guest gpu_virgl: shown\n");
	delay_ms(5000);
	return ret;
}
