/* SPDX-License-Identifier: MIT */
/*
 * dcx_core.c: what amdgpu_dm.c (Linux 6.8, MIT, AMD) does around Display Core, without DRM: the display processor's service,
 * the stream and plane states of a monitor, the check of a configuration. Used by the harness (dcx_main.c, simulated card)
 * and by the program that lights real monitors (phxdisplay.c): what the tests see is what the card gets.
 */
#include "dcx_core.h"

int dcx_die_code = 2;
void dcx_die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(dcx_die_code);
}

/* ---- DMUB service: dm_dmub_sw_init and dm_dmub_hw_init ------------------------------------------------------------------------------------- */
struct dmub_srv *dcx_dmub;
static struct dmub_srv_fb_info fbinfo;
struct dc *dcx_dc;
static uint32_t dmub_rd(void *ctx, uint32_t a) { return dm_read_reg_func(dcx_dc ? dcx_dc->ctx : NULL, a, "dmub"); }
static void dmub_wr(void *ctx, uint32_t a, uint32_t v) { dm_write_reg_func(dcx_dc ? dcx_dc->ctx : NULL, a, v, "dmub"); }
/* fw: the file dcn_3_2_0_dmcub.bin (struct dmcub_firmware_header_v1_0), or NULL on the simulated card, where only its size counts */
void dcx_dmub_sw_init(size_t vbios_size, const uint8_t *fw, size_t fw_size)
{
	struct dmub_srv_create_params cp = {0};
	struct dmub_srv_region_params rp = {0};
	struct dmub_srv_region_info ri;
	struct dmub_srv_memory_params mp = {0};
	static uint8_t fake_inst[0x20000];
	uint64_t mc;

	dcx_dmub = kzalloc(sizeof(*dcx_dmub), GFP_KERNEL);
	cp.funcs.reg_read = dmub_rd;
	cp.funcs.reg_write = dmub_wr;
	cp.asic = DMUB_ASIC_DCN32;
	if (fw) {	/* dm_dmub_sw_init: the parts between the security processor's header and footer, 256 bytes each */
		struct dcx_dmcub_fw f;
		if (!dcx_dmcub_parse(fw, fw_size, &f)) dcx_die("the display processor's firmware file is not one");
		cp.fw_version = f.version;
		rp.inst_const_size = f.psp_size - 512;
		rp.bss_data_size = f.bss_size;
		rp.fw_inst_const = f.psp + 256;
		rp.fw_bss_data = f.bss_size ? f.psp + f.psp_size : NULL;
	} else {
		rp.inst_const_size = sizeof(fake_inst);
		rp.fw_inst_const = fake_inst;
	}
	if (dmub_srv_create(dcx_dmub, &cp) != DMUB_STATUS_OK) dcx_die("dmub_srv_create failed");
	rp.vbios_size = (uint32_t)vbios_size;
	if (dmub_srv_calc_region_info(dcx_dmub, &rp, &ri) != DMUB_STATUS_OK) dcx_die("dmub_srv_calc_region_info failed");
	mp.cpu_fb_addr = dcx_vram_alloc(ri.fb_size, &mc);
	if (!mp.cpu_fb_addr) dcx_die("the display processor needs %u bytes, more than there is room for", ri.fb_size);
	mp.gpu_fb_addr = mc;
	mp.region_info = &ri;
	if (dmub_srv_calc_mem_info(dcx_dmub, &mp, &fbinfo) != DMUB_STATUS_OK) dcx_die("dmub_srv_calc_mem_info failed");
	if (rp.fw_bss_data)
		memcpy(fbinfo.fb[DMUB_WINDOW_2_BSS_DATA].cpu_addr, rp.fw_bss_data, rp.bss_data_size);
}
bool dcx_dmcub_parse(const uint8_t *fw, size_t size, struct dcx_dmcub_fw *f)
{	/* common_firmware_header, then inst_const_bytes and bss_data_bytes (amdgpu_ucode.h) */
	uint32_t w[10];

	if (size < sizeof(w))
		return false;
	memcpy(w, fw, sizeof(w));
	*f = (struct dcx_dmcub_fw){.version = w[4], .psp_size = w[8], .bss_size = w[9]};
	if (w[0] != size || w[6] >= size || f->psp_size <= 1024 || f->psp_size > size - w[6] || f->bss_size > size - w[6] - f->psp_size)
		return false;
	f->psp = fw + w[6];
	return true;
}
void dcx_dmub_hw_init(struct dc *dc, const uint8_t *vbios)
{
	struct dmub_srv_hw_params hp = {0};
	bool sup = false;

	dcx_dmub->hw_funcs.init_reg_offsets(dcx_dmub, dc->ctx);
	if (dmub_srv_has_hw_support(dcx_dmub, &sup) != DMUB_STATUS_OK || !sup) dcx_die("this card says it has no display processor");
	dmub_srv_hw_reset(dcx_dmub);
	if (vbios)	/* dm_dmub_hw_init: the VBIOS copy; the queues, trace and state start as zeroes (dcx_vram_alloc) */
		memcpy(fbinfo.fb[DMUB_WINDOW_3_VBIOS].cpu_addr, vbios, min_t(size_t, fbinfo.fb[DMUB_WINDOW_3_VBIOS].size, dc->ctx->dc_bios->bios_size));
	hp.fb_base = dcx_opt.fb_mc_base;	/* adev->gmc.fb_start */
	hp.fb_offset = 0;			/* vram_base_offset */
	hp.load_inst_const = false;		/* the PSP loads the firmware on this card */
	for (unsigned i = 0; i < fbinfo.num_fb; i++)
		hp.fb[i] = &fbinfo.fb[i];
	if (dmub_srv_hw_init(dcx_dmub, &hp) != DMUB_STATUS_OK) dcx_die("dmub_srv_hw_init failed");
	if (dmub_srv_wait_for_auto_load(dcx_dmub, 100000) != DMUB_STATUS_OK) dcx_die("the display processor did not start");
	dc->ctx->dmub_srv = dc_dmub_srv_create(dc, dcx_dmub);
}

