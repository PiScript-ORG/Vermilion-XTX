/* SPDX-License-Identifier: MIT */
/*
 * dcx_fake.c: the fake card. A register file (reads return what was written last, or a snapshot, or 0) plus the few things
 * that answer on the real card and that DC waits for or reads:
 *   - status bits that follow a control bit: OTG / OPTC clock on, update lock, DET and COMPBUF size current, power domains,
 *     HUBP blank status, DIG FIFO reset done, DENTIST divider change done, watermark change done, DP stream status;
 *   - a running timing generator: position, blank / active flags and frame counter from the virtual clock;
 *   - the DP AUX engines and the DC_I2C engine, connected to the monitors of dcx_sink.c; HPD and DDC pins;
 *   - DMCUB: boots, acknowledges GPINT, consumes the inbox and answers QUERY_FEATURE_CAPS; TRANSMITTER_CONTROL turns the DIG
 *     back end on and off, as the firmware does;
 *   - the power controller behind the DAL mailbox with the clock tables of a real RX 7900 XTX.
 * Everything the model decides is listed in README.md. A REG_WAIT the model does not know about is satisfied by force and
 * marked "forced" in the log.
 */
#include "dcx.h"
#include "dm_services.h"
#include "dc.h"
#include "dmub/dmub_srv.h"
#include "dcn/dcn_3_2_0_offset.h"
#include "dcn/dcn_3_2_0_sh_mask.h"

#define S0 0x12u
#define S1 0xC0u
#define S2 0x34C0u
#define S3 0x9000u
#define SEG_(i) S##i
#define SEG(i) SEG_(i)
#define R(r) (SEG(reg##r##_BASE_IDX) + reg##r)
#define RI(b, r, n) (R(b##0_##r) + (n) * (R(b##1_##r) - R(b##0_##r)))	/* instance n of a block with an even stride */
#define F(v, r, f) (((v) & r##__##f##_MASK) >> r##__##f##__SHIFT)
#define FM(r, f) r##__##f##_MASK
#define FV(r, f, x) (((uint32_t)(x) << r##__##f##__SHIFT) & r##__##f##_MASK)

#define DAL_MSG 0x1628Au
#define DAL_ARG 0x16273u
#define DAL_RESP 0x16274u
#define CLK1_PLL_REQ 0x16E37u
#define CLK1_CLK2_DFS 0x16E6Fu

static uint32_t rf[DCX_BAR5_DWORDS];
static struct dcx_opts opt;
static struct dmub_srv *dmub;
static uint64_t otg_t0[4];		/* start time of a running OTG */
static uint32_t crtc_pclk_100hz[4];	/* from DMUB SET_PIXEL_CLOCK (TMDS) */
struct aux { uint8_t buf[32]; unsigned n; uint8_t rep[20]; unsigned nrep, ri; bool done_ack; };
static struct aux aux[DCX_NPHY];
static uint8_t i2cbuf[1024];
static unsigned i2c_wi, i2c_ri;

void dcx_fake_set_reg(uint32_t a, uint32_t v) { if (a < DCX_BAR5_DWORDS) rf[a] = v; }
uint32_t dcx_fake_get_reg(uint32_t a) { return a < DCX_BAR5_DWORDS ? rf[a] : 0; }
static void fake_set_dmub(struct dmub_srv *srv) { dmub = srv; }

/* ---- memory the GPU could reach ------------------------------------------------------------------------------------ */
static struct { uint64_t mc; size_t n; uint8_t *p; } mem[64];
static unsigned nmem;
static uint64_t next_mc;
static void *fake_alloc(size_t size, uint64_t *mc)
{
	size = ALIGN(size, 0x10000);
	if (!next_mc)
		next_mc = opt.fb_mc_base + opt.vram_bytes - 0x20000000ull;	/* near the top of VRAM */
	if (nmem == ARRAY_SIZE(mem))
		return NULL;
	mem[nmem].mc = next_mc; mem[nmem].n = size; mem[nmem].p = calloc(1, size);
	next_mc += size;
	*mc = mem[nmem].mc;
	return mem[nmem++].p;
}
void *dcx_vram_ptr(uint64_t mc)
{
	for (unsigned i = 0; i < nmem; i++)
		if (mc >= mem[i].mc && mc < mem[i].mc + mem[i].n)
			return mem[i].p + (mc - mem[i].mc);
	return NULL;
}

/* ---- power controller (DAL mailbox) --------------------------------------------------------------------------------- */
/* The frequency tables of a Radeon RX 7900 XTX: SkuTable_t in the card's soft power table (LACT's public test data,
 * tests/snapshots/amd/rx7900xtx/card0/device/pp_table, decoded with smu13_driver_if_v13_0_0.h). Clocks with SnapToDiscrete 0
 * answer "fine grained, 2 levels" (bit 31). UCLK reads one MHz lower on a running card (pp_dpm_mclk 96 456 772 1249). */
