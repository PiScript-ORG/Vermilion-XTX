// SPDX-License-Identifier: MIT
// heads_test.cpp: up to four heads from the table of lit monitors, the real headers of both kexts and of the Metal plugin:
// phxheads.h, phxhead.h, phxrotate.h, phxsurfmap.h, nvmtl_headmap.h. Built and mutated by heads_test.sh.
#include <cstdio>
#include <cstring>
#include "phxheads.h"
#include "phxrotate.h"
#include "phxsurfmap.h"
#include "nvmtl_headmap.h"

static int gPass, gFail;
static void check(bool ok, const char *what) { if (ok) gPass++; else { gFail++; printf("FAIL  %s\n", what); } }
static constexpr uint64_t kWin = 256ull << 20;

static phx_display disp(uint32_t pipe, uint32_t w, uint32_t h, uint32_t khz, uint32_t hfp, uint32_t hs, uint32_t ht, uint32_t vfp, uint32_t vs, uint32_t vt, uint32_t flags) {
    phx_display d; memset(&d, 0, sizeof d);
    d.pipe = pipe; d.width = w; d.height = h; d.pitch = (w * 4 + 255) / 256 * 256; d.khz = khz;
    d.hfp = hfp; d.hsync = hs; d.htotal = ht; d.vfp = vfp; d.vsync = vs; d.vtotal = vt; d.flags = flags;
    return d;
}
// 1080p60 console on pipe 0, 1440p60 on pipe 2, 3440x1440 (pitch 13824) on pipe 1, 1080p144 on pipe 3
static phx_displays table() {
    phx_displays t; memset(&t, 0, sizeof t);
    t.version = PHX_DISPLAYS_VERSION; t.n = 4;
    t.d[0] = disp(0, 1920, 1080, 148500, 88, 44, 2200, 4, 5, 1125, 3);
    t.d[1] = disp(2, 2560, 1440, 241500, 48, 32, 2720, 3, 5, 1481, 1);
    t.d[2] = disp(1, 3440, 1440, 319750, 48, 32, 3600, 3, 10, 1481, 1);
    t.d[3] = disp(3, 1920, 1080, 325080, 8, 32, 2056, 3, 5, 1098, 2);
    phx_displays_place(&t, kWin);
    return t;
}
static void sums(uint8_t *e, uint32_t len) { for (uint32_t b = 0; b < len; b += 128) { uint8_t s = 0; for (int i = 0; i < 127; i++) s = (uint8_t)(s + e[b + i]); e[b + 127] = (uint8_t)-s; } }

