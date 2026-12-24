/* SPDX-License-Identifier: MIT */
#ifndef DCX_DRM_PRINT_H
#define DCX_DRM_PRINT_H
#include "dcx_kernel.h"
/* the device argument only selects the message prefix in Linux; it is evaluated (so DC_LOGGER must resolve) and dropped */
#define drm_err(d, fmt, ...) ((void)(d), dcx_log(DCX_LOG_ERR, __func__, __LINE__, fmt, ##__VA_ARGS__))
#define drm_warn(d, fmt, ...) ((void)(d), dcx_log(DCX_LOG_WARN, __func__, __LINE__, fmt, ##__VA_ARGS__))
#define drm_info(d, fmt, ...) ((void)(d), dcx_log(DCX_LOG_INFO, __func__, __LINE__, fmt, ##__VA_ARGS__))
#define drm_dbg(d, fmt, ...) ((void)(d), dcx_log(DCX_LOG_DBG, __func__, __LINE__, fmt, ##__VA_ARGS__))
#define drm_dbg_core drm_dbg
#define drm_dbg_kms drm_dbg
#define drm_dbg_dp drm_dbg
#define drm_dbg_driver drm_dbg
#define drm_dbg_atomic drm_dbg
#define DRM_ERROR(fmt, ...) dcx_log(DCX_LOG_ERR, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define DRM_WARN(fmt, ...) dcx_log(DCX_LOG_WARN, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define DRM_INFO(fmt, ...) dcx_log(DCX_LOG_INFO, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define DRM_DEBUG(fmt, ...) dcx_log(DCX_LOG_DBG, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define DRM_DEBUG_DRIVER DRM_DEBUG
#define DRM_DEBUG_KMS DRM_DEBUG
#define DRM_DEBUG_DP DRM_DEBUG
#define DRM_DEBUG_ATOMIC DRM_DEBUG
#endif