/* ---- streams and planes ----------------------------------------------------------------------------------------------------------------------- */
struct dcx_connector dcx_conns[DCX_CONNS];
struct dc_stream_state *dcx_streams[DCX_MAX_DISP];
struct dc_plane_state *dcx_planes[DCX_MAX_DISP];
struct mod_freesync *dcx_freesync;

static struct dcx_connector *conn_of(const struct dcx_display *d)
{
	for (unsigned i = 0; i < ARRAY_SIZE(dcx_conns); i++)
		if (dcx_conns[i].link && dcx_conns[i].disp == d)
			return &dcx_conns[i];
	return NULL;
}
struct dc_stream_state *dcx_make_stream(struct dc *dc, struct dcx_display *d)
{
	struct dcx_connector *c = conn_of(d);
	struct dc_sink *sink = c ? c->link->local_sink : NULL;
	struct dc_stream_state *s;
	struct dc_crtc_timing *t;
	const struct dcx_timing *m = &d->t;
	const struct dc_edid_caps *ec;

	if (!sink) dcx_die("%s: no sink on PHY %c (detection failed)", d->name, 'A' + d->phy);
	c->sink = sink;
	s = dc_create_stream_for_sink(sink);
	if (!s) dcx_die("dc_create_stream_for_sink failed");
	s->dm_stream_context = c;
	t = &s->timing;
	/* fill_stream_properties_from_drm_display_mode */
	t->pixel_encoding = PIXEL_ENCODING_RGB;	/* Linux sends YCbCr 4:4:4 to HDMI sinks whose EDID offers it; these EDIDs do not */
	t->timing_3d_format = TIMING_3D_FORMAT_NONE;
	t->display_color_depth = d->bpc == 10 ? COLOR_DEPTH_101010 : d->bpc == 6 ? COLOR_DEPTH_666 : COLOR_DEPTH_888;
	t->scan_type = SCANNING_TYPE_NODATA;
	t->vic = m->vic;
	t->flags.HSYNC_POSITIVE_POLARITY = m->hpos;
	t->flags.VSYNC_POSITIVE_POLARITY = m->vpos;
	t->h_addressable = m->ha; t->h_total = m->ht; t->h_sync_width = m->hse - m->hss; t->h_front_porch = m->hss - m->ha;
	t->v_addressable = m->va; t->v_total = m->vt; t->v_sync_width = m->vse - m->vss; t->v_front_porch = m->vss - m->va;
	t->pix_clk_100hz = m->pclk_khz * 10;
	t->aspect_ratio = m->cea_16_9 ? ASPECT_RATIO_16_9 : ASPECT_RATIO_NO_DATA;
	if (s->signal == SIGNAL_TYPE_HDMI_TYPE_A) {	/* adjust_colour_depth_from_display_info */
		const uint32_t max = d->max_tmds_khz ? d->max_tmds_khz : 340000;
		if (t->display_color_depth == COLOR_DEPTH_101010 && m->pclk_khz * 30ull / 24 > max)
			t->display_color_depth = COLOR_DEPTH_888;
	}
	s->output_color_space = COLOR_SPACE_SRGB;
	s->content_type = 0;
	/* update_stream_scaling_settings: full screen */
	s->src.width = s->dst.width = m->ha;
	s->src.height = s->dst.height = m->va;
	/* DSC: update_dsc_caps, apply_dsc_policy_for_stream */
	if (sink->sink_signal == SIGNAL_TYPE_DISPLAY_PORT) {
		struct dsc_dec_dpcd_caps dcaps = {0};
		if (dc_dsc_parse_dsc_dpcd(dc, c->link->dpcd_caps.dsc_caps.dsc_basic_caps.raw, c->link->dpcd_caps.dsc_caps.dsc_branch_decoder_caps.raw, &dcaps) && dcaps.is_dsc_supported) {
			struct dc_dsc_config_options o = {0};
			dc_dsc_get_default_config_option(dc, &o);
			dc_dsc_policy_set_enable_dsc_when_not_needed(false);
			if (dc_dsc_compute_config(dc->res_pool->dscs[0], &dcaps, &o, dc_link_bandwidth_kbps(c->link, dc_link_get_link_cap(c->link)), t,
						  dc_link_get_highest_encoding_format(c->link), &t->dsc_cfg))
				t->flags.DSC = 1;
		}
	}
	/* fill_audio_info */
	ec = &sink->edid_caps;
	s->audio_info.manufacture_id = ec->manufacturer_id;
	s->audio_info.product_id = ec->product_id;
	snprintf((char *)s->audio_info.display_name, AUDIO_INFO_DISPLAY_NAME_SIZE_IN_CHARS, "%s", (const char *)ec->display_name);
	s->audio_info.mode_count = ec->audio_mode_count;
	for (unsigned i = 0; i < ec->audio_mode_count; i++) {
		s->audio_info.modes[i].format_code = (enum audio_format_code)ec->audio_modes[i].format_code;
		s->audio_info.modes[i].channel_count = ec->audio_modes[i].channel_count;
		s->audio_info.modes[i].sample_rates.all = ec->audio_modes[i].sample_rate;
		s->audio_info.modes[i].sample_size = ec->audio_modes[i].sample_size;
	}
	s->audio_info.flags.all = ec->speaker_flags;
	/* update_stream_signal */
	s->signal = sink->sink_signal == SIGNAL_TYPE_NONE ? s->link->connector_signal : sink->sink_signal;
	if (dc_is_dvi_signal(s->signal))
		s->signal = m->pclk_khz * 10 > TMDS_MAX_PIXEL_CLOCK * 10 && sink->sink_signal != SIGNAL_TYPE_DVI_SINGLE_LINK ? SIGNAL_TYPE_DVI_DUAL_LINK : SIGNAL_TYPE_DVI_SINGLE_LINK;
	if (s->signal == SIGNAL_TYPE_HDMI_TYPE_A)
		mod_build_hf_vsif_infopacket(s, &s->vsp_infopacket);
	else if (s->signal == SIGNAL_TYPE_DISPLAY_PORT) {
		s->use_vsc_sdp_for_colorimetry = c->link->dpcd_caps.dprx_feature.bits.VSC_SDP_COLORIMETRY_SUPPORTED;
		mod_build_vsc_infopacket(s, &s->vsc_infopacket, s->output_color_space, TRANSFER_FUNC_UNKNOWN);
	}
	/* amdgpu_dm_update_crtc_color_mgmt with no LUT and no CTM */
	s->out_transfer_func->type = TF_TYPE_BYPASS;
	s->out_transfer_func->tf = TRANSFER_FUNCTION_LINEAR;
	/* get_freesync_config_for_crtc */
	if (d->vrr_capable)
		s->ignore_msa_timing_param = true;
	s->abm_level = 255;	/* ABM_LEVEL_IMMEDIATE_DISABLE? set below as amdgpu_dm does: 0 for external displays */
	s->abm_level = 0;
	return s;
}
struct dc_plane_state *dcx_make_plane(struct dc *dc, const struct dcx_display *d)
{
	struct dc_plane_state *p = dc_create_plane_state(dc);

