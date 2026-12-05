// SPDX-License-Identifier: MIT
// vmflush_test.cpp (audit K-11): PhxBringup::vmBind and vmFlushUser, extracted from src/vermilion-boot/phx_vm.cpp by
// vmflush_test.sh into vmflush_fn.inc, run against a model GPU whose TLB invalidations are sometimes not acknowledged.
// The model keeps, per hardware VMID, whether its TLB may hold stale translations: set by every page-table change (a
// rebind to another context's root, an unmap) and cleared only by an acknowledged invalidation. The rule: vmBind never
// hands out a VMID (a submission runs on it) while it may be stale.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
typedef int32_t SInt32;
static void OSIncrementAtomic(volatile SInt32 *p) { ++*p; }
static void IODelay(unsigned) {}
static volatile SInt32 gVmInvRefused;
static bool gMmvmOn = false;
static constexpr uint32_t kFirstUserVmid = 8, kNumUserVmids = 8, kMaxCtx = 32;
static constexpr uint32_t kRegCtx0Cntl = 0x28E8, kRegCtx0BaseLo = 0x2953, kRegCtx0StartLo = 0x2973, kRegCtx0EndLo = 0x2993;
static constexpr uint32_t kMmCtx0Cntl = 0x1, kMmCtx0BaseLo = 0x2, kMmCtx0StartLo = 0x3, kMmCtx0EndLo = 0x4;
static uint64_t gRetired, gSeq;
static uint32_t gRng = 1;
static uint32_t rnd() { gRng = gRng * 1103515245u + 12345u; return gRng >> 8; }
static int gAckPct = 70;            // chance an invalidation is acknowledged
static bool gStale[16];             // the model: VMID may hold stale translations
static long gViol, gBinds, gRefusals;
struct PhxBringup {
    struct VmCtx { uint32_t hw; uint64_t phys; };
    struct HwVmid { uint32_t ctx; uint64_t lastSeq, lastUse; uint32_t qmask; bool flushPending; };
    VmCtx vm[kMaxCtx]{};
    HwVmid hwv[8]{};
    uint64_t hwTick{0};
    uint64_t gpuRetired() const { return gRetired; }
    uint64_t gpuRetiredMask(uint32_t) const { return gRetired; }
    void wreg(uint32_t r, uint32_t) const {   // a root pointer write re-points the VMID: its TLB is stale
        if (r >= kRegCtx0BaseLo && r < kRegCtx0BaseLo + 32) gStale[(r - kRegCtx0BaseLo) / 2] = true;
    }
    bool vmFlushTlb(uint32_t vmid) const {
        if (static_cast<int>(rnd() % 100) < gAckPct) { gStale[vmid] = false; return true; }
        return false;   // not acknowledged: it may or may not have happened, the model assumes not
    }
    uint32_t vmBind(uint32_t handle);
    bool vmFlushUser(uint32_t vmid);
};
#include "vmflush_fn.inc"
int main(int argc, char **argv) {
    const int seeds = argc > 1 ? atoi(argv[1]) : 20, steps = argc > 2 ? atoi(argv[2]) : 200000;
    int pass = 0, fail = 0;
    for (int s = 1; s <= seeds; s++) {
        gRng = static_cast<uint32_t>(s) * 2654435761u; gViol = 0; gRetired = gSeq = 0;
        for (bool &b : gStale) b = false;
        gAckPct = 40 + s % 60;
        PhxBringup g;
        for (int i = 0; i < steps; i++) {
            const uint32_t op = rnd() % 10, h = 1 + rnd() % 12;
            if (op < 5) {                                    // a submission
                const uint32_t v = g.vmBind(h);
                if (v) {
                    gBinds++;
                    if (gStale[v]) gViol++;
                    g.hwv[v - kFirstUserVmid].lastSeq = ++gSeq;
                } else gRefusals++;
            } else if (op < 8) {                             // an unmap or map on a bound context (vmUnmap / vmMap)
                const uint32_t v = g.vm[h - 1].hw;
                if (v) { gStale[v] = true; g.vmFlushUser(v); }
            } else {                                         // the GPU retires some work
                gRetired += rnd() % 3;
                if (gRetired > gSeq) gRetired = gSeq;
            }
        }
        if (gViol) { fail++; printf("seed %d: VIOLATION: %ld submissions on a VMID with unacknowledged invalidations\n", s, gViol); }
        else pass++;
    }
    printf("binds %ld, refused %ld\nRESULT: %d passed, %d failed\n", gBinds, gRefusals, pass, fail);
    return fail ? 1 : 0;
}
