// SPDX-License-Identifier: MIT
// PhxPlane.h (kext b136): PhxAccel's side of one head's picture address, callPlatformFunction("phxPlane", false, struct phx_plane *).
// Only for heads from the table of lit monitors; the rules are PhxScanHead.h's.
#pragma once
#include <stdint.h>

#define PHX_PLANE_FN "phxPlane"
enum { PHX_PLANE_ASK = 0, PHX_PLANE_FLIP = 1, PHX_PLANE_FLIP_NOW = 2, PHX_PLANE_TAKE = 3 };
struct phx_plane {
    uint32_t op, head;
    uint64_t mc;         // FLIP: where to (the GPU's address of one of the head's own pictures); out: where the pipe points
    uint32_t gpu;        // out: 1 = a client shows its own frames there: do not copy, do not flip
    uint32_t surface;    // out: with gpu: the IOSurface whose frame is up or on its way, 0 = none yet
    uint64_t frames;     // out: with gpu: how many it has shown
};
// kIOReturnSuccess; kIOReturnBusy: a client has the head; kIOReturnBadArgument: not a picture of this head; kIOReturnNotReady: no table
