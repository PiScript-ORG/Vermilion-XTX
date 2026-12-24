/* SPDX-License-Identifier: MIT */
/*
 * dcx_main.c: reads a case file, brings Display Core up the way amdgpu_dm does (amdgpu_dm.c: dm_dmub_sw_init,
 * amdgpu_dm_init, dm_dmub_hw_init, dc_hardware_init, detection of every connector), then commits the displays the way
 * amdgpu_dm_atomic_commit_tail does (dc_commit_streams, then dc_update_planes_and_stream per display, then the next page
 * flip, at which DC lowers clocks and watermarks). The values in the stream and plane states are the ones create_stream_for_sink,
 * fill_stream_properties_from_drm_display_mode and fill_dc_plane_attributes would set.
 */
#include "dcx_core.h"
#include "dcx_case.h"

static const char *sum_path;

/* ---- report -------------------------------------------------------------------------------------------------------------------------------------- */
static void report(struct dc *dc, FILE *f, const char *title)
{
	const struct dc_clocks *c = &dc->current_state->bw_ctx.bw.dcn.clk;

	fprintf(f, "%s\n", title);
	fprintf(f, "  clocks (kHz): dispclk %d dppclk %d dcfclk %d dcfclk_ds %d socclk %d dramclk %d fclk %d phyclk %d\n", c->dispclk_khz, c->dppclk_khz,
		c->dcfclk_khz, c->dcfclk_deep_sleep_khz, c->socclk_khz, c->dramclk_khz, c->fclk_khz, c->phyclk_khz);
	fprintf(f, "  p_state_change_support %d fclk_p_state_change_support %d fw_based_mclk_switching %d dtbclk_en %d ref_dtbclk %d num_ways %d\n", c->p_state_change_support,
		c->fclk_p_state_change_support, c->fw_based_mclk_switching, c->dtbclk_en, c->ref_dtbclk_khz, c->num_ways);
	for (int i = 0; i < dc->res_pool->pipe_count; i++) {
		const struct pipe_ctx *p = &dc->current_state->res_ctx.pipe_ctx[i];
		if (!p->stream)
			continue;
		fprintf(f, "  pipe %d: OTG%d DIG%d %s DET %u KB dppclk %d kHz, link %u x%u, odm %d mpc %d, vstartup %d subvp %d, pclk %u.%u kHz\n", i,
			p->stream_res.tg ? p->stream_res.tg->inst : -1, p->stream_res.stream_enc ? (int)p->stream_res.stream_enc->id : -1,
			p->plane_state ? "plane" : "no plane", p->det_buffer_size_kb, p->plane_res.bw.dppclk_khz, p->link_config.dp_link_settings.link_rate,
			p->link_config.dp_link_settings.lane_count, resource_get_opp_heads_for_otg_master(p, &dc->current_state->res_ctx, (struct pipe_ctx *[MAX_PIPES]){0}),
			p->bottom_pipe != NULL, p->pipe_dlg_param.vstartup_start, 0, p->stream->timing.pix_clk_100hz / 10, p->stream->timing.pix_clk_100hz % 10);
	}
	fprintf(f, "  compbuf %u KB, unbounded %d, mall_ss_size %u, watermark A: urgent %u ns, sr exit %u, sr enter+exit %u, pstate %u, fclk %u, usr %u\n",
		dc->current_state->bw_ctx.bw.dcn.compbuf_size_kb, dc->current_state->res_ctx.pipe_ctx[0].unbounded_req, dc->current_state->bw_ctx.bw.dcn.mall_ss_size_bytes,
		dc->current_state->bw_ctx.bw.dcn.watermarks.a.urgent_ns, dc->current_state->bw_ctx.bw.dcn.watermarks.a.cstate_pstate.cstate_exit_ns,
		dc->current_state->bw_ctx.bw.dcn.watermarks.a.cstate_pstate.cstate_enter_plus_exit_ns, dc->current_state->bw_ctx.bw.dcn.watermarks.a.cstate_pstate.pstate_change_ns,
		dc->current_state->bw_ctx.bw.dcn.watermarks.a.cstate_pstate.fclk_pstate_change_ns, dc->current_state->bw_ctx.bw.dcn.watermarks.a.usr_retraining_ns);
}