enum { CLK_SOC = 1, CLK_U = 2, CLK_F = 3, CLK_DISP = 8, CLK_DPP = 9, CLK_DPREF = 10, CLK_DCF = 11, CLK_DTB = 12, NCLK = 13 };
struct dpm { uint8_t n; bool fine; uint16_t mhz[8]; uint16_t dc_max; };
static struct dpm dpm[NCLK] = {
	[CLK_SOC] = {2, true, {500, 1500}, 1500},
	[CLK_U] = {4, false, {96, 456, 772, 1249}, 1249},
	[CLK_F] = {8, false, {601, 1000, 1200, 1600, 2000, 2200, 2250, 2300}, 2300},
	[CLK_DISP] = {2, true, {148, 2150}, 2150},
	[CLK_DPP] = {2, true, {148, 2150}, 2150},
	[CLK_DPREF] = {2, true, {717, 717}, 717},
	[CLK_DCF] = {2, true, {148, 1564}, 1564},
	[CLK_DTB] = {2, true, {148, 1564}, 1564},
};
static const char *const clkname[NCLK] = {"GFXCLK", "SOCCLK", "UCLK", "FCLK", "DCLK0", "VCLK0", "DCLK1", "VCLK1", "DISPCLK", "DPPCLK", "DPREFCLK", "DCFCLK", "DTBCLK"};
static const char *const dalmsg[] = {"?", "TestMessage", "GetSmuVersion", "GetDriverIfVersion", "GetMsgHeaderVersion",
	"SetDalDramAddrHigh", "SetDalDramAddrLow", "TransferTableSmu2Dram", "TransferTableDram2Smu", "SetHardMinByFreq",
	"SetHardMaxByFreq", "GetDpmFreqByIndex", "GetDcModeMaxDpmFreq", "SetMinDeepSleepDcfclk", "NumOfDisplays",
	"SetExternalClientDfCstateAllow", "BacoAudioD3PME", "SetFclkSwitchAllow", "SetCabForUclkPstate",
	"SetWorstCaseUclkLatency", "SetAlwaysWaitDmcubResp", "ReturnHardMinStatus"};
static uint32_t wm_hi, wm_lo;

/* the divider id of the DENTIST for a frequency: clk_mgr.c dentist_get_did_from_divider(), VCO 4.3 GHz */
static uint32_t did_for_mhz(uint32_t mhz)
{
	const uint64_t vco_khz = (uint64_t)((rf[CLK1_PLL_REQ] & 0x1ff) * 65536ull + (rf[CLK1_PLL_REQ] >> 16)) * 100000ull / 65536ull;
	uint32_t div, did;

	if (!mhz)
		return 127;
	div = (uint32_t)(4 * vco_khz / (mhz * 1000ull));	/* floor: the clock is at least what was asked for */
	if (div < 64)
		did = 8 + (div - 8);			/* base did 8, start 2.00, step 0.25 */
	else if (div < 128)
		did = 0x40 + (div - 64) / 2;		/* start 16, step 0.5 */
	else if (div < 248)
		did = 0x60 + (div - 128) / 4;		/* start 32, step 1 */
	else
		did = 0x7e + (div - 248) / 264;		/* start 62, step 66 */
	return did > 127 ? 127 : did;
}
static void dal_message(uint32_t id)
{
	const uint32_t arg = rf[DAL_ARG];
	const unsigned clk = arg >> 16, lo = arg & 0xffff;
	uint32_t out = arg, resp = 1;
	char txt[160] = "";

	switch (id) {
	case 2: out = 0x4e8300; snprintf(txt, sizeof(txt), "SMU firmware 78.131.0"); break;
	case 3: out = 0x3d; break;
	case 4: out = 1; break;
	case 5: wm_hi = arg; break;
	case 6: wm_lo = arg; break;
	case 8: {
		const uint32_t *t = dcx_vram_ptr((uint64_t)wm_hi << 32 | wm_lo);
		if (t && arg == 2)
			snprintf(txt, sizeof(txt), "watermark table rows %08x %08x %08x %08x", t[0], t[1], t[2], t[3]);
		break;
	}
	case 9: case 10:
		snprintf(txt, sizeof(txt), "%s %u MHz", clk < NCLK ? clkname[clk] : "?", lo);
		out = lo;
		if (id == 9 && clk == CLK_DISP) {
			const uint32_t did = did_for_mhz(lo);
			rf[R(DENTIST_DISPCLK_CNTL)] = (rf[R(DENTIST_DISPCLK_CNTL)] & ~0x7f7fu) | did | did << 8;
		} else if (id == 9 && clk == CLK_DPP) {
			rf[R(DENTIST_DISPCLK_CNTL)] = (rf[R(DENTIST_DISPCLK_CNTL)] & ~0x7f000000u) | did_for_mhz(lo) << 24;
		}
		break;
	case 11:
		out = 0;
		if (clk < NCLK && dpm[clk].n) {
			if (lo == 0xff)
				out = dpm[clk].n | (dpm[clk].fine ? 0x80000000u : 0);
			else if (lo < dpm[clk].n)
				out = dpm[clk].mhz[lo];
		}
		snprintf(txt, sizeof(txt), "%s level 0x%x", clk < NCLK ? clkname[clk] : "?", lo);
		break;
	case 12: out = clk < NCLK ? dpm[clk].dc_max : 0; snprintf(txt, sizeof(txt), "%s", clk < NCLK ? clkname[clk] : "?"); break;
	case 13: snprintf(txt, sizeof(txt), "%u MHz", arg); break;
	case 0x15: out = 0x3f; break;
	default: break;
	}
	rf[DAL_ARG] = out;
	rf[DAL_RESP] = resp;
	dcx_ev('S', "0x%02x\t%s\t0x%08x\t-> 0x%08x\t%s", id, id < ARRAY_SIZE(dalmsg) ? dalmsg[id] : "?", arg, out, txt);
	dcx_time_advance(20000);
}

