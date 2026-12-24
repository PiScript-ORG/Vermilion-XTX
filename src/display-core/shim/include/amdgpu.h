/* SPDX-License-Identifier: MIT */
/* The two things Display Core takes from struct amdgpu_device: the DRM device (log prefix) and the ATOM context
 * (command table revisions, command_table2.c, which includes the Linux tree's own amd/amdgpu/atom.h itself). */
#ifndef DCX_AMDGPU_H
#define DCX_AMDGPU_H
#include "dcx_kernel.h"
#include <drm/drm_device.h>
#include <drm/drm_print.h>
struct atom_context;
struct amdgpu_device {
	struct drm_device ddev;
	struct { struct atom_context *atom_context; } mode_info;
	void *dcx;	/* struct dcx * (src/dcx.h) */
};
static inline struct drm_device *adev_to_drm(struct amdgpu_device *adev) { return &adev->ddev; }
#endif
