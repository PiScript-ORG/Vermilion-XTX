/* SPDX-License-Identifier: MIT */
/*
 * phxdisplay: lights the monitors of an RX 7900 XTX / XT with AMD's own Display Core (Linux 6.8, unmodified), started the way amdgpu
 * starts it, and tells the boot kext what is lit (src/vermilion-boot/PhxDisplays.h). Runs once, as root, after the card's
 * start-up (navi31_up.sh) and before macOS' accelerator takes the card.
 *
 *   phxdisplay --firmware dcn_3_2_0_dmcub.bin [--vbios FILE] [--only-boot-monitor] [--stay] [--log FILE] [-v]
 *
 * Without --vbios the card's video BIOS comes from the ACPI table VFCT (vbios.h).
 *
 * The monitor with the boot picture keeps exactly the timing the firmware gave it, and its picture stays where it is. Every other
 * one gets the mode it prefers, as far as output, cable and all monitors together allow it; one that cannot be lit is left dark.
 * --stay: goes on running after "monitors lit" and looks at the connectors twice a second. A monitor that went and comes back (cable,
 * power switch, a lost DisplayPort link) gets its signal again, the way amdgpu repairs a lost link; its pipe runs on all the
 * time, so macOS does not notice. A monitor that is new gets lit too and is added to the table. SIGTERM ends it, the monitors stay lit.
 * Exit 0: lit, and the kext agrees. 3: nothing was changed. 1: the card was changed, and the monitors are not as they should be.
 */
#include <signal.h>
#include "dcx_core.h"
#include "dm_helpers.h"
#include "link.h"
#include "card.h"
#include "monitor.h"
#include "vbios.h"
#include "../vermilion-boot/PhxDisplays.h"
#include "dcn/dcn_3_2_0_offset.h"
#include "dcn/dcn_3_2_0_sh_mask.h"

#define SEG1 0xC0u
#define SEG2 0x34C0u
#define R(r) ((reg##r##_BASE_IDX == 1 ? SEG1 : SEG2) + reg##r)
#define RI(b, r, n) (R(b##0_##r) + (n) * (R(b##1_##r) - R(b##0_##r)))
#define F(v, r, f) (((v) & r##__##f##_MASK) >> r##__##f##__SHIFT)
#define MEMSIZE 0xDE3u		/* RCC_CONFIG_MEMSIZE, MiB */

static bool touched;		/* from here on a failure is not "nothing was changed" */
struct boot { int phy; uint32_t w, h, pitch, khz, htotal, vtotal, hfp, hsync, vfp, vsync; bool hpos, vpos; };
struct want {
	struct dcx_display d;
	struct monitor m;
	struct mon_limits l;
	struct dc_sink *sink;
	unsigned conn;
	bool boot;
};