/* ---- DMCUB ------------------------------------------------------------------------------------------------------------ */
static void decode_dmub(const uint32_t *d, char *t, size_t n)
{
	const uint8_t *p = (const uint8_t *)&d[1];
	const unsigned type = d[0] & 0xff, sub = d[0] >> 8 & 0xff;
	static const char *const act[] = {"DISABLE", "ENABLE", "2", "3", "LCD_BLOFF?", "5", "6", "INIT", "8", "9", "10", "SETUP_VSEMPH", "POWER_ON", "POWER_OFF"};

	switch (type) {
	case 128:
		if (sub == 0)		/* dig_encoder_stream_setup_parameters_v1_5 */
			snprintf(t, n, "DIGX_ENCODER_CONTROL dig %u action 0x%02x digmode %u lanes %u symclk %u0 kHz bpc %u refclk %u", p[0], p[1], p[2], p[3], d[2], p[8], p[9]);
		else if (sub == 1) {	/* dmub_dig_transmitter_control_data_v1_7 */
			snprintf(t, n, "TRANSMITTER_CONTROL phy %u action %s mode/laneset 0x%02x lanes %u symclk %u0 kHz hpdsel %u digfe %u connobj 0x%02x hpo %u",
				 p[0], p[1] < ARRAY_SIZE(act) ? act[p[1]] : "?", p[2], p[3], d[2], p[8], p[9], p[10], p[11]);
			if (p[0] < DCX_NPHY && (p[1] == 0 || p[1] == 1)) {
				const uint32_t en = RI(DIG, DIG_BE_EN_CNTL, p[0]);
				rf[en] = p[1] ? rf[en] | 0x101u : rf[en] & ~0x101u;
				dcx_sink_tmds(p[0], p[1]);
				/* ENABLE takes the front end off the back end (digfe_sel 0 in the command): DC then reads DIG_BE_CNTL
				 * 0x00030000 and connects it again, phx_s2_plan_*.inc steps S2.2-62/63 */
				if (p[1])
					rf[RI(DIG, DIG_BE_CNTL, p[0])] &= ~FM(DIG0_DIG_BE_CNTL, DIG_FE_SOURCE_SELECT);
			}
		} else if (sub == 2) {	/* set_pixel_clock_parameter_v1_7 */
			snprintf(t, n, "SET_PIXEL_CLOCK pixclk %u00 Hz pll %u encoderobj 0x%02x encmode %u misc 0x%02x crtc %u refsel %u", d[1], p[4], p[5], p[6], p[7], p[8], p[9]);
			if (p[8] < 4)
				crtc_pclk_100hz[p[8]] = d[1];
			if (d[1] && p[4] >= 20 && p[4] < 25)	/* COMBOPHY_PLL0-4: the resync bits the capture shows after the command (S2.2-07: 0x103) */
				rf[R(PHYPLLA_PIXCLK_RESYNC_CNTL) + (p[4] - 20) * (R(PHYPLLB_PIXCLK_RESYNC_CNTL) - R(PHYPLLA_PIXCLK_RESYNC_CNTL))] = 0x103;
		} else
			snprintf(t, n, "VBIOS sub %u", sub);
		break;
	case 6: snprintf(t, n, "QUERY_FEATURE_CAPS"); break;
	case 69: snprintf(t, n, "HW_LOCK"); break;
	case 71: snprintf(t, n, "OUTBOX1_ENABLE %u", d[1]); break;
	case 75: snprintf(t, n, "CAB_FOR_SS sub %u", sub); break;
	case 76: snprintf(t, n, "FW_ASSISTED_MCLK_SWITCH sub %u", sub); break;
	case 64: snprintf(t, n, "PSR sub %u", sub); break;
	case 66: snprintf(t, n, "ABM sub %u", sub); break;
	case 68: snprintf(t, n, "UPDATE_CURSOR_INFO"); break;
	case 1: snprintf(t, n, "REG_SEQ_READ_MODIFY_WRITE"); break;
	case 3: snprintf(t, n, "REG_SEQ_BURST_WRITE"); break;
	case 4: snprintf(t, n, "REG_WAIT"); break;
	default: snprintf(t, n, "type %u sub %u", type, sub); break;
	}
}
uint8_t *(*dcx_fake_queue)(void);	/* the queue in simulated VRAM instead of the service's own copy */
static void dmcub_inbox(uint32_t wptr)
{
	const uint32_t size = rf[R(DMCUB_INBOX1_SIZE)];
	uint32_t rptr = rf[R(DMCUB_INBOX1_RPTR)];

	if (!dmub || !size || !dmub->inbox1_rb.base_address)
		return;
	while (rptr != wptr) {
		uint32_t *c = (uint32_t *)((dcx_fake_queue ? dcx_fake_queue() : (uint8_t *)dmub->inbox1_rb.base_address) + rptr);
		char t[256] = "", h[16 * 11 + 1];
		unsigned k = 0;

		for (unsigned i = 0; i < 16; i++)
			k += snprintf(h + k, sizeof(h) - k, "%s%08x", i ? " " : "", c[i]);
		decode_dmub(c, t, sizeof(t));
		dcx_ev('D', "%s\t%s", h, t);
		if ((c[0] & 0xff) == 6) {	/* the answer of Linux's firmware as far as DC reads it: FAMS supported */
			struct dmub_rb_cmd_query_feature_caps *q = (void *)c;
			memset(&q->query_feature_caps_data.feature_caps, 0, sizeof(q->query_feature_caps_data.feature_caps));
			q->query_feature_caps_data.feature_caps.fw_assisted_mclk_switch = 1;
			q->header.ret_status = 1;
		}
		dcx_time_advance(10000);
		rptr = (rptr + 64) % size;
	}
	rf[R(DMCUB_INBOX1_RPTR)] = wptr;
}

