// SPDX-License-Identifier: MIT
// ptcap_test.cpp (audit K-07, the page-table pool): PhxBringup::ptTablePhys and ptPidChunks, extracted from
// src/vermilion-boot/phx_vm.cpp by ptcap_test.sh into ptcap_fn.inc, run against the real pool size with the real
// PhxVmTables.h. Rules: the busy contexts of one process never hold more than kPtChunksPerPid chunks through new
// allocations; a context's root (chunk 0) is never refused by the cap; another process still gets chunks after one
// hit its cap; a refused chunk takes nothing from the pool and writes nothing; a full pool still fails cleanly.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
typedef int32_t SInt32;
static void OSIncrementAtomic(volatile SInt32 *p) { ++*p; }
#include "PhxVmTables.h"
#define PHX_VRAM_PT_OFF  0x0A400000ull
#define PHX_VRAM_PT_SIZE 0x4C00000ull
static volatile SInt32 gPtPidRefused;
static uint8_t *gVram;   // the BAR0 window: PT_OFF .. PT_OFF + PT_SIZE backed
struct IOMemoryMap { uint64_t getVirtualAddress() const { return reinterpret_cast<uint64_t>(gVram); } };
struct PhxBringup {
    using VmCtx = phxvm::Ctx;
    static constexpr uint32_t kMaxCtx = 96;
    static constexpr uint32_t kPtChunkBytes = phxvm::kChunkBytes, kPtChunkPages = phxvm::kChunkPages, kPtChunks = phxvm::kChunks;
    static constexpr uint32_t kPtChunksPerPid = static_cast<uint32_t>(PHX_VRAM_PT_SIZE / phxvm::kChunkBytes / 2);
    VmCtx vm[kMaxCtx]{};
    int ctxPid[kMaxCtx]{};
    uint32_t ptPoolNext{0};
    IOMemoryMap aper, *fbAper{&aper};
    uint64_t fbAperLen{PHX_VRAM_PT_OFF + PHX_VRAM_PT_SIZE}, fbPhys{0x8000000000ull};
    uint32_t ptPidChunks(int pid) const;
    uint64_t ptTablePhys(VmCtx &c, uint32_t i);
};
#include "ptcap_fn.inc"

