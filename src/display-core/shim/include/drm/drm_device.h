/* SPDX-License-Identifier: MIT */
#ifndef DCX_DRM_DEVICE_H
#define DCX_DRM_DEVICE_H
#include "dcx_kernel.h"
struct drm_device { struct device *dev; void *dev_private; };
#endif