/* ---- timing generator ---------------------------------------------------------------------------------------------------- */
static bool otg_running(unsigned n) { return rf[RI(OTG, OTG_CONTROL, n)] & 1; }
static double otg_pclk(unsigned n)	/* Hz */
{
	const uint32_t c = rf[RI(OTG, PIXEL_RATE_CNTL, n)];

	if (c & 0x10) {		/* DP_DTOn_ENABLE: phase / modulo x DPREFCLK, two pixels per clock when K1 /1, K2 /2 */
		const double ph = rf[R(DP_DTO0_PHASE) + 4 * n], mo = rf[R(DP_DTO0_MODULO) + 4 * n];
		const uint32_t div = rf[R(OTG_PIXEL_RATE_DIV)] >> (3 * n) & 7;
		if (mo > 0 && ph > 0)
			return ph / mo * 716666000.0 * (div == 2 ? 2 : 1);
	}
	return crtc_pclk_100hz[n] ? crtc_pclk_100hz[n] * 100.0 : 148500000.0;
}
static void otg_pos(unsigned n, uint32_t *line, uint32_t *px, uint64_t *frame)
{
	const uint32_t ht = (rf[RI(OTG, OTG_H_TOTAL, n)] & 0x7fff) + 1, vt = (rf[RI(OTG, OTG_V_TOTAL, n)] & 0x7fff) + 1;
	const uint64_t el = dcx_time_ns() - otg_t0[n];
	const uint64_t p = (uint64_t)((double)el * otg_pclk(n) / 1e9), fr = (uint64_t)ht * vt;

	*frame = p / fr;
	*line = (uint32_t)(p % fr / ht);
	*px = (uint32_t)(p % fr % ht);
}
static uint32_t otg_status(unsigned n)
{
	uint32_t line, px, v = 0;
	uint64_t fr;
	const uint32_t vb = rf[RI(OTG, OTG_V_BLANK_START_END, n)], hb = rf[RI(OTG, OTG_H_BLANK_START_END, n)];

	if (!otg_running(n))
		return FM(OTG0_OTG_STATUS, OTG_V_BLANK);
	otg_pos(n, &line, &px, &fr);
	if (line >= (vb & 0x7fff) || line < (vb >> 16 & 0x7fff))
		v |= FM(OTG0_OTG_STATUS, OTG_V_BLANK);
	else
		v |= FM(OTG0_OTG_STATUS, OTG_V_ACTIVE_DISP);
	if (line < (rf[RI(OTG, OTG_V_SYNC_A, n)] >> 16 & 0x7fff))
		v |= FM(OTG0_OTG_STATUS, OTG_V_SYNC_A);
	if (px >= (hb & 0x7fff) || px < (hb >> 16 & 0x7fff))
		v |= FM(OTG0_OTG_STATUS, OTG_H_BLANK);
	else
		v |= FM(OTG0_OTG_STATUS, OTG_H_ACTIVE_DISP);
	return v;
}

