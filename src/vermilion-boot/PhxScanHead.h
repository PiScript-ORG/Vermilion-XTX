// SPDX-License-Identifier: MIT
/*
 * PhxScanHead.h (kext b136): who may move the picture address of one head's pipe (HUBP), and how. One Head per monitor of the
 * table of lit monitors (PhxDisplays.h); every method is called with that head's lock held. No kernel, no hardware:
 * tests/mock/scanheads_test.sh runs it against a model of the four pipes.
 *
 * There is one writer of a pipe's address at any time, and it is this file:
 *   kCpu   PhxAccel copies the frames; its double buffer flips through cpuFlip(), between the entry's own pictures only.
 *   kGpu   one client (WindowServer's Metal plugin) shows the slots it fills on the GPU. cpuFlip() is refused.
 *   kBack  the client let go, or was taken off. Its last frame stays on the screen until PhxAccel has copied a whole one and
 *          flips to it: never a black or an old picture. Nobody flips within a second = the entry's picture goes up here.
 * The register sequence is Linux's (dcn30_hubp.c hubp3_program_surface_flip_and_addr): flip type, high half, low half (which
 * arms the latch); pending = bit 8, or EARLIEST_INUSE is not yet the address asked for (dcn20_hubp.c hubp2_is_flip_pending).
 */
#pragma once
#include "PhxScanMap.h"

namespace phxscan {

struct Io {
    void *ctx;
    uint32_t (*rd)(void *, uint32_t);
    void (*wr)(void *, uint32_t, uint32_t);
    void (*us)(void *, uint32_t);
    uint64_t (*ns)(void *);
};
// Dwords of BAR5: DCN 3.2 segment 2 (0x34C0) + dcn_3_2_0_offset.h; HUBP and HUBPREQ n are 0xDC apart, OTG n 0x80.
struct Regs {
    uint32_t config, tiling, start, dimension, cntl, pitch, addrLo, addrHi, control, flip, inuseLo, inuseHi, otg, frame;
};
constexpr Regs regs(unsigned pipe) {
    const uint32_t h = 0xDCu * pipe, o = 0x80u * pipe;
    return Regs{0x3AA5 + h, 0x3AA7 + h, 0x3AA9 + h, 0x3AAA + h, 0x3AB3 + h, 0x3AC7 + h, 0x3ACA + h, 0x3ACB + h,
                0x3ADA + h, 0x3ADB + h, 0x3AE4 + h, 0x3AE5 + h, 0x5001 + o, 0x500C + o};
}

constexpr uint32_t kNone = 0xFFFFFFFFu, kFormatArgb8888 = 8, kPending = 1u << 8, kImmediate = 1u << 1;
constexpr uint64_t kIdleNs = 5000000000ull;           // a client that does not call for this long has gone away
constexpr uint64_t kBackNs = 1000000000ull;           // PhxAccel's time to put a whole frame up
constexpr uint64_t kHead0Back = 16 * kMiB;            // head 0's back buffer (phxhead.h flipBRange); the table names none for it

struct Pic {                                          // of the head's entry
    uint32_t pipe, width, height, pitch;
    uint64_t a, b;
};
inline bool same(const Pic &x, const Pic &y) {
    return x.pipe == y.pipe && x.width == y.width && x.height == y.height && x.pitch == y.pitch && x.a == y.a && x.b == y.b;
}
// Slots are named head << 4 | slot, so that one head's name can never mean another head's memory.
constexpr uint32_t tagOf(unsigned head, unsigned slot) { return head << 4 | slot; }

enum Result { kOk, kRefused, kBusy, kNotYours, kNotReady, kBad, kFull };
enum Owner { kCpu, kGpu, kBack };

struct Head {
    unsigned head;
    Owner own;
    const void *who;
    Pic pic;
    uint64_t fb;                                      // the GPU's address of video memory
    bool used[kSlots];
    uint32_t front, pending, ghost;                   // slots, kNone; ghost = a flip that a newer one replaced: the pipe may have taken it
    uint32_t shown, wanted;                           // the surface numbers the client gave with them, 0 = none
    uint64_t lastCall, backAt, frameExt;
    uint32_t frameLast;
    uint64_t presents, latched, replaced, refused, taken, watchdog;
    uint32_t slotPresents[kSlots], slotLatches[kSlots];
    uint64_t slotFrame[kSlots], firstLatch, lastLatch;
    const char *why;                                  // the last refusal or hand-over, for the log