static void tables() {
    const phx_displays t = table();
    using phxheads::unusable;
    check(!unusable(t, 1920, 1080, 7680, 0, kWin), "the table of four is taken");
    check(unusable(t, 1920, 1200, 7680, 0, kWin) && unusable(t, 1680, 1080, 7680, 0, kWin) && unusable(t, 1920, 1080, 8192, 0, kWin), "another console: not taken");
    check(unusable(t, 1920, 1080, 7680, 0x100000, kWin), "a console elsewhere in VRAM: not taken");
    phx_displays b = t; b.d[2].pipe = 2;
    check(unusable(b, 1920, 1080, 7680, 0, kWin), "an impossible table: not taken");
    for (unsigned i = 0; i < t.n; i++) {
        const phx_display &d = t.d[i];
        const phxhead::HeadMode m = phxheads::modeOf(d);
        const phxhead::DetailedTiming x = phxheads::timingOf(d);
        check(m.id == 1 && m.w == d.width && m.h == d.height && m.hTotal == d.htotal && m.vTotal == d.vtotal && m.milliHz == phx_display_mhz(&d), "the mode is the entry's");
        check(x.pixelHz == d.khz * 1000ull && x.hActive + x.hBlank == d.htotal && x.vActive + x.vBlank == d.vtotal && x.hSyncOffset == d.hfp && x.hSyncWidth == d.hsync &&
              x.vSyncOffset == d.vfp && x.vSyncWidth == d.vsync && x.hSyncPos == ((d.flags & 1) != 0) && x.vSyncPos == ((d.flags & 2) != 0), "the timing is the entry's");
        const uint32_t one = 1;
        check(phxrot::rotatable(x, i, &one, 1, &m), "a head from the table can be rotated");
        const double ns = 1e6 * d.htotal * d.vtotal / d.khz, got = (double)phxheads::frameNs(d);
        check(got > ns - 1 && got < ns + 1, "the frame time is the pixel clock's");
    }
    check(phxrot::gateOk(0xf) && !phxrot::gateOk(0x10) && phxrot::kGateDefault == 0xf, "rotation on every head, and no more");
    phx_display z{}; check(phxheads::frameNs(z) == 16666667ull, "no clock: 60 Hz");
}
static void growing() {
    const phx_displays all = table();
    phx_displays t = all; t.n = 2; memset(&t.d[2], 0, 2 * sizeof t.d[2]);
    const phx_displays before = t;
    using phxheads::grow;
    check(!grow(t, before, kWin) && t.n == 2, "nothing new");
    phx_displays x = all; x.d[1].pipe = 1; x.d[2].pipe = 2; check(!grow(t, x, kWin) && !memcmp(&t, &before, sizeof t), "a monitor on another pipe: not taken");
    x = all; x.d[1].a = all.d[1].b; x.d[1].b = all.d[1].a; check(!grow(t, x, kWin) && !memcmp(&t, &before, sizeof t), "pictures that moved: not taken");
    x = all; x.d[0].width = 1680; check(!grow(t, x, kWin) && !memcmp(&t, &before, sizeof t), "another size: not taken");
    x = all; x.d[3].a = all.d[1].a; check(!grow(t, x, kWin) && !memcmp(&t, &before, sizeof t), "an impossible table: not taken");
    x = all; x.n = 1; check(!grow(t, x, kWin) && t.n == 2, "one less: not taken");
    x = all; x.n = 3; check(grow(t, x, kWin) && t.n == 3 && !memcmp(&t.d[2], &all.d[2], sizeof t.d[2]), "a third monitor");
    check(grow(t, all, kWin) && t.n == 4 && !memcmp(&t, &all, sizeof t), "and a fourth");
}
static void edids() {
    phx_displays t = table();
    uint8_t out[PHX_DISPLAY_EDID_MAX]; bool own = false;
    phx_display &d = t.d[1];
    check(phxheads::edidOf(d, out, &own) == 128 && !own, "no EDID read: one is made");
    phxhead::DetailedTiming x{};
    check(phxrot::dtdDecode(out + 54, &x) && x.pixelHz == 241500000 && x.hActive == 2560 && x.hBlank == 160 && x.hSyncOffset == 48 && x.hSyncWidth == 32 && x.vActive == 1440 &&
          x.vBlank == 41 && x.vSyncOffset == 3 && x.vSyncWidth == 5 && x.hSyncPos && !x.vSyncPos, "it has the timing the pipe runs");
    phx_display y = t.d[3];
    check(phxheads::edidOf(y, out, &own) == 128 && phxrot::dtdDecode(out + 54, &x) && !x.hSyncPos && x.vSyncPos, "and its polarities");
    for (uint32_t len = 128; len <= 512; len += 128) {   // the monitor's own, up to four blocks
        for (uint32_t i = 0; i < 512; i++) d.edid[i] = (uint8_t)(i * 7 + 3);
        static const uint8_t h[8] = {0, 255, 255, 255, 255, 255, 255, 0}; memcpy(d.edid, h, 8);
        sums(d.edid, 512); d.edid_len = len;
        check(phxheads::edidOf(d, out, &own) == len && own && !memcmp(out, d.edid, len), "the monitor's own EDID, every block");
        d.edid[len - 20] ^= 1;
        check(phxheads::edidOf(d, out, &own) == 128 && !own, "a broken block: not served");
        d.edid[len - 20] ^= 1; d.edid[0] = 1; d.edid[127]--;
        check(phxheads::edidOf(d, out, &own) == 128 && !own, "no EDID header: not served");
        d.edid[0] = 0; d.edid[127]++;
    }
    d.edid_len = 130; check(phxheads::edidOf(d, out, &own) == 128 && !own, "half a block: not served");
    uint8_t *next = reinterpret_cast<uint8_t *>(&t.d[2]), s = 0;   // even when what follows in the table adds up
    for (int i = 0; i < 128; i++) s = (uint8_t)(s + next[i]);
    next[127] = (uint8_t)(next[127] - s);
    d.edid_len = 640; check(phxheads::edidOf(d, out, &own) == 128 && !own, "too long: not served");
    phx_display k = disp(1, 5120, 2160, 900000, 48, 32, 5280, 3, 10, 2222, 1);
    check(phxheads::edidOf(k, out, &own) == 0 && !own, "a timing an EDID descriptor cannot carry: none");
}
static void buffers() {
    const phx_displays t = table();
    for (unsigned i = 1; i < t.n; i++) {
        const uint64_t size = phx_display_bytes(&t.d[i]);
        const phxheads::Back b = phxheads::backBuffer(&t, i, t.d[i].a, size);
        check(t.d[i].b ? b.off == t.d[i].b && b.end == b.off + size : !b.end, "a head's back buffer is its entry's, or none");
    }
    phx_displays u = t; u.d[1].b = 0;
    check(!phxheads::backBuffer(&u, 1, u.d[1].a, 100).end, "no back buffer in the entry: none");
    u = t; u.n = 2; u.d[2].b = 60ull << 20;
    check(!phxheads::backBuffer(&u, 2, 0, 100).end, "beyond the table: none");
    // as before: head 0 in 16-48 MiB, head 1 without a table at 72 MiB
    const uint64_t f = 1920 * 1080 * 4, q = 2560 * 1440 * 4, k = 3840ull * 2160 * 4;
    const phx_displays *const both[] = {nullptr, &t};
    for (const phx_displays *p : both) {
        check(phxheads::backBuffer(p, 0, 0, f).off == 16ull << 20 && phxheads::backBuffer(p, 0, 0, q).off == 16ull << 20, "head 0: 16 MiB");
        check(!phxheads::backBuffer(p, 0, 0, k).end, "head 0 at 2160p: none");
    }
    for (uint64_t size = 1u << 20; size <= 50ull << 20; size += 7680 * 8) {   // both kexts ask the same function; without a table as ever
        const phxheads::Back b = phxheads::backBuffer(&t, 0, 0, size), old = phxheads::backBuffer(nullptr, 0, 0, size);
        if (b.off != phx_display_console_back(size) || b.off != old.off || b.end != old.end || (b.off && b.end != b.off + size)) { check(false, "head 0's back buffer is where the boot kext lets it be"); break; }
    }
    check(!phxheads::backBuffer(&t, 0, 4096, f).end, "a console that is not at the start of the memory: none");
    const phxheads::Back h1 = phxheads::backBuffer(nullptr, 1, 64ull << 20, f);
    check(h1.off == 72ull << 20 && h1.end == h1.off + f && !phxheads::backBuffer(nullptr, 1, 64ull << 20, q).end, "head 1 without a table: 72 MiB, up to 8 MiB");
}
static void registers() {   // dcn_3_2_0_offset.h, segment 2 = 0x34c0
    const phxhead::PipeRegs p = phxhead::pipeRegs(3), q = phxhead::pipeRegs(2);
    const phxhead::FlipRegs f = phxhead::flipRegs(3);
    check(q.otgControl == 0x5101 && q.frame == 0x510c && p.otgControl == 0x5181 && p.pos == 0x518a && p.hubpCntl == 0x3d47 && p.addrLo == 0x3d5e, "pipes 2 and 3");
    check(f.pitch == 0x3d5b && f.flipCtl == 0x3d6f && f.inuseLo == 0x3d78 && f.inuseHi == 0x3d79, "pipe 3's flip registers");
    check(phxhead::kMinRegs > 0x518c && phxhead::kMinRegs * 4 <= 0x100000, "BAR5 bound: past pipe 3, inside 1 MiB");
}
static void agdc() {
    static const uint64_t mask[] = {2, 6, 14, 30};
    for (unsigned n = 1; n <= 4; n++) {
        const phxhead::GpuCaps c = phxhead::agdcCaps(n);
        check(c.portMask == mask[n - 1] && c.countA == n && c.maxFramebuffers == n && c.countB == 1 && c.countC == 1 && c.countD == 1, "AGDC: a port for every head");
    }
    check(phxhead::agdcCaps(5).countA == 4 && phxhead::agdcCaps(0).countA == 1, "AGDC: never more than four, never none");
}
struct Fake {   // NMXAccel's side: when head i comes up (polls after its nub), -1 = refuses, -2 = never
    int when[4]; bool nub[4]; int t[4]; unsigned makes, drops, sleeps, maxOut; bool noNub, order;
    phxheads::State state(unsigned i) {
        if (!i) return phxheads::stateOf(true, false, when[0] == 0 ? 1 : 3);
        if (!nub[i]) return phxheads::stateOf(false, false, 0);
        if (when[i] == -1 && t[i] > 2) return phxheads::stateOf(false, true, -4);
        const bool up = when[i] >= 0 && t[i] >= when[i];
        return phxheads::stateOf(up || t[i] + 1 >= when[i], true, up ? 1 : 3);   // announced one poll before it is done
    }
    bool make(unsigned i) { if (noNub) return false; if (i > 1 && state(i - 1) != phxheads::kUp) order = false; makes++; nub[i] = true; t[i] = 0; return true; }
    void drop(unsigned i) { drops++; nub[i] = false; }
    void sleep(unsigned ms) { sleeps += ms; for (int i = 0; i < 4; i++) if (nub[i]) t[i]++; }
};
static void publishing() {
    using namespace phxheads;
    unsigned up = 9;
    { Fake f{{0, 3, 0, 40}, {}, {}, 0, 0, 0, 0, false, true}; check(publish(4, f, &up) == kAll && up == 4 && f.makes == 3 && f.order && !f.drops, "four heads, each after the one before");
      check(publish(4, f, &up) == kAll && up == 4 && f.makes == 3, "written twice: nothing new"); }
    { Fake f{{0, 1, -1, 1}, {}, {}, 0, 0, 0, 0, false, true}; check(publish(4, f, &up) == kRefused && up == 2 && f.makes == 2 && f.drops == 1 && !f.nub[2] && !f.nub[3], "head 2 refuses: head 3 is not published, no hole");
      f.when[2] = 0; check(publish(4, f, &up) == kAll && up == 4 && f.order, "a second try goes on behind it"); }
    { Fake f{{0, -2, 1, 1}, {}, {}, 0, 0, 0, 0, false, true}; check(publish(3, f, &up) == kLate && up == 1 && f.makes == 1 && !f.drops && f.sleeps == kWaitMs, "head 1 never answers: a bounded wait, its nub stays");
      f.when[1] = f.t[1] + 5; check(publish(3, f, &up) == kAll && up == 3 && f.makes == 2, "it came later: no second nub"); }
    { Fake f{{0, 1, 1, 1}, {}, {}, 0, 0, 0, 0, true, true}; check(publish(2, f, &up) == kNoNub && up == 1, "no nub"); }
    { Fake f{{1, 1, 1, 1}, {}, {}, 0, 0, 0, 0, false, true}; check(publish(4, f, &up) == kNoHead0 && up == 0 && !f.makes, "head 0 not up: nothing"); }
    { Fake f{{0, 1, 1, 1}, {}, {}, 0, 0, 0, 0, false, true}; check(publish(1, f, &up) == kAll && up == 1 && !f.makes, "one monitor: no nub");
      check(publish(0, f, &up) == kNoHead0 && publish(5, f, &up) == kNoHead0 && !f.makes, "no table, or an impossible one"); }
    check(stateOf(true, true, 3) == kWaiting && stateOf(true, true, 1) == kUp && stateOf(true, true, 2) == kUp && stateOf(false, true, 1) == kWaiting && stateOf(false, false, 0) == kAbsent &&
          stateOf(false, true, -2) == kFailed && stateOf(true, false, 0) == kWaiting, "announced is not yet up");
}
static void gate() {
    const uint64_t s = 1000000000ull;
    phxsurfmap::Table t{};
    for (unsigned h = 0; h < 4; h++) for (unsigned k = 0; k < 6; k++) check(phxsurfmap::learn(t, 100 * (h + 1) + k, h, 5 * s) >= 0, "a surface of head 0 to 3 is learned");
    check(phxsurfmap::learn(t, 7, 4, 5 * s) == phxsurfmap::kRefusedHead, "head 4 is refused");
    phxsurfmap::learn(t, 100, 3, 5 * s + 1000);          // on heads 0 and 3
    phxsurfmap::learn(t, 200, 2, 9 * s);                 // moved to head 2 long after
    uint8_t b[phxsurfmap::kBlobMax]; const size_t n = phxsurfmap::exportBlob(t, 10 * s, b, sizeof b);
    static_assert(sizeof b == NVMTL_HM_HDR + NVMTL_HM_MAX * NVMTL_HM_ENT && phxsurfmap::kHeads == NVMTL_HM_HEADS && phxsurfmap::kMax == NVMTL_HM_MAX, "kernel and plugin read the same table");
    nvmtl_hm m;
    check(n && nvmtl_hm_parse(&m, b, n) == 0 && m.n == 24, "24 surfaces of four heads: the plugin reads them");
    check(nvmtl_hm_verdict(&m, 101) == NVMTL_HM_OK && nvmtl_hm_verdict(&m, 201) == NVMTL_HM_OTHER && nvmtl_hm_verdict(&m, 305) == NVMTL_HM_OTHER && nvmtl_hm_verdict(&m, 405) == NVMTL_HM_OTHER, "only head 0's are head 0's");
    check(nvmtl_hm_verdict(&m, 100) == NVMTL_HM_AMBIGUOUS && nvmtl_hm_verdict(&m, 200) == NVMTL_HM_OTHER && nvmtl_hm_verdict(&m, 999) == NVMTL_HM_UNKNOWN, "on two heads at once, moved, unknown");
    b[NVMTL_HM_HDR + 4] = 4; check(nvmtl_hm_parse(&m, b, n) != 0, "a head that cannot be: the table is refused");
    // a missing or refused table
    check(nvmtl_hm_verdict(nullptr, 101) == NVMTL_HM_NOMAP, "no table");
    check(nvmtl_hm_may_present(2, NVMTL_HM_NOMAP, 1) && nvmtl_hm_may_present(2, NVMTL_HM_NOMAP, 0), "one head: presents, as before");
    for (unsigned h = 2; h <= 4; h++) check(!nvmtl_hm_may_present(2, NVMTL_HM_NOMAP, h), "more than one head and no table: nothing on HUBP0");
    check(nvmtl_hm_may_present(0, NVMTL_HM_NOMAP, 2) && nvmtl_hm_may_present(1, NVMTL_HM_OTHER, 2), "off and observe without a table of monitors: as before");
    check(nvmtl_hm_effective(0, 0) == 0 && nvmtl_hm_effective(1, 1) == 1 && nvmtl_hm_effective(2, 0) == 2 && nvmtl_hm_effective(0, 2) == 2 && nvmtl_hm_effective(1, 4) == 2, "heads from the table: always enforced");
    check(nvmtl_hm_heads(1, 1) == 1 && nvmtl_hm_heads(1, 0) == 0 && nvmtl_hm_heads(1, 3) == 2 && nvmtl_hm_heads(1, 15) == 4 && nvmtl_hm_heads(0, 1) > 1, "how many heads; not readable = more than one");
    // the fail-safe
    nvmtl_hm_stats st; memset(&st, 0, sizeof st);
    bool gaveUp = false;
    for (int i = 0; i < 100000; i++) gaveUp |= nvmtl_hm_decide(&st, 2, NVMTL_HM_OTHER, 2) != 0;
    check(!gaveUp && st.refused == 100000 && !st.stalls, "a video on another monitor: every frame refused, and no stall");
    memset(&st, 0, sizeof st); unsigned at = 0;
    for (unsigned i = 1; i <= 1000 && !at; i++) { nvmtl_hm_decide(&st, 2, NVMTL_HM_OTHER, 2); if (nvmtl_hm_decide(&st, 2, NVMTL_HM_UNKNOWN, 2) < 0) at = i; }
    check(at == NVMTL_HM_STALL_REFUSALS && st.stalls == 1, "frames of nobody: the stall still counts, and other heads' frames do not hide it");
    memset(&st, 0, sizeof st); at = 0;
    for (unsigned i = 1; i <= 1000 && !at; i++) if (nvmtl_hm_decide(&st, 2, NVMTL_HM_NOMAP, 4) < 0) at = i;
    check(at == NVMTL_HM_STALL_REFUSALS, "no table for good: the plane goes back to the CPU copy");
    memset(&st, 0, sizeof st);
    for (unsigned i = 0; i < 1000; i++) if (nvmtl_hm_decide(&st, 2, i % 100 ? NVMTL_HM_UNKNOWN : NVMTL_HM_OK, 2) < 0) at = 0;
    check(at != 0, "a presented frame ends the count");
}
int main() {
    tables(); growing(); edids(); buffers(); registers(); agdc(); publishing(); gate();
    printf("RESULT: %d passed, %d failed\n", gPass, gFail);
    return gFail != 0;
}