/* ---- AUX and I2C ------------------------------------------------------------------------------------------------------------ */
#define AUXR(r, n) (R(DP_AUX0_##r) + (n) * (R(DP_AUX1_##r) - R(DP_AUX0_##r)))
static void aux_go(unsigned n)
{
	struct aux *a = &aux[n];
	const uint32_t st = AUXR(AUX_SW_STATUS, n);
	const uint8_t cmd = a->buf[0] >> 4;
	const uint32_t addr = (uint32_t)(a->buf[0] & 0xf) << 16 | a->buf[1] << 8 | a->buf[2];
	const unsigned len = a->n > 3 ? a->buf[3] + 1u : 0;
	uint8_t data[16];
	unsigned rn = 0;
	int rc = dcx_sink_aux(n, cmd, addr, &a->buf[4], len, data, &rn);
	char h[3 * 16 + 1] = "";
	const bool wr = !(cmd & 1);
	const uint8_t *s = wr ? &a->buf[4] : data;
	const unsigned sn = wr ? len : rn;

	for (unsigned i = 0; i < sn && i < 16; i++)
		snprintf(h + 3 * i, 4, "%02x ", s[i]);
	dcx_ev('X', "AUX%u\t%s\t0x%05x\t%u\t%s\t%s", n, cmd == 9 ? "DPCD read" : cmd == 8 ? "DPCD write" : cmd & 1 ? "I2C read" : "I2C write",
	       addr, len, h, rc < 0 ? "no answer" : rc == 0 ? "ACK" : "NACK/DEFER");
	rf[st] &= ~(0xffffffffu);
	if (rc < 0) {
		rf[st] = FM(DP_AUX0_AUX_SW_STATUS, AUX_SW_DONE) | FM(DP_AUX0_AUX_SW_STATUS, AUX_SW_RX_TIMEOUT);
	} else {
		a->rep[0] = (uint8_t)(rc << 4);
		memcpy(&a->rep[1], data, rn);
		a->nrep = rn + 1;
		rf[st] = FM(DP_AUX0_AUX_SW_STATUS, AUX_SW_DONE) | FV(DP_AUX0_AUX_SW_STATUS, AUX_SW_REPLY_BYTE_COUNT, rn + 1);
	}
	a->n = 0;
	dcx_time_advance(300000);
}
static void i2c_go(void)
{
	const uint32_t c = rf[R(DC_I2C_CONTROL)];
	const unsigned line = F(c, DC_I2C_CONTROL, DC_I2C_DDC_SELECT), cnt = F(c, DC_I2C_CONTROL, DC_I2C_TRANSACTION_COUNT) + 1;
	unsigned at = 0;
	bool ok = true;

	for (unsigned i = 0; i < cnt && ok; i++) {
		const uint32_t t = rf[R(DC_I2C_TRANSACTION0) + i];
		const unsigned n = F(t, DC_I2C_TRANSACTION0, DC_I2C_COUNT0);
		const uint8_t a = i2cbuf[at];
		char h[3 * 16 + 1] = "";

		ok = dcx_sink_i2c(line, a >> 1, a & 1, &i2cbuf[at + 1], n);
		for (unsigned k = 0; k < n && k < 16; k++)
			snprintf(h + 3 * k, 4, "%02x ", i2cbuf[at + 1 + k]);
		dcx_ev('I', "DDC%u\t%s\t0x%02x\t%u\t%s\t%s", line + 1, a & 1 ? "read" : "write", a >> 1, n, h, ok ? "ACK" : "NACK");
		at += 1 + n;
		dcx_time_advance((uint64_t)(n + 1) * 90000);
	}
	rf[R(DC_I2C_SW_STATUS)] = ok ? FM(DC_I2C_SW_STATUS, DC_I2C_SW_DONE) : FM(DC_I2C_SW_STATUS, DC_I2C_SW_STOPPED_ON_NACK);
}

