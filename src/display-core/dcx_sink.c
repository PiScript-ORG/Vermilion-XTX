/* SPDX-License-Identifier: MIT */
/*
 * dcx_sink.c: the monitors behind the fake card. Each display of the case answers on its HPD pin, on its DDC line (EDID at
 * 0x50, SCDC at 0x54 when it has it, a type 1 HDMI adapter at 0x40) or on its AUX channel (DPCD, I2C over AUX). A DisplayPort
 * monitor also takes part in link training: it asks for the drive level given in the case and then reports lock.
 */
#include "dcx.h"
#include <drm/display/drm_dp.h>

/* The board's connectors, phxddc::boardConnectors() (src/vermilion-boot/PhxDdc.h), with the PHY from the project's traces
 * (PhxDpLink.h kConns, CHANGELOG 116-119): path 0 DP A HPD3 AUX3, path 1 DP E HPD4 AUX4, path 2 DP B HPD2 AUX2, path 3
 * HDMI PHY D HPD0 DDC1. connector_id / encoder_id are ATOM object ids: DisplayPort 19, HDMI type A 12; UNIPHY 0x1E = PHY A/B,
 * UNIPHY1 0x20 = C/D, UNIPHY2 0x21 = E/F, bits 8-11 = which of the two. */
const struct dcx_conn dcx_board[] = {
	{0, 1, 3, 3, 0x3113, 0x211E, 0x0008, "DP A"},
	{4, 1, 4, 4, 0x3213, 0x2121, 0x0080, "DP E"},
	{1, 1, 2, 2, 0x3313, 0x221E, 0x0200, "DP B"},
	{3, 0, 0, 0, 0x310C, 0x2220, 0x0400, "HDMI D"},
};
const unsigned dcx_board_n = ARRAY_SIZE(dcx_board);

struct sink {
	struct dcx_display *d;
	const struct dcx_conn *c;
	uint8_t *dpcd;			/* 1 MiB */
	uint8_t edid[256], scdc[256];
	unsigned edid_len, i2c_off, scdc_off;
	bool gone, deaf, mute;		/* deaf: never locks to the signal; mute: does not answer on AUX / DDC */
	bool tmds;			/* HDMI, DVI: the output was switched on since it was plugged in */
};
static struct sink sinks[DCX_MAX_DISP];
static unsigned nsinks;

static struct sink *on_line(unsigned line)
{
	for (unsigned i = 0; i < nsinks; i++)
		if (sinks[i].c->ddc == line && !sinks[i].gone && !sinks[i].mute)
			return &sinks[i];
	return NULL;
}
struct dcx_display *dcx_sink_on_ddc(unsigned line) { struct sink *s = on_line(line); return s ? s->d : NULL; }
struct dcx_display *dcx_sink_on_hpd(unsigned hpd)
{
	for (unsigned i = 0; i < nsinks; i++)
		if (sinks[i].c->hpd == hpd && !sinks[i].gone)
			return sinks[i].d;
	return NULL;
}

