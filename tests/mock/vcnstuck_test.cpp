// SPDX-License-Identifier: MIT
// vcnstuck_test.cpp (audit K-13): PhxBringup::gpuRetiredMask and gcQueueMask, extracted from
// src/vermilion-boot/phx_queue.cpp by vcnstuck_test.sh into vcnstuck_fn.inc, run against a model of the three queues
// (compute, gfx, VCN) in which VCN is often slower than 200 ms. Rules checked at every step:
//   strict: gpuRetiredMask(m) >= X only if every entry with sequence <= X on a ready queue in m has finished, a stuck
//           VCN included (its BOs and tables were released under a slow job);
//   gc:     gpuRetiredMask(GC queues) is exactly the GC queues' own answer, whatever VCN does;
//   lax:    a fence wait (lax) on a stuck VCN does not count VCN entries (b68: a hung VCN must not stall a wait);
//   stuck:  a VCN entry older than 200 ms marks VCN stuck, whichever kind of call sees it.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
typedef int32_t SInt32;
typedef uint32_t UInt32;
static void OSIncrementAtomic(volatile SInt32 *p) { ++*p; }
static bool OSCompareAndSwap(UInt32 o, UInt32 n, volatile UInt32 *p) { if (*p != o) return false; *p = n; return true; }
static uint64_t gNow;   // the model clock, in ns
static uint64_t mach_absolute_time() { return gNow; }
static void absolutetime_to_nanoseconds(uint64_t a, uint64_t *ns) { *ns = a; }
static uint64_t gVcnSubAbs[64], gVcnStuckAbs;
static volatile SInt32 gVcnStuck, gVcnStuckCount;
static uint32_t gRng = 1;
static uint32_t rnd() { gRng = gRng * 1103515245u + 12345u; return gRng >> 8; }
struct GpuQueue { bool ready, vcn, gfx; uint32_t head, tail; uint64_t fseq[64]; uint64_t fence; };
struct PhxBringup {
    GpuQueue gq[3]{};
    uint64_t gSeq{0};
    uint64_t queueFence(const GpuQueue &q) const { return q.fence; }
    uint64_t gpuRetiredMask(uint32_t qmask, bool lax = false) const;
    uint32_t gcQueueMask() const;
};
#include "vcnstuck_fn.inc"

static long gViol;
static const char *gWhy = "";
static void bad(const char *why) { if (!gViol++) gWhy = why; }
// the oldest unfinished entry on the queues in m (ready ones), minus one; the model's reference
static uint64_t ref(const PhxBringup &g, uint32_t m) {
    uint64_t r = g.gSeq;
    for (uint32_t qi = 0; qi < 3; qi++) {
        const GpuQueue &q = g.gq[qi];
        if (!q.ready || !(m & (1u << qi))) continue;
        for (uint32_t i = q.head; i != q.tail; i++)
            if (q.fseq[i & 63] > q.fence) { if (q.fseq[i & 63] - 1 < r) r = q.fseq[i & 63] - 1; break; }
    }
    return r;
}
int main(int argc, char **argv) {
    const int seeds = argc > 1 ? atoi(argv[1]) : 20, steps = argc > 2 ? atoi(argv[2]) : 200000;
    int pass = 0, fail = 0;
    for (int s = 1; s <= seeds; s++) {
        gRng = static_cast<uint32_t>(s) * 2654435761u; gViol = 0; gWhy = ""; gNow = 1000; gVcnStuck = 0;
        PhxBringup g;
        for (uint32_t i = 0; i < 3; i++) { g.gq[i].ready = true; g.gq[i].vcn = i == 2; g.gq[i].gfx = i == 1; }
        const uint32_t vcnPct = 1 + s % 8;   // how often VCN makes progress: low = often past 200 ms
        long stuckSeen = 0, laxSkips = 0;
        for (int t = 0; t < steps; t++) {
            gNow += 1000000ull * (1 + rnd() % 3);   // 1-3 ms a step
            const uint32_t op = rnd() % 100;
            if (op < 30) {   // a submission
                const uint32_t qi = rnd() % 3;
                GpuQueue &q = g.gq[qi];
                if (q.tail - q.head < 63 && !(q.vcn && gVcnStuck)) {   // vcnSubmitReady refuses a stuck VCN
                    q.fseq[q.tail & 63] = ++g.gSeq;
                    if (q.vcn) gVcnSubAbs[q.tail & 63] = gNow;
                    q.tail++;
                }
            } else if (op < 70) {   // a queue finishes its next entry (VCN rarely)
                const uint32_t qi = rnd() % 3;
                GpuQueue &q = g.gq[qi];
                if (q.vcn && rnd() % 100 >= vcnPct) continue;
                for (uint32_t i = q.head; i != q.tail; i++)
                    if (q.fseq[i & 63] > q.fence) { q.fence = q.fseq[i & 63]; break; }
            } else if (op < 80) {   // gpuSubmit retires finished entries (head moves)
                for (GpuQueue &q : g.gq)
                    while (q.head != q.tail && q.fseq[q.head & 63] <= q.fence) q.head++;
            } else if (op < 82 && gVcnStuck) {   // VCN off and on once drained (vcnCtl 0 then 1 clears stuck)
                GpuQueue &q = g.gq[2];
                if (q.head == q.tail || q.fseq[(q.tail - 1) & 63] <= q.fence) gVcnStuck = 0;
            }
            // VCN's oldest unfinished entry and its age
            uint64_t vOld = 0, vAge = 0;
            { const GpuQueue &q = g.gq[2];
              for (uint32_t i = q.head; i != q.tail; i++)
                  if (q.fseq[i & 63] > q.fence) { vOld = q.fseq[i & 63]; vAge = gNow - gVcnSubAbs[i & 63]; break; } }
            const uint32_t m = rnd() % 8;
            const bool wasStuck = gVcnStuck;
            const uint64_t strict = g.gpuRetiredMask(m);
            if (strict != ref(g, m)) bad("strict: retired differs from the oldest unfinished entry on the mask's queues");
            if ((m & 4) && vOld && strict >= vOld) bad("strict: an unfinished VCN entry counted as retired");
            if (vOld && vAge > 200000000ull && (m & 4) && !gVcnStuck) bad("stuck: a VCN entry past 200 ms did not mark VCN stuck");
            if (!wasStuck && gVcnStuck) stuckSeen++;
            if (g.gpuRetiredMask(g.gcQueueMask()) != ref(g, 3)) bad("gc: the GC queues' answer depends on VCN");
            if (g.gcQueueMask() != 3) bad("gc: gcQueueMask is not compute + gfx");
            const uint64_t lax = g.gpuRetiredMask(m, true);
            if (gVcnStuck && lax != ref(g, m & 3)) bad("lax: a fence wait on a stuck VCN still counts VCN entries");
            if (!gVcnStuck && lax != ref(g, m)) bad("lax: a fence wait skipped an entry with VCN not stuck");
            if (gVcnStuck && (m & 4) && vOld && lax > strict) laxSkips++;
        }
        const bool ok = !gViol && stuckSeen > 0 && laxSkips > 0;
        if (ok) pass++; else fail++;
        printf("%s seed %d: VCN progress %u%%, stuck %ld times, lax skips %ld, violations %ld%s%s\n", ok ? "PASS" : "FAIL", s, vcnPct,
               stuckSeen, laxSkips, gViol, gViol ? ": first " : (ok ? "" : ": the model never reached a stuck VCN"), gViol ? gWhy : "");
    }
    printf("RESULT: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