/* ---- the register file --------------------------------------------------------------------------------------------------------- */
static uint32_t fk_peek(uint32_t a)
{
	uint32_t line, px;
	uint64_t fr;

	if (a >= DCX_BAR5_DWORDS)
		return 0;
	for (unsigned n = 0; n < 4; n++) {
		if (a == RI(OTG, OTG_STATUS, n))
			return otg_status(n);
		if (a != RI(OTG, OTG_STATUS_POSITION, n) && a != RI(OTG, OTG_NOM_VERT_POSITION, n) && a != RI(OTG, OTG_STATUS_FRAME_COUNT, n))
			continue;
		if (!otg_running(n))
			return rf[a];
		otg_pos(n, &line, &px, &fr);
		if (a == RI(OTG, OTG_STATUS_POSITION, n))
			return line | px << 16;
		if (a == RI(OTG, OTG_NOM_VERT_POSITION, n))
			return line;
		return (uint32_t)(fr & 0xffffff);
	}
	if (a == R(DMCUB_TIMER_CURRENT))
		return (uint32_t)(dcx_time_ns() / 1000);
	if (a == R(DC_GPIO_HPD_Y)) {
		static const uint8_t b[5] = {0, 8, 16, 24, 26};
		uint32_t v = 0;
		for (unsigned h = 0; h < 5; h++)
			if (dcx_sink_on_hpd(h))
				v |= 1u << b[h];
		return v;
	}
	for (unsigned n = 0; n < 5; n++) {
		if (a == RI(HPD, DC_HPD_INT_STATUS, n))
			return (rf[a] & ~0x12u) | (dcx_sink_on_hpd(n) ? 0x12u : 0);
		if (a == R(DC_GPIO_DDC1_Y) + n * (R(DC_GPIO_DDC2_Y) - R(DC_GPIO_DDC1_Y))) {
			/* a DisplayPort sink pulls the AUX lines, seen as low clock and data; a passive adapter leaves them high */
			const struct dcx_display *d = dcx_sink_on_ddc(n);
			return d && d->sig != DCX_DP ? 0x101u : 0;
		}
	}
	return rf[a];
}
static uint32_t fk_read(uint32_t a)
{
	uint32_t v;

	dcx_time_advance(500);
	if (a == R(DC_I2C_DATA)) {
		v = FV(DC_I2C_DATA, DC_I2C_DATA, i2c_ri < sizeof(i2cbuf) ? i2cbuf[i2c_ri] : 0);
		i2c_ri++;
		return v;
	}
	for (unsigned n = 0; n < DCX_NPHY; n++)
		if (a == AUXR(AUX_SW_DATA, n) && (rf[a] & FM(DP_AUX0_AUX_SW_DATA, AUX_SW_DATA_RW))) {
			struct aux *x = &aux[n];
			v = (rf[a] & ~FM(DP_AUX0_AUX_SW_DATA, AUX_SW_DATA)) |
			    FV(DP_AUX0_AUX_SW_DATA, AUX_SW_DATA, x->ri < x->nrep ? x->rep[x->ri] : 0);
			x->ri++;
			return v;
		}
	return fk_peek(a);
}
#define FOLLOW(v, src, dst) ((v) = (v) & (src) ? (v) | (dst) : (v) & ~(uint32_t)(dst))
static void fk_write(uint32_t a, uint32_t v)
{
	uint32_t old;

	dcx_time_advance(100);
	if (a >= DCX_BAR5_DWORDS)
		return;
	old = rf[a];
	rf[a] = v;
	if (a == DAL_MSG) { dal_message(v); return; }
	if (a == R(DMCUB_INBOX1_WPTR)) { dmcub_inbox(v); return; }
	if (a == R(DMCUB_CNTL2)) {
		if (!(v & 1) && (old & 1)) {		/* out of reset: the firmware boots */
			rf[R(DMCUB_SCRATCH0)] = 0x3;	/* dal_fw, mailbox_rdy */
			rf[R(DMCUB_SCRATCH1)] = 0x07002F00;
			rf[R(DMCUB_SCRATCH7)] = 0;
		}
		return;
	}
	if (a == R(DMCUB_GPINT_DATAIN1)) {
		if (v >> 28) {
			dcx_ev('G', "0x%08x\tcommand 0x%x param 0x%x", v, v >> 16 & 0xfff, v & 0xffff);
			rf[a] = v & 0x0fffffffu;	/* acknowledged */
			rf[R(DMCUB_SCRATCH7)] = (v >> 16 & 0xfff) == 2 ? 0xDEADDEADu : 0;
		}
		return;
	}
	if (a == R(DC_I2C_DATA)) {
		const unsigned idx = F(v, DC_I2C_DATA, DC_I2C_INDEX);
		if (v & FM(DC_I2C_DATA, DC_I2C_DATA_RW)) {
			i2c_ri = idx;
		} else {
			if (v & FM(DC_I2C_DATA, DC_I2C_INDEX_WRITE))
				i2c_wi = idx;
			if (i2c_wi < sizeof(i2cbuf))
				i2cbuf[i2c_wi++] = (uint8_t)F(v, DC_I2C_DATA, DC_I2C_DATA);
		}
		return;
	}
	if (a == R(DC_I2C_CONTROL)) {
		if (v & FM(DC_I2C_CONTROL, DC_I2C_SW_STATUS_RESET))
			rf[R(DC_I2C_SW_STATUS)] = 0;
		if (v & FM(DC_I2C_CONTROL, DC_I2C_GO)) {
			i2c_go();
			rf[a] &= ~FM(DC_I2C_CONTROL, DC_I2C_GO);
		}
		return;
	}
	if (a == R(DC_I2C_ARBITRATION)) {
		rf[a] = v & ~(FM(DC_I2C_ARBITRATION, DC_I2C_REG_RW_CNTL_STATUS) | FM(DC_I2C_ARBITRATION, DC_I2C_SW_DONE_USING_I2C_REG));
		if (v & FM(DC_I2C_ARBITRATION, DC_I2C_SW_USE_I2C_REG_REQ))
			rf[a] |= FV(DC_I2C_ARBITRATION, DC_I2C_REG_RW_CNTL_STATUS, 1);
		return;
	}
	for (unsigned n = 0; n < DCX_NPHY; n++) {
		if (a == AUXR(AUX_SW_DATA, n)) {
			struct aux *x = &aux[n];
			if (v & FM(DP_AUX0_AUX_SW_DATA, AUX_SW_DATA_RW)) {
				x->ri = F(v, DP_AUX0_AUX_SW_DATA, AUX_SW_INDEX);
			} else {
				if (v & FM(DP_AUX0_AUX_SW_DATA, AUX_SW_AUTOINCREMENT_DISABLE))
					x->n = F(v, DP_AUX0_AUX_SW_DATA, AUX_SW_INDEX);
				if (x->n < sizeof(x->buf))
					x->buf[x->n++] = (uint8_t)F(v, DP_AUX0_AUX_SW_DATA, AUX_SW_DATA);
			}
			return;
		}
		if (a == AUXR(AUX_SW_CONTROL, n)) {
			if (v & FM(DP_AUX0_AUX_SW_CONTROL, AUX_SW_GO)) {
				aux_go(n);
				rf[a] &= ~FM(DP_AUX0_AUX_SW_CONTROL, AUX_SW_GO);
			}
			return;
		}
		if (a == AUXR(AUX_INTERRUPT_CONTROL, n)) {
			if (v & FM(DP_AUX0_AUX_INTERRUPT_CONTROL, AUX_SW_DONE_ACK))
				rf[AUXR(AUX_SW_STATUS, n)] &= ~FM(DP_AUX0_AUX_SW_STATUS, AUX_SW_DONE);
			rf[a] &= ~FM(DP_AUX0_AUX_INTERRUPT_CONTROL, AUX_SW_DONE_ACK);
			return;
		}
		if (a == AUXR(AUX_ARB_CONTROL, n)) {
			rf[a] = v & ~(FM(DP_AUX0_AUX_ARB_CONTROL, AUX_REG_RW_CNTL_STATUS) | FM(DP_AUX0_AUX_ARB_CONTROL, AUX_SW_DONE_USING_AUX_REG));
			if (v & FM(DP_AUX0_AUX_ARB_CONTROL, AUX_SW_USE_AUX_REG_REQ))
				rf[a] |= FV(DP_AUX0_AUX_ARB_CONTROL, AUX_REG_RW_CNTL_STATUS, 1);
			return;
		}
		if (a == AUXR(AUX_CONTROL, n)) { FOLLOW(rf[a], FM(DP_AUX0_AUX_CONTROL, AUX_RESET), FM(DP_AUX0_AUX_CONTROL, AUX_RESET_DONE)); return; }
		if (a == RI(DIG, DIG_FIFO_CTRL0, n)) {
			FOLLOW(rf[a], FM(DIG0_DIG_FIFO_CTRL0, DIG_FIFO_RESET), FM(DIG0_DIG_FIFO_CTRL0, DIG_FIFO_RESET_DONE));
			rf[a] &= ~FM(DIG0_DIG_FIFO_CTRL0, DIG_FIFO_ERROR);
			return;
		}
		if (a == RI(DP, DP_VID_STREAM_CNTL, n)) {
			FOLLOW(rf[a], FM(DP0_DP_VID_STREAM_CNTL, DP_VID_STREAM_ENABLE), FM(DP0_DP_VID_STREAM_CNTL, DP_VID_STREAM_STATUS));
			return;
		}
	}
	for (unsigned n = 0; n < 4; n++) {
		if (a == RI(OTG, OTG_CLOCK_CONTROL, n)) {
			FOLLOW(rf[a], FM(OTG0_OTG_CLOCK_CONTROL, OTG_CLOCK_EN), FM(OTG0_OTG_CLOCK_CONTROL, OTG_CLOCK_ON));
			rf[a] = (rf[a] & ~FM(OTG0_OTG_CLOCK_CONTROL, OTG_BUSY)) | (otg_running(n) ? FM(OTG0_OTG_CLOCK_CONTROL, OTG_BUSY) : 0);
			return;
		}
		if (a == RI(OTG, OTG_CONTROL, n)) {
			const uint32_t ck = RI(OTG, OTG_CLOCK_CONTROL, n);
			if ((v & 1) && !(old & 1))
				otg_t0[n] = dcx_time_ns();
			FOLLOW(rf[a], FM(OTG0_OTG_CONTROL, OTG_MASTER_EN), FM(OTG0_OTG_CONTROL, OTG_CURRENT_MASTER_EN_STATE));
			rf[ck] = v & 1 ? rf[ck] | FM(OTG0_OTG_CLOCK_CONTROL, OTG_BUSY) : rf[ck] & ~FM(OTG0_OTG_CLOCK_CONTROL, OTG_BUSY);
			return;
		}
		if (a == RI(OTG, OTG_MASTER_UPDATE_LOCK, n)) {
			FOLLOW(rf[a], FM(OTG0_OTG_MASTER_UPDATE_LOCK, OTG_MASTER_UPDATE_LOCK), FM(OTG0_OTG_MASTER_UPDATE_LOCK, UPDATE_LOCK_STATUS));
			return;
		}
		if (a == RI(ODM, OPTC_INPUT_CLOCK_CONTROL, n)) {
			FOLLOW(rf[a], FM(ODM0_OPTC_INPUT_CLOCK_CONTROL, OPTC_INPUT_CLK_EN), FM(ODM0_OPTC_INPUT_CLOCK_CONTROL, OPTC_INPUT_CLK_ON));
			return;
		}
		if (a == RI(HUBP, DCHUBP_CNTL, n)) {	/* blank takes effect at once, and a blanked HUBP has nothing outstanding */
			FOLLOW(rf[a], FM(HUBP0_DCHUBP_CNTL, HUBP_BLANK_EN), FM(HUBP0_DCHUBP_CNTL, HUBP_IN_BLANK) | FM(HUBP0_DCHUBP_CNTL, HUBP_NO_OUTSTANDING_REQ));
			rf[a] &= ~FM(HUBP0_DCHUBP_CNTL, HUBP_UNDERFLOW_STATUS);
			return;
		}
		if (a == R(DCHUBBUB_DET0_CTRL) + n) { rf[a] = (v & ~0x1f00u) | (v & 0x1f) << 8; return; }
		if (a == RI(HUBPREQ, DCSURF_PRIMARY_SURFACE_ADDRESS, n)) {
			rf[RI(HUBPREQ, DCSURF_SURFACE_EARLIEST_INUSE, n)] = v;
			rf[RI(HUBPREQ, DCSURF_SURFACE_EARLIEST_INUSE_HIGH, n)] = rf[RI(HUBPREQ, DCSURF_PRIMARY_SURFACE_ADDRESS_HIGH, n)];
			return;
		}
		if (a == R(DOMAIN0_PG_CONFIG) + 2 * n || a == R(DOMAIN16_PG_CONFIG) + 2 * n) {
			const bool gate = v & FM(DOMAIN0_PG_CONFIG, DOMAIN_POWER_GATE);
			rf[a + 1] = FV(DOMAIN0_PG_STATUS, DOMAIN_PGFSM_PWR_STATUS, gate ? 2 : 0) | FV(DOMAIN0_PG_STATUS, DOMAIN_DESIRED_PWR_STATE, gate ? 0 : 1);
			return;
		}
	}
	if (a == R(DCHUBBUB_COMPBUF_CTRL)) { rf[a] = (v & ~0x1f00u) | (v & 0x1f) << 8; return; }
	if (a == R(DENTIST_DISPCLK_CNTL)) {
		rf[a] = (v & ~0x7f00u) | (v & 0x7f) << 8 | FM(DENTIST_DISPCLK_CNTL, DENTIST_DISPCLK_CHG_DONE) | FM(DENTIST_DISPCLK_CNTL, DENTIST_DPPCLK_CHG_DONE);
		return;
	}
}

