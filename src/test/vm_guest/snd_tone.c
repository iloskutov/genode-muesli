/*
 * \brief  Test guest 'snd_tone': PCM playback of virtio-snd
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * PCM_INFO of stream 0 (output, S16, 48 kHz), SET_PARAMS (stereo, periods of
 * 1102 frames, as PulseAudio's, no multiple of the 10 ms the VMM plays at
 * once), PREPARE, START, then 1.01 s of a 1 kHz square wave in 44 periods with
 * 4 of them in flight, STOP, RELEASE. Passes if every request
 * is answered OK and the device returns the periods at the pace of
 * playback: the last one 0.9 to 1.2 s after the first was sent. The sound
 * itself is checked outside: on Qemu in its wav file, in the VMM by
 * test-record_check behind the mixer.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "guest.h"

enum {
	R_PCM_INFO = 0x100, R_PCM_SET_PARAMS, R_PCM_PREPARE, R_PCM_RELEASE,
	R_PCM_START, R_PCM_STOP, S_OK = 0x8000,
	FMT_S16 = 5, RATE_48000 = 7,
	FRAMES = 1102, CHANNELS = 2, PERIOD_BYTES = FRAMES * CHANNELS * 2,
	PERIODS = 44, IN_FLIGHT = 4,
	CONTROLQ = 0, TXQ = 2,
	DESC_NEXT = 1, DESC_WRITE = 2,
};

struct query      { u32 code, start_id, count, size; };
struct pcm_info   { u32 hda_fn_nid, features; u64 formats, rates;
                    u8 direction, channels_min, channels_max, pad[5]; };
struct set_params { u32 code, stream_id, buffer_bytes, period_bytes, features;
                    u8 channels, format, rate, pad; };
struct pcm_hdr    { u32 code, stream_id; };
struct pcm_status { u32 status, latency_bytes; };

static struct virtio_dev snd;
static struct virtq      ctrlq, txq;

static u64 now(void)  { u64 v; __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(v)); return v; }
static u64 freq(void) { u64 v; __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(v)); return v; }

static int control(void *req, u32 len, void *resp, u32 resp_len)
{
	struct buf bufs[2] = { { req, len, 0 }, { resp, resp_len, BUF_WRITE } };
	return virtq_send(&snd, &ctrlq, CONTROLQ, bufs, 2) < 0 ? -1 : 0;
}

static int pcm(u32 code)
{
	static struct pcm_hdr h;
	static u32 status;
	h.code = code; h.stream_id = 0; status = 0;
	return control(&h, sizeof(h), &status, sizeof(status)) || status != S_OK ? -1 : 0;
}

/* tx chains of the slots, slot k on descriptors 3k...3k+2 */
static u32               tx_hdr[IN_FLIGHT];
static u16               tx_data[IN_FLIGHT][FRAMES * CHANNELS];
static struct pcm_status tx_status[IN_FLIGHT];

static void tx_post(unsigned slot, unsigned period)
{
	/* 1 kHz square wave: 24 frames high, 24 low */
	for (unsigned f = 0; f < FRAMES; f++) {
		u16 const v = ((period * FRAMES + f) / 24) & 1 ? (u16)-8000 : 8000;
		tx_data[slot][2*f] = tx_data[slot][2*f + 1] = v;
	}
	tx_hdr[slot] = 0;
	tx_status[slot].status = 0;

	struct virtq_desc *d = &txq.desc[3 * slot];
	d[0] = (struct virtq_desc){ (u64)&tx_hdr[slot],    4, DESC_NEXT, (u16)(3*slot + 1) };
	d[1] = (struct virtq_desc){ (u64)tx_data[slot], PERIOD_BYTES, DESC_NEXT, (u16)(3*slot + 2) };
	d[2] = (struct virtq_desc){ (u64)&tx_status[slot], sizeof(struct pcm_status), DESC_WRITE, 0 };

	txq.avail.ring[txq.avail_idx % QUEUE_SIZE] = (u16)(3 * slot);
	barrier();
	txq.avail_idx++;
	txq.avail.idx = txq.avail_idx;
	barrier();
	wr32(snd.base + 0x50, TXQ);
}

