// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// phxheads.h: up to four heads from the table of lit monitors (../../vermilion-boot/PhxDisplays.h), the pure pieces. PhxAccel
// builds it (phxfb.cpp, nvrm-accel.cpp) and so does tests/mock/heads_test.sh.
//
// The boot kext hands the table out ("phxDisplays") only when src/display-core lit the monitors in this boot. Entry i is head
// i = IOFBDependentIndex i = place i in the AppleGraphicsDeviceControl list, for the whole boot. A head drives the pipe its
// entry names. With no table everything is as before: head 0 on pipe 0, and head 1 (debug.phxhead2) on pipe 1.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "phxhead.h"
#include "../../vermilion-boot/PhxDisplays.h"
#include "../../vermilion-boot/PhxEdid.h"

namespace phxheads {

static_assert(PHX_DISPLAYS_MAX == phxhead::kMaxHeads, "a head for every entry");

// May head 0 take this table? The boot console it found (w x h, `pitch` bytes a line, `off` bytes into the BAR of barLen
// bytes) has to be entry 0. NULL, or why not: then there is one head, as without a table.
inline const char *unusable(const struct phx_displays &t, uint32_t w, uint32_t h, uint32_t pitch, uint64_t off, uint64_t barLen) {
    if (const char *why = phx_displays_wrong(&t, barLen)) return why;
    const struct phx_display &d = t.d[0];
    if (off) return "the boot console is not at the start of video memory";
    if (d.width != w || d.height != h || d.pitch != pitch) return "entry 0 is not the boot console";
    return nullptr;
}

// The table has got longer (a monitor was plugged in after the start): takes over the new entries. The ones there are never
// change, heads already use them. The entries come before the count: whoever reads n finds them complete.
// barLen as for unusable(). Returns whether there are new ones.
inline bool grow(struct phx_displays &t, const struct phx_displays &now, uint64_t barLen) {
    if (now.n <= t.n || phx_displays_wrong(&now, barLen)) return false;
    for (uint32_t i = 0; i < t.n; i++) {
        const struct phx_display &x = t.d[i], &y = now.d[i];
        if (x.pipe != y.pipe || x.width != y.width || x.height != y.height || x.pitch != y.pitch || x.a != y.a || x.b != y.b) return false;
    }
    for (uint32_t i = t.n; i < now.n; i++) t.d[i] = now.d[i];
    __atomic_store_n(&t.n, now.n, __ATOMIC_RELEASE);
    return true;
}

// A head's one mode (id 1) and its timing
inline phxhead::HeadMode modeOf(const struct phx_display &d) {
    return {1, d.width, d.height, phx_display_mhz(&d), (d.khz + 5) / 10, d.htotal, d.vtotal};
}
inline phxhead::DetailedTiming timingOf(const struct phx_display &d) {
    return {static_cast<uint64_t>(d.khz) * 1000u, d.width, d.htotal - d.width, d.hfp, d.hsync, d.height, d.vtotal - d.height, d.vfp, d.vsync,
            (d.flags & PHX_DISPLAY_HPOS) != 0, (d.flags & PHX_DISPLAY_VPOS) != 0};
}
// One frame in nanoseconds, from the pixel clock itself
inline uint64_t frameNs(const struct phx_display &d) {
    return d.khz ? (static_cast<uint64_t>(d.htotal) * d.vtotal * 1000000u + d.khz / 2) / d.khz : 16666667ull;
}

// The EDID a head serves: the monitor's own when every block of it is sound, else one made from the timing it runs, else
// none (0: the caller's built-in one; macOS needs some EDID). *own says which.
inline uint32_t edidOf(const struct phx_display &d, uint8_t out[PHX_DISPLAY_EDID_MAX], bool *own) {
    *own = false;
    bool ok = d.edid_len >= 128 && d.edid_len <= PHX_DISPLAY_EDID_MAX && d.edid_len % 128 == 0 && phxedid::headerOk(d.edid);
    for (uint32_t b = 0; ok && b < d.edid_len; b += 128) ok = phxedid::blockSumOk(d.edid + b);
    if (ok) {
        for (uint32_t i = 0; i < d.edid_len; i++) out[i] = d.edid[i];
        *own = true;
        return d.edid_len;
    }
    const uint32_t hbs = d.htotal - d.hfp, vbs = d.vtotal - d.vfp;   // counters start with the sync, as optc1_program_timing sets them
    const phxedid::OtgTiming t = {d.htotal - 1, hbs | (hbs - d.width) << 16, d.hsync << 16, (d.flags & PHX_DISPLAY_HPOS) ? 0u : 1u,
                                  d.vtotal - 1, vbs | (vbs - d.height) << 16, d.vsync << 16, (d.flags & PHX_DISPLAY_VPOS) ? 0u : 1u};
    return phxedid::fromOtg(t, phx_display_mhz(&d), out) ? phxedid::kGenLen : 0;
}

// Where the back buffer of a head may be: with a table heads >= 1 have theirs in it (none = frames are copied into the
// picture on screen, which tears). Head 0, and head 1 without a table: the next 2 MiB step after A, in a fixed window.
struct Back { uint64_t off, end; };   // end 0 = none
inline Back backBuffer(const struct phx_displays *t, unsigned head, uint64_t a, uint64_t size) {
    if (t && head) {
        const uint64_t b = head < t->n ? t->d[head].b : 0;
        return b ? Back{b, b + size} : Back{0, 0};
    }
    if (t) {   // the boot kext refuses any other place (PhxScanHead.h cpuPicture)
        const uint64_t b = a ? 0 : phx_display_console_back(size);
        return b ? Back{b, b + size} : Back{0, 0};
    }
    const phxhead::Range w = phxhead::flipBRange(head);
    uint64_t b = (a + size + 0x1fffff) & ~0x1fffffull;
    if (b < w.lo) b = w.lo;
    return b + size > w.hi ? Back{0, 0} : Back{b, b + size};
}

// ---- publishing (debug.phxheads=1) ------------------------------------------------------------------------------------
// One nub after the other, the next only when the framebuffer of the one before is up: IOGraphics and the accelerator walk
// the heads by number and stop at the first that is missing, so a hole would lose every head behind it.
// Ops: State state(i); bool make(i) publishes head i's nub; void drop(i) takes the nub of a head that refused to start back;
// void sleep(ms).
enum State : int { kAbsent = 0, kWaiting, kUp, kFailed };
enum Result : int { kAll = 0, kNoHead0, kNoNub, kRefused, kLate };
// published = the accelerator has its framebuffer, nub = its nub is out, start = the framebuffer's own word (< 0 refused, 1 up,
// 3 starting). Published alone is too early: IOFramebuffer announces itself before PhxAMDFB is done, and the next head
// needs the one before it complete.
constexpr State stateOf(bool published, bool nub, int start) {
    return start < 0 ? kFailed : published && (start == 1 || start == 2) ? kUp : nub || published ? kWaiting : kAbsent;
}
constexpr unsigned kPollMs = 20, kWaitMs = 10000;
template <class Ops>
inline Result publish(unsigned n, Ops &o, unsigned *up) {
    *up = 0;
    if (n < 1 || n > phxhead::kMaxHeads || o.state(0) != kUp) return kNoHead0;
    for (*up = 1; *up < n; ++*up) {
        const unsigned i = *up;
        State s = o.state(i);
        if (s == kAbsent) {
            if (!o.make(i)) return kNoNub;
            s = o.state(i);
        }
        for (unsigned t = 0; s != kUp && s != kFailed && t < kWaitMs; t += kPollMs) { o.sleep(kPollMs); s = o.state(i); }
        if (s == kFailed) { o.drop(i); return kRefused; }
        if (s != kUp) return kLate;     // its nub stays: writing 1 again goes on waiting for it
    }
    return kAll;
}

}  // namespace phxheads
