/* SPDX-License-Identifier: MIT */
/*
 * card.c: Display Core's register and memory accesses on a real card (card.h). Almost everything passes straight through; the
 * boot kext decides what it lets by. Three things have their own way there:
 *   - the power controller's mailbox (DAL): Display Core writes answer, argument and message registers; the message goes to the kext
 *     as a whole, and what Display Core then reads are the card's registers again;
 *   - the display processor's memory: Display Core and dmub_srv.c work on a copy here. It goes to the card at the moment the
 *     processor is let out of reset, and its command queue command by command;
 *   - the watermark table for the power controller, which goes to its fixed place right before the message that announces it.
 * Whatever is refused or fails is remembered (card_backend_failed): the program then does not say that the monitors are lit.
 */
#include "dcx.h"
#include "card.h"

#define DAL_ARG 0x16273u
#define DAL_RESP 0x16274u
#define DAL_MSG 0x1628Au
#define DMCUB_CNTL2 0x36C0u
#define INBOX1_WPTR 0x3696u
#define INBOX1_RPTR 0x3697u
#define CW4_OFFSET 0x367Du
#define QUEUE_BYTES 0x2000u

static uint64_t mc_base, room_off, room_size, watermark_mc;
static uint8_t *room, *watermarks;
static size_t room_used, watermark_len;
static uint32_t dal_arg, cw4_low, sent, answered;
static uint64_t place[QUEUE_BYTES / 64];	/* where each command of the queue went, VRAM offset */
static bool running, failed;

static void fail(const char *what, uint32_t a, uint32_t b, int e)
{
	if (!failed || dcx_opt.log_debug)
		fprintf(stderr, "display: %s (0x%x, 0x%x): %s\n", what, a, b, card->error(e));
	failed = true;
}
bool card_backend_failed(void) { return failed; }

/* memory the card can reach: the first request is the display processor's (dcx_dmub_sw_init), the second the watermark table */
static void *card_alloc(size_t size, uint64_t *mc)
{
	if (!room) {
		room = calloc(1, room_size);
		if (!room || size > room_size)
			return NULL;
		room_used = ALIGN(size, 4);
		*mc = mc_base + room_off;
		return room;
	}
	if (watermarks || size > 4096)
		return NULL;
	watermarks = calloc(1, 4096);
	watermark_len = ALIGN(size, 4);
	*mc = watermark_mc;
	return watermarks;
}

static uint32_t queue_off(void) { return cw4_low - (uint32_t)(mc_base + room_off); }	/* of the queue in the room */

/* what the processor wrote into its queue as answers, back into the copy */
static void take_answers(uint32_t rptr)
{
	while (answered != rptr && answered != sent && rptr < QUEUE_BYTES) {
		uint32_t w[16];
		int e = card->vram_read(place[answered / 64], w, 16);

		if (e)
			fail("reading an answer of the display processor", answered, 0, e);
		else
			memcpy(room + queue_off() + answered, w, 64);
		answered = (answered + 64) % QUEUE_BYTES;
	}
}
static uint32_t card_read(uint32_t a)
{
	const uint32_t v = card->read(a);

	if (a == INBOX1_RPTR && running)
		take_answers(v);
	return v;
}
static void card_write(uint32_t a, uint32_t v)
{
	uint32_t w[16], resp = 0, after = 0;
	int e;

	switch (a) {
	case DAL_RESP:		/* always 0 here, before a message: the kext does that itself */
		return;
	case DAL_ARG:
		dal_arg = v;
		return;
	case DAL_MSG:
		if (v == 8 && watermarks) {
			e = card->watermarks(watermarks, (uint32_t)watermark_len);
			if (e)
				fail("watermark table", 0, 0, e);
		}
		e = card->dal(v, dal_arg, &resp, &after);
		if (e || resp != 1)
			fail("message to the power controller", v, dal_arg, e);
		dcx_ev('S', "0x%02x\t0x%08x\t-> 0x%08x\t%u", v, dal_arg, after, resp);
		return;
	case CW4_OFFSET:
		cw4_low = v;
		break;
	case DMCUB_CNTL2:
		if (v & 1) {
			running = false;
		} else if (!running) {
			for (size_t at = 0; at < room_used; at += 4096) {
				e = card->memory(at, room + at, (uint32_t)min_t(size_t, 4096, room_used - at));
				if (e) {
					fail("memory of the display processor", (uint32_t)at, 0, e);
					return;	/* it must not start on half of it */
				}
			}
			sent = answered = 0;
			running = true;
		}
		break;
	case INBOX1_WPTR:
		if (!running)
			break;
		if (v >= QUEUE_BYTES || v % 64) {
			fail("write pointer of the queue", v, sent, 0);
			return;
		}
		while (sent != v) {
			memcpy(w, room + queue_off() + sent, 64);
			for (unsigned tries = 0; (e = card->command(w, &place[sent / 64])) == ENOSPC && tries < 100; tries++)
				dcx_delay_ns(1000000, __func__, __LINE__);
			if (e) {
				fail("command for the display processor", w[0], w[1], e);
				return;
			}
			sent = (sent + 64) % QUEUE_BYTES;
		}
		return;
	default:
		break;
	}
	e = card->write(a, v);
	if (e)
		fail(dcx_regname(a), a, v, e);
}
static struct dcx_backend card_backend = {.name = "card", .read = card_read, .write = card_write, .peek = card_read};

void card_backend_use(uint64_t mc, uint64_t off, uint64_t size)
{
	mc_base = mc;
	room_off = off;
	room_size = size;
	watermark_mc = mc + 0x9000000ull + 0xFF000ull;	/* PhxNativeABI.h PHX_VRAM_DALWM_OFF */
	card_backend.wait_hint = card->wait_hint;
	dcx_be = &card_backend;
	dcx_alloc = card_alloc;
	dcx_real_time = card->real_time;
}