	p->address.type = PLN_ADDR_TYPE_GRAPHICS;
	p->address.grph.addr.low_part = lower_32_bits(d->s.mc_addr);
	p->address.grph.addr.high_part = upper_32_bits(d->s.mc_addr);
	p->src_rect.x = d->s.x; p->src_rect.y = d->s.y;
	p->src_rect.width = d->s.w; p->src_rect.height = d->s.h;
	p->dst_rect.width = d->s.w; p->dst_rect.height = d->s.h;	/* no scaling: a smaller surface stands in the top left corner */
	p->clip_rect = p->dst_rect;
	p->format = d->s.a2r10g10b10 ? SURFACE_PIXEL_FORMAT_GRPH_ARGB2101010 : SURFACE_PIXEL_FORMAT_GRPH_ARGB8888;
	p->color_space = COLOR_SPACE_SRGB;
	p->plane_size.surface_size.width = d->s.fb_w ? d->s.fb_w : d->s.w;
	p->plane_size.surface_size.height = d->s.fb_h ? d->s.fb_h : d->s.h;
	p->plane_size.surface_pitch = d->s.pitch_bytes / 4;
	p->rotation = ROTATION_ANGLE_0;
	p->tiling_info.gfx9.swizzle = d->s.swizzle;
	/* amdgpu_dm_plane_fill_gfx9_tiling_info_from_device: GB_ADDR_CONFIG of Navi 31 (navi31: 32 pipes, 256 B interleave, 6 SE ...) */
	p->tiling_info.gfx9.num_pipes = 32;
	p->tiling_info.gfx9.num_banks = 1;
	p->tiling_info.gfx9.pipe_interleave = 256;
	p->tiling_info.gfx9.num_shader_engines = 8;
	p->tiling_info.gfx9.max_compressed_frags = 1;
	p->tiling_info.gfx9.num_rb_per_se = 4;
	p->tiling_info.gfx9.num_pkrs = 32;
	p->tiling_info.gfx9.shaderEnable = 1;
	p->visible = true;
	p->per_pixel_alpha = false;
	p->pre_multiplied_alpha = true;
	p->global_alpha = false;
	p->global_alpha_value = 0xff;
	p->flip_int_enabled = true;
	p->in_transfer_func->type = TF_TYPE_BYPASS;
	p->in_transfer_func->tf = TRANSFER_FUNCTION_LINEAR;
	p->update_flags.bits.full_update = 1;
	return p;
}

