// SPDX-License-Identifier: MIT
// Host test of the EDID made from the lit timing (PhxEdid.h fromOtg) and of the refresh measurement (phxhead.h
// measureFrames / refreshMilliHz), and of the driver code around them: edidgen_fn.inc is measureRefresh, head0SingleRate
// and edidFromOtg extracted from phxfb.cpp, run on a simulated register file. Built and run by edidgen_test.sh.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "PhxEdid.h"
#include "phxhead.h"
#include "phxrotate.h"
namespace phxdps {
#include "edidgen_regs.inc"   // PipeRegs and pipeRegs, extracted from PhxDpStream.h
}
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
struct Sim { double hz, phase, t, over, late; uint32_t base; };   // a counter stepping at hz, clock t in seconds
static uint32_t simRate(Sim s, uint32_t px) {
    uint32_t fr = 0; uint64_t ns = 0;
    const auto frame = [&] { s.t += 1e-6; return (uint32_t)(s.base + (uint32_t)(s.phase + s.hz * s.t)) & 0xffffff; };
    const bool ok = phxhead::measureFrames(frame, [&] { return (uint64_t)(s.t * 1e9); },
        [&](unsigned us) { s.t += us * 1e-6; if (s.late > 0 && rand() % 20000 == 0) s.t += s.late; },   // the thread is held up now and then
        [&](unsigned ms) { s.t += ms * 1e-3 + s.over; }, &fr, &ns);
    return ok ? phxhead::refreshMilliHz(fr, ns, px) : 0;
}
// ---- the driver's own functions on a simulated card
constexpr unsigned kRegs = 0x5200;
static uint32_t gReg[kRegs], gSnap[kRegs]; static double gT, gHz; static unsigned gHead; static int gMaps; static uint64_t gMapLen;
static void tick(double s) { gT += s; gReg[phxhead::pipeRegs(gHead).frame] = (uint32_t)(gHz * gT) & 0xffffff; }
static uint64_t mach_absolute_time() { tick(1e-6); return (uint64_t)(gT * 1e9); }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
static void IODelay(unsigned us) { tick(us * 1e-6); }
static void IOSleep(unsigned ms) { tick(ms * 1e-3 + 0.0013); }
struct IOMemoryMap { uint64_t getLength() { return gMapLen; } void *getVirtualAddress() { return gReg; } void release() { gMaps--; } };
static IOMemoryMap gMap;
struct IOPCIDevice { IOMemoryMap *mapDeviceMemoryWithRegister(int) { if (!gMapLen) return nullptr; gMaps++; return &gMap; } };
static IOPCIDevice gPci;
enum { kIOPCIConfigBaseAddress5 = 0x24 };
#define OSSafeReleaseNULL(x) do { if (x) (x)->release(); (x) = nullptr; } while (0)
#define PFBLOG(...) do { if (0) printf(__VA_ARGS__); } while (0)
struct Fb {
    IOPCIDevice *fPCI = &gPci; unsigned fPipe = 0;
    uint8_t fEdid[256]; uint32_t fEdidLen = 256;
    uint64_t fFrameNs = 16666667; uint32_t fRefreshMilliHz = 60000, fHTotal = 0, fVTotal = 0;
    phxhead::HeadMode fSingle = {}; bool fSingleOk = false;
    Fb() { memset(fEdid, 0x77, sizeof fEdid); }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat"
#include "edidgen_fn.inc"
#pragma clang diagnostic pop
};
static void card(unsigned head, const phxedid::OtgTiming &t, double hz, uint64_t len = 0x80000) {
    for (unsigned i = 0; i < kRegs; i++) gReg[i] = 0xDEAD0000u + i;   // any register read by mistake is visibly wrong
    const auto P = phxdps::pipeRegs(head);                            // addresses from the other file, not from phxhead.h
    gReg[P.otgCtl] = 0x10001; gReg[P.hTotal] = t.hTotal; gReg[P.hBlank] = t.hBlank; gReg[P.hSyncA] = t.hSync; gReg[P.hSyncCntl] = t.hSyncCntl;
    gReg[P.vTotal] = t.vTotal; gReg[P.vBlank] = t.vBlank; gReg[P.vSyncA] = t.vSync; gReg[P.vSyncCntl] = t.vSyncCntl;
    gHead = head; gHz = hz; gMapLen = len; gT = (rand() % 100000) * 1e-6; tick(0); memcpy(gSnap, gReg, sizeof gReg);
}
static bool untouched() { gSnap[phxhead::pipeRegs(gHead).frame] = gReg[phxhead::pipeRegs(gHead).frame]; return !memcmp(gSnap, gReg, sizeof gReg) && gMaps == 0; }
static bool still(const Fb &f) { for (uint8_t b : f.fEdid) if (b != 0x77) return false; return f.fEdidLen == 256; }
static void driver() {
    const phxedid::OtgTiming dvi = {1903, 1824 | 384u << 16, 152u << 16, 1, 933, 931 | 31u << 16, 6u << 16, 0};
    const phxedid::OtgTiming hdmi = {2199, 2112 | 192u << 16, 44u << 16, 0, 1124, 1121 | 41u << 16, 5u << 16, 0};
    for (int i = 0; i < 60; i++) {
        const bool d = i & 1; Fb f; card(0, d ? dvi : hdmi, d ? 106.5e6 / (1904 * 934) : 60.0);
        uint8_t want[128]; phxedid::fromOtg(d ? dvi : hdmi, d ? 59887 : 60000, want);
        if (!f.edidFromOtg() || f.fEdidLen != 128 || memcmp(f.fEdid, want, 128)) { check(false, "driver: the EDID of the lit monitor, 128 bytes, the same at every start"); break; }
        if (f.fRefreshMilliHz != (d ? 59887u : 60000u) || f.fHTotal != (d ? 1904u : 2200u) || f.fVTotal != (d ? 934u : 1125u) ||
            f.fFrameNs != 1000000000000ull / f.fRefreshMilliHz) { check(false, "driver: refresh and totals"); break; }
        if (!untouched()) { check(false, "driver: a register was written or a mapping leaked"); break; }
        if (i == 59) check(true, "");
    }
    { Fb f; card(0, hdmi, 60); gReg[0x5001] = gSnap[0x5001] = 0; check(!f.edidFromOtg() && still(f) && untouched(), "driver: OTG0 off, built-in EDID kept"); }
    { Fb f; card(0, hdmi, 0); check(!f.edidFromOtg() && still(f) && untouched(), "driver: the counter does not step, built-in EDID kept"); }
    { Fb f; card(0, hdmi, 5); check(!f.edidFromOtg() && still(f) && untouched(), "driver: a rate out of range, built-in EDID kept"); }
    { Fb f; auto t = hdmi; t.hSync = 0; card(0, t, 60); check(!f.edidFromOtg() && still(f) && untouched(), "driver: unusable timing, built-in EDID kept"); }
    { Fb f; card(0, hdmi, 60, 0x1000); check(!f.edidFromOtg() && still(f) && untouched(), "driver: a short register window, built-in EDID kept"); }
    { Fb f; card(0, hdmi, 60, 0); check(!f.edidFromOtg() && still(f) && untouched(), "driver: no register window, built-in EDID kept"); }
    { Fb f; f.fPipe = 1; card(1, dvi, 106.5e6 / (1904 * 934)); f.measureRefresh(); check(f.fRefreshMilliHz == 59887 && f.fHTotal == 1904 && untouched(), "driver: a head on pipe 1 measures OTG1"); }
    const auto adopt = [](uint32_t measured, uint32_t named, bool ok) { Fb f; f.fRefreshMilliHz = measured; f.fFrameNs = 1; f.fSingle.milliHz = named; f.fSingleOk = ok; f.head0SingleRate(); return f; };
    check(adopt(59951, 59950, true).fRefreshMilliHz == 59950 && adopt(59951, 59950, true).fFrameNs == 1000000000000ull / 59950, "driver: the EDID timing's own rate is reported");
    check(adopt(75000, 60000, true).fRefreshMilliHz == 75000 && adopt(60000, 75000, true).fFrameNs == 1, "driver: not when the panel runs at another rate");
    check(adopt(59951, 59950, false).fRefreshMilliHz == 59951 && adopt(59951, 0, true).fRefreshMilliHz == 59951, "driver: not without a named mode");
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
    for (int i = 0; i < 150000; i++) {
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
    // 5. the registers are the ones PhxDpStream.h programs, on every pipe
    for (unsigned n = 0; n < 4; n++) {
        const phxhead::OtgRegs R = phxhead::otgRegs(n); const auto P = phxdps::pipeRegs(n);
        check(R.r[0] == P.hTotal && R.r[1] == P.hBlank && R.r[2] == P.hSyncA && R.r[3] == P.hSyncCntl && R.r[4] == P.vTotal &&
              R.r[5] == P.vBlank && R.r[6] == P.vSyncA && R.r[7] == P.vSyncCntl, "register addresses");
    }
    // 6. the refresh: one value per mode at any phase and sleep overshoot, also when the thread is held up now and then
    const struct { uint32_t ht, vt; double clk; uint32_t want; } modes[] = {
        {2200, 1125, 148.5e6, 60000}, {1904, 934, 106.5e6, 59887}, {2720, 1481, 241.5e6, 59951}, {2080, 1235, 154e6, 59950}, {2240, 1089, 146.25e6, 59954},
        {3600, 1481, 319.75e6, 59973}, {4400, 2250, 594e6, 60000}, {4000, 2222, 533.25e6, 59997}, {2200, 1125, 148.5e6 / 1.001, 59940}, {1344, 806, 65e6, 60004},
        {2720, 1525, 597.25e6, 143985}, {2056, 1100, 325.67e6, 0}, {1000, 1000, 24.5e6, 24500}, {1688, 1066, 135e6, 75025}};
    for (const auto &m : modes) {
        uint32_t lo = ~0u, hi = 0;
        for (int i = 0; i < 600; i++) {
            const uint32_t v = simRate({m.clk / (m.ht * m.vt), (rand() % 10000) / 10000.0, 0, (rand() % 10000) * 1e-6, i % 3 ? 0 : (rand() % 3000) * 1e-6, (i & 1) ? 0xfffffau : 5u}, m.ht * m.vt);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        // want 0: a clock on neither grid (it comes from an EDID, whose timing then names the rate): close, not one value
        char w[128]; snprintf(w, sizeof w, "%ux%u at %.3f MHz: one refresh at every start (%u..%u mHz, want %u)", m.ht, m.vt, m.clk / 1e6, lo, hi, m.want);
        check(m.want ? lo == m.want && hi == m.want : lo + 40.0 >= m.clk * 1000 / (m.ht * m.vt) && hi <= m.clk * 1000 / (m.ht * m.vt) + 40.0, w);
    }
    check(simRate({0, 0, 0, 0, 0, 0}, 2475000) == 0, "a counter that never steps: no rate, no endless wait");
    check(phxhead::refreshMilliHz(3, 50000000, 2475000) == 0 && phxhead::refreshMilliHz(12, 0, 2475000) == 0 && phxhead::refreshMilliHz(12, 200000000, 0) == 0, "too few frames, no time, no raster: no rate");
    // 7. the driver's own code
    driver();
    printf("  RESULT: %d passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
}
