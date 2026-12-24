/* SPDX-License-Identifier: MIT */
/*
 * dcx_dm.c: what Display Core expects from the display manager and the OS. In Linux these functions are in
 * amdgpu_dm/amdgpu_dm_helpers.c, amdgpu_dm_services.c, amdgpu_dm_pp_smu.c and dc_fpu.c (MIT, AMD); they are written again
 * here without DRM. The AUX and I2C paths keep Linux's transaction order (a probe read of DPCD 0 before every read, 32 tries,
 * 16 bytes per I2C over AUX transaction, address-only transactions around it: drm_dp_helper.c) and end in DC's own engine
 * code (dc_link_aux_transfer_raw, dc_submit_i2c), so every AUX and I2C register access is AMD's.
 */
#include "dcx.h"
#include "dm_services.h"
#include "dc.h"
#include "dm_helpers.h"
#include "dc_dmub_srv.h"
#include "core_types.h"
#include "link.h"
#include "link_hwss.h"
#include "amdgpu.h"
#include "atom.h"
#include "atomfirmware.h"
#include <drm/display/drm_dp.h>

/* ---- FPU guards: nothing to do in user space ----------------------------------------------------------------------------- */
static int fpu_depth;
void dc_assert_fp_enabled(void) { WARN_ON(fpu_depth <= 0); }
void dc_fpu_begin(const char *function_name, const int line) { fpu_depth++; }
void dc_fpu_end(const char *function_name, const int line) { fpu_depth--; }

/* ---- DMUB ------------------------------------------------------------------------------------------------------------------- */
bool dm_execute_dmub_cmd(const struct dc_context *ctx, union dmub_rb_cmd *cmd, enum dm_dmub_wait_type wait_type)
{
	return dc_dmub_srv_cmd_run(ctx->dmub_srv, cmd, wait_type);
}
bool dm_execute_dmub_cmd_list(const struct dc_context *ctx, unsigned int count, union dmub_rb_cmd *cmd, enum dm_dmub_wait_type wait_type)
{
	return dc_dmub_srv_cmd_run_list(ctx->dmub_srv, count, cmd, wait_type);
}
int dm_helper_dmub_aux_transfer_sync(struct dc_context *ctx, const struct dc_link *link, struct aux_payload *payload,
				     enum aux_return_code_type *operation_result)
{
	*operation_result = AUX_RET_ERROR_UNKNOWN;	/* only for DPIA (USB4), not on this chip */
	return -1;
}
int dm_helpers_dmub_set_config_sync(struct dc_context *ctx, const struct dc_link *link, struct set_config_cmd_payload *payload,
				    enum set_config_status *operation_result) { return -1; }
bool dm_helpers_dmub_outbox_interrupt_control(struct dc_context *ctx, bool enable)
{
	return dc_interrupt_set(ctx->dc, DC_IRQ_SOURCE_DMCUB_OUTBOX, enable);
}

/* ---- memory the GPU reads (the watermark table for the power controller) --------------------------------------------------- */
void *dm_helpers_allocate_gpu_mem(struct dc_context *ctx, enum dc_gpu_mem_alloc_type type, size_t size, long long *addr)
{
	uint64_t mc = 0;
	void *p = dcx_vram_alloc(size, &mc);

	*addr = (long long)mc;
	return p;
}
void dm_helpers_free_gpu_mem(struct dc_context *ctx, enum dc_gpu_mem_alloc_type type, void *pvMem) {}