static void __attribute__((__noreturn__, __format__(printf, 1, 2))) stop(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	printf("phxdisplay: ");
	vprintf(fmt, ap);
	printf("%s\n", touched ? "" : ": nothing was changed");
	va_end(ap);
	card->close();
	exit(touched ? 1 : 3);
}
static uint8_t *load(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;
	long len;

	if (!f || fseek(f, 0, SEEK_END) || (len = ftell(f)) <= 0 || len > 4 << 20 || fseek(f, 0, SEEK_SET) || !(b = malloc((size_t)len)) || fread(b, 1, (size_t)len, f) != (size_t)len)
		stop("cannot read %s", path);
	fclose(f);
	*n = (size_t)len;
	return b;
}
/* Which output shows the boot picture, and how. The firmware puts it on pipe 0, the picture at the start of video memory. */
static bool find_boot(struct boot *b, uint64_t mc_base)
{
	const uint32_t on = card->read(R(OTG0_OTG_CONTROL)), hb = card->read(R(OTG0_OTG_H_BLANK_START_END)), vb = card->read(R(OTG0_OTG_V_BLANK_START_END));
	const uint32_t hs = card->read(R(OTG0_OTG_H_SYNC_A)), vs = card->read(R(OTG0_OTG_V_SYNC_A));
	const uint64_t at = (uint64_t)(card->read(R(HUBPREQ0_DCSURF_PRIMARY_SURFACE_ADDRESS_HIGH)) & 0xffff) << 32 | card->read(R(HUBPREQ0_DCSURF_PRIMARY_SURFACE_ADDRESS));
	const uint32_t view = card->read(R(HUBP0_DCSURF_PRI_VIEWPORT_DIMENSION));

	*b = (struct boot){.phy = -1};
	if (on == 0xffffffff || (on & 0x10001) != 0x10001 || at != mc_base)
		return false;
	for (int d = 0; d < 5 && b->phy < 0; d++) {
		if (!(card->read(RI(DIG, DIG_BE_EN_CNTL, d)) & 1))
			continue;
		const uint32_t fes = F(card->read(RI(DIG, DIG_BE_CNTL, d)), DIG0_DIG_BE_CNTL, DIG_FE_SOURCE_SELECT);
		for (int fe = 0; fe < 5; fe++)
			if (fes >> fe & 1 && F(card->read(RI(DIG, DIG_FE_CNTL, fe)), DIG0_DIG_FE_CNTL, DIG_SOURCE_SELECT) == 0)
				b->phy = d;
	}
	b->w = view & 0x3fff;
	b->h = view >> 16 & 0x3fff;
	b->pitch = ((card->read(R(HUBPREQ0_DCSURF_SURFACE_PITCH)) & 0x3fff) + 1) * 4;
	b->htotal = (card->read(R(OTG0_OTG_H_TOTAL)) & 0x7fff) + 1;
	b->vtotal = (card->read(R(OTG0_OTG_V_TOTAL)) & 0x7fff) + 1;
	/* the timing generator counts from the start of the sync: active ends at blank start, front porch = total - blank start */
	b->hfp = b->htotal - (hb & 0x7fff);
	b->vfp = b->vtotal - (vb & 0x7fff);
	b->hsync = (hs >> 16 & 0x7fff) - (hs & 0x7fff);
	b->vsync = (vs >> 16 & 0x7fff) - (vs & 0x7fff);
	b->hpos = !(card->read(R(OTG0_OTG_H_SYNC_A_CNTL)) & 1);
	b->vpos = !(card->read(R(OTG0_OTG_V_SYNC_A_CNTL)) & 1);
	if ((hb & 0x7fff) - (hb >> 16 & 0x7fff) != b->w || (vb & 0x7fff) - (vb >> 16 & 0x7fff) != b->h)
		return false;	/* a scaled picture: not something this program can keep */
	/* its pixel clock: count pictures for half a second */
	const uint32_t f0 = card->read(R(OTG0_OTG_STATUS_FRAME_COUNT)) & 0xffffff;
	uint32_t f1 = f0, f2;
	const uint64_t limit = dcx_time_ns() + 200000000;
	while ((f1 = card->read(R(OTG0_OTG_STATUS_FRAME_COUNT)) & 0xffffff) == f0 && dcx_time_ns() < limit)
		dcx_time_advance(20000);
	const uint64_t t1 = dcx_time_ns();
	dcx_time_advance(500000000);
	f2 = card->read(R(OTG0_OTG_STATUS_FRAME_COUNT)) & 0xffffff;
	while ((card->read(R(OTG0_OTG_STATUS_FRAME_COUNT)) & 0xffffff) == f2 && dcx_time_ns() < limit + 900000000)
		dcx_time_advance(20000);
	const uint64_t t2 = dcx_time_ns();
	const uint32_t frames = (f2 + 1 - f1) & 0xffffff;
	if (f1 == f0 || !frames || frames > 200)
		return false;
	b->khz = (uint32_t)((double)frames * b->htotal * b->vtotal / ((double)(t2 - t1) / 1e9) / 1000.0 + 0.5);
	return b->phy >= 0 && b->w >= 640 && b->h >= 400;
}
/* the exact clock behind a measured one: that of the same timing in the monitor's own list, else rounded to 10 kHz */
static uint32_t exact_khz(const struct boot *b, const struct monitor *m)
{
	uint32_t best = 0, off = b->khz / 200;

	for (unsigned i = 0; i < m->n; i++) {
		const struct mon_timing *t = &m->t[i];
		const uint32_t d = t->khz > b->khz ? t->khz - b->khz : b->khz - t->khz;
		if (t->htotal == b->htotal && t->vtotal == b->vtotal && t->hact == b->w && t->vact == b->h && d < off)
			best = t->khz, off = d;
	}
	return best ? best : (b->khz + 5) / 10 * 10;
}
static void set_timing(struct want *w, const struct mon_timing *t)
{
	w->d.t = (struct dcx_timing){.pclk_khz = t->khz, .ha = t->hact, .hss = t->hact + t->hfp, .hse = t->hact + t->hfp + t->hsync, .ht = t->htotal,
				     .va = t->vact, .vss = t->vact + t->vfp, .vse = t->vact + t->vfp + t->vsync, .vt = t->vtotal,
				     .hpos = t->hpos, .vpos = t->vpos, .vic = t->vic, .cea_16_9 = t->vic && t->hact * 9u == t->vact * 16u};
	w->d.s = (struct dcx_surface){.pitch_bytes = ALIGN(t->hact, 64u) * 4, .w = t->hact, .h = t->vact, .present = true};
}
/* the monitor's best mode within w->l; false = none left */
static bool choose(struct want *w)
{
	const int i = mon_pick(&w->m, &w->l, 0);

	if (i < 0)
		return false;
	set_timing(w, &w->m.t[i]);
	return true;
}
/* the next one down, by pixel clock */
static bool lower(struct want *w)
{
	if (w->boot || w->d.t.pclk_khz <= 25175)
		return false;
	w->l.max_khz = w->d.t.pclk_khz - 1;
	return choose(w);
}

