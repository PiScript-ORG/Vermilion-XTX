/* SPDX-License-Identifier: MIT */
/*
 * dcx.h: the harness around AMD's Display Core (Linux 6.8) in user space.
 *
 *   dcx_env.c    virtual clock, messages, counted ASSERTs
 *   dcx_regs.c   the register access functions DC calls (dm_read_reg_func ...), the ordered log, register names
 *   dcx_fake.c   back end 1: a fake card (register file plus the status bits, engines and firmware DC talks to)
 *   dcx_sink.c   the monitors behind the fake card: EDID, DPCD, link training, SCDC
 *   dcx_vbios.c  a synthetic ATOM image with the tables AMD's bios_parser2.c reads
 *   dcx_dm.c     the display manager functions DC expects from the OS side (amdgpu_dm_helpers.c / _services.c)
 *   dcx_main.c   reads the cases, runs amdgpu_dm's start-up and commit order, writes the logs
 */
#ifndef DCX_H
#define DCX_H
#include "dcx_kernel.h"
#include <stdio.h>

#define DCX_MAX_DISP 4
#define DCX_NPHY 5
#define DCX_BAR5_DWORDS 0x40000u

struct dc;
struct dc_context;
struct dmub_srv;

/* ---- cases ------------------------------------------------------------------------------------------------------ */
enum dcx_signal { DCX_HDMI, DCX_DVI, DCX_DP };
struct dcx_timing {
	uint32_t pclk_khz;
	uint32_t ha, hss, hse, ht;	/* active, sync start, sync end, total */
	uint32_t va, vss, vse, vt;
	bool hpos, vpos;		/* sync polarity positive */
	uint32_t vic;			/* CEA-861 video code, 0 = none; UINT32_MAX = look it up (as drm_match_cea_mode) */
	bool cea_16_9;
};
struct dcx_surface {
	uint64_t mc_addr;		/* GPU (MC) address: what goes into PRIMARY_SURFACE_ADDRESS */
	uint32_t pitch_bytes, w, h;	/* w, h: the part this display shows */
	uint32_t x, y;			/* where that part starts in the framebuffer */
	uint32_t fb_w, fb_h;		/* the whole framebuffer; 0 = w, h */
	bool a2r10g10b10;
	uint32_t swizzle;		/* enum swizzle_mode_values; 0 = linear */
	bool present;
};
struct dcx_display {
	char name[32];
	int phy;			/* 0-4 = PHY A-E */
	enum dcx_signal sig;
	bool passive;			/* DVI or HDMI through a passive adapter on a DisplayPort connector */
	uint32_t dp_rate, dp_lanes;	/* sink's maximum: link rate code (6, 10, 20, 30) and lanes */
	uint8_t dpcd_rev;
	uint8_t train_vs, train_pe;	/* the drive level the sink asks for */
	uint32_t bpc;			/* what the sink can do (EDID) */
	bool audio, vsc_sdp, no_tps3;
	uint32_t max_tmds_khz;
	bool scdc;
	bool vrr_capable;
	uint32_t vrr_min_hz, vrr_max_hz;
	struct dcx_timing t;
	struct dcx_surface s;
};
struct dcx_opts {
	uint32_t vram_channels;		/* 20 = RX 7900 XT, 24 = RX 7900 XTX */
	uint64_t vram_bytes;
	uint64_t fb_mc_base;
	uint32_t pci_rev;
	int cable_det;
	bool log_reads, log_debug, quiet;
	bool skip_detect;		/* no dc_link_detect: sinks made from the case directly (needs no AUX/I2C traffic) */
	bool one_by_one;		/* commit the displays one after the other, not all in one dc_commit_streams */
	bool no_optimize;		/* leave out the later page flip that lets DC lower clocks and watermarks */
	const char *snapshot, *dump_after;
	const char *dmcub_fw;
};

