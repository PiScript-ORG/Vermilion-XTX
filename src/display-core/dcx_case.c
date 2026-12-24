/* SPDX-License-Identifier: MIT */
/* dcx_case.c: the case files of the harness: monitors, their modes, the steps in which they go on and off */
#include "dcx_core.h"
#include "dcx_case.h"

struct dcx_display disp[DCX_MAX_DISP];
unsigned ndisp;
struct dcx_step step[16];
unsigned nstep;
struct dbgopt { const char *name; int off, size; };
#define DO(f) {#f, offsetof(struct dc_debug_options, f), sizeof(((struct dc_debug_options *)0)->f)}
#define CO(f) {"config." #f, (int)(offsetof(struct dc_config, f) | 0x40000000), sizeof(((struct dc_config *)0)->f)}
static const struct dbgopt dbgopts[] = {
	DO(force_disable_subvp), DO(force_subvp_mclk_switch), DO(disable_subvp_high_refresh), DO(disable_fams), DO(disable_fams_gaming),
	DO(disable_fpo_optimizations), DO(disable_fpo_vactive), DO(pipe_split_policy), DO(enable_single_display_2to1_odm_policy),
	DO(disable_stutter), DO(disable_dsc), DO(disable_dcc), DO(disable_clock_gate), DO(disable_unbounded_requesting), DO(disable_dtb_ref_clk_switch),
	DO(disable_dpp_power_gate), DO(disable_hubp_power_gate), DO(disable_dsc_power_gate), DO(disable_optc_power_gate),
	DO(override_dispclk_programming), DO(enable_dp_dig_pixel_rate_div_policy), DO(disable_dp_plus_plus_wa), DO(min_disp_clk_khz), DO(min_dpp_clk_khz),
	DO(skip_detection_link_training), DO(disable_idle_power_optimizations), DO(use_max_lb), DO(max_disp_clk), DO(force_clock_mode),
	DO(disable_min_fclk), DO(force_odm_combine), DO(underflow_assert_delay_us), DO(enable_driver_sequence_debug), DO(sanity_checks),
	CO(use_default_clock_table), CO(forced_clocks), CO(clamp_min_dcfclk), CO(multi_mon_pp_mclk_switch),
};
static struct { const struct dbgopt *o; long v; } dbgset[32];
static unsigned ndbg;

/* ---- timings ------------------------------------------------------------------------------------------------------------------ */
/* CEA-861 modes, drm_edid.c edid_cea_modes: only the ones a desktop monitor meets */
static const struct { uint8_t vic; const char *name; struct dcx_timing t; } cea[] = {
	{1, "cea-640x480@60", {25175, 640, 656, 752, 800, 480, 490, 492, 525, false, false, 1, false}},
	{3, "cea-720x480@60", {27000, 720, 736, 798, 858, 480, 489, 495, 525, false, false, 3, true}},
	{4, "cea-1280x720@60", {74250, 1280, 1390, 1430, 1650, 720, 725, 730, 750, true, true, 4, true}},
	{16, "cea-1920x1080@60", {148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, true, true, 16, true}},
	{31, "cea-1920x1080@50", {148500, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125, true, true, 31, true}},
	{63, "cea-1920x1080@120", {297000, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, true, true, 63, true}},
	{95, "cea-3840x2160@30", {297000, 3840, 4016, 4104, 4400, 2160, 2168, 2178, 2250, true, true, 95, true}},
	{97, "cea-3840x2160@60", {594000, 3840, 4016, 4104, 4400, 2160, 2168, 2178, 2250, true, true, 97, true}},
	{118, "cea-3840x2160@120", {1188000, 3840, 4016, 4104, 4400, 2160, 2168, 2178, 2250, true, true, 118, true}},
};
/* VESA CVT reduced blanking, version 1 (blank 160) or 2 (blank 80, exact clock steps of 1 kHz) */
static struct dcx_timing cvt_rb(unsigned w, unsigned h, unsigned hz, int ver)
{
	struct dcx_timing t = {0};
	const unsigned hb = ver == 1 ? 160 : 80;
	const double hper = ((1e6 / hz) - 460.0) / h;	/* us */
	unsigned vbi = (unsigned)(460.0 / hper) + 1, minv = (ver == 1 ? 3 + (w * 10 == h * 16 ? 6 : 5) : 1 + 8) + 6;
	double pclk;