static struct phx_display entry(const struct want *w, unsigned pipe)
{
	const struct dcx_timing *m = &w->d.t;
	const struct dc_edid *e = &w->sink->dc_edid;
	struct phx_display d = {.pipe = pipe, .width = m->ha, .height = m->va, .pitch = w->d.s.pitch_bytes, .khz = m->pclk_khz, .hfp = m->hss - m->ha,
					  .hsync = m->hse - m->hss, .htotal = m->ht, .vfp = m->vss - m->va, .vsync = m->vse - m->vss, .vtotal = m->vt,
					  .flags = (m->hpos ? PHX_DISPLAY_HPOS : 0) | (m->vpos ? PHX_DISPLAY_VPOS : 0), .edid_len = min_t(uint32_t, e->length, PHX_DISPLAY_EDID_MAX)};

	memcpy(d.edid, e->raw_edid, d.edid_len);
	return d;
}
static void make_table(struct phx_displays *t, const struct want *w, unsigned n)
{
	memset(t, 0, sizeof(*t));
	t->version = PHX_DISPLAYS_VERSION;
	t->n = n;
	for (unsigned i = 0; i < n; i++)
		t->d[i] = entry(&w[i], i);
}
/* the monitor on connector i: what it is and what it can show */
static bool look(struct want *x, unsigned i, bool boot)
{
	struct dc_link *link = dcx_conns[i].link;
	const int phy = (int)link->link_enc->transmitter;

	*x = (struct want){.sink = link->local_sink, .conn = i, .boot = boot};
	snprintf(x->d.name, sizeof(x->d.name), "output %c", 'A' + phy);
	x->d.phy = phy;
	x->d.bpc = 8;
	x->d.sig = x->sink->sink_signal == SIGNAL_TYPE_DISPLAY_PORT ? DCX_DP : x->sink->sink_signal == SIGNAL_TYPE_HDMI_TYPE_A ? DCX_HDMI : DCX_DVI;
	return mon_parse(x->sink->dc_edid.raw_edid, x->sink->dc_edid.length, &x->m);
}
/* its best mode, when it is not the boot monitor */
static bool first_mode(struct want *x, bool edid)
{
	if (!edid) { printf("%s: a monitor that does not say what it can show: left dark\n", x->d.name); return false; }
	x->l.max_khz = x->d.sig == DCX_DVI ? 165000 : x->d.sig == DCX_HDMI ? (x->m.scdc ? 600000 : 340000) : 0;
	if (!choose(x)) { printf("%s: no mode that fits: left dark\n", x->d.name); return false; }
	return true;
}
static const char *sig_name(const struct want *w) { return w->d.sig == DCX_DP ? "DisplayPort" : w->d.sig == DCX_HDMI ? "HDMI" : "DVI"; }
static void say_lit(const struct want *w, const struct phx_display *d, bool boot)
{
	const uint32_t mhz = phx_display_mhz(d);

	printf("lit: %s, %s, pipe %u: %ux%u at %u.%02u Hz%s\n", w->d.name, sig_name(w), d->pipe, d->width, d->height, mhz / 1000, mhz % 1000 / 10,
	       boot ? ", boot picture" : d->b ? ", double buffer" : ", single buffer");
}
/* the one pipe that shows stream i, -1 = none or more */
static int pipe_of(const struct dc *dc, unsigned i)
{
	int pipe = -1;

	for (int p = 0; p < dc->res_pool->pipe_count; p++) {
		const struct pipe_ctx *x = &dc->current_state->res_ctx.pipe_ctx[p];
		if (x->stream == dcx_streams[i] && x->plane_state)
			pipe = pipe < 0 && x->stream_res.tg && x->stream_res.tg->inst == p ? p : 99;
	}
	return pipe > 3 ? -1 : pipe;
}

