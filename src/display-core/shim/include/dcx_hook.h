/* SPDX-License-Identifier: MIT */
/*
 * dcx_hook.h is included in front of every dc/ source file (compiler option -include), so AMD's files stay untouched.
 * It wraps the calls of DC's register helpers to note which function asked (for the log), and tells the register back end
 * which condition a REG_WAIT is about to poll for. The helpers themselves are AMD's (dc/dc_helper.c).
 */
#ifndef DCX_HOOK_H
#define DCX_HOOK_H
#include "dm_services.h"
extern void dcx_site(const char *func, int line);
/* = AMD's generic_reg_wait() with a note to the register back end before and after it (src/dcx_regs.c) */
extern void dcx_reg_wait(const struct dc_context *ctx, uint32_t addr, uint32_t shift, uint32_t mask, uint32_t cond,
			 unsigned int delay_us, unsigned int tries, const char *func, int line);
#define generic_reg_update_ex(...) (dcx_site(__func__, __LINE__), (generic_reg_update_ex)(__VA_ARGS__))
#define generic_reg_set_ex(...) (dcx_site(__func__, __LINE__), (generic_reg_set_ex)(__VA_ARGS__))
#define generic_reg_wait(...) dcx_reg_wait(__VA_ARGS__)
#endif