	if (vbi < minv)
		vbi = minv;
	t.ha = w; t.ht = w + hb;
	t.va = h; t.vt = h + vbi;
	pclk = (double)hz * t.ht * t.vt / 1000.0;	/* kHz */
	t.pclk_khz = ver == 1 ? (uint32_t)(pclk / 250.0) * 250 : (uint32_t)pclk;
	if (ver == 1) {
		t.hss = w + 48; t.hse = t.hss + 32;
		t.vss = h + 3; t.vse = t.vss + (w * 10 == h * 16 ? 6 : 5);
	} else {
		t.hss = w + 8; t.hse = t.hss + 32;
		t.vss = t.vt - 6 - 8; t.vse = t.vss + 8;
	}
	t.hpos = true;
	return t;
}
static bool parse_mode(const char *s, struct dcx_timing *t)
{
	char hp, vp;
	unsigned w, h, hz;

	memset(t, 0, sizeof(*t));
	t->vic = UINT32_MAX;
	for (unsigned i = 0; i < ARRAY_SIZE(cea); i++)
		if (!strcmp(s, cea[i].name)) { *t = cea[i].t; return true; }
	if (sscanf(s, "cvt-rb:%ux%u@%u", &w, &h, &hz) == 3) { *t = cvt_rb(w, h, hz, 1); return true; }
	if (sscanf(s, "cvt-rb2:%ux%u@%u", &w, &h, &hz) == 3) { *t = cvt_rb(w, h, hz, 2); return true; }
	if (sscanf(s, "%u:%u:%u:%u:%u:%u:%u:%u:%u:%ch:%cv", &t->pclk_khz, &t->ha, &t->hss, &t->hse, &t->ht, &t->va, &t->vss, &t->vse, &t->vt, &hp, &vp) != 11)
		return false;
	t->hpos = hp == '+';
	t->vpos = vp == '+';
	return true;
}
/* drm_match_cea_mode for the table above: same totals and polarities, clock within 0.1 % (60 / 59.94 Hz) */
static void match_cea(struct dcx_timing *t)
{
	if (t->vic != UINT32_MAX)
		return;
	t->vic = 0;
	for (unsigned i = 0; i < ARRAY_SIZE(cea); i++) {
		const struct dcx_timing *c = &cea[i].t;
		const uint32_t alt = (uint32_t)((uint64_t)c->pclk_khz * 1000 / 1001);
		if (c->ha == t->ha && c->hss == t->hss && c->hse == t->hse && c->ht == t->ht && c->va == t->va && c->vss == t->vss &&
		    c->vse == t->vse && c->vt == t->vt && c->hpos == t->hpos && c->vpos == t->vpos &&
		    (t->pclk_khz == c->pclk_khz || (t->pclk_khz + 1 >= alt && t->pclk_khz <= alt + 1))) {
			t->vic = cea[i].vic;
			t->cea_16_9 = c->cea_16_9;
		}
	}
}