    uint64_t slotMc(unsigned k) const { return fb + slotOffset(head, k); }
    uint64_t plane(const Io &io) const { const Regs r = regs(pic.pipe); return static_cast<uint64_t>(io.rd(io.ctx, r.addrHi) & 0xFFFF) << 32 | io.rd(io.ctx, r.addrLo); }
    uint64_t inuse(const Io &io) const { const Regs r = regs(pic.pipe); return static_cast<uint64_t>(io.rd(io.ctx, r.inuseHi) & 0xFFFF) << 32 | io.rd(io.ctx, r.inuseLo); }
    uint32_t slotAt(uint64_t mc) const { for (unsigned k = 0; k < kSlots; k++) if (mc == slotMc(k)) return k; return kNone; }
    // the pictures the CPU copies into: the entry's, and head 0's back buffer when the console leaves it room (to 48 MiB)
    bool cpuPicture(uint64_t mc) const {
        const uint64_t size = static_cast<uint64_t>(pic.pitch) * pic.height;
        return mc == fb + pic.a || (pic.b && mc == fb + pic.b) || (!head && size <= kHead0Back && mc == fb + kHead0Back);
    }
    uint64_t frames(const Io &io) {
        const uint32_t f = io.rd(io.ctx, regs(pic.pipe).frame) & 0xFFFFFF;
        frameExt += (f - frameLast) & 0xFFFFFF;
        frameLast = f;
        return frameExt;
    }
    void flip(const Io &io, uint64_t mc, bool immediate) const {
        const Regs r = regs(pic.pipe);
        const uint32_t c = io.rd(io.ctx, r.flip);
        io.wr(io.ctx, r.flip, immediate ? c | kImmediate : c & ~kImmediate);
        io.wr(io.ctx, r.addrHi, static_cast<uint32_t>(mc >> 32) & 0xFFFF);
        io.wr(io.ctx, r.addrLo, static_cast<uint32_t>(mc));
    }
    void poll(const Io &io) {                         // whether the flip asked for has happened
        if (pending == kNone || (io.rd(io.ctx, regs(pic.pipe).flip) & kPending) || inuse(io) != slotMc(pending)) return;
        front = pending; pending = ghost = kNone;
        shown = wanted;
        latched++; slotLatches[front]++;
        slotFrame[front] = frames(io);
        lastLatch = io.ns(io.ctx);
        if (!firstLatch) firstLatch = lastLatch;
    }
    Result no(Result r, const char *text) { refused++; why = text; return r; }
    bool holds(const void *w) const { return own == kGpu && who == w; }

    // ---- PhxAccel's side
    // The one way its frames reach the pipe. Refused while a client has the head, and to anything but the head's own pictures.
    Result cpuFlip(const Io &io, uint64_t mc, bool immediate) {
        if (own == kGpu) return kBusy;
        if (!cpuPicture(mc)) return no(kBad, "not a picture of this head");
        flip(io, mc, immediate);
        own = kCpu; front = pending = ghost = kNone; shown = 0;
        return kOk;
    }