static void one_pipe_each(struct dc *dc)
{	/* a lone fast monitor would get two pipes and lose one when a second monitor comes: here every picture has one, for good */
	dc->debug.enable_single_display_2to1_odm_policy = false;
	/* SubVP hides memory clock switches of fast monitors with hidden second pipes, which have to be told of every new picture;
	 * macOS' pictures are swapped without Display Core. Without it the memory stays fast with such monitors. */
	dc->debug.force_disable_subvp = true;
}

/* ---- --stay ---------------------------------------------------------------------------------------------------------------------- */
static volatile sig_atomic_t leave;
static void on_signal(int s) { (void)s; leave = 1; }

#define TICK 500000000ull
#define SECOND 1000000000ull
struct spot {			/* one connector */
	int lit;		/* its place in the table, -1 = none */
	bool here, back;	/* a monitor is plugged in; it came back since its signal was last made */
	bool done;		/* nothing more to do for the one that is there */
	unsigned tries, bad;
	uint64_t next;		/* not before */
};
static bool plugged(const struct dc_link *l)
{
	return card->read(RI(HPD, DC_HPD_INT_STATUS, l->link_enc->hpd_source)) & HPD0_DC_HPD_INT_STATUS__DC_HPD_SENSE_DELAYED_MASK;
}
/* a DisplayPort monitor that says it does not get the signal */
static bool lost(struct dc *dc, struct dc_link *l)
{
	union hpd_irq_data irq = {0};

	return dc->link_srv->dp_read_hpd_rx_irq_data(l, &irq) == DC_OK && dc->link_srv->dp_parse_link_loss_status(l, &irq);
}
/* 1: the monitor there now can show what its pipe sends; 0: it cannot; -1: it does not answer yet */
static int fits(struct dc *dc, struct dc_link *l, const struct want *w)
{
	const struct dc_edid *old = &w->sink->dc_edid;
	const struct dcx_timing *t = &w->d.t;
	struct dc_sink *probe = kzalloc(sizeof(*probe), GFP_KERNEL);
	static struct monitor m;
	int r;

	if (!probe)
		return -1;
	probe->ctx = dc->ctx;
	probe->link = l;
	probe->sink_signal = w->sink->sink_signal;
	const enum dc_edid_status st = dm_helpers_read_local_edid(dc->ctx, l, probe);
	r = st == EDID_OK || st == EDID_THE_SAME ? 0 : -1;
	if (!r && probe->dc_edid.length == old->length && !memcmp(probe->dc_edid.raw_edid, old->raw_edid, old->length))
		r = 1;
	if (!r && mon_parse(probe->dc_edid.raw_edid, probe->dc_edid.length, &m))
		for (unsigned i = 0; i < m.n; i++)
			if (m.t[i].hact == t->ha && m.t[i].vact == t->va && m.t[i].htotal == t->ht && m.t[i].vtotal == t->vt &&
			    abs((int)m.t[i].khz - (int)t->pclk_khz) <= (int)(t->pclk_khz / 200))
				r = 1;
	kfree(probe);
	return r;
}
/* a monitor that is new: the others keep mode, pipe and place; it takes what is left. false = stays dark, nothing was changed */
static bool add(struct dc *dc, struct want *w, unsigned *count, struct phx_displays *table, uint64_t mc, uint64_t window, unsigned conn)
{
	struct dc_link *l = dcx_conns[conn].link;
	const unsigned n = *count;
	struct want *x = &w[n];
	struct phx_displays t = *table;
	int e;

	if (!dc_link_detect(l, DETECT_REASON_HPD) || !l->local_sink || !l->local_sink->dc_edid.length)
		return false;
	if (!first_mode(x, look(x, conn, false)))
		return false;
	dcx_conns[conn].disp = &x->d;
	for (;;) {
		t.n = n + 1;
		t.d[n] = entry(x, n);
		if ((t.d[n].a = phx_display_find(&t, n, phx_display_bytes(&t.d[n]), window))) {
			t.d[n].b = phx_display_find(&t, n + 1, phx_display_bytes(&t.d[n]), window);
			x->d.s.mc_addr = mc + t.d[n].a;
			dcx_streams[n] = dcx_make_stream(dc, &x->d);
			dcx_planes[n] = dcx_make_plane(dc, &x->d);
			const enum dc_status st = dcx_check(dc, dcx_streams, dcx_planes, n + 1, (1u << (n + 1)) - 1);
			if (st == DC_OK)
				break;
			dc_plane_state_release(dcx_planes[n]);
			dc_stream_release(dcx_streams[n]);
			printf("%u monitors like this: %s\n", n + 1, dc_status_to_str(st));
		} else
			printf("%s: %ux%u: no room in video memory\n", x->d.name, t.d[n].width, t.d[n].height);
		if (!lower(x)) {
			printf("%s: left dark\n", x->d.name);
			dcx_conns[conn].disp = NULL;
			return false;
		}
	}
	if ((e = card->dark(t.d[n].a, phx_display_bytes(&t.d[n]))) || (t.d[n].b && (e = card->dark(t.d[n].b, phx_display_bytes(&t.d[n])))))
		stop("the memory for a picture cannot be cleared (%s)", card->error(e));
	dcx_commit(dc, n + 1, (1u << n) - 1, (1u << (n + 1)) - 1, true);
	dcx_time_advance(100000000);
	for (unsigned i = 0; i <= n; i++) {
		const int pipe = pipe_of(dc, i);
		if (pipe < 0 || (i < n && (uint32_t)pipe != t.d[i].pipe)) stop("%s is not on the pipe it should have", w[i].d.name);
		t.d[i].pipe = (uint32_t)pipe;
	}
	if (card_backend_failed()) stop("the kext or the card did not take everything Display Core sent");
	if ((e = card->lit(&t, sizeof(t)))) stop("the card does not do what it was told (%s; sysctl debug.phxdisplays)", card->error(e));
	*table = t;
	*count = n + 1;
	say_lit(x, &t.d[n], false);
	if (card->heads)
		printf("%s: macOS has %d screens; it uses a new one after a log-out\n", x->d.name, card->heads());
	return true;
}
static void watch(struct dc *dc, struct want *w, unsigned n, struct phx_displays *table, uint64_t mc, uint64_t window, uint32_t mib, bool only_boot)
{
	struct spot s[DCX_CONNS] = {0};

	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	for (unsigned i = 0; i < dc->link_count; i++) {
		s[i].lit = -1;
		for (unsigned k = 0; k < n; k++)
			if (w[k].conn == i)
				s[i].lit = (int)k;
		s[i].here = dcx_conns[i].link && plugged(dcx_conns[i].link);
		s[i].done = s[i].here && s[i].lit < 0;	/* it was looked at a moment ago */
	}
	while (!leave) {
		dcx_time_advance(TICK);
		if (leave)
			break;
		if (card->read(MEMSIZE) != mib) stop("the card does not answer any more");
		const uint64_t now = dcx_time_ns();
		for (unsigned i = 0; i < dc->link_count; i++) {
			struct dc_link *l = dcx_conns[i].link;
			struct spot *p = &s[i];
			if (!l)
				continue;
			const char out = (char)('A' + l->link_enc->transmitter);
			const bool here = plugged(l);
			if (here != p->here) {
				*p = (struct spot){.lit = p->lit, .here = here, .back = here, .next = now + SECOND};
				printf("output %c: the monitor is %s\n", out, here ? "plugged in" : "gone");
				continue;
			}
			if (!here || p->done || now < p->next)
				continue;
			if (p->lit < 0) {
				p->done = true;
				if (!only_boot && n < DCX_MAX_DISP && add(dc, w, &n, table, mc, window, i)) {
					p->lit = (int)n - 1;
					p->done = p->back = false;
				}
				p->next = dcx_time_ns() + 2 * SECOND;
				continue;
			}
			const struct want *x = &w[p->lit];
			if (!p->back) {		/* it was not unplugged: does it still get its signal? Two bad answers in a row count */
				p->next = now + 2 * SECOND;
				p->bad = x->d.sig == DCX_DP && lost(dc, l) ? p->bad + 1 : 0;
				if (p->bad < 2) {
					if (!p->bad) p->tries = 0;
					continue;
				}
			}
			const int f = p->back ? fits(dc, l, x) : 1;
			if (!f) {
				printf("%s: another monitor, and it cannot show %ux%u as the one before: dark until the next start\n", x->d.name, x->d.t.ha, x->d.t.va);
				p->done = true;
				continue;
			}
			if (f > 0)		/* amdgpu's own repair: the output off and on again, with training; the pipe behind it runs on */
				dc->link_srv->dp_handle_link_loss(l);
			if (card_backend_failed()) stop("the kext or the card did not take everything Display Core sent");
			if (f > 0 && !(x->d.sig == DCX_DP && lost(dc, l))) {
				printf("%s: has its picture again\n", x->d.name);
				p->back = false;
				p->bad = 0;
				p->next = dcx_time_ns() + 2 * SECOND;
			} else if (++p->tries < 6)
				p->next = dcx_time_ns() + (SECOND << p->tries);
			else {			/* asleep perhaps: it may wake up without a word */
				if (p->tries == 6) printf("%s: does not take the signal: tried once a minute from now on\n", x->d.name);
				p->next = dcx_time_ns() + 60 * SECOND;
			}
		}
	}
	printf("phxdisplay: ends, the monitors stay as they are\n");
}

