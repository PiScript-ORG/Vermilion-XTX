// SPDX-License-Identifier: MIT
// Host test of the EDID made from the lit timing (PhxEdid.h fromOtg) and of the refresh measurement (phxhead.h
// measureFrames / refreshMilliHz). Built and run by edidgen_test.sh against the real headers.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "PhxEdid.h"
#include "phxhead.h"
#include "phxrotate.h"
static int gPass, gFail;
static void check(bool ok, const char *what) { ok ? gPass++ : gFail++; if (!ok) printf("  FAIL  %s\n", what); }
// OTG registers for a mode given as the DTD numbers: what DCN programs (sync starts at 0, blank_end = sync + back porch)
static phxedid::OtgTiming otg(uint32_t w, uint32_t hfp, uint32_t hsw, uint32_t ht, uint32_t h, uint32_t vfp, uint32_t vsw, uint32_t vt, bool hneg, bool vneg) {
    const uint32_t hbs = ht - hfp, vbs = vt - vfp;
    return {ht - 1, hbs | (hbs - w) << 16, hsw << 16, hneg, vt - 1, vbs | (vbs - h) << 16, vsw << 16, vneg};
}
static void good(const char *name, const phxedid::OtgTiming &t, uint32_t mhz, phxhead::DetailedTiming want, uint64_t tolHz, const char *dump) {
    char m[128]; uint8_t e[128]; memset(e, 0xAA, sizeof e);
    const auto is = [&](bool ok, const char *w) { snprintf(m, sizeof m, "%s: %s", name, w); check(ok, m); };
    is(phxedid::fromOtg(t, mhz, e), "made");
    is(phxedid::check(e, 128) == phxedid::kLive, "a valid EDID");
    phxhead::DetailedTiming d{};
    is(phxrot::dtdDecode(e + 54, &d), "the timing decodes");
    is(d.pixelHz + tolHz >= want.pixelHz && d.pixelHz <= want.pixelHz + tolHz, "pixel clock");
    is(d.hActive == want.hActive && d.hBlank == want.hBlank && d.hSyncOffset == want.hSyncOffset && d.hSyncWidth == want.hSyncWidth, "horizontal");
    is(d.vActive == want.vActive && d.vBlank == want.vBlank && d.vSyncOffset == want.vSyncOffset && d.vSyncWidth == want.vSyncWidth, "vertical");
    is(d.hSyncPos == want.hSyncPos && d.vSyncPos == want.vSyncPos, "polarities");
    phxhead::HeadMode one{}; phxhead::DetailedTiming od{};
    is(phxrot::singleMode(e, 128, d.hActive, d.vActive, (t.hTotal & 0x7fff) + 1, (t.vTotal & 0x7fff) + 1, &one, &od), "the driver's one mode finds it");
    is(!e[12] && !e[13] && !e[14] && !e[15] && !e[126], "no serial number, no extension");
    if (dump) { char p[512]; snprintf(p, sizeof p, "%s/%s.edid", dump, name); if (FILE *f = fopen(p, "wb")) { fwrite(e, 1, 128, f); fclose(f); } }
}
struct Sim { double hz, phase, t, over; uint32_t base; };   // a counter stepping at hz, clock t in seconds
static uint32_t simRate(Sim s) {
    uint32_t fr = 0; uint64_t ns = 0;
    const auto frame = [&] { s.t += 1e-6; return (uint32_t)(s.base + (uint32_t)(s.phase + s.hz * s.t)) & 0xffffff; };
    const bool ok = phxhead::measureFrames(frame, [&] { return (uint64_t)(s.t * 1e9); }, [&](unsigned us) { s.t += us * 1e-6; },
                                           [&](unsigned ms) { s.t += ms * 1e-3 + s.over; }, &fr, &ns);
    return ok ? phxhead::refreshMilliHz(fr, ns) : 0;
}
int main(int argc, char **argv) {
    const char *dump = argc > 1 ? argv[1] : nullptr;
    // 1. what Linux's display log and its DRM state say for the same modes on an RX 7900 XTX (register values from the log)
    good("dvi-1440x900", {1903, 1824 | 384u << 16, 0 | 152u << 16, 1, 933, 931 | 31u << 16, 0 | 6u << 16, 0}, 59887, {106500000, 1440, 464, 80, 152, 900, 34, 3, 6, false, true}, 10000, dump);
    good("hdmi-1920x1080", {2199, 2112 | 192u << 16, 0 | 44u << 16, 0, 1124, 1121 | 41u << 16, 0 | 5u << 16, 0}, 60000, {148500000, 1920, 280, 88, 44, 1080, 45, 4, 5, true, true}, 0, dump);
    // 2. other common modes
    good("2560x1440", otg(2560, 48, 32, 2720, 1440, 3, 5, 1481, false, true), 59951, {241500000, 2560, 160, 48, 32, 1440, 41, 3, 5, true, false}, 10000, dump);
    good("3840x2160", otg(3840, 176, 88, 4400, 2160, 8, 10, 2250, false, false), 60000, {594000000, 3840, 560, 176, 88, 2160, 90, 8, 10, true, true}, 0, dump);
    good("1024x768", otg(1024, 24, 136, 1344, 768, 3, 6, 806, true, true), 60004, {65000000, 1024, 320, 24, 136, 768, 38, 3, 6, false, false}, 10000, dump);
    // 3. register files that hold no usable timing: refused, the buffer untouched
    uint8_t e[128], z[128]; memset(z, 0x5C, sizeof z);
    const phxedid::OtgTiming ok = {2199, 2112 | 192u << 16, 44u << 16, 0, 1124, 1121 | 41u << 16, 5u << 16, 0};
    const auto refused = [&](phxedid::OtgTiming t, uint32_t mhz, const char *w) { memcpy(e, z, 128); check(!phxedid::fromOtg(t, mhz, e) && !memcmp(e, z, 128), w); };
    refused({}, 60000, "all zero"); refused({~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u}, 60000, "all ones");
    { auto t = ok; t.hTotal = 2000; refused(t, 60000, "blank start past the total"); }
    { auto t = ok; t.hSync = 0; refused(t, 60000, "no hsync"); }
    { auto t = ok; t.vSync = 60u << 16; refused(t, 60000, "vsync longer than the blank"); }
    refused(ok, 0, "no refresh"); refused(ok, 300000, "refresh out of an EDID's range");
    refused(otg(3840, 176, 88, 4400, 2160, 8, 10, 2250, false, false), 144000, "a pixel clock past the descriptor's 655.35 MHz");
    // 4. any register file: refused, or an EDID that decodes to exactly those registers
    srand(7); unsigned made = 0;
    for (int i = 0; i < 400000; i++) {
        phxedid::OtgTiming t;
        const auto r = [] { return (uint32_t)rand() ^ (uint32_t)rand() << 16; };
        if (i & 1) { const uint32_t hs = 1 + rand() % 200, vs = 1 + rand() % 20, w = 600 + rand() % 3600, h = 380 + rand() % 3800, hf = rand() % 300, vf = rand() % 70;
            t = otg(w, hf, hs, w + hf + hs + rand() % 400, h, vf, vs, h + vf + vs + rand() % 60, rand() & 1, rand() & 1); }
        else t = {r(), r(), r(), r(), r(), r(), r(), r()};
        const uint32_t mhz = 20000 + rand() % 240000; memcpy(e, z, 128);
        if (!phxedid::fromOtg(t, mhz, e)) { if (memcmp(e, z, 128)) { check(false, "random: refused but wrote"); break; } continue; }
        made++; phxhead::DetailedTiming d{};
        const uint32_t ht = (t.hTotal & 0x7fff) + 1, vt = (t.vTotal & 0x7fff) + 1;
        if (phxedid::check(e, 128) || !phxrot::dtdDecode(e + 54, &d) || d.hActive + d.hBlank != ht || d.vActive + d.vBlank != vt ||
            d.hActive != (t.hBlank & 0x7fff) - ((t.hBlank >> 16) & 0x7fff) || d.vActive != (t.vBlank & 0x7fff) - ((t.vBlank >> 16) & 0x7fff) ||
            d.hSyncWidth != ((t.hSync >> 16) & 0x7fff) - (t.hSync & 0x7fff) || d.vSyncWidth != ((t.vSync >> 16) & 0x7fff) - (t.vSync & 0x7fff)) {
            check(false, "random: the EDID is not the registers' timing"); break; }
    }
    check(made > 1000, "random: enough accepted"); printf("  random register files made into an EDID: %u\n", made);
    // 5. the registers are the ones the rest of the driver uses
    const phxhead::OtgRegs R = phxhead::otgRegs(0), Q = phxhead::otgRegs(1); const phxhead::PipeRegs P = phxhead::pipeRegs(0);
    check(R.r[0] == P.hTotal && R.r[4] == P.vTotal && R.r[5] == P.vBlank && Q.r[0] == 0x506A && Q.r[5] == phxhead::pipeRegs(1).vBlank, "register addresses");
    // 6. the refresh: any phase, any sleep overshoot
    const double rates[] = {24.5, 59.887, 59.94, 60.0, 74.973, 143.856, 144.0, 239.76};
    for (double hz : rates) {
        uint32_t lo = ~0u, hi = 0;
        for (int i = 0; i < 4000; i++) {
            const uint32_t m = simRate({hz, (rand() % 10000) / 10000.0, 0, (rand() % 10000) * 1e-6, (i & 1) ? 0xfffffau : 5u});
            if (m < lo) lo = m;
            if (m > hi) hi = m;
        }
        char w[96]; snprintf(w, sizeof w, "refresh %.3f Hz measured %u..%u mHz", hz, lo, hi);
        check(lo + hz >= hz * 1000 && hi <= hz * 1000 + hz, w);   // within 0.1 %
    }
    check(simRate({60.0, 0.3, 0, 0.004, 0}) == 60000 && simRate({144.0, 0.3, 0, 0.004, 0}) == 144000, "exact rates are reported exactly");
    check(simRate({0, 0, 0, 0, 0}) == 0, "a counter that never steps: no rate, no endless wait");
    printf("  RESULT: %d passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
}