/* ---- AUX ------------------------------------------------------------------------------------------------------------------------ */
static int aux_xfer(const struct dc_link *link, uint8_t request, uint32_t address, uint8_t *buf, uint32_t size, uint8_t *reply)
{	/* amdgpu_dm_mst_types.c dm_dp_aux_transfer */
	struct aux_payload p = {0};
	enum aux_return_code_type rc = AUX_RET_ERROR_UNKNOWN;
	int r;

	p.address = address;
	p.data = buf;
	p.length = size;
	p.reply = reply;
	p.i2c_over_aux = (request & DP_AUX_NATIVE_WRITE) == 0;
	p.write = (request & DP_AUX_I2C_READ) == 0;
	p.mot = (request & DP_AUX_I2C_MOT) != 0;
	p.write_status_update = (request & DP_AUX_I2C_WRITE_STATUS_UPDATE) != 0;
	r = dc_link_aux_transfer_raw(link->ddc, &p, &rc);
	if (p.write && r >= 0)
		r = (int)size;
	if (r < 0)
		switch (rc) {
		case AUX_RET_SUCCESS: break;
		case AUX_RET_ERROR_INVALID_REPLY: case AUX_RET_ERROR_ENGINE_ACQUIRE: r = -EBUSY; break;
		case AUX_RET_ERROR_TIMEOUT: r = -ETIMEDOUT; break;
		default: r = -EIO; break;
		}
	return r;
}
static int dpcd_access(const struct dc_link *link, uint8_t request, uint32_t offset, uint8_t *buf, uint32_t size)
{	/* drm_dp_dpcd_access */
	int err = 0, ret = 0;
	uint8_t reply;

	for (int retry = 0; retry < 32; retry++) {
		if (ret != 0 && ret != -ETIMEDOUT)
			usleep_range(500, 600);
		reply = 0;
		ret = aux_xfer(link, request, offset, buf, size, &reply);
		if (ret >= 0) {
			if ((reply & DP_AUX_NATIVE_REPLY_MASK) == DP_AUX_NATIVE_REPLY_ACK) {
				if (ret == (int)size)
					return ret;
				ret = -EPROTO;
			} else
				ret = -EIO;
		}
		if (!err)
			err = ret;
	}
	return err;
}
bool dm_helpers_dp_read_dpcd(struct dc_context *ctx, const struct dc_link *link, uint32_t address, uint8_t *data, uint32_t size)
{
	uint8_t probe;

	if (!link->priv || dpcd_access(link, DP_AUX_NATIVE_READ, DP_DPCD_REV, &probe, 1) < 0)
		return false;
	return dpcd_access(link, DP_AUX_NATIVE_READ, address, data, size) == (int)size;
}
bool dm_helpers_dp_write_dpcd(struct dc_context *ctx, const struct dc_link *link, uint32_t address, const uint8_t *data, uint32_t size)
{
	return link->priv && dpcd_access(link, DP_AUX_NATIVE_WRITE, address, (uint8_t *)(uintptr_t)data, size) > 0;
}

struct msg { uint8_t addr; bool rd; uint8_t *buf; uint32_t len; };
static int i2c_aux_one(const struct dc_link *link, uint8_t request, uint8_t addr, uint8_t *buf, uint32_t size)
{	/* drm_dp_i2c_do_msg */
	uint8_t reply;
	int r;

	for (int retry = 0; retry < 7; retry++) {
		reply = 0;
		r = aux_xfer(link, request, addr, buf, size, &reply);
		if (r == -EBUSY)
			continue;
		if (r < 0)
			return r;
		if ((reply & DP_AUX_NATIVE_REPLY_MASK) == DP_AUX_NATIVE_REPLY_NACK || (reply & DP_AUX_I2C_REPLY_MASK) == DP_AUX_I2C_REPLY_NACK)
			return -EREMOTEIO;
		if (reply) {
			usleep_range(500, 600);
			continue;
		}
		return r;
	}
	return -EREMOTEIO;
}
/* A monitor's EDID sits in a memory chip that some monitors leave writable. Nothing here ever writes one: an EDID address gets
 * the one byte that says where to read from, and only addresses Display Core has a use for on this chip are spoken to. */
