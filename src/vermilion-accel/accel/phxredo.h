// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// phxredo.h: heads whose frames the GPU shows itself (GPU present on the monitors of the table, ../../vermilion-boot/
// PhxScanHead.h): what becomes of the frame the CPU did not copy. Kernel-free: nvrm-accel.cpp builds it and so does
// tests/mock/scanheads_test.sh.
//
// macOS hands every frame over once (performTransaction) and calls it shown. While the GPU has the head it is not copied, but
// remembered. If the GPU's side then never puts that surface on the screen, or lets the head go, nobody would draw the frame
// again on a desktop that stands still. So the last one is looked after until it is up, one way or the other.
#pragma once
#include <stdint.h>

namespace phxredo {

constexpr unsigned kPollMs = 50;
constexpr uint64_t kLateNs = 500000000ull;     // the GPU's side copies in a millisecond and flips at the next vblank, if the GPU has the time

enum Step { kDrop, kWait, kCopy, kTake };      // nothing left to do; look again later; copy it now; take the head back, then copy it

// `frame`: the remembered surface, 0 = none; `gpu`, `surface`: PhxPlane.h; `sinceNs`: how long the GPU's side has been showing
// another surface than the remembered one
constexpr Step next(uint32_t frame, bool gpu, uint32_t surface, uint64_t sinceNs) {
    return !frame ? kDrop : !gpu ? kCopy : surface == frame || sinceNs < kLateNs ? kWait : kTake;
}
// When the GPU's side fell behind: `was` = since when (0 = it did not). Starts over once the remembered frame is up, and with
// every frame it shows (`moved`): while something moves on the screen, the remembered frame is often the next one.
constexpr uint64_t behindSince(uint64_t was, uint32_t frame, uint32_t surface, bool moved, uint64_t now) {
    return !frame || surface == frame || moved ? 0 : was ? was : now;
}

}  // namespace phxredo