/* ---- EDID ---------------------------------------------------------------------------------------------------------------- */
static void dtd(uint8_t *p, const struct dcx_timing *t)
{
	const uint32_t hb = t->ht - t->ha, vb = t->vt - t->va, hf = t->hss - t->ha, hs = t->hse - t->hss, vf = t->vss - t->va, vs = t->vse - t->vss;
	const uint32_t c = t->pclk_khz / 10;

	p[0] = c; p[1] = c >> 8; p[2] = t->ha; p[3] = hb; p[4] = (t->ha >> 8 & 0xf) << 4 | (hb >> 8 & 0xf);
	p[5] = t->va; p[6] = vb; p[7] = (t->va >> 8 & 0xf) << 4 | (vb >> 8 & 0xf);
	p[8] = hf; p[9] = hs; p[10] = (vf & 0xf) << 4 | (vs & 0xf);
	p[11] = (hf >> 8 & 3) << 6 | (hs >> 8 & 3) << 4 | (vf >> 4 & 3) << 2 | (vs >> 4 & 3);
	p[12] = 600 & 0xff; p[13] = 340 & 0xff; p[14] = (600 >> 8) << 4 | 340 >> 8;
	p[17] = 0x18 | (t->vpos ? 4 : 0) | (t->hpos ? 2 : 0);
}
static void sum(uint8_t *b) { uint8_t s = 0; for (int i = 0; i < 127; i++) s += b[i]; b[127] = -s; }
unsigned dcx_edid_build(const struct dcx_display *d, uint8_t *e)
{
	static const uint8_t hdr[8] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
	const bool hdmi = d->sig == DCX_HDMI, dp = d->sig == DCX_DP, cea = hdmi || (dp && d->audio);
	unsigned n = 128;

	memset(e, 0, 256);
	memcpy(e, hdr, 8);
	e[8] = 0x10; e[9] = 0xAC;			/* some manufacturer id */
	e[10] = 1; e[16] = 1; e[17] = 36; e[18] = 1; e[19] = 4;	/* EDID 1.4, 2026 */
	e[20] = dp ? 0xA5 : 0x80 | (hdmi ? 0x22 : 0x21);	/* digital, 8 bpc DisplayPort / HDMI-a / DVI */
	if (dp && d->bpc == 10)
		e[20] = 0xB5;
	e[21] = 60; e[22] = 34; e[23] = 120; e[24] = 0x06;
	e[38] = e[40] = e[42] = e[44] = e[46] = e[48] = e[50] = e[52] = 1;
	e[39] = e[41] = e[43] = e[45] = e[47] = e[49] = e[51] = e[53] = 1;
	if (d->t.pclk_khz <= 655350)
		dtd(&e[54], &d->t);
	e[72 + 3] = 0xfc;
	snprintf((char *)&e[72 + 5], 13, "%-12.12s", d->name);
	e[90 + 3] = 0xfd;
	e[90 + 5] = d->vrr_capable ? d->vrr_min_hz : 50;
	e[90 + 6] = d->vrr_capable ? d->vrr_max_hz : 75; e[90 + 7] = 30; e[90 + 8] = 160;
	e[90 + 9] = (d->max_tmds_khz ? d->max_tmds_khz : 600000) / 10000;
	e[108 + 3] = 0x10;
	if (cea) {
		uint8_t *x = e + 128;
		unsigned k = 4;
		x[0] = 2; x[1] = 3; x[3] = d->audio ? 0x40 : 0;
		if (d->t.vic && d->t.vic < 128) { x[k++] = 0x41; x[k++] = d->t.vic; }
		if (d->audio) {
			x[k++] = 0x23; x[k++] = 0x09; x[k++] = 0x07; x[k++] = 0x07;	/* LPCM 2 channels, 32-48 kHz, 16-24 bit */
			x[k++] = 0x83; x[k++] = 0x01; x[k++] = 0; x[k++] = 0;
		}
		if (hdmi) {						/* HDMI VSDB, physical address 1.0.0.0, max TMDS clock */
			const uint32_t mt = (d->max_tmds_khz ? d->max_tmds_khz : 340000) / 5000;
			x[k++] = 0x67; x[k++] = 0x03; x[k++] = 0x0c; x[k++] = 0; x[k++] = 0x10; x[k++] = 0; x[k++] = 0; x[k++] = mt > 68 ? 68 : mt;
			if (d->scdc) {					/* HF-VSDB: SCDC present */
				x[k++] = 0x67; x[k++] = 0xd8; x[k++] = 0x5d; x[k++] = 0xc4; x[k++] = 1; x[k++] = d->max_tmds_khz / 5000; x[k++] = 0x80; x[k++] = 0;
			}
		}
		x[2] = k;
		sum(x);
		e[126] = 1;
		n = 256;
	}
	sum(e);
	return n;
}

