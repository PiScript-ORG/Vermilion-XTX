/* SPDX-License-Identifier: MIT */
#ifndef DCX_CASE_H
#define DCX_CASE_H
struct dcx_step { unsigned mask; bool noflip; };
extern struct dcx_display disp[DCX_MAX_DISP];
extern unsigned ndisp;
extern struct dcx_step step[16];
extern unsigned nstep;
void dcx_case_load(const char *path);
void dcx_case_set_debug(char *s);		/* NAME=VALUE */
void dcx_case_debug(struct dc *dc);		/* apply them: dcx_start's tweak */
#endif