#ifdef PHXDISPLAY_SIM
#define main phxdisplay_main	/* test/card_sim.cpp starts it on the simulated card */
int phxdisplay_main(int argc, char **argv);
#endif
int main(int argc, char **argv)
{
	const char *vb = NULL, *fwp = NULL, *logp = NULL;
	bool only_boot = false, stay = false;
	uint64_t mc, room_off, room_size, window;
	uint8_t *bios, *fw;
	size_t bios_n, fw_n;
	struct dcx_dmcub_fw f;
	struct boot boot;
	struct want w[DCX_MAX_DISP];
	unsigned n = 0;
	struct phx_displays table;
	struct dc *dc;
	int e;

	setvbuf(stdout, NULL, _IOLBF, 0);
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--vbios") && i + 1 < argc) vb = argv[++i];
		else if (!strcmp(argv[i], "--firmware") && i + 1 < argc) fwp = argv[++i];
		else if (!strcmp(argv[i], "--log") && i + 1 < argc) logp = argv[++i];
		else if (!strcmp(argv[i], "--only-boot-monitor")) only_boot = true;
		else if (!strcmp(argv[i], "--stay")) stay = true;
		else if (!strcmp(argv[i], "-v")) dcx_opt.log_debug = true;
		else { fprintf(stderr, "usage: phxdisplay --firmware FILE [--vbios FILE] [--only-boot-monitor] [--stay] [--log FILE] [-v]\n"); return 2; }
	}
	if (!fwp) { fprintf(stderr, "phxdisplay: --firmware is needed\n"); return 2; }

	/* 1. everything that can go wrong without touching the card */
	e = card->open(&mc, &room_off, &room_size, &window);
	if (e) { printf("phxdisplay: the boot kext does not let us in (%s): nothing was changed\n", card->error(e)); return 3; }
	bios = vb ? load(vb, &bios_n) : card->vbios ? card->vbios(&bios_n) : NULL;
	if (!bios) stop("the PC keeps no copy of the card's video BIOS (ACPI table VFCT); save one under Linux and give it with --vbios");
	if (!(bios_n = vbios_ok(bios, bios_n))) stop("%s is not the video BIOS of an RX 7900 XT or XTX", vb ? vb : "what the PC keeps");
	fw = load(fwp, &fw_n);
	if (!dcx_dmcub_parse(fw, fw_n, &f)) stop("%s is not the display processor's firmware", fwp);
	const uint32_t mib = card->read(MEMSIZE);
	if (mib < 8000 || mib > 24576) stop("the card does not answer (memory size 0x%x)", mib);
	dcx_real_time = card->real_time;
	if (!find_boot(&boot, mc)) stop("no monitor shows the firmware's boot picture in a way that can be kept");
	printf("boot monitor: output %c, %ux%u, %u kHz\n", 'A' + boot.phy, boot.w, boot.h, boot.khz);
	if (boot.pitch % 256 || boot.pitch < boot.w * 4 || (uint64_t)boot.pitch * boot.h > PHX_DISPLAY_CONSOLE_END) stop("the boot picture has an unusable layout (%u bytes a line)", boot.pitch);

	/* 2. the display processor's own firmware, then Display Core, which looks at every connector */
	dcx_opt.fb_mc_base = mc;
	dcx_opt.vram_bytes = (uint64_t)mib << 20;
	dcx_opt.vram_channels = mib > 20480 ? 24 : 20;
	dcx_opt.pci_rev = mib > 20480 ? 0xc8 : 0xcc;
	if (logp && !(dcx_logf = fopen(logp, "w"))) stop("cannot write %s", logp);
	touched = true;
	dcx_die_code = 1;
	if ((e = card->firmware(51, f.psp, f.psp_size))) stop("the security processor did not take the display firmware (%s)", card->error(e));
	card_backend_use(mc, room_off, room_size);
	dc = dcx_start(bios, bios_n, fw, fw_n, one_pipe_each);
	printf("display processor: firmware 0x%08x runs\n", f.version);

	/* 3. who is there, and what they can show. The boot monitor is number 0. */
	for (unsigned pass = 0; pass < 2; pass++)
		for (unsigned i = 0; i < dc->link_count && n < DCX_MAX_DISP; i++) {
			struct dc_link *link = dcx_conns[i].link;
			struct want *x = &w[n];
			if (!link || !link->local_sink)
				continue;
			const int phy = (int)link->link_enc->transmitter;
			if ((phy == boot.phy) != (pass == 0) || (pass && (!n || only_boot)))
				continue;
			const bool edid = look(x, i, pass == 0);
			if (x->boot) {
				const struct mon_timing t = {.khz = edid ? exact_khz(&boot, &x->m) : (boot.khz + 5) / 10 * 10, .hact = (uint16_t)boot.w, .hfp = (uint16_t)boot.hfp, .hsync = (uint16_t)boot.hsync,
							     .htotal = (uint16_t)boot.htotal, .vact = (uint16_t)boot.h, .vfp = (uint16_t)boot.vfp, .vsync = (uint16_t)boot.vsync,
							     .vtotal = (uint16_t)boot.vtotal, .hpos = boot.hpos, .vpos = boot.vpos};
				set_timing(x, &t);
				x->d.s.pitch_bytes = boot.pitch;
			} else if (!first_mode(x, edid))
				continue;
			dcx_conns[i].disp = &x->d;
			n++;
		}
	if (!n) stop("Display Core does not see the boot monitor any more");

	/* 4. a mode for each that all of them can have together, and a place for every picture */
	for (;;) {
		make_table(&table, w, n);
		if (phx_displays_place(&table, window)) {
			for (unsigned i = 0; i < n; i++) {
				w[i].d.s.mc_addr = mc + table.d[i].a;
				dcx_conns[w[i].conn].disp = &w[i].d;
				dcx_streams[i] = dcx_make_stream(dc, &w[i].d);
				dcx_planes[i] = dcx_make_plane(dc, &w[i].d);
			}
			const enum dc_status st = dcx_check(dc, dcx_streams, dcx_planes, n, (1u << n) - 1);
			if (st == DC_OK)
				break;
			for (unsigned i = 0; i < n; i++) {
				dc_plane_state_release(dcx_planes[i]);
				dc_stream_release(dcx_streams[i]);
			}
			printf("%u monitors like this: %s\n", n, dc_status_to_str(st));
		} else
			printf("%u pictures of this size: no room in video memory\n", n);
		/* the most demanding one steps down; one that cannot any more stays dark */
		unsigned k = 0;
		for (unsigned i = 1; i < n; i++)
			if (!k || w[i].d.t.pclk_khz > w[k].d.t.pclk_khz)
				k = i;
		if (!k) stop("not even the boot monitor alone is possible");
		if (!lower(&w[k])) {
			printf("%s: left dark\n", w[k].d.name);
			dcx_conns[w[k].conn].disp = NULL;
			for (unsigned i = k; i + 1 < n; i++) w[i] = w[i + 1];
			n--;
		}
	}
	for (unsigned i = 1; i < n; i++)
		if ((e = card->dark(table.d[i].a, phx_display_bytes(&table.d[i]))) || (table.d[i].b && (e = card->dark(table.d[i].b, phx_display_bytes(&table.d[i])))))
			stop("the memory for a picture cannot be cleared (%s)", card->error(e));

	/* 5. light them all */
	dcx_commit(dc, n, 0, (1u << n) - 1, true);
	dcx_time_advance(100000000);
	for (unsigned i = 0; i < n; i++) {
		const int pipe = pipe_of(dc, i);
		if (pipe < 0) stop("%s has no pipe of its own", w[i].d.name);
		table.d[i].pipe = (uint32_t)pipe;
	}
	if (card_backend_failed()) stop("the kext or the card did not take everything Display Core sent");

	/* 6. the kext compares that with the card */
	if ((e = card->lit(&table, sizeof(table)))) stop("the card does not do what it was told (%s; sysctl debug.phxdisplays)", card->error(e));
	for (unsigned i = 0; i < n; i++)
		say_lit(&w[i], &table.d[i], !i);
	const struct dc_clocks *c = &dc->current_state->bw_ctx.bw.dcn.clk;
	printf("clocks: display %d MHz, memory %d MHz, %s\n", c->dispclk_khz / 1000, c->dramclk_khz / 1000,
	       c->p_state_change_support ? "the memory may slow down when idle" : "the memory stays fast");
	printf("phxdisplay: %u monitor%s lit\n", n, n == 1 ? "" : "s");
	if (stay)
		watch(dc, w, n, &table, mc, window, mib, only_boot);
	card->close();
	return 0;
}