static bool i2c_harmless(const struct msg *m, int num)
{
	for (int i = 0; i < num; i++)
		switch (m[i].addr) {
		case 0x50: case 0x30: case 0x40: case 0x3a:	/* EDID, its block pointer, DisplayPort adapter type, HDCP version */
			if (!m[i].rd && m[i].len > 1)
				return false;
			break;
		case 0x54:					/* HDMI 2.0 status and control */
			break;
		default:
			return false;
		}
	return true;
}
static bool i2c_over_aux(const struct dc_link *link, struct msg *m, int num)
{	/* drm_dp_i2c_xfer */
	int err = 0;
	uint8_t req = 0;

	if (!i2c_harmless(m, num))
		return false;
	for (int i = 0; i < num && err >= 0; i++) {
		req = (m[i].rd ? DP_AUX_I2C_READ : DP_AUX_I2C_WRITE) | DP_AUX_I2C_MOT;
		err = i2c_aux_one(link, req, m[i].addr, NULL, 0);
		for (uint32_t j = 0; j < m[i].len && err >= 0; j += 16)
			err = i2c_aux_one(link, req, m[i].addr, m[i].buf + j, min(16u, m[i].len - j));
	}
	i2c_aux_one(link, req & ~DP_AUX_I2C_MOT, m[0].addr, NULL, 0);
	return err >= 0;
}
static bool i2c_hw(const struct dc_link *link, struct msg *m, int num)
{	/* amdgpu_dm_i2c_xfer */
	struct i2c_payload p[4];
	struct i2c_command cmd = {.payloads = p, .number_of_payloads = num, .engine = I2C_COMMAND_ENGINE_DEFAULT, .speed = 100};

	if (!link->ddc->ddc_pin || !link->ddc->ddc_pin->hw_info.hw_supported || !i2c_harmless(m, num))
		return false;
	for (int i = 0; i < num; i++)
		p[i] = (struct i2c_payload){.write = !m[i].rd, .address = m[i].addr, .length = m[i].len, .data = m[i].buf};
	return dc_submit_i2c((struct dc *)(uintptr_t)link->dc, link->link_index, &cmd);
}
bool dm_helpers_submit_i2c(struct dc_context *ctx, const struct dc_link *link, struct i2c_command *cmd)
{
	struct msg m[4];

	if (!link->priv || cmd->number_of_payloads > 4)
		return false;
	for (int i = 0; i < cmd->number_of_payloads; i++)
		m[i] = (struct msg){cmd->payloads[i].address, !cmd->payloads[i].write, cmd->payloads[i].data, cmd->payloads[i].length};
	return i2c_hw(link, m, cmd->number_of_payloads);
}
bool dm_helpers_is_dp_sink_present(struct dc_link *link) { return dc_link_is_dp_sink_present(link); }

/* ---- EDID: drm_get_edid / drm_do_probe_ddc_edid, then the fields DC wants ------------------------------------------------------- */
int dcx_dm_edid_parse(const uint8_t *e, unsigned len, void *caps)
{
	struct dc_edid_caps *c = caps;
	bool hdmi = false;

	c->manufacturer_id = e[8] | e[9] << 8;
	c->product_id = e[10] | e[11] << 8;
	c->serial_number = e[12] | e[13] << 8 | e[14] << 16 | (uint32_t)e[15] << 24;
	c->manufacture_week = e[16];
	c->manufacture_year = e[17];
	for (int d = 54; d < 126; d += 18)
		if (!e[d] && !e[d + 1] && e[d + 3] == 0xfc)
			for (int i = 0; i < 13; i++) {
				if (e[d + 5 + i] == 0x0a)
					break;
				c->display_name[i] = e[d + 5 + i];
			}
	c->speaker_flags = 0;
	if (len >= 256 && e[128] == 2) {
		const uint8_t *x = e + 128;
		for (unsigned k = 4; k < x[2]; k += 1 + (x[k] & 0x1f)) {
			const unsigned tag = x[k] >> 5, n = x[k] & 0x1f;
			if (tag == 3 && n >= 5 && x[k + 1] == 3 && x[k + 2] == 0x0c && x[k + 3] == 0)
				hdmi = true;
			if (tag == 1)
				for (unsigned i = 0; i < n / 3 && c->audio_mode_count < DC_MAX_AUDIO_DESC_COUNT; i++) {
					struct dc_cea_audio_mode *a = &c->audio_modes[c->audio_mode_count++];
					a->format_code = x[k + 1 + 3 * i] >> 3 & 0xf;
					a->channel_count = (x[k + 1 + 3 * i] & 7) + 1;
					a->sample_rate = x[k + 2 + 3 * i];
					a->sample_size = x[k + 3 + 3 * i];
				}
			if (tag == 4)
				c->speaker_flags = x[k + 1];
		}
	}
	if (c->audio_mode_count && !c->speaker_flags)
		c->speaker_flags = 5;	/* DEFAULT_SPEAKER_LOCATION */
	c->edid_hdmi = hdmi;
	return 0;
}
enum dc_edid_status dm_helpers_parse_edid_caps(struct dc_link *link, const struct dc_edid *edid, struct dc_edid_caps *caps)
{
	uint8_t s = 0;

