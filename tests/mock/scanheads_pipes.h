// SPDX-License-Identifier: MIT
// scanheads_pipes.h: the four pipes of the display engine as far as GPU present touches them: registers, a flip that is taken at
// the next vblank, EARLIEST_INUSE. Any write to a register that is not one of a pipe's three flip registers is counted.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include "PhxScanHead.h"

struct Pipes {
    std::map<uint32_t, uint32_t> reg;
    uint64_t now = 1000000000ull, slept = 0;
    unsigned foreign = 0, writes[4] = {};
    bool dead[4] = {};                               // takes no flip
    static constexpr uint64_t kFb = 0x8000000000ull;
    static uint32_t rd(void *c, uint32_t r) { return static_cast<Pipes *>(c)->reg[r]; }
    static void wr(void *c, uint32_t r, uint32_t v) {
        Pipes &p = *static_cast<Pipes *>(c);
        for (unsigned i = 0; i < 4; i++) {
            const phxscan::Regs q = phxscan::regs(i);
            if (r != q.flip && r != q.addrHi && r != q.addrLo) continue;
            p.writes[i]++;
            if (r == q.flip) { p.reg[r] = (v & ~phxscan::kPending) | (p.reg[r] & phxscan::kPending); return; }
            p.reg[r] = v;
            if (r == q.addrLo) { p.reg[q.flip] |= phxscan::kPending; if (p.reg[q.flip] & phxscan::kImmediate) p.latch(i); }
            return;
        }
        p.foreign++;
        p.reg[r] = v;
    }
    static void us(void *c, uint32_t n) { Pipes &p = *static_cast<Pipes *>(c); p.now += n * 1000ull; p.slept += n; if (p.slept % 16000 < n) p.vblank(); }
    static uint64_t ns(void *c) { return static_cast<Pipes *>(c)->now; }
    phxscan::Io io() { return {this, rd, wr, us, ns}; }
    void latch(unsigned i) {
        const phxscan::Regs q = phxscan::regs(i);
        if (dead[i]) return;
        reg[q.inuseHi] = reg[q.addrHi]; reg[q.inuseLo] = reg[q.addrLo]; reg[q.flip] &= ~phxscan::kPending;
    }
    void vblank() { for (unsigned i = 0; i < 4; i++) { const phxscan::Regs q = phxscan::regs(i); reg[q.frame] = (reg[q.frame] + 1) & 0xFFFFFF; if (reg[q.flip] & phxscan::kPending) latch(i); } }
    uint64_t up(unsigned pipe) { const phxscan::Regs q = phxscan::regs(pipe); return static_cast<uint64_t>(reg[q.inuseHi]) << 32 | reg[q.inuseLo]; }
    void light(const phxscan::Pic &p) {              // as Display Core leaves a pipe
        const phxscan::Regs q = phxscan::regs(p.pipe);
        reg[q.otg] = 0x10001; reg[q.cntl] = 0; reg[q.config] = 8; reg[q.tiling] = 0; reg[q.control] = 0; reg[q.start] = 0;
        reg[q.dimension] = p.height << 16 | p.width; reg[q.pitch] = p.pitch / 4 - 1;
        reg[q.addrHi] = reg[q.inuseHi] = static_cast<uint32_t>((kFb + p.a) >> 32); reg[q.addrLo] = reg[q.inuseLo] = static_cast<uint32_t>(kFb + p.a);
    }
};