static int fk_wait_hint(uint32_t a, uint32_t mask, uint32_t want)
{
	if ((fk_peek(a) & mask) == want)
		return 0;
	for (unsigned n = 0; n < 4; n++)	/* these move by themselves */
		if (otg_running(n) && (a == RI(OTG, OTG_STATUS, n) || a == RI(OTG, OTG_STATUS_POSITION, n) || a == RI(OTG, OTG_STATUS_FRAME_COUNT, n)))
			return 0;
	rf[a] = (rf[a] & ~mask) | want;
	return 1;
}

const struct dcx_backend dcx_fake_backend = {"fake", fk_read, fk_write, fk_peek, fk_wait_hint};

void dcx_fake_init(const struct dcx_opts *o)
{
	dcx_be = &dcx_fake_backend;
	dcx_alloc = fake_alloc;
	dcx_on_dmub = fake_set_dmub;
	opt = *o;
	memset(rf, 0, sizeof(rf));
	rf[DAL_RESP] = 1;				/* mailbox ready */
	rf[CLK1_PLL_REQ] = 43;				/* display PLL: 43 x 100 MHz = 4300 MHz (dcn3_2_soc.dispclk_dppclk_vco_speed_mhz) */
	rf[CLK1_CLK2_DFS] = 0x18;			/* DPREFCLK: 4 x 4300 / 24 = 716.67 MHz, as in the traces of a real card */
	rf[R(DENTIST_DISPCLK_CNTL)] = 0x7f787f7f;	/* slowest dividers, change done */
	rf[R(CC_DC_PIPE_DIS)] = FM(CC_DC_PIPE_DIS, DC_DMCUB_ENABLE);	/* no pipe fused off, DMCUB present */
	rf[R(DC_PINSTRAPS)] = FV(DC_PINSTRAPS, DC_PINSTRAPS_AUDIO, 3);	/* HDMI and DP audio */
	rf[R(DCN_VM_FB_LOCATION_BASE)] = (uint32_t)(o->fb_mc_base >> 24);
	rf[R(DCN_VM_FB_LOCATION_TOP)] = (uint32_t)((o->fb_mc_base + o->vram_bytes - 1) >> 24);
	rf[R(DCN_VM_FB_OFFSET)] = 0;
	rf[R(DMCUB_CNTL2)] = 1;				/* DMCUB in reset */
	rf[R(DCHUBBUB_GLOBAL_TIMER_CNTL)] = 0x1002;	/* 100 MHz / 2: read on the card under Linux and under the boot firmware (wm144.sh) */
	for (unsigned n = 0; n < 4; n++) {
		rf[RI(MPCC, MPCC_TOP_SEL, n)] = 0xf;
		rf[RI(MPCC, MPCC_BOT_SEL, n)] = 0xf;
		rf[RI(MPCC, MPCC_OPP_ID, n)] = 0xf;
		rf[RI(MPCC, MPCC_STATUS, n)] = FM(MPCC0_MPCC_STATUS, MPCC_IDLE) | FM(MPCC0_MPCC_STATUS, MPCC_DISABLED);
		rf[RI(MPC_OUT, MUX, n)] = 0xf;
		rf[RI(HUBP, DCHUBP_CNTL, n)] = 0xb;	/* blanked, nothing outstanding */
	}
}

/* "0x0506A 0x00000897" per line, # comments */
int dcx_fake_load_snapshot(const char *path)
{
	FILE *f = fopen(path, "r");
	char l[256];
	int n = 0;

	if (!f)
		return -1;
	while (fgets(l, sizeof(l), f)) {
		unsigned a, v;
		if (sscanf(l, "#pclk %u %u", &a, &v) == 2 && a < 4)
			crtc_pclk_100hz[a] = v;	/* set by a command, no register shows it */
		if (l[0] != '#' && sscanf(l, "%x %x", &a, &v) == 2 && a < DCX_BAR5_DWORDS) {
			rf[a] = v;
			n++;
		}
	}
	fclose(f);
	return n;
}
void dcx_fake_dump(const char *path)
{
	FILE *f = fopen(path, "w");

	if (!f)
		return;
	for (unsigned n = 0; n < 4; n++)
		fprintf(f, "#pclk %u %u\n", n, crtc_pclk_100hz[n]);
	for (uint32_t a = 0; a < DCX_BAR5_DWORDS; a++)
		if (rf[a])
			fprintf(f, "0x%05x 0x%08x %s\n", a, fk_peek(a), dcx_regname(a));
	fclose(f);
}