/* ---- case file ---------------------------------------------------------------------------------------------------------------------- */
static char *kv(char *tok, const char *key)
{
	const size_t n = strlen(key);

	return !strncmp(tok, key, n) && tok[n] == '=' ? tok + n + 1 : NULL;
}
static void parse_display(char *line)
{
	struct dcx_display *d = &disp[ndisp];
	char *save = NULL, *v;
	bool have_mode = false;

	if (ndisp == DCX_MAX_DISP)
		dcx_die("at most %d displays", DCX_MAX_DISP);
	*d = (struct dcx_display){.phy = -1, .dp_rate = 0x14, .dp_lanes = 4, .dpcd_rev = 0x12, .bpc = 8, .audio = true, .vrr_min_hz = 48};
	snprintf(d->name, sizeof(d->name), "display%u", ndisp);
	for (char *t = strtok_r(line, " \t\r\n", &save); t; t = strtok_r(NULL, " \t\r\n", &save)) {
		if ((v = kv(t, "name"))) snprintf(d->name, sizeof(d->name), "%s", v);
		else if ((v = kv(t, "phy"))) d->phy = v[0] >= 'A' && v[0] <= 'E' ? v[0] - 'A' : atoi(v);
		else if ((v = kv(t, "signal"))) {
			if (!strcmp(v, "hdmi")) d->sig = DCX_HDMI;
			else if (!strcmp(v, "dvi")) d->sig = DCX_DVI;
			else if (!strcmp(v, "dp")) d->sig = DCX_DP;
			else dcx_die("signal=%s: hdmi, dvi or dp", v);
		}
		else if ((v = kv(t, "rate"))) d->dp_rate = !strcmp(v, "rbr") ? 6 : !strcmp(v, "hbr") ? 10 : !strcmp(v, "hbr2") ? 0x14 : !strcmp(v, "hbr3") ? 0x1e : strtoul(v, NULL, 0);
		else if ((v = kv(t, "lanes"))) d->dp_lanes = atoi(v);
		else if ((v = kv(t, "dpcd"))) d->dpcd_rev = strtoul(v, NULL, 16);
		else if ((v = kv(t, "vs"))) d->train_vs = atoi(v);
		else if ((v = kv(t, "pe"))) d->train_pe = atoi(v);
		else if ((v = kv(t, "bpc"))) d->bpc = atoi(v);
		else if ((v = kv(t, "audio"))) d->audio = atoi(v);
		else if ((v = kv(t, "vsc"))) d->vsc_sdp = atoi(v);
		else if ((v = kv(t, "tps3"))) d->no_tps3 = !atoi(v);
		else if ((v = kv(t, "tmds"))) d->max_tmds_khz = strtoul(v, NULL, 0);
		else if ((v = kv(t, "scdc"))) d->scdc = atoi(v);
		else if ((v = kv(t, "vrr"))) { d->vrr_capable = true; if (sscanf(v, "%u-%u", &d->vrr_min_hz, &d->vrr_max_hz) != 2) dcx_die("vrr=min-max"); }
		else if ((v = kv(t, "vic"))) d->t.vic = atoi(v);
		else if ((v = kv(t, "mode"))) { const uint32_t vic = d->t.vic; if (!parse_mode(v, &d->t)) dcx_die("mode=%s not understood", v); if (vic) d->t.vic = vic; have_mode = true; }
		else if ((v = kv(t, "surface"))) {	/* address:pitch bytes:WxH:format[:swizzle] */
			char f[16] = "";
			unsigned long long a;
			unsigned sw = 0;
			if (sscanf(v, "%llx:%u:%ux%u:%15[^:]:%u", &a, &d->s.pitch_bytes, &d->s.w, &d->s.h, f, &sw) < 5) dcx_die("surface=%s not understood", v);
			d->s.mc_addr = a; d->s.swizzle = sw; d->s.present = true;
			d->s.a2r10g10b10 = !strcmp(f, "argb2101010");
			if (!d->s.a2r10g10b10 && strcmp(f, "xrgb8888")) dcx_die("surface format %s: xrgb8888 or argb2101010", f);
		}
		else if ((v = kv(t, "view"))) { if (sscanf(v, "%u,%u", &d->s.x, &d->s.y) != 2) dcx_die("view=x,y"); }
		else if ((v = kv(t, "fb"))) { if (sscanf(v, "%ux%u", &d->s.fb_w, &d->s.fb_h) != 2) dcx_die("fb=WxH"); }
		else dcx_die("display: unknown word %s", t);
	}
	if (d->phy < 0 || d->phy >= DCX_NPHY) dcx_die("display %s: phy=A..E missing", d->name);
	if (!have_mode) dcx_die("display %s: mode= missing", d->name);
	for (unsigned c = 0; c < dcx_board_n; c++)
		if (dcx_board[c].phy == d->phy) {
			if (d->sig == DCX_DP && !dcx_board[c].is_dp) dcx_die("display %s: PHY %c is the HDMI connector", d->name, 'A' + d->phy);
			d->passive = dcx_board[c].is_dp && d->sig != DCX_DP;
		}
	if (d->sig == DCX_DVI) d->audio = false;
	match_cea(&d->t);
	ndisp++;
}
void dcx_case_set_debug(char *s)
{
	char *eq = strchr(s, '=');

	if (!eq) dcx_die("debug %s: name=value", s);
	*eq = 0;
	for (unsigned i = 0; i < ARRAY_SIZE(dbgopts); i++)
		if (!strcmp(dbgopts[i].name, s) && ndbg < ARRAY_SIZE(dbgset)) {
			dbgset[ndbg].o = &dbgopts[i];
			dbgset[ndbg++].v = strtol(eq + 1, NULL, 0);
			return;
		}
	fprintf(stderr, "known names:");
	for (unsigned i = 0; i < ARRAY_SIZE(dbgopts); i++)
		fprintf(stderr, " %s", dbgopts[i].name);
	dcx_die("\ndebug %s: not known", s);
}
static void parse_line(char *l)
{
	char *c = strchr(l, '#');

	if (c) *c = 0;
	while (*l == ' ' || *l == '\t') l++;
	l[strcspn(l, "\r\n")] = 0;
	if (!*l) return;
	if (!strncmp(l, "display ", 8)) parse_display(l + 8);
	else if (!strncmp(l, "debug ", 6)) dcx_case_set_debug(l + 6);
	else if (!strncmp(l, "commit ", 7)) {	/* names of the displays that are on after this commit */
		unsigned m = 0;
		bool nf = false;
		for (char *s = NULL, *t = strtok_r(l + 7, " \t", &s); t; t = strtok_r(NULL, " \t", &s)) {
			unsigned i;
			if (!strcmp(t, "noflip")) { nf = true; continue; }	/* no page flip after this commit */
			if (!strcmp(t, "none")) continue;
			for (i = 0; i < ndisp && strcmp(disp[i].name, t); i++) ;
			if (i == ndisp) dcx_die("commit: no display %s", t);
			m |= 1u << i;
		}
		if (nstep < ARRAY_SIZE(step)) { step[nstep].mask = m; step[nstep++].noflip = nf; }
	} else if (!strncmp(l, "card ", 5)) {
		if (!strcmp(l + 5, "xt")) { dcx_opt.vram_channels = 20; dcx_opt.vram_bytes = 20ull << 30; dcx_opt.pci_rev = 0xcc; }
		else if (!strcmp(l + 5, "xtx")) { dcx_opt.vram_channels = 24; dcx_opt.vram_bytes = 24ull << 30; dcx_opt.pci_rev = 0xc8; }
		else dcx_die("card %s: xt or xtx", l + 5);
	} else dcx_die("line not understood: %s", l);
}

void dcx_case_debug(struct dc *dc)
{
	for (unsigned i = 0; i < ndbg; i++) {
		uint8_t *base = dbgset[i].o->off & 0x40000000 ? (uint8_t *)&dc->config : (uint8_t *)&dc->debug;
		memcpy(base + (dbgset[i].o->off & 0x3fffffff), &dbgset[i].v, dbgset[i].o->size);
		dcx_ev('M', "option\t%s = %ld", dbgset[i].o->name, dbgset[i].v);
	}
}

/* a case file: README.md */
void dcx_case_load(const char *path)
{
	char l[1024];
	FILE *f = fopen(path, "r");

	if (!f) dcx_die("cannot read %s", path);
	while (fgets(l, sizeof(l), f))
		parse_line(l);
	fclose(f);
	if (!ndisp) dcx_die("no display in %s", path);
	if (!nstep) step[nstep++].mask = (1u << ndisp) - 1;
}