void dcx_sink_attach(struct dcx_display *ds, unsigned n)
{
	nsinks = 0;
	for (unsigned i = 0; i < n; i++) {
		struct sink *s = &sinks[nsinks];
		memset(s, 0, sizeof(*s));
		s->d = &ds[i];
		for (unsigned c = 0; c < dcx_board_n; c++)
			if (dcx_board[c].phy == ds[i].phy)
				s->c = &dcx_board[c];
		if (!s->c) {
			fprintf(stderr, "display %u: the board has no connector on PHY %c\n", i, 'A' + ds[i].phy);
			exit(2);
		}
		s->edid_len = dcx_edid_build(&ds[i], s->edid);
		s->scdc[1] = 1;			/* Sink_Version */
		if (ds[i].sig == DCX_DP) {
			uint8_t *p = s->dpcd = calloc(1, 0x100000);
			p[DP_DPCD_REV] = ds[i].dpcd_rev;
			p[DP_MAX_LINK_RATE] = ds[i].dp_rate > 0x14 && ds[i].dpcd_rev >= 0x14 ? 0x14 : ds[i].dp_rate;
			p[DP_MAX_LANE_COUNT] = ds[i].dp_lanes | DP_ENHANCED_FRAME_CAP | (ds[i].no_tps3 ? 0 : DP_TPS3_SUPPORTED);
			p[DP_MAX_DOWNSPREAD] = 1 | (ds[i].dp_rate >= 0x1e ? DP_TPS4_SUPPORTED : 0);
			p[DP_NORP] = 1;
			p[DP_MAIN_LINK_CHANNEL_CODING] = 1;
			p[DP_DOWN_STREAM_PORT_COUNT] = 0x80 | (ds[i].vrr_capable ? DP_MSA_TIMING_PAR_IGNORED : 0);
			p[DP_TRAINING_AUX_RD_INTERVAL] = ds[i].dpcd_rev >= 0x14 ? DP_EXTENDED_RECEIVER_CAP_FIELD_PRESENT : 0;
			p[DP_SINK_COUNT] = 0x41;	/* one sink, HDCP capable ready */
			p[DP_SET_POWER] = 1;
			p[0x500] = 0; p[0x501] = 0x22; p[0x502] = 0xb9;
			if (ds[i].dpcd_rev >= 0x14) {
				memcpy(&p[DP_DP13_DPCD_REV], p, 16);
				p[DP_DP13_DPCD_REV + DP_MAX_LINK_RATE] = ds[i].dp_rate;
				p[DP_DPRX_FEATURE_ENUMERATION_LIST] = ds[i].vsc_sdp ? DP_VSC_SDP_EXT_FOR_COLORIMETRY_SUPPORTED : 0;
			}
		}
		nsinks++;
	}
}

/* ---- what happens to a monitor while the program watches ---- */
static void no_link(struct sink *s)
{
	if (s->dpcd) {
		s->dpcd[DP_LANE0_1_STATUS] = s->dpcd[DP_LANE2_3_STATUS] = 0;
		s->dpcd[DP_LANE_ALIGN_STATUS_UPDATED] = 0x80;
	}
}
bool dcx_sink_event(int phy, enum dcx_event e)
{
	static struct dcx_display small = {.t = {.pclk_khz = 74250, .ha = 1280, .hss = 1390, .hse = 1430, .ht = 1650, .va = 720, .vss = 725, .vse = 730, .vt = 750, .hpos = true, .vpos = true}};

	for (unsigned i = 0; i < nsinks; i++) {
		struct sink *s = &sinks[i];
		if (s->d->phy != phy)
			continue;
		switch (e) {
		case DCX_GONE: s->gone = true; break;
		case DCX_BACK: s->gone = false; break;
		case DCX_LOSS: break;
		case DCX_TWIN: s->edid[10] ^= 0x55; sum(s->edid); s->gone = false; break;	/* another product number */
		case DCX_SMALL: small.sig = s->d->sig; s->edid_len = dcx_edid_build(&small, s->edid); s->gone = false; break;
		case DCX_DEAF: s->deaf = !s->deaf; break;
		case DCX_MUTE: s->mute = !s->mute; return true;
		}
		no_link(s);
		s->tmds = false;
		if (s->dpcd) s->dpcd[DP_SET_POWER] = 1;
		memset(s->scdc, 0, sizeof(s->scdc)); s->scdc[1] = 1;
		return true;
	}
	return false;
}
void dcx_sink_tmds(int phy, bool on)
{
	for (unsigned i = 0; i < nsinks; i++)
		if (sinks[i].d->phy == phy)
			sinks[i].tmds = on;
}
int dcx_sink_happy(unsigned i, char *name)
{
	*name = 0;
	if (i >= nsinks)
		return -1;
	const struct sink *s = &sinks[i];
	*name = (char)('A' + s->d->phy);
	if (s->gone)
		return -1;
	return s->d->sig == DCX_DP ? (s->dpcd[DP_LANE_ALIGN_STATUS_UPDATED] & 1) && s->dpcd[DP_LANE0_1_STATUS] && !(s->dpcd[DP_TRAINING_PATTERN_SET] & 0xf) : s->tmds;
}