	if (!edid || !caps)
		return EDID_BAD_INPUT;
	for (unsigned i = 0; i < edid->length; i++)
		s += edid->raw_edid[i];
	dcx_dm_edid_parse(edid->raw_edid, edid->length, caps);
	return s ? EDID_BAD_CHECKSUM : EDID_OK;
}
enum dc_edid_status dm_helpers_read_local_edid(struct dc_context *ctx, struct dc_link *link, struct dc_sink *sink)
{
	uint8_t *e = sink->dc_edid.raw_edid;
	unsigned blocks = 1;

	for (unsigned b = 0; b < blocks; b++) {
		uint8_t start = (uint8_t)(b * 128), seg = (uint8_t)(b / 2);
		struct msg m[3] = {{0x30, false, &seg, 1}, {0x50, false, &start, 1}, {0x50, true, e + 128 * b, 128}};
		const int skip = seg ? 0 : 1;	/* drm_do_probe_ddc_edid: the pointer only from the third block on */
		bool ok = false;
		for (unsigned tries = 0; tries < 4 && !ok; tries++)
			ok = link->aux_mode ? i2c_over_aux(link, m + skip, 3 - skip) : i2c_hw(link, m + skip, 3 - skip);
		if (!ok) {
			if (!b)
				return EDID_NO_RESPONSE;
			blocks = b;	/* the blocks read so far say enough */
			break;
		}
		if (!b)
			blocks += min_t(unsigned, e[126], 3);
	}
	sink->dc_edid.length = 128 * blocks;
	if (link->aux_mode) {
		uint8_t req = 0;
		dm_helpers_dp_read_dpcd(ctx, link, DP_TEST_REQUEST, &req, 1);
	}
	return dm_helpers_parse_edid_caps(link, &sink->dc_edid, &sink->edid_caps);
}

/* ---- the rest: not needed for single stream transport on a desktop card, or a plain no ------------------------------------------- */
bool dm_helpers_dp_write_dsc_enable(struct dc_context *ctx, const struct dc_stream_state *stream, bool enable)
{
	const uint8_t v = enable;

	return dc_is_dp_signal(stream->signal) && dm_helpers_dp_write_dpcd(ctx, stream->link, DP_DSC_ENABLE, &v, 1);
}
void dm_helpers_mst_enable_stream_features(const struct dc_stream_state *stream)
{
	const struct dc_link *link = stream->link;
	uint8_t o, n;

	if (link->aux_access_disabled || !dm_helpers_dp_read_dpcd(link->ctx, link, DP_DOWNSPREAD_CTRL, &o, 1))
		return;
	n = (o & 0x7f) | (stream->ignore_msa_timing_param ? 0x80 : 0);
	if (n != o)
		dm_helpers_dp_write_dpcd(link->ctx, link, DP_DOWNSPREAD_CTRL, &n, 1);
}
void dm_helpers_dp_update_branch_info(struct dc_context *ctx, const struct dc_link *link) {}
bool dm_helpers_dp_mst_write_payload_allocation_table(struct dc_context *ctx, const struct dc_stream_state *stream,
	struct dc_dp_mst_stream_allocation_table *proposed_table, bool enable) { return false; }
