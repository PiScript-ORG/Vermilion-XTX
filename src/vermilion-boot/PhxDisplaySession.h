// SPDX-License-Identifier: MIT
// PhxDisplaySession.h: the one door through which the program that lights the monitors reaches the card (kext b133, user
// client selector 114, root and phxdebug=1). One program at a time; it asks, PhxDisplayGuard.h decides, this file does it.
// When it is done it hands over the table of what it lit (PhxDisplays.h), and the card is asked whether that is true.
//
// Kernel-free: tests/mock/dispguard_test.sh runs this exact code under Display Core itself. The caller holds a lock.
#pragma once
#include "PhxDisplayGuard.h"
#include "PhxDisplays.h"

namespace phxdisp {

enum Op : uint32_t {
    kOpen = 1,      // -> [0] MC address of VRAM [1] VRAM offset of the display processor's room [2] its size [3] version | how much of VRAM the CPU sees, in MiB, << 32
    kWrite = 2,     // [1] register [2] value
    kCommand64 = 3, // struct in: one 64-byte command -> [0] VRAM offset of its place in the queue (the answer comes there) [1] write pointer
    kMemory = 4,    // [1] offset in the room, struct in: bytes
    kWatermarks = 5,// struct in: the watermark table for the power controller, into its fixed place
    kLit = 6,       // struct in: struct phx_displays -> [0] how often a table was taken. A later one may only add monitors at the end
    kClose = 7,
    kDark = 8,      // [1] VRAM offset [2] bytes: zeroes, only in the room for pictures and never where macOS draws
};
constexpr uint32_t kSessionVersion = 1;
enum Result : uint32_t { kDone = 0, kRefused, kNotOpen, kBusy, kBad, kFull, kNotReady };

struct Io {
    void *ctx;
    uint32_t (*rd)(void *ctx, uint32_t reg);
    void (*wr)(void *ctx, uint32_t reg, uint32_t value);
    void (*put)(void *ctx, uint64_t vramOff, const void *bytes, uint32_t len);   // into VRAM, and on to the card before it returns
};
struct Place {              // this driver's map of VRAM, and what has to be true before the first word
    uint64_t mcBase, roomOff, roomSize, watermarkOff, window;
    uint32_t watermarkSize;
    bool ready;             // the card is up and the PSP's memory is where the display processor's firmware needs it
};

struct Session {
    const void *owner;
    Processor cpu;
    uint32_t taken;         // tables taken
    uint32_t why, whyReg, whyValue;   // the last refusal
    const char *notLit;     // what was wrong with the last table, or NULL
    struct phx_displays lit;

    Result refuse(uint32_t w, uint32_t reg, uint32_t value) { why = w; whyReg = reg; whyValue = value; return kRefused; }
    void leave(const void *who) { if (owner == who) owner = nullptr; }   // the monitors stay as they are