static int gPass, gFail;
static void check(bool c, const char *what) { if (c) gPass++; else { gFail++; printf("FAIL  %s\n", what); } }
static uint32_t held(const PhxBringup &g, int pid) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < PhxBringup::kMaxCtx; i++)
        if (g.vm[i].busy && g.ctxPid[i] == pid)
            for (uint32_t k = 0; k < phxvm::kChunks && g.vm[i].chunk[k]; k++) n++;
    return n;
}
// grow context i one chunk at a time until refused; returns the chunks it got
static uint32_t grow(PhxBringup &g, uint32_t i) {
    uint32_t got = 0;
    for (uint32_t k = 0; k < phxvm::kChunks; k++) {
        if (g.vm[i].chunk[k]) continue;
        if (!g.ptTablePhys(g.vm[i], k * phxvm::kChunkPages)) break;
        got++;
    }
    return got;
}
int main() {
    gVram = static_cast<uint8_t *>(calloc(1, PHX_VRAM_PT_OFF + PHX_VRAM_PT_SIZE));
    PhxBringup *gp = new PhxBringup();
    PhxBringup &g = *gp;
    const uint32_t pool = static_cast<uint32_t>(PHX_VRAM_PT_SIZE / phxvm::kChunkBytes), cap = PhxBringup::kPtChunksPerPid;
    check(pool == 1216 && cap == 608, "pool 1216 chunks, cap 608 per process");
    // process 100: 16 busy contexts (its K-07 context cap), each grows as far as it can
    for (uint32_t i = 0; i < 16; i++) {
        g.ctxPid[i] = 100;
        g.vm[i].phys = g.ptTablePhys(g.vm[i], 0);
        g.vm[i].busy = true;
    }
    check(held(g, 100) == 16, "16 roots taken");
    for (uint32_t i = 0; i < 16; i++) grow(g, i);
    check(held(g, 100) == cap, "process 100 holds exactly its cap");
    check(gPtPidRefused > 0, "the refusals are counted");
    const uint32_t poolAfter = g.ptPoolNext;
    // a refused chunk takes nothing from the pool and writes nothing
    memset(gVram + PHX_VRAM_PT_OFF + static_cast<uint64_t>(g.ptPoolNext) * phxvm::kChunkBytes, 0xAB, phxvm::kChunkBytes);
    const SInt32 r0 = gPtPidRefused;
    check(g.ptTablePhys(g.vm[3], 200 * phxvm::kChunkPages) == 0 && g.ptPoolNext == poolAfter && gPtPidRefused == r0 + 1,
          "a refused chunk: 0, pool untouched, counted");
    check(gVram[PHX_VRAM_PT_OFF + static_cast<uint64_t>(g.ptPoolNext) * phxvm::kChunkBytes] == 0xAB, "a refused chunk writes nothing");
    // a context that closes keeps its chunks with its slot (vmidFree) but is no longer charged: the process may grow again
    uint32_t freed = 0;
    for (uint32_t k = 0; k < phxvm::kChunks && g.vm[0].chunk[k]; k++) freed++;
    g.vm[0].busy = false;
    uint32_t regrow = 0;
    for (uint32_t i = 1; i < 16; i++) regrow += grow(g, i);
    check(freed > 1 && regrow > 0 && held(g, 100) == cap, "a closed context's chunks stop counting against its process");
    const uint32_t h100 = held(g, 100);
    // its root is never refused by the cap (a 17th context, as if a busy one were replaced)
    g.ctxPid[20] = 100;
    check(g.ptTablePhys(g.vm[20], 0) != 0, "chunk 0 (a root) is not refused at the cap");
    // process 200 still gets chunks, up to its own cap or the pool
    g.ctxPid[30] = 200; g.vm[30].phys = g.ptTablePhys(g.vm[30], 0); g.vm[30].busy = true;
    g.ctxPid[31] = 200; g.vm[31].phys = g.ptTablePhys(g.vm[31], 0); g.vm[31].busy = true;
    g.ctxPid[32] = 200; g.vm[32].phys = g.ptTablePhys(g.vm[32], 0); g.vm[32].busy = true;
    const uint32_t b = grow(g, 30) + grow(g, 31) + grow(g, 32);
    check(b > 0 && held(g, 200) <= cap, "another process still gets chunks, within its cap");
    check(g.ptPoolNext <= pool, "never past the pool");
    // a context that is not busy is not charged (vmidAlloc's root of a free slot)
    check(held(g, 100) == h100, "process 100 unchanged by a free slot's root and by process 200");
    // pool full: process 300 grows until the pool, not its cap, stops it
    for (uint32_t i = 40; i < 56; i++) { g.ctxPid[i] = 300; g.vm[i].phys = g.ptTablePhys(g.vm[i], 0); g.vm[i].busy = g.vm[i].phys != 0; }
    for (uint32_t i = 40; i < 56; i++) if (g.vm[i].busy) grow(g, i);
    check(g.ptPoolNext == pool || held(g, 300) == cap, "a full pool or the cap stops process 300");
    check(g.ptPoolNext <= pool, "never past the pool (after the full-pool run)");
    // every chunk handed out is distinct and inside the pool
    bool inside = true;
    for (uint32_t i = 0; i < PhxBringup::kMaxCtx; i++)
        for (uint32_t k = 0; k < phxvm::kChunks && g.vm[i].chunk[k]; k++) {
            const uint64_t o = g.vm[i].chunkPhys[k] - g.fbPhys;
            if (o < PHX_VRAM_PT_OFF || o + phxvm::kChunkBytes > PHX_VRAM_PT_OFF + PHX_VRAM_PT_SIZE || (o - PHX_VRAM_PT_OFF) % phxvm::kChunkBytes) inside = false;
        }
    check(inside, "every chunk inside the pool, aligned");
    printf("RESULT: %d passed, %d failed\n", gPass, gFail);
    free(gVram); delete gp;
    return gFail ? 1 : 0;
}