    // ---- the client's side
    // `p`: the head's entry now; `free`: the slots may be used (notFree)
    Result acquire(const Io &io, const void *w, unsigned h, const Pic &p, uint64_t vramMc, bool free) {
        if (own == kGpu) return kBusy;
        if (!free) return no(kRefused, "no memory for slots");
        if (static_cast<uint64_t>(p.pitch) * p.height > kSlotBytes) return no(kRefused, "the picture is larger than a slot");
        Head was = *this;
        head = h; pic = p; fb = vramMc;
        const Regs r = regs(p.pipe);
        const char *text = nullptr;
        if ((io.rd(io.ctx, r.otg) & 0x10001u) != 0x10001u || (io.rd(io.ctx, r.cntl) & 1u)) text = "the pipe shows nothing";
        else if ((io.rd(io.ctx, r.config) & 0x7F) != kFormatArgb8888 || (io.rd(io.ctx, r.tiling) & 0x1F) || (io.rd(io.ctx, r.control) & 1u)) text = "the pipe shows another kind of picture";
        else if ((io.rd(io.ctx, r.pitch) & 0x3FFF) + 1 != p.pitch / 4 || (io.rd(io.ctx, r.start) & 0x3FFF3FFFu) ||
                 (io.rd(io.ctx, r.dimension) & 0x3FFF3FFFu) != (p.height << 16 | p.width)) text = "the pipe shows a picture of another size";
        if (text) { *this = was; return no(kRefused, text); }
        const uint64_t at = plane(io);
        const uint32_t k = slotAt(at);                // the last client's frame may still be up (kBack)
        // A flip of the CPU's double buffer may still be on its way (at 60 frames a second there nearly always is one): the
        // first frame of the client simply comes after it.
        if (!cpuPicture(at) && k == kNone) { *this = was; return no(kNotReady, "the pipe shows something unknown"); }
        own = kGpu; who = w;
        for (bool &u : used) u = false;
        front = k; pending = kNone;                   // ghost stays: a slot the last client left behind
        shown = k == kNone ? 0 : was.shown; wanted = 0;
        frameLast = io.rd(io.ctx, r.frame) & 0xFFFFFF; frameExt = 0;
        presents = latched = replaced = refused = 0;
        for (unsigned i = 0; i < kSlots; i++) { slotPresents[i] = slotLatches[i] = 0; slotFrame[i] = 0; }
        firstLatch = lastLatch = 0;
        lastCall = io.ns(io.ctx);
        why = nullptr;
        return kOk;
    }
    Result allocSlot(const Io &io, const void *w, uint32_t width, uint32_t height, uint32_t pitch, uint32_t format, uint64_t offset, unsigned *slot) {
        if (!holds(w)) return kNotYours;
        if (offset || format != kFormatArgb8888 || pitch != pic.pitch || width != pic.width || height != pic.height) return no(kBad, "a slot of another size");
        for (unsigned k = 0; k < kSlots; k++) {
            if (used[k]) continue;
            used[k] = true;
            *slot = k;
            lastCall = io.ns(io.ctx);
            return kOk;
        }
        return kFull;
    }
    // `mine`: the pipe is still this head's (stillMine in phx_scan_heads.cpp)
    Result present(const Io &io, const void *w, uint32_t tag, uint32_t surface, bool mine) {
        if (!holds(w)) return kNotYours;
        const uint32_t k = tag & 15u;
        if (tag >> 4 != head || k >= kSlots || !used[k]) return no(kBad, "not a slot of this head");
        if (!mine) return no(kNotReady, "the monitor is being set up");
        poll(io);
        if (pending != kNone && pending != k) { replaced++; ghost = pending; }   // not on the screen yet: the newest frame wins
        flip(io, slotMc(k), false);
        pending = k; wanted = surface;
        presents++; slotPresents[k]++;
        lastCall = io.ns(io.ctx);
        return kOk;
    }
    // Whether the GPU may write into slot k: neither on the screen nor on its way there, nor a flip the pipe may have taken
    // just before a newer one replaced it (its address shows up in EARLIEST_INUSE a little late).
    bool reusable(const Io &io, unsigned k) const { return used[k] && k != pending && k != front && k != ghost && inuse(io) != slotMc(k) && plane(io) != slotMc(k); }
    void release(const Io &io, const void *w) { if (holds(w)) letGo(io, "the client released it"); }
    // PhxAccel found the screen behind (a frame macOS showed never came up): the client loses the head
    bool take(const Io &io) {
        if (own != kGpu) return false;
        taken++;
        letGo(io, "its frames did not come up");
        return true;
    }
    void letGo(const Io &io, const char *text) {
        why = text;
        own = kBack; who = nullptr;
        backAt = io.ns(io.ctx);
        for (bool &u : used) u = false;
    }
    // Every 50 ms while own != kCpu. false = nothing left to watch.
    bool watch(const Io &io, bool allowed, bool mine) {
        const uint64_t now = io.ns(io.ctx);
        if (own == kGpu) {
            if (!mine) {                              // the pipe belongs to the program that sets it up: not a register is touched
                watchdog++;
                own = kCpu; who = nullptr; front = pending = ghost = kNone; shown = 0;
                for (bool &u : used) u = false;
                why = "the monitor is being set up";
                return false;
            }
            poll(io);
            const uint64_t at = plane(io);
            if (cpuPicture(at) || slotAt(at) != kNone) {
                if (!allowed) { watchdog++; letGo(io, "debug.phxscan=0"); }
                else if (now - lastCall > kIdleNs) { watchdog++; letGo(io, "5 s without a call"); }
            } else {                                  // somebody else moved it: the entry's own picture back up
                watchdog++;
                letGo(io, "the pipe pointed elsewhere");
                home(io, false);
            }
        }
        if (own == kBack) {
            if (!mine || cpuPicture(plane(io))) own = kCpu;
            else if (now - backAt > kBackNs) home(io, false);
        }
        return own != kCpu;
    }
    // The entry's picture up from here. `wait`: until the pipe shows it, at most 50 ms (the PC switches off).
    bool home(const Io &io, bool wait) {
        if (own == kCpu) return true;
        const uint64_t a = fb + pic.a;
        flip(io, a, false);
        own = kCpu; who = nullptr; front = pending = ghost = kNone; shown = 0;
        for (bool &u : used) u = false;
        if (!wait) return true;
        for (int i = 0; i < 500; i++) {
            if (!(io.rd(io.ctx, regs(pic.pipe).flip) & kPending) && inuse(io) == a) return true;
            io.us(io.ctx, 100);
        }
        flip(io, a, true);                            // it never latched at a vblank: at once
        io.us(io.ctx, 1000);
        return inuse(io) == a;
    }
};

}  // namespace phxscan