/* ---- log --------------------------------------------------------------------------------------------------------- */
extern FILE *dcx_logf;
extern struct dcx_opts dcx_opt;
void dcx_phase(const char *fmt, ...) __attribute__((__format__(printf, 1, 2)));
void dcx_ev(char kind, const char *fmt, ...) __attribute__((__format__(printf, 2, 3)));
const char *dcx_regname(uint32_t dword);
unsigned dcx_warn_total(void);
void dcx_warn_report(FILE *f);
void dcx_time_advance(uint64_t ns);

/* ---- register back end -------------------------------------------------------------------------------------------- */
struct dcx_backend {
	const char *name;
	uint32_t (*read)(uint32_t dword);
	void (*write)(uint32_t dword, uint32_t value);
	uint32_t (*peek)(uint32_t dword);	/* read without side effects, for the log; may be the same as read */
	/* DC is about to poll dword until (value & mask) == want. Returns 0 = nothing to do, 1 = the condition had to be forced */
	int (*wait_hint)(uint32_t dword, uint32_t mask, uint32_t want);
};
extern const struct dcx_backend *dcx_be;
extern const struct dcx_backend dcx_fake_backend;

/* fake card */
void dcx_fake_init(const struct dcx_opts *o);
extern uint8_t *(*dcx_fake_queue)(void);
void dcx_fake_set_reg(uint32_t dword, uint32_t v);
uint32_t dcx_fake_get_reg(uint32_t dword);
int dcx_fake_load_snapshot(const char *path);
void dcx_fake_dump(const char *path);
void *dcx_vram_alloc(size_t size, uint64_t *mc);	/* memory the GPU could reach; mc = its GPU address */
void *dcx_vram_ptr(uint64_t mc);
extern void (*dcx_on_dmub)(struct dmub_srv *srv);	/* the simulated card wants to know it */
extern void *(*dcx_alloc)(size_t size, uint64_t *mc);	/* who hands that memory out */
extern bool dcx_real_time;		/* a real card: delays take their time */

/* monitors (dcx_sink.c) */
struct dcx_conn { uint8_t phy, is_dp, hpd, ddc; uint16_t connector_id, encoder_id, device_tag; const char *name; };
extern const struct dcx_conn dcx_board[];		/* the board's connectors, phxddc::boardConnectors() */
extern const unsigned dcx_board_n;
void dcx_sink_attach(struct dcx_display *d, unsigned n);
struct dcx_display *dcx_sink_on_ddc(unsigned line);
struct dcx_display *dcx_sink_on_hpd(unsigned hpd);
/* one AUX transaction: cmd = request nibble (native 8/9, I2C 0/1/4/5); returns the reply nibble, *rn data bytes, -1 = no answer */
int dcx_sink_aux(unsigned line, uint8_t cmd, uint32_t addr, const uint8_t *w, unsigned len, uint8_t *r, unsigned *rn);
/* one I2C transaction to a 7-bit address; false = NACK */
bool dcx_sink_i2c(unsigned line, uint8_t addr7, bool read, uint8_t *buf, unsigned len);
unsigned dcx_edid_build(const struct dcx_display *d, uint8_t *e);

/* video BIOS */
uint8_t *dcx_vbios_build(const struct dcx_opts *o, size_t *size);

/* the OS side */
struct dcx_connector {		/* what link->priv points to, amdgpu_dm_connector's role */
	struct dc_link *link;
	struct dc_sink *sink;
	struct dcx_display *disp;
	int index;
};
/* the simulated monitor on a PHY: gone / back / its DisplayPort link lost / another one of the same kind / one that can only show 720p */
enum dcx_event { DCX_GONE, DCX_BACK, DCX_LOSS, DCX_TWIN, DCX_SMALL, DCX_DEAF, DCX_MUTE };
void dcx_sink_tmds(int phy, bool on);
bool dcx_sink_event(int phy, enum dcx_event e);
int dcx_sink_happy(unsigned i, char *name);	/* 1: monitor i is plugged in and has a signal, 0: has none, -1: is not there / no such monitor (*name 0) */
int dcx_dm_edid_parse(const uint8_t *raw, unsigned len, void *caps);

#endif