/* atomic check: a state with streams and planes, bandwidth validated */
enum dc_status dcx_check(struct dc *dc, struct dc_stream_state *const *streams, struct dc_plane_state *const *planes, unsigned ndisp, unsigned mask)
{
	struct dc_state *st = dc_state_create(dc);
	enum dc_status r = DC_OK;

	for (unsigned i = 0; i < ndisp && r == DC_OK; i++)
		if (mask >> i & 1)
			r = dc_state_add_stream(dc, st, streams[i]);
	for (unsigned i = 0; i < ndisp && r == DC_OK; i++)
		if ((mask >> i & 1) && planes[i] && !dc_state_add_plane(dc, streams[i], planes[i], st))
			r = DC_FAIL_ATTACH_SURFACES;
	if (r == DC_OK)
		r = dc_validate_global_state(dc, st, false);
	dc_state_release(st);
	return r;
}


/* ---- amdgpu_dm_init, amdgpu_dm_initialize_drm_device: Display Core up, every connector looked at ------------------------------------- */
static uint32_t f_cgs_rd(struct cgs_device *d, unsigned o) { return dm_read_reg_func(NULL, o, "cgs"); }
static void f_cgs_wr(struct cgs_device *d, unsigned o, uint32_t v) { dm_write_reg_func(NULL, o, v, "cgs"); }
static uint32_t f_cgs_rdi(struct cgs_device *d, enum cgs_ind_reg s, unsigned i) { return 0; }
static void f_cgs_wri(struct cgs_device *d, enum cgs_ind_reg s, unsigned i, uint32_t v) {}

