// SPDX-License-Identifier: MIT
/*
 * PhxVramFill.h (kext b137): buffers of apps in the card's own memory, the rules: where the pool may lie, and how a piece of
 * it is cleared before an app gets it. No kernel, no hardware: tests/mock/vram_test.sh runs it. The idea and the order of the
 * clear are ownback's (github.com/ownback/vermilion-xtx, MIT; PhxVramPool.h, PhxCpDma.h), the turning command buffers after
 * KawaiiHachimi's fix of them (the processor may still read the last one when the next is written).
 */
#pragma once
#include "PhxCpDma.h"
#include "PhxScanMap.h"
#include "PhxVramPool.h"

namespace phxvram {

constexpr uint64_t kTopReserve = 112ull << 20;        // the firmware's part at the end; the PSP's protected memory lies in it
constexpr uint64_t kMinPool = 1024ull << 20;          // less is not worth it

struct Limits {
    uint32_t apertureLow, apertureHigh;               // GCMC_VM_SYSTEM_APERTURE_LOW / HIGH_ADDR as read, 256 KiB units
    uint64_t vramMc, vramBytes;
    uint64_t tmrPlace, tmrNow;                        // as phxscan::Facts
    phxscan::Claims bios;
};
// [*lo, *hi) in VRAM byte offsets. NULL, or why there is no pool. The clear reaches VRAM by its MC address, which the GPU
// only translates inside the system aperture: what lies outside could not be cleared, so it is not in the pool.
inline const char *range(const Limits &l, uint64_t *lo, uint64_t *hi) {
    *lo = *hi = 0;
    if (l.apertureLow == 0xFFFFFFFFu || l.apertureHigh == 0xFFFFFFFFu) return "the card does not answer";
    if (!l.vramMc || !l.tmrPlace || l.vramBytes < l.tmrPlace) return "the size of the video memory does not read right";
    if (!l.tmrNow) return "the PSP's protected memory is not set up";
    if (!l.bios.known) return "what the card's BIOS keeps for itself is not known";
    const uint64_t apLo = static_cast<uint64_t>(l.apertureLow & 0x3FFFFFFFu) << 18, apEnd = (static_cast<uint64_t>(l.apertureHigh & 0x3FFFFFFFu) + 1) << 18;
    if (apLo > l.vramMc || apEnd <= l.vramMc) return "the GPU's own window does not cover the video memory";
    uint64_t end = l.vramBytes - kTopReserve;
    const uint64_t base = phxscan::kPoolMayStart;
    const uint64_t biosFree = l.bios.atEnd <= l.vramBytes ? l.vramBytes - l.bios.atEnd : 0;
    if (apEnd - l.vramMc < end) end = apEnd - l.vramMc;
    if (l.tmrPlace < end) end = l.tmrPlace;
    if (biosFree < end) end = biosFree;
    if (l.tmrNow >= base && l.tmrNow < end) end = l.tmrNow;
    for (const auto &r : l.bios.r) if (r.lo < r.hi && r.hi > base && r.lo < end) end = r.lo;   // up to what the BIOS keeps
    if (end < base + kMinPool) return "too little free video memory";
    *lo = base;
    *hi = end & ~(kFragment - 1);
    return nullptr;
}

// ---- the clear. One caller at a time. Env:
//   uint32_t *ib(unsigned slot)            the CPU's view of command buffer `slot`
//   uint64_t ibMc(unsigned slot)           the GPU's address of it
//   unsigned idle()                        a queue of the GPU that has nothing to do right now, kNoQueue = none
//   bool gfx(unsigned q)                   whether that is the graphics one, which needs CP_SYNC on the last packet
//   bool send(unsigned q, unsigned slot, uint32_t dw, uint64_t *seq)   hands it over, but only while q still has nothing to do
//   bool passed(unsigned q, uint64_t seq)  the GPU is done with it
//   uint64_t ns(); void rest(uint64_t waitedNs)
// A clear never waits behind the work of an app: that may take seconds and be in perfect health. So it is the first thing its
// queue does, and one that is not done after two seconds hangs. No queue free for a moment = kFillBusy, nothing was sent.
constexpr unsigned kIbs = 8, kNoQueue = ~0u;
constexpr uint32_t kIbDwords = 32768;                 // 128 KiB each: 153 MiB of memory
constexpr uint64_t kIbAll = 4ull * kIbs * kIbDwords;
constexpr uint64_t kChunk = (static_cast<uint64_t>(kIbDwords / phxcpdma::kDwPerPacket) * phxcpdma::kMaxBytes) & ~(kGranule - 1);
constexpr uint64_t kPatienceNs = 2000000000ull;
constexpr uint64_t kMomentNs = 4000000ull;            // how long an app waits for a free queue before its buffer goes to the PC's memory
enum Fill { kFilled = 0, kFillBad, kFillBusy, kFillStuck };   // kFillStuck: the GPU may still write there and read the command buffer: never again in this boot

template <class Env>
inline Fill fill(Env &e, unsigned *turn, uint64_t vramMc, uint64_t vramBytes, uint64_t off, uint64_t bytes, uint32_t value, uint64_t moment = kMomentNs) {
    if (!bytes || (off & 3) || (bytes & 3) || off > vramBytes || bytes > vramBytes - off) return kFillBad;
    while (bytes) {
        const uint64_t n = bytes < kChunk ? bytes : kChunk;
        const unsigned slot = *turn % kIbs;
        unsigned q = kNoQueue;
        uint64_t seq = 0;
        for (const uint64_t t0 = e.ns();;) {
            if ((q = e.idle()) != kNoQueue) {
                const uint32_t dw = phxcpdma::fill(e.ib(slot), kIbDwords, vramMc + off, n, value, e.gfx(q));
                if (!dw) return kFillBad;
                if (e.send(q, slot, dw, &seq)) break;
            }
            const uint64_t t = e.ns() - t0;
            if (t > moment) return kFillBusy;
            e.rest(t);
        }
        ++*turn;
        for (const uint64_t t0 = e.ns(); !e.passed(q, seq);) {
            const uint64_t t = e.ns() - t0;
            if (t > kPatienceNs) return kFillStuck;
            e.rest(t);
        }
        off += n;
        bytes -= n;
    }
    return kFilled;
}

// ---- whose buffers. `list`: names separated by commas; "*" = every process except WindowServer, whose pictures the CPU
// copies and which has to keep running when anything goes wrong here. A name in the list always counts.
inline bool wanted(const char *list, const char *me) {
    size_t n = 0;
    while (me[n]) n++;
    if (!n) return false;
    bool all = false;
    for (const char *p = list; *p;) {
        const char *e = p;
        while (*e && *e != ',') e++;
        if (static_cast<size_t>(e - p) == n && !memcmp(p, me, n)) return true;
        if (e - p == 1 && *p == '*') all = true;
        p = *e ? e + 1 : e;
    }
    return all && strcmp(me, "WindowServer") != 0;
}

}  // namespace phxvram
