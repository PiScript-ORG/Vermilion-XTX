/* SPDX-License-Identifier: MIT */
/* Linux trace points used by DC (dc_trace.h): no-ops here. The register log is made one level lower (dcx_regs.c). */
#ifndef DCX_AMDGPU_DM_TRACE_H
#define DCX_AMDGPU_DM_TRACE_H
#define trace_amdgpu_dm_dc_pipe_state(...) do {} while (0)
#define trace_amdgpu_dm_dce_clocks_state(...) do {} while (0)
#define trace_amdgpu_dm_dc_clocks_state(...) do {} while (0)
#define trace_dcn_fpu(...) do {} while (0)
#define trace_dcn_optc_lock_unlock_state(...) do {} while (0)
#define trace_amdgpu_dc_performance(...) do {} while (0)
#endif