void dm_helpers_dp_mst_poll_pending_down_reply(struct dc_context *ctx, const struct dc_link *link) {}
void dm_helpers_dp_mst_clear_payload_allocation_table(struct dc_context *ctx, const struct dc_link *link) {}
enum act_return_status dm_helpers_dp_mst_poll_for_allocation_change_trigger(struct dc_context *ctx, const struct dc_stream_state *stream) { return ACT_FAILED; }
void dm_helpers_dp_mst_send_payload_allocation(struct dc_context *ctx, const struct dc_stream_state *stream) {}
void dm_helpers_dp_mst_update_mst_mgr_for_deallocation(struct dc_context *ctx, const struct dc_stream_state *stream) {}
bool dm_helpers_dp_mst_start_top_mgr(struct dc_context *ctx, const struct dc_link *link, bool boot) { return false; }
bool dm_helpers_dp_mst_stop_top_mgr(struct dc_context *ctx, struct dc_link *link) { return false; }
void dm_helpers_dp_mst_update_branch_bandwidth(struct dc_context *ctx, struct dc_link *link) {}
bool dm_helpers_dp_handle_test_pattern_request(struct dc_context *ctx, const struct dc_link *link, union link_test_pattern p, union test_misc t) { return false; }
void dm_helpers_enable_periodic_detection(struct dc_context *ctx, bool enable) {}
void dm_helpers_init_panel_settings(struct dc_context *ctx, struct dc_panel_config *config, struct dc_sink *sink) {}
void dm_helpers_override_panel_settings(struct dc_context *ctx, struct dc_panel_config *config) {}
void dm_helpers_smu_timeout(struct dc_context *ctx, unsigned int msg_id, unsigned int param, unsigned int timeout_us)
{
	pr_err("DAL mailbox message 0x%x (0x%x) timed out\n", msg_id, param);
}
void dm_set_dcn_clocks(struct dc_context *ctx, struct dc_clocks *clks) {}

unsigned long long dm_get_elapse_time_in_ns(struct dc_context *ctx, unsigned long long now, unsigned long long last) { return now - last; }
void dm_perf_trace_timestamp(const char *func_name, unsigned int line, struct dc_context *ctx) {}
void dm_dtn_log_begin(struct dc_context *ctx, struct dc_log_buffer_ctx *log_ctx) {}
void dm_dtn_log_append_v(struct dc_context *ctx, struct dc_log_buffer_ctx *log_ctx, const char *msg, ...)
{	/* DC's own dump of its hardware state (dc->hwss.log_hw_state) */
	va_list ap;

	va_start(ap, msg);
	vfprintf(stdout, msg, ap);
	va_end(ap);
}
void dm_dtn_log_end(struct dc_context *ctx, struct dc_log_buffer_ctx *log_ctx) {}

/* DCN 3.2 talks to the power controller itself (DAL mailbox); these are for older chips */
bool dm_pp_get_clock_levels_by_type(const struct dc_context *ctx, enum dm_pp_clock_type t, struct dm_pp_clock_levels *l) { return false; }
bool dm_pp_get_clock_levels_by_type_with_latency(const struct dc_context *ctx, enum dm_pp_clock_type t, struct dm_pp_clock_levels_with_latency *l) { return false; }
bool dm_pp_get_clock_levels_by_type_with_voltage(const struct dc_context *ctx, enum dm_pp_clock_type t, struct dm_pp_clock_levels_with_voltage *l) { return false; }
bool dm_pp_notify_wm_clock_changes(const struct dc_context *ctx, struct dm_pp_wm_sets_with_clock_ranges *w) { return false; }
void dm_pp_get_funcs(struct dc_context *ctx, struct pp_smu_funcs *funcs) { memset(funcs, 0, sizeof(*funcs)); }
bool dm_pp_apply_display_requirements(const struct dc_context *ctx, const struct dm_pp_display_configuration *c) { return true; }
bool dm_pp_apply_power_level_change_request(const struct dc_context *ctx, struct dm_pp_power_level_change_request *r) { return false; }
bool dm_pp_apply_clock_for_voltage_request(const struct dc_context *ctx, struct dm_pp_clock_for_voltage_req *r) { return false; }
bool dm_pp_get_static_clocks(const struct dc_context *ctx, struct dm_pp_static_clock_info *i) { return false; }

/* ---- ATOM command tables: only their revisions exist in the synthetic image ----------------------------------------------------------- */
bool amdgpu_atom_parse_cmd_header(struct atom_context *ctx, int index, uint8_t *frev, uint8_t *crev)
{
	const uint8_t *bios = ctx->bios;
	const uint16_t off = *(const uint16_t *)(bios + ctx->cmd_table + 4 + 2 * index);

	if (!off)
		return false;
	if (frev) *frev = bios[off + 2];
	if (crev) *crev = bios[off + 3];
	return true;
}
int amdgpu_atom_execute_table(struct atom_context *ctx, int index, uint32_t *params)
{
	pr_err("ATOM command table %d was asked for: not available, everything must go through DMCUB\n", index);
	return -EINVAL;
}
