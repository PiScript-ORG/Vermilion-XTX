/* SPDX-License-Identifier: MIT */
/* sim_glue.c: the C side of card_sim.cpp: the simulated card and its monitors (dcx_fake.c, dcx_sink.c), the files it stands on */
#include "../dcx_core.h"
#include "../dcx_case.h"

static const struct dcx_backend *fake;
void sim_start(const char *kase, const char *snapshot)
{
	dcx_opt = (struct dcx_opts){.vram_channels = 24, .vram_bytes = 24ull << 30, .fb_mc_base = 0x8000000000ull, .pci_rev = 0xc8};
	dcx_case_load(kase);
	dcx_fake_init(&dcx_opt);
	fake = dcx_be;
	if (dcx_fake_load_snapshot(snapshot) < 0) dcx_die("cannot read %s", snapshot);
	dcx_sink_attach(disp, ndisp);
}
uint32_t sim_read(uint32_t reg) { return fake->read(reg); }
void sim_write(uint32_t reg, uint32_t value) { fake->write(reg, value); }
int sim_wait_hint(uint32_t reg, uint32_t mask, uint32_t want) { return fake->wait_hint(reg, mask, want); }
void sim_queue(uint8_t *(*where)(void)) { dcx_fake_queue = where; }
void sim_end(void)
{
	const char *d = getenv("SIM_DUMP");

	if (d) dcx_fake_dump(d);
	dcx_warn_report(stdout);
}
/* files good enough for phxdisplay: a video BIOS and a firmware image (its content never runs) */
int sim_files(const char *vbios, const char *fw)
{
	struct dcx_opts o = {.vram_channels = 24};
	uint32_t w[64 + (0x20000 + 512) / 4] = {0};
	size_t n;
	const uint8_t *b = dcx_vbios_build(&o, &n);
	FILE *f = fopen(vbios, "wb"), *g = fopen(fw, "wb");

	w[0] = sizeof(w); w[4] = 0x07003600; w[6] = 256; w[8] = 0x20000 + 512;
	return !f || !g || fwrite(b, 1, n, f) != n || fwrite(w, 1, sizeof(w), g) != sizeof(w) || fclose(f) || fclose(g);
}