    Result run(const void *who, uint32_t op, uint64_t a, uint64_t b, const void *bytes, uint32_t len, uint64_t out[4], const Io &io, const Place &pl) {
        if (op == kOpen) {
            if (owner && owner != who)
                return kBusy;
            if (!pl.ready || !pl.mcBase)
                return kNotReady;
            owner = who;
            cpu.roomMc = pl.mcBase + pl.roomOff;
            cpu.roomSize = pl.roomSize;
            out[0] = pl.mcBase; out[1] = pl.roomOff; out[2] = pl.roomSize; out[3] = kSessionVersion | (pl.window >> 20) << 32;
            return kDone;
        }
        if (owner != who || !who)
            return kNotOpen;
        switch (op) {
        case kWrite: {
            if (a > 0xFFFFFFFFull || b > 0xFFFFFFFFull)
                return kBad;
            const uint32_t reg = static_cast<uint32_t>(a), v = static_cast<uint32_t>(b);
            if (const uint32_t w = regWrite(reg, v, cpu))
                return refuse(w, reg, v);
            if (macosPicture(reg))                // left as it is, without an error: Display Core only repeats what it knows
                return kDone;
            io.wr(io.ctx, reg, v);
            return kDone;
        }
        case kCommand64: {
            if (len != kCommandBytes || !bytes)
                return kBad;
            uint32_t w[16];
            for (unsigned i = 0; i < 16; i++) {   // a copy: what is checked is what is sent
                const uint8_t *p = static_cast<const uint8_t *>(bytes) + 4 * i;
                w[i] = p[0] | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
            }
            if (!cpu.running || !cpu.queueMc)
                return refuse(kState, w[0], 0);
            if (const uint32_t y = command(w))
                return refuse(y, w[0], w[1]);
            const uint32_t at = io.rd(io.ctx, kInbox1Wptr), next = (at + kCommandBytes) % kQueueBytes;
            if (at >= kQueueBytes || at % kCommandBytes)   // also a card that reads as all ones
                return kNotReady;
            if (next == io.rd(io.ctx, kInbox1Rptr))
                return kFull;
            const uint64_t off = cpu.queueMc - pl.mcBase + at;
            io.put(io.ctx, off, w, sizeof(w));
            io.wr(io.ctx, kInbox1Wptr, next);
            out[0] = off; out[1] = next;
            return kDone;
        }
        case kMemory:
            if (!bytes || !len || (len & 3u) || (a & 3u) || a >= pl.roomSize || len > pl.roomSize - a)
                return kBad;
            if (cpu.running)                      // from then on this memory is the processor's
                return refuse(kState, static_cast<uint32_t>(a), len);
            io.put(io.ctx, pl.roomOff + a, bytes, len);
            return kDone;
        case kWatermarks:
            if (!bytes || !len || (len & 3u) || len > pl.watermarkSize)
                return kBad;
            io.put(io.ctx, pl.watermarkOff, bytes, len);
            return kDone;
        case kLit: {
            if (!bytes || len != sizeof(struct phx_displays))
                return kBad;
            const struct phx_displays *t = static_cast<const struct phx_displays *>(bytes);
            if (taken && (notLit = moved(*t)))
                return kRefused;
            if ((notLit = phx_displays_wrong(t, pl.window)) || (notLit = phx_displays_not_lit(t, taken ? lit.n : 0, io.rd, io.ctx)))
                return kRefused;
            lit = *t;
            out[0] = ++taken;
            return kDone;
        }
        case kDark: {
            static const uint32_t zero[256] = {};
            bool room = false;
            for (const auto &r : phx_display_room)
                room |= a >= r.lo && a < r.hi && b <= r.hi - a;
            if (!room || !b || (a & 3u) || (b & 3u) || a >= pl.window || b > pl.window - a)
                return kBad;
            for (unsigned i = 0; taken && i < lit.n; i++) {   // macOS draws there
                const struct phx_display &d = lit.d[i];
                if (phx_display_overlap(a, b, d.a, phx_display_bytes(&d)) || (d.b && phx_display_overlap(a, b, d.b, phx_display_bytes(&d))))
                    return refuse(kState, static_cast<uint32_t>(a), static_cast<uint32_t>(b));
            }
            for (uint64_t at = 0; at < b; at += sizeof(zero))
                io.put(io.ctx, a + at, zero, static_cast<uint32_t>(b - at < sizeof(zero) ? b - at : sizeof(zero)));
            return kDone;
        }
        case kClose:
            leave(who);
            return kDone;
        default:
            return kBad;
        }
    }
    // Which picture a pipe of the table shows is macOS' choice alone (it swaps front and back). Lighting another monitor makes
    // Display Core write the addresses of all pipes again, as they were at the start: a still screen would keep an old picture.
    bool macosPicture(uint32_t reg) const {
        for (unsigned i = 0; taken && i < lit.n; i++) {
            const uint32_t at = 0x3ACA + 0xDC * lit.d[i].pipe;   // HUBPREQn_DCSURF_PRIMARY_SURFACE_ADDRESS, _HIGH
            if (reg == at || reg == at + 1)
                return true;
        }
        return false;
    }
    // macOS keeps drawing where the table told it to: pipe, place and size of a picture stay for the whole boot, in the same
    // order. A monitor that came later is added behind them.
    const char *moved(const struct phx_displays &t) const {
        if (t.version != lit.version || t.n < lit.n || t.n > PHX_DISPLAYS_MAX)
            return "fewer monitors than macOS was told about";
        for (unsigned i = 0; i < lit.n; i++) {
            const struct phx_display &x = t.d[i], &y = lit.d[i];
            if (x.width != y.width || x.height != y.height || x.pitch != y.pitch || x.a != y.a || x.b != y.b || x.pipe != y.pipe)
                return "a picture macOS already draws into would move";
        }
        return nullptr;
    }
};

}  // namespace phxdisp