struct dc *dcx_start(const uint8_t *bios, size_t bios_size, const uint8_t *fw, size_t fw_size, void (*tweak)(struct dc *dc))
{
	static uint32_t dcn_off[6] = {0x12, 0xC0, 0x34C0, 0x9000, 0x02403C00, 0};
	static uint32_t nbio_off[6] = {0x0, 0x14, 0xD20, 0x10400, 0x0241B000, 0x04040000};
	static const struct cgs_ops ops = {.read_register = f_cgs_rd, .write_register = f_cgs_wr, .read_ind_register = f_cgs_rdi, .write_ind_register = f_cgs_wri};
	static struct cgs_device cgs = {.ops = &ops};
	static struct amdgpu_device adev;
	static struct atom_context atom;
	struct dc_init_data id = {0};
	struct dc *dc;

	atom.bios = (void *)(uintptr_t)bios;
	atom.cmd_table = *(uint16_t *)((uint8_t *)atom.bios + *(uint16_t *)((uint8_t *)atom.bios + 0x48) + ATOM_ROM_CMD_PTR);
	atom.data_table = *(uint16_t *)((uint8_t *)atom.bios + *(uint16_t *)((uint8_t *)atom.bios + 0x48) + ATOM_ROM_DATA_PTR);
	adev.mode_info.atom_context = &atom;

	/* amdgpu_dm_init */
	dcx_phase("dc_create");
	dcx_dmub_sw_init(bios_size, fw, fw_size);
	if (dcx_on_dmub)
		dcx_on_dmub(dcx_dmub);
	id.asic_id.chip_family = AMDGPU_FAMILY_GC_11_0_0;
	id.asic_id.pci_revision_id = dcx_opt.pci_rev;
	id.asic_id.hw_internal_rev = GC_11_0_0_A0;	/* soc21.c: rev_id + 1 */
	id.asic_id.chip_id = 0x744c;
	id.asic_id.vram_width = dcx_opt.vram_channels * 16;
	id.asic_id.atombios_base_address = atom.bios;
	id.driver = &adev;
	id.cgs_device = &cgs;
	id.dce_environment = DCE_ENV_PRODUCTION_DRV;
	id.flags.multi_mon_pp_mclk_switch = true;	/* amdgpu_dc_feature_mask = 2 */
	id.flags.enable_mipi_converter_optimization = true;
	id.flags.disable_ips_in_vpb = 1;
	id.num_virtual_links = 1;
	id.dcn_reg_offsets = dcn_off;
	id.nbio_reg_offsets = nbio_off;
	id.clk_reg_offsets = nbio_off;
	dc = dc_create(&id);
	if (!dc) dcx_die("dc_create failed");
	dcx_dc = dc;
	dc->debug.ignore_cable_id = true;
	if (tweak)
		tweak(dc);
	dcx_phase("dmub_hw_init");
	dcx_dmub_hw_init(dc, fw ? bios : NULL);
	dcx_phase("dc_hardware_init");
	dc_hardware_init(dc);
	dcx_freesync = mod_freesync_create(dc);
	if (dc_is_dmub_outbox_supported(dc))
		dc_enable_dmub_outbox(dc);