/* wait for the next used tx chain, its slot or -1 after 2 s */
static int tx_wait(void)
{
	u64 const deadline = now() + 2 * freq();
	while (now() < deadline) {
		barrier();
		if (*(volatile u16 *)&txq.used.idx != txq.last_used) {
			u32 const id = txq.used.ring[txq.last_used % QUEUE_SIZE].id;
			txq.last_used++;
			wr32(snd.base + 0x64, rd32(snd.base + 0x60));
			return (int)(id / 3);
		}
	}
	return -1;
}

#define FAIL(what) return result("snd_tone", 0, what)

int test_main(void const *dtb)
{
	if (!virtio_find(dtb, VIRTIO_ID_SOUND, &snd)) FAIL("no virtio-snd");
	if (virtio_init(&snd, 0) || virtio_queue(&snd, CONTROLQ, &ctrlq)
	 || virtio_queue(&snd, TXQ, &txq))
		FAIL("device setup");
	virtio_ready(&snd);

	puts("vm_guest snd_tone: jacks "); put_dec(virtio_config32(&snd, 0));
	puts(" streams "); put_dec(virtio_config32(&snd, 4));
	puts(" chmaps "); put_dec(virtio_config32(&snd, 8)); puts("\n");
	if (virtio_config32(&snd, 4) < 1) FAIL("no stream");

	static struct query q;
	static struct __attribute__((packed)) { u32 status; struct pcm_info info; } qr;
	q.code = R_PCM_INFO; q.start_id = 0; q.count = 1; q.size = sizeof(struct pcm_info);
	if (control(&q, sizeof(q), &qr, sizeof(qr)) || qr.status != S_OK) FAIL("PCM_INFO");
	puts("vm_guest snd_tone: stream 0 direction "); put_dec(qr.info.direction);
	puts(" formats "); put_hex(qr.info.formats);
	puts(" rates "); put_hex(qr.info.rates);
	puts(" channels "); put_dec(qr.info.channels_min); puts("-");
	put_dec(qr.info.channels_max); puts("\n");
	if (qr.info.direction != 0 || !(qr.info.formats & (1ull << FMT_S16))
	 || !(qr.info.rates & (1ull << RATE_48000)) || qr.info.channels_max < 2)
		FAIL("stream 0 cannot play S16 stereo at 48 kHz");

	static struct set_params p;
	static u32 status;
	p.code = R_PCM_SET_PARAMS; p.stream_id = 0; p.buffer_bytes = IN_FLIGHT * PERIOD_BYTES;
	p.period_bytes = PERIOD_BYTES; p.features = 0; p.channels = CHANNELS;
	p.format = FMT_S16; p.rate = RATE_48000;
	if (control(&p, sizeof(p), &status, sizeof(status)) || status != S_OK) FAIL("SET_PARAMS");
	if (pcm(R_PCM_PREPARE)) FAIL("PREPARE");

	/* fill the queue, start, refill each returned period */
	unsigned sent = 0, done = 0;
	for (; sent < IN_FLIGHT; sent++) tx_post(sent, sent);
	u64 const start = now();
	if (pcm(R_PCM_START)) FAIL("START");

	while (done < PERIODS) {
		int const slot = tx_wait();
		if (slot < 0) FAIL("a period was not returned within 2 s");
		if (tx_status[slot].status != S_OK) FAIL("tx status");
		done++;
		if (sent < PERIODS) tx_post((unsigned)slot, sent++);
	}
	u64 const ms = (now() - start) * 1000 / freq();
	puts("vm_guest snd_tone: "); put_dec(PERIODS); puts(" periods in "); put_dec(ms); puts(" ms\n");

	if (pcm(R_PCM_STOP))    FAIL("STOP");
	if (pcm(R_PCM_RELEASE)) FAIL("RELEASE");

	return result("snd_tone", ms >= 900 && ms <= 1200, "not at the pace of playback");
}