/* ---- DPCD ------------------------------------------------------------------------------------------------------------------ */
static void training(struct sink *s)
{
	uint8_t *p = s->dpcd;
	const unsigned lanes = p[DP_LANE_COUNT_SET] & 0x1f, pat = p[DP_TRAINING_PATTERN_SET] & 0xf;
	bool ok = !s->deaf;

	for (unsigned i = 0; i < lanes && i < 4; i++)
		if ((p[DP_TRAINING_LANE0_SET + i] & 3) < s->d->train_vs || (p[DP_TRAINING_LANE0_SET + i] >> 3 & 3) < s->d->train_pe)
			ok = false;
	p[DP_ADJUST_REQUEST_LANE0_1] = p[DP_ADJUST_REQUEST_LANE2_3] = (s->d->train_vs | s->d->train_pe << 2) * 0x11;
	p[DP_LANE0_1_STATUS] = p[DP_LANE2_3_STATUS] = 0;
	p[DP_LANE_ALIGN_STATUS_UPDATED] = 0x80;
	if (!ok || !lanes)
		return;
	for (unsigned i = 0; i < lanes; i++)
		p[DP_LANE0_1_STATUS + i / 2] |= (pat == 1 ? DP_LANE_CR_DONE : 7) << (4 * (i & 1));
	if (pat != 1)
		p[DP_LANE_ALIGN_STATUS_UPDATED] = 0x81;
}
static void dpcd_write(struct sink *s, uint32_t a, uint8_t v)
{
	uint8_t *p = s->dpcd;

	if (a < 0x100 || (a >= 0x202 && a < 0x210 && a != 0x201))
		return;				/* read only */
	if (a == DP_DEVICE_SERVICE_IRQ_VECTOR) { p[a] &= ~v; return; }
	p[a] = v;
	if (a >= DP_TRAINING_PATTERN_SET && a <= DP_TRAINING_LANE3_SET)
		training(s);
}
int dcx_sink_aux(unsigned line, uint8_t cmd, uint32_t addr, const uint8_t *w, unsigned len, uint8_t *r, unsigned *rn)
{
	struct sink *s = on_line(line);

	*rn = 0;
	if (!s || s->d->sig != DCX_DP)
		return -1;
	switch (cmd) {
	case 9:		/* native read */
		if (addr >= 0xf0000 && addr < 0xf0008)
			memset(r, 0, len);	/* no LTTPR */
		else
			memcpy(r, &s->dpcd[addr], len);
		*rn = len;
		return 0;
	case 8:
		for (unsigned i = 0; i < len; i++)
			dpcd_write(s, addr + i, w[i]);
		return 0;
	case 4: case 0:	/* I2C write, with / without MOT */
		if (addr == 0x50) { if (len) s->i2c_off = w[0]; return 0; }
		if (addr == 0x30) return len && w[0] ? 4 : 0;
		return 4;	/* I2C NACK */
	case 5: case 1:
		if (addr != 0x50)
			return 4;
		for (unsigned i = 0; i < len; i++)
			r[i] = s->i2c_off < s->edid_len ? s->edid[s->i2c_off++] : 0;
		*rn = len;
		return 0;
	default:
		return 4;
	}
}

/* ---- I2C (DDC) --------------------------------------------------------------------------------------------------------------- */
bool dcx_sink_i2c(unsigned line, uint8_t a7, bool read, uint8_t *b, unsigned len)
{
	struct sink *s = on_line(line);

	if (!s || s->d->sig == DCX_DP)
		return false;
	if (a7 == 0x50) {
		if (!read) { if (len) s->i2c_off = b[0]; return true; }
		for (unsigned i = 0; i < len; i++)
			b[i] = s->i2c_off < s->edid_len ? s->edid[s->i2c_off++] : 0;
		return true;
	}
	if (a7 == 0x40 && s->d->passive && s->d->sig == DCX_HDMI) {	/* type 1 DP-HDMI adapter: only the signature */
		static const char id[] = "DP-HDMI ADAPTOR\x04";
		if (read)
			for (unsigned i = 0; i < len; i++)
				b[i] = i < 16 ? id[i] : 0;
		return true;
	}
	if (a7 == 0x54 && s->d->scdc) {
		if (!read) {
			if (len) s->scdc_off = b[0];
			for (unsigned i = 1; i < len; i++) s->scdc[(s->scdc_off + i - 1) & 0xff] = b[i];
			return true;
		}
		for (unsigned i = 0; i < len; i++) b[i] = s->scdc[(s->scdc_off + i) & 0xff];
		return true;
	}
	return false;
}
