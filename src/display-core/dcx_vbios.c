/* SPDX-License-Identifier: MIT */
/*
 * dcx_vbios.c: a synthetic ATOM image. It holds only the tables AMD's own parser (dc/bios/bios_parser2.c, command_table2.c)
 * reads for DCN 3.2, so all of AMD's BIOS code stays in use: display object table v1.5, GPIO pin table v2.1, firmware info
 * v3.4, display controller info v4.5, SMU info v4.0, VRAM info v3.0 and a command table that has only the revisions (the
 * commands themselves go to DMCUB as inbox commands, dc->debug.dmub_command_table). No byte comes from a card's BIOS.
 *
 * Where the values come from:
 *   connectors, HPD pins, DDC lines   the project's board table (dcx_sink.c dcx_board)
 *   dce_refclk 100 MHz                bios_parser2.c "100MHz expected"; dcn32_clk_mgr dfs_ref_freq_khz = 100000
 *   i2c_engine_refclk 50 MHz          bios_parser2.c "50MHz expected"
 *   no spread spectrum                a card's own values are not known here; see README "What is assumed"
 *   latencies 0                       0 = DC keeps its own numbers (dcn32_fpu.c dcn32_update_bw_bounding_box_fpu)
 *   VRAM channels                     option --channels: 20 (RX 7900 XT) or 24 (RX 7900 XTX), 16 bit each
 */
#include "dcx.h"
#include "atomfirmware.h"
#include "dcn/dcn_3_2_0_offset.h"
#include "dcn/dcn_3_2_0_sh_mask.h"

#define S2 0x34C0u

static uint8_t *img;
static uint32_t top;
static void *put(size_t n, uint32_t *off)
{
	top = ALIGN(top, 4);
	*off = top;
	top += n;
	return img + *off;
}
static void hdr(void *p, size_t n, uint8_t f, uint8_t c)
{
	struct atom_common_table_header *h = p;

	h->structuresize = (uint16_t)n;
	h->format_revision = f;
	h->content_revision = c;
}

