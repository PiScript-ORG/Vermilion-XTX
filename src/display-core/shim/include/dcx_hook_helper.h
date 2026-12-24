/* SPDX-License-Identifier: MIT */
/*
 * dcx_hook_helper.h is included in front of dc/dc_helper.c only. In generic_reg_update_ex() and generic_reg_set_ex() a local
 * variable `field_value_mask` holds the mask of all fields being written. The macro below hands that mask to the register back
 * end together with the value. In the other functions of the file the name resolves to the file-scope constant (all bits).
 */
#ifndef DCX_HOOK_HELPER_H
#define DCX_HOOK_HELPER_H
#include "dm_services.h"
extern void dcx_write_reg_mask(const struct dc_context *ctx, uint32_t address, uint32_t value, uint32_t mask, const char *func);
static const struct { uint32_t value, mask; } field_value_mask = {0u, 0xffffffffu};
#undef dm_write_reg
#define dm_write_reg(ctx, address, value) dcx_write_reg_mask(ctx, address, value, field_value_mask.mask, __func__)
#endif
