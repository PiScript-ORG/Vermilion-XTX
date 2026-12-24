/* SPDX-License-Identifier: MIT */
#ifndef DCX_CORE_H
#define DCX_CORE_H
#include "dcx.h"
#include "dm_services.h"
#include "dc.h"
#include "core_types.h"
#include "dc_dmub_srv.h"
#include "dc_state.h"
#include "dc_state_priv.h"
#include "dmub/dmub_srv.h"
#include "dal_asic_id.h"
#include "mod_info_packet.h"
#include "mod_freesync.h"
#include "amdgpu.h"
#include "atom.h"
#include "resource.h"
#include "clk_mgr.h"
#include "dcn32/dcn32_resource.h"
#include <drm/display/drm_dp.h>


#define DCX_CONNS (MAX_PIPES * 2)
struct dcx_dmcub_fw { const uint8_t *psp; uint32_t psp_size, bss_size, version; };	/* psp: what the security processor gets */
extern struct dc *dcx_dc;
extern struct dmub_srv *dcx_dmub;
extern struct dcx_connector dcx_conns[DCX_CONNS];
extern struct dc_stream_state *dcx_streams[DCX_MAX_DISP];
extern struct dc_plane_state *dcx_planes[DCX_MAX_DISP];
extern struct mod_freesync *dcx_freesync;
extern int dcx_die_code;	/* what dcx_die ends the program with */
void dcx_die(const char *fmt, ...) __attribute__((__noreturn__, __format__(printf, 1, 2)));
bool dcx_dmcub_parse(const uint8_t *fw, size_t size, struct dcx_dmcub_fw *f);
void dcx_dmub_sw_init(size_t vbios_size, const uint8_t *fw, size_t fw_size);
void dcx_dmub_hw_init(struct dc *dc, const uint8_t *vbios);
/* bios: the card's ATOM image; fw: the display processor's firmware file, NULL on the simulated card. dcx_conns is filled after it */
struct dc *dcx_start(const uint8_t *bios, size_t bios_size, const uint8_t *fw, size_t fw_size, void (*tweak)(struct dc *dc));
struct dc_stream_state *dcx_make_stream(struct dc *dc, struct dcx_display *d);
struct dc_plane_state *dcx_make_plane(struct dc *dc, const struct dcx_display *d);
/* atomic check: may the streams in mask be on together? */
enum dc_status dcx_check(struct dc *dc, struct dc_stream_state *const *streams, struct dc_plane_state *const *planes, unsigned ndisp, unsigned mask);
void dcx_commit(struct dc *dc, unsigned ndisp, unsigned on, unsigned mask, bool next_flip);
#endif