	/* amdgpu_dm_initialize_drm_device: detect every connector */
	for (unsigned i = 0; i < dc->link_count; i++) {
		struct dc_link *link = dc_get_link_at_index(dc, i);
		enum dc_connection_type type = dc_connection_none;

		if (link->connector_signal == SIGNAL_TYPE_VIRTUAL)
			continue;
		dcx_conns[i].link = link;
		dcx_conns[i].index = i;
		link->priv = &dcx_conns[i];
		dcx_phase("detect link %u PHY %c", i, 'A' + link->link_enc->transmitter);
		if (!dc_link_detect_connection_type(link, &type))
			dcx_die("dc_link_detect_connection_type failed");
		if (!dc_link_detect(link, DETECT_REASON_BOOT) && type != dc_connection_none)
			fprintf(stderr, "link %u: dc_link_detect failed\n", i);
	}
	return dc;
}

/* amdgpu_dm_atomic_commit_tail: from the monitors in `on` to those in `mask` */
void dcx_commit(struct dc *dc, unsigned ndisp, unsigned on, unsigned mask, bool next_flip)
{
	struct dc_stream_state *list[DCX_MAX_DISP];
	unsigned n = 0;
	enum dc_status r;

	/* streams that stay come first, in their old order, as dc_state->streams keeps them */
	for (unsigned i = 0; i < ndisp; i++)
		if (mask & on & (1u << i))
			list[n++] = dcx_streams[i];
	for (unsigned i = 0; i < ndisp; i++)
		if (mask & ~on & (1u << i))
			list[n++] = dcx_streams[i];
	dcx_phase("dc_commit_streams, displays 0x%x -> 0x%x", on, mask);
	r = dc_commit_streams(dc, list, n);
	if (r != DC_OK) dcx_die("dc_commit_streams: %s", dc_status_to_str(r));
	for (unsigned i = 0; i < ndisp; i++) {
		struct dc_surface_update *su;
		struct dc_scaling_info si = {0};
		struct dc_stream_update stu = {0};
		if (!(mask & ~on & (1u << i)))
			continue;
		dcx_phase("dc_update_planes_and_stream %u", i);
		su = kzalloc(sizeof(*su) * MAX_SURFACES, GFP_KERNEL);
		si.src_rect = dcx_planes[i]->src_rect; si.dst_rect = dcx_planes[i]->dst_rect; si.clip_rect = dcx_planes[i]->clip_rect;
		su[0].surface = dcx_planes[i];
		su[0].scaling_info = &si;
		stu.stream = dcx_streams[i];
		stu.src = dcx_streams[i]->src;
		stu.dst = dcx_streams[i]->dst;
		if (!dc_update_planes_and_stream(dc, su, 1, dcx_streams[i], &stu)) dcx_die("dc_update_planes_and_stream failed");
		kfree(su);
		dcx_time_advance(20000000);
	}
	if (next_flip) {	/* Display Core lowers clocks and watermarks then */
		dcx_phase("next page flip, dc_post_update_surfaces_to_stream");
		dcx_time_advance(20000000);
		dc_post_update_surfaces_to_stream(dc);
	}
}