static void usage(void)
{
	puts("dcoracle [options] case.txt\n"
	     "  -o FILE     the ordered log (default: stdout)\n"
	     "  -s FILE     also write the summary to FILE\n"
	     "  -D FILE     dump every non-zero register after the last commit\n"
	     "  -S FILE     start from a register snapshot (lines \"0xADDR 0xVALUE\")\n"
	     "  -d NAME=V   set dc->debug.NAME (or config.NAME) as 'debug NAME=V' in the case file\n"
	     "  -r          log register reads and delays too\n"
	     "  -v          log DC's debug messages\n"
	     "  -q          no messages on stderr\n"
	     "  -n          stop after the commit: no later page flip (DC then has not lowered clocks and watermarks)");
}

int main(int argc, char **argv)
{
	const char *cf = NULL, *dump = NULL;
	size_t bios_size;
	uint8_t *bios;
	FILE *sumf = NULL;
	struct dc *dc;
	unsigned on = 0;

	dcx_logf = stdout;
	dcx_opt = (struct dcx_opts){.vram_channels = 24, .vram_bytes = 24ull << 30, .fb_mc_base = 0x8000000000ull, .pci_rev = 0xc8};
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-o") && i + 1 < argc) { dcx_logf = fopen(argv[++i], "w"); if (!dcx_logf) dcx_die("cannot write %s", argv[i]); }
		else if (!strcmp(argv[i], "-s") && i + 1 < argc) sum_path = argv[++i];
		else if (!strcmp(argv[i], "-D") && i + 1 < argc) dump = argv[++i];
		else if (!strcmp(argv[i], "-S") && i + 1 < argc) dcx_opt.snapshot = argv[++i];
		else if (!strcmp(argv[i], "-d") && i + 1 < argc) dcx_case_set_debug(argv[++i]);
		else if (!strcmp(argv[i], "-r")) dcx_opt.log_reads = true;
		else if (!strcmp(argv[i], "-v")) dcx_opt.log_debug = true;
		else if (!strcmp(argv[i], "-q")) dcx_opt.quiet = true;
		else if (!strcmp(argv[i], "-n")) dcx_opt.no_optimize = true;
		else if (argv[i][0] == '-') { usage(); return 2; }
		else cf = argv[i];
	}
	if (!cf) { usage(); return 2; }
	dcx_case_load(cf);

	dcx_fake_init(&dcx_opt);
	if (dcx_opt.snapshot && dcx_fake_load_snapshot(dcx_opt.snapshot) < 0) dcx_die("cannot read %s", dcx_opt.snapshot);
	dcx_sink_attach(disp, ndisp);

	bios = dcx_vbios_build(&dcx_opt, &bios_size);
	dc = dcx_start(bios, bios_size, NULL, 0, dcx_case_debug);
	for (unsigned i = 0; i < dc->link_count; i++)
		for (unsigned k = 0; k < ndisp; k++)
			if (dcx_conns[i].link && disp[k].phy == (int)dcx_conns[i].link->link_enc->transmitter)
				dcx_conns[i].disp = &disp[k];

	for (unsigned i = 0; i < ndisp; i++) {
		if (!disp[i].s.present)		/* a linear full screen surface each, 64 MiB apart */
			disp[i].s = (struct dcx_surface){.mc_addr = dcx_opt.fb_mc_base + 0x4000000ull * (i + 1), .pitch_bytes = ALIGN(disp[i].t.ha, 64) * 4,
							 .w = disp[i].t.ha, .h = disp[i].t.va, .present = true};
		dcx_streams[i] = dcx_make_stream(dc, &disp[i]);
		dcx_planes[i] = dcx_make_plane(dc, &disp[i]);
	}

	for (unsigned k = 0; k < nstep; k++) {
		const unsigned mask = step[k].mask;
		enum dc_status r;
		char title[128];

		r = dcx_check(dc, dcx_streams, dcx_planes, ndisp, mask);
		if (r != DC_OK) {
			dcx_phase("commit %u refused by validation: %s", k, dc_status_to_str(r));
			dcx_die("validation: %s", dc_status_to_str(r));
		}
		dcx_commit(dc, ndisp, on, mask, !dcx_opt.no_optimize && !step[k].noflip);
		on = mask;
		snprintf(title, sizeof(title), "after commit %u (displays 0x%x)", k, mask);
		report(dc, stderr, title);
		if (sum_path && (sumf || (sumf = fopen(sum_path, "w"))))
			report(dc, sumf, title);
	}
	if (dump)
		dcx_fake_dump(dump);
	dcx_warn_report(stderr);
	if (sumf) { dcx_warn_report(sumf); fclose(sumf); }
	if (dcx_logf != stdout) fclose(dcx_logf);
	return 0;
}
