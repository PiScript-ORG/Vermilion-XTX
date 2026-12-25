// SPDX-License-Identifier: MIT
// vram_test.cpp: buffers of apps in the card's memory (kext b137): where the pool may lie, the clear against a model of the
// GPU's queue, whose buffers. Run by tests/mock/vram_test.sh.
#include "PhxNativeABI.h"
#include "PhxRegGuard.h"
#include "PhxVramFill.h"
#include "PhxDisplays.h"
#include <cstdio>
#include <vector>
using namespace phxvram;
static int passed, failed;
static void ok(const char *what, bool c) { if (c) passed++; else { failed++; printf("FAIL  %s\n", what); } }
static constexpr uint64_t MiB = 1ull << 20, kMc = 0x8000000000ull;

static Limits xtx() { Limits l{}; l.apertureLow = 0x200000; l.apertureHigh = 0x217fff; l.vramMc = kMc; l.vramBytes = 24560 * MiB; l.tmrPlace = l.tmrNow = phxguard::tmrOffset(24560); l.bios.known = true; return l; }
static void ranges() {
    uint64_t lo, hi; Limits l = xtx();
    ok("an RX 7900 XTX", !range(l, &lo, &hi) && lo == 1536 * MiB && hi == 24448 * MiB && hi <= l.tmrPlace);
    ok("above the slots for GPU present, below the PSP's memory", lo >= phxscan::kSlotsEnd && hi + 64 * MiB <= l.tmrPlace);
    l.apertureHigh = 0x213fbf; ok("the GPU's window ends earlier: so does the pool", !range(l, &lo, &hi) && hi == 20464 * MiB && hi <= (0x213fc0ull << 18) - kMc);
    l = xtx(); l.apertureLow = 0x200001; ok("the window starts later: none", range(l, &lo, &hi) && !hi);
    l = xtx(); l.apertureHigh = 0x1ffffe; ok("a window elsewhere: none", range(l, &lo, &hi) && !hi);
    l = xtx(); l.apertureHigh = ~0u; ok("a card that is gone: none", range(l, &lo, &hi)); l = xtx(); l.apertureLow = ~0u; ok("a card that is gone, low", range(l, &lo, &hi) && strstr(range(l, &lo, &hi), "answer"));
    l = xtx(); l.vramMc = 0; ok("no address of the memory", range(l, &lo, &hi)); l = xtx(); l.tmrPlace = 0; ok("a size none of our cards has", range(l, &lo, &hi) && strstr(range(l, &lo, &hi), "size"));
    l = xtx(); l.vramBytes = 16384 * MiB; ok("a size that does not go with it", range(l, &lo, &hi));
    l = xtx(); l.tmrNow = 0; ok("no protected memory yet", range(l, &lo, &hi)); l = xtx(); l.bios.known = false; ok("claims of the BIOS not known", range(l, &lo, &hi));
    l = xtx(); l.tmrNow = 96 * MiB; ok("protected memory in the old low place: not in the way", !range(l, &lo, &hi) && hi == 24448 * MiB);
    l = xtx(); l.tmrNow = 9001 * MiB; ok("protected memory in the middle: the pool ends there", !range(l, &lo, &hi) && hi == 9000 * MiB);
    l = xtx(); l.tmrPlace = 24000 * MiB; ok("or where Linux has it", !range(l, &lo, &hi) && hi == 24000 * MiB);
    l = xtx(); l.bios.atEnd = 300 * MiB; ok("the BIOS keeps more at the end", !range(l, &lo, &hi) && hi == 24260 * MiB);
    l = xtx(); l.bios.atEnd = 25000 * MiB; ok("the BIOS keeps everything", range(l, &lo, &hi));
    l = xtx(); l.bios.r[0].lo = 8001 * MiB; l.bios.r[0].hi = 8002 * MiB; ok("the BIOS keeps a piece in the middle", !range(l, &lo, &hi) && hi == 8000 * MiB);
    l.bios.r[1].lo = 5000 * MiB; l.bios.r[1].hi = 5000 * MiB + 1; ok("or two", !range(l, &lo, &hi) && hi == 5000 * MiB);
    l.bios.r[1].lo = 1000 * MiB; l.bios.r[1].hi = 1537 * MiB; ok("the start is taken: none", range(l, &lo, &hi) && !hi);
    l = xtx(); l.bios.r[0].lo = 0; l.bios.r[0].hi = 1536 * MiB; ok("below the pool: not in the way", !range(l, &lo, &hi) && hi == 24448 * MiB);
    l.bios.r[0].lo = l.bios.r[0].hi = 3000 * MiB; ok("an empty range", !range(l, &lo, &hi) && hi == 24448 * MiB);
    l = xtx(); l.bios.r[0].lo = 2559 * MiB; l.bios.r[0].hi = 2600 * MiB; ok("too little: none", range(l, &lo, &hi) && !lo && !hi);
}
// the kext's own command buffers and test MiB touch nothing else of the map below 256 MiB
static void map() {
    const uint64_t lo = PHX_VRAM_CLEARIB_OFF, hi = PHX_VRAM_SELFTEST_OFF + PHX_VRAM_SELFTEST_SIZE;
    ok("eight command buffers fit", kIbAll == PHX_VRAM_CLEARIB_SIZE && PHX_VRAM_CLEARIB_OFF + PHX_VRAM_CLEARIB_SIZE == PHX_VRAM_SELFTEST_OFF);
    bool free = lo >= PHX_VRAM_DISP_OFF + PHX_VRAM_DISP_SIZE && hi <= 160 * MiB;
    for (const auto &r : phx_display_room) free &= hi <= r.lo || lo >= r.hi;
    ok("nobody else is there", free);
}
// a GPU with two queues: takes command buffers, works on them later, looks at them only then. An app may have work in either.
struct Gpu {
    std::vector<uint32_t> mem = std::vector<uint32_t>(64 * MiB / 4, 0x77777777);     // video memory from `base` on
    uint64_t base = 4096 * MiB, now = 0, seq = 0, done[2] = {}, step = 100000;
    std::vector<uint32_t> cb = std::vector<uint32_t>(static_cast<size_t>(kIbs) * kIbDwords);
    struct Job { unsigned slot; uint32_t dw; uint64_t seq; };
    std::vector<Job> jobs[2]; bool hung = false, lazy = false, sneaks = false; uint64_t app[2] = {}; int sent = 0, on[2] = {}; bool sync = true, outside = false, row = true, behind = false; uint64_t end = 0;
    uint64_t slotUse[kIbs] = {}, bytes = 0;
    uint32_t *ib(unsigned s) { return &cb[static_cast<size_t>(s) * kIbDwords]; }
    uint64_t ibMc(unsigned s) { return kMc + PHX_VRAM_CLEARIB_OFF + s * 4ull * kIbDwords; }
    bool gfx(unsigned q) { return q == 1; }
    bool free(unsigned q) { return jobs[q].empty() && now >= app[q]; }
    unsigned idle() { return free(0) ? 0 : free(1) ? 1 : kNoQueue; }
    bool send(unsigned q, unsigned s, uint32_t dw, uint64_t *n) {
        if (sneaks) { sneaks = false; app[q] = now + 3000000; return false; }        // an app was quicker
        behind |= !free(q);
        jobs[q].push_back({s, dw, *n = ++seq}); slotUse[s]++; sent++; on[q]++; return true;
    }
    void work(unsigned at) {
        if (hung || jobs[at].empty()) return;
        const Job j = jobs[at].front(); jobs[at].erase(jobs[at].begin());
        for (uint32_t i = 0; i < j.dw; i += 7) {
            const uint32_t *p = ib(j.slot) + i; const uint64_t to = (static_cast<uint64_t>(p[5]) << 32 | p[4]) - kMc;
            if (p[0] != phxcpdma::kPkt3DmaData || (p[1] & ~phxcpdma::kCpSync) != phxcpdma::kHdrFill) { outside = true; return; }
            sync &= ((p[1] & phxcpdma::kCpSync) != 0) == (at == 1 && i + 7 == j.dw);
            bytes += p[6]; row &= !end || to == end; end = to + p[6];
            if (to < base || to + p[6] > base + mem.size() * 4) { if (!lazy) outside = true; continue; }
            for (uint64_t k = 0; k < p[6]; k += 4) mem[(to - base + k) / 4] = p[2];
        }
        done[at] = j.seq;
    }
    bool passed(unsigned q, uint64_t s) { return done[q] >= s; }
    uint64_t ns() { return now; }
    void rest(uint64_t) { now += step; if (now % (3 * step) == 0) { work(0); work(1); } }
};
static void clears() {
    const uint64_t all = 24560 * MiB; Gpu g; unsigned turn = 0;
    ok("a small buffer", fill(g, &turn, kMc, all, g.base + MiB, 64 * 1024, 0) == kFilled && !g.outside && g.sync && g.sent == 1 && g.on[0] == 1);
    bool right = true; for (size_t i = 0; i < g.mem.size(); i++) right &= g.mem[i] == (i >= MiB / 4 && i < (MiB + 65536) / 4 ? 0u : 0x77777777u);
    ok("all of it is zero, and nothing next to it", right);
    ok("a pattern", fill(g, &turn, kMc, all, g.base, 32736ull * 3 + 4, 0x12345678) == kFilled && g.mem[0] == 0x12345678 && g.mem[32736 * 3 / 4] == 0x12345678 && g.mem[32736 * 3 / 4 + 1] == 0x77777777);
    { Gpu q; q.app[0] = ~0ull; ok("the compute queue works for an app: the graphics queue, whose last packet waits for the others", fill(q, &turn, kMc, all, q.base, 40 * MiB, 0) == kFilled && q.on[1] == 1 && !q.on[0] && q.sync && !q.outside); }
    { Gpu q; q.app[0] = q.app[1] = 3000000; ok("both work for a moment: it waits", fill(q, &turn, kMc, all, q.base, MiB, 0) == kFilled && !q.behind && q.now >= 3000000); }
    { Gpu q; q.app[0] = q.app[1] = 3000000000ull; const unsigned t = turn; ok("both work for three seconds: not a hang, and nothing was sent", fill(q, &turn, kMc, all, q.base, MiB, 0) == kFillBusy && !q.sent && q.now < 5000000 && turn == t);
      ok("the test of it has more time", fill(q, &turn, kMc, all, q.base, MiB, 0, 4000000000ull) == kFilled && !q.behind); }
    { Gpu q; q.sneaks = true; ok("an app comes in between: the other queue", fill(q, &turn, kMc, all, q.base, MiB, 0) == kFilled && !q.behind && q.on[1] == 1 && q.sync); }
    { Gpu b; b.lazy = true; unsigned t = 6; ok("a large one, in pieces", fill(b, &t, kMc, all, b.base, 2048 * MiB, 0) == kFilled && b.bytes == 2048 * MiB && b.row && b.end == b.base + 2048 * MiB && b.sent == static_cast<int>((2048 * MiB + kChunk - 1) / kChunk) && b.sent > 8);
      bool turns = true; for (uint64_t u : b.slotUse) turns &= u >= 1 && u <= 2; ok("each command buffer in its turn", turns); }
    ok("a piece fits a command buffer", phxcpdma::dwordsFor(kChunk) <= kIbDwords && kChunk > 128 * MiB);
    { Gpu h; h.hung = true; ok("a GPU that hangs: after 2 s", fill(h, &turn, kMc, all, h.base, MiB, 0) == kFillStuck && h.now >= kPatienceNs && h.now < kPatienceNs + 10 * h.step); }
    ok("not beyond the memory", fill(g, &turn, kMc, all, all - 4, 8, 0) == kFillBad && fill(g, &turn, kMc, all, all + 4, 4, 0) == kFillBad && fill(g, &turn, kMc, all, 4096, ~3ull, 0) == kFillBad);
    ok("whole dwords", fill(g, &turn, kMc, all, g.base + 2, 4, 0) == kFillBad && fill(g, &turn, kMc, all, g.base, 6, 0) == kFillBad && fill(g, &turn, kMc, all, g.base, 0, 0) == kFillBad);
}
static void names() {
    ok("everyone", wanted("*", "Safari") && wanted("Dock,*", "Safari")); ok("but not WindowServer", !wanted("*", "WindowServer"));
    ok("unless it is named", wanted("*,WindowServer", "WindowServer") && wanted("WindowServer", "WindowServer"));
    ok("one", wanted("Dock,Safari", "Safari") && !wanted("Dock,Safari", "Saf") && !wanted("Dock,Saf", "Safari") && !wanted("Dock", "Safari")); ok("no one", !wanted("", "Safari") && !wanted(",", "Safari") && !wanted("*", ""));
}
int main() { ranges(); map(); clears(); names(); printf("RESULT: %d passed, %d failed\n", passed, failed); return failed != 0; }