uint8_t *dcx_vbios_build(const struct dcx_opts *o, size_t *size)
{
	uint32_t off, dataoff, cmdoff, objoff;
	struct atom_rom_header_v2_2 *rom;
	struct atom_master_data_table_v2_1 *md;
	struct atom_master_command_function_v2_1 { struct atom_common_table_header h; struct atom_master_list_of_command_functions_v2_1 l; } *mc;

	img = calloc(1, 0x10000);
	top = 0x100;
	img[0] = 0x55; img[1] = 0xAA; img[2] = 0x10000 / 512;	/* 64 KiB */
	memcpy(img + 0x30, " 761295520", 10);
	*(uint16_t *)(img + 0x18) = 0xC0;	/* the PCI data structure: AMD, Navi 31 */
	memcpy(img + 0xC0, "PCIR\x02\x10\x4c\x74", 8);

	rom = put(sizeof(*rom), &off);
	hdr(rom, sizeof(*rom), 2, 2);
	memcpy(rom->atom_bios_string, "ATOM", 4);
	*(uint16_t *)(img + 0x48) = (uint16_t)off;
	md = put(sizeof(*md), &dataoff);
	hdr(md, sizeof(*md), 2, 1);
	rom->masterdatatable_offset = (uint16_t)dataoff;
	mc = put(sizeof(*mc), &cmdoff);
	hdr(mc, sizeof(*mc), 2, 1);
	rom->masterhwfunction_offset = (uint16_t)cmdoff;

	/* firmware info */
	struct atom_firmware_info_v3_4 *fw = put(sizeof(*fw), &off);
	hdr(fw, sizeof(*fw), 3, 4);
	md->listOfdatatables.firmwareinfo = (uint16_t)off;
	fw->bootup_sclk_in10khz = 50000;
	fw->bootup_mclk_in10khz = 9600;
	fw->bios_scratch_reg_startaddr = 0x4c;

	/* display controller info */
	struct atom_display_controller_info_v4_5 *dce = put(sizeof(*dce), &off);
	hdr(dce, sizeof(*dce), 4, 5);
	md->listOfdatatables.dce_info = (uint16_t)off;
	dce->dce_refclk_10khz = 10000;
	dce->i2c_engine_refclk_10khz = 5000;
	dce->dpphy_refclk_10khz = 10000;
	dce->max_disp_pipe_num = 4;
	dce->max_ppll_num = 5;
	dce->max_disp_phy_num = 5;
	dce->max_aux_pairs = 5;
	dce->dcnip_min_ver = 2; dce->dcnip_max_ver = 3;

	/* SMU info: bios_parser2.c reads nothing out of v4.0, the revision selects the DCN 3.2 path */
	struct atom_smu_info_v4_0 *smu = put(sizeof(*smu), &off);
	hdr(smu, sizeof(*smu), 4, 0);
	md->listOfdatatables.smu_info = (uint16_t)off;

	/* VRAM info */
	struct atom_vram_info_header_v3_0 *vr = put(sizeof(*vr), &off);
	hdr(vr, sizeof(*vr), 3, 0);
	md->listOfdatatables.vram_info = (uint16_t)off;
	vr->channel_num = (uint8_t)o->vram_channels;
	vr->channel_width = 4;			/* 1 << 4 = 16 bit */
	vr->vram_module_num = 1;

	/* GPIO pins: HPD1-5 = ids 1-5 on DC_GPIO_HPD_A, DDC lines 1-5 = ids 0x90-0x94 on DC_GPIO_DDCn_A */
	struct { struct atom_common_table_header h; struct atom_gpio_pin_assignment p[10]; } *g = put(sizeof(*g), &off);
	static const uint8_t hpdbit[5] = {DC_GPIO_HPD_A__DC_GPIO_HPD1_A__SHIFT, DC_GPIO_HPD_A__DC_GPIO_HPD2_A__SHIFT,
		DC_GPIO_HPD_A__DC_GPIO_HPD3_A__SHIFT, DC_GPIO_HPD_A__DC_GPIO_HPD4_A__SHIFT, DC_GPIO_HPD_A__DC_GPIO_HPD5_A__SHIFT};
	static const uint32_t ddc[5] = {S2 + regDC_GPIO_DDC1_A, S2 + regDC_GPIO_DDC2_A, S2 + regDC_GPIO_DDC3_A, S2 + regDC_GPIO_DDC4_A, S2 + regDC_GPIO_DDC5_A};
	hdr(g, sizeof(*g), 2, 1);
	md->listOfdatatables.gpio_pin_lut = (uint16_t)off;
	for (int i = 0; i < 5; i++) {
		g->p[i] = (struct atom_gpio_pin_assignment){.data_a_reg_index = S2 + regDC_GPIO_HPD_A, .gpio_bitshift = hpdbit[i], .gpio_id = i + 1};
		g->p[5 + i] = (struct atom_gpio_pin_assignment){.data_a_reg_index = ddc[i], .gpio_bitshift = 0, .gpio_id = 0x90 + i};
	}

	/* display object table: one path per connector, each with its record list behind the table */
	struct display_object_info_table_v1_5 *ob = put(sizeof(*ob) + 64 * dcx_board_n, &objoff);
	hdr(ob, sizeof(*ob) + 64 * dcx_board_n, 1, 5);
	md->listOfdatatables.displayobjectinfo = (uint16_t)objoff;
	ob->number_of_path = (uint8_t)dcx_board_n;
	for (unsigned i = 0; i < dcx_board_n; i++) {
		const struct dcx_conn *c = &dcx_board[i];
		const uint32_t rec = sizeof(*ob) + 64 * i;
		uint8_t *r = (uint8_t *)ob + rec;
		struct atom_i2c_record *ir = (void *)r;
		struct atom_hpd_int_record *hr = (void *)(r + 4);
struct atom_connector_speed_record *sr = (void *)(r + 8);

		ob->supporteddevices |= c->device_tag;
		ob->display_path[i] = (struct atom_display_object_path_v3){.display_objid = c->connector_id, .disp_recordoffset = (uint16_t)rec,
			.encoderobjid = c->encoder_id, .device_tag = c->device_tag};
		ir->record_header.record_type = ATOM_I2C_RECORD_TYPE; ir->record_header.record_size = 4; ir->i2c_id = 0x90 + c->ddc;
		hr->record_header.record_type = ATOM_HPD_INT_RECORD_TYPE; hr->record_header.record_size = 4; hr->pin_id = c->hpd + 1;
		/* the connector's top speed: 13.5 Gbit/s per lane on DisplayPort (UHBR13.5, AMD's data sheet of the card), 12 on HDMI.
		 * bios_parser2.c bios_parser_get_connector_speed_cap_info turns it into HBR2 / HBR3 / UHBR / 6 Gbit/s flags */
		sr->record_header.record_type = ATOM_CONNECTOR_SPEED_UPTO; sr->record_header.record_size = sizeof(*sr);
		sr->connector_max_speed = c->is_dp ? 13500 : 12000;
		r[8 + sizeof(*sr)] = ATOM_RECORD_END_TYPE;
	}

	/* command tables: only headers. The content revisions are the ones command_table2.c has code for on this chip and that the
	 * commands in the project's traces have (TRANSMITTER_CONTROL v1.7 with a 60 byte payload, SET_PIXEL_CLOCK v1.7, stream
	 * setup v1.5) */
	static const struct { uint16_t idx; uint8_t f, c; } cmds[] = {
		{offsetof(struct atom_master_list_of_command_functions_v2_1, digxencodercontrol) / 2, 1, 5},
		{offsetof(struct atom_master_list_of_command_functions_v2_1, setpixelclock) / 2, 1, 7},
		{offsetof(struct atom_master_list_of_command_functions_v2_1, enabledisppowergating) / 2, 2, 1},
		{offsetof(struct atom_master_list_of_command_functions_v2_1, setcrtc_usingdtdtiming) / 2, 2, 3},
		{offsetof(struct atom_master_list_of_command_functions_v2_1, enablecrtc) / 2, 1, 1},
		{offsetof(struct atom_master_list_of_command_functions_v2_1, setdceclock) / 2, 2, 1},
		{offsetof(struct atom_master_list_of_command_functions_v2_1, dig1transmittercontrol) / 2, 1, 7},
	};
	for (unsigned i = 0; i < ARRAY_SIZE(cmds); i++) {
		struct atom_common_table_header *h = put(8, &off);
		hdr(h, 8, cmds[i].f, cmds[i].c);
		((uint16_t *)&mc->l)[cmds[i].idx] = (uint16_t)off;
	}
	for (uint32_t i = 0; i < 0xffff; i++)
		img[0xffff] -= img[i];	/* the sum of all bytes is 0 */
	*size = 0x10000;
	return img;
}
