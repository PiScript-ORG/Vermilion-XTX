// SPDX-License-Identifier: MIT
// Host test of the display door of the boot kext (PhxDisplaySession.h, PhxDisplayGuard.h): the kext's own code on a simulated
// register file. Whether AMD's Display Core gets through it is tested next to it (src/display-core). NO hardware.
#include "PhxDisplaySession.h"
#include <cstdio>
#include <cstring>
#include <vector>
using namespace phxdisp;

static int passed, failed;
static void ok(const char *what, bool c) { c ? passed++ : failed++; if (!c) printf("FAIL  %s\n", what); }

static constexpr uint64_t kMc = 0x8000000000ull, kRoom = 146ull << 20, kRoomSize = 2ull << 20, kWm = (145ull << 20) - 4096;
static uint32_t reg[0x20000];
static std::vector<uint8_t> vram(256u << 20);
static unsigned writes, stores;
static uint32_t rd(void *, uint32_t r) { return r < 0x20000 ? reg[r] : ~0u; }
static void wr(void *, uint32_t r, uint32_t v) { writes++; if (r < 0x20000) reg[r] = v; }
static void put(void *, uint64_t off, const void *p, uint32_t n) { stores++; if (off + n <= vram.size()) memcpy(&vram[off], p, n); else printf("FAIL  a write beyond the window\n"), failed++; }
static const Io io{nullptr, rd, wr, put};
static Place place{kMc, kRoom, kRoomSize, kWm, 256ull << 20, 4096, true};
static Session s;
static const int me = 0, other = 0;
static uint64_t out[4];

static Result run(const void *who, uint32_t op, uint64_t a = 0, uint64_t b = 0, const void *p = nullptr, uint32_t n = 0) { return s.run(who, op, a, b, p, n, out, io, place); }
static bool goes(uint32_t r, uint32_t v) { const unsigned w = writes; return run(&me, kWrite, r, v) == kDone && writes == w + 1 && reg[r] == v; }
static bool refused(uint32_t r, uint32_t v, uint32_t why) {
    const unsigned w = writes; const uint32_t was = r < 0x20000 ? reg[r] : 0;
    return run(&me, kWrite, r, v) == kRefused && writes == w && (r >= 0x20000 || reg[r] == was) && s.why == why && s.whyReg == r && s.whyValue == v;
}
static void fresh() { s = Session{}; memset(reg, 0, sizeof(reg)); writes = stores = 0; place.ready = true; place.window = 256ull << 20; }
static bool window(unsigned n, uint64_t mc, uint32_t size) {   // CW3 + n as dmub_dcn32_setup_windows programs it
    const uint32_t base = 0x63000000u + (n << 24);
    bool g = goes(kCwOffset + 2 * n, static_cast<uint32_t>(mc)) && goes(kCwOffset + 2 * n + 1, static_cast<uint32_t>(mc >> 32)) && goes(kCwBase + n, base);
    return g && run(&me, kWrite, kCwTop + n, 0x80000000u | (base + size)) == kDone;
}
static bool started() {
    return window(1, kMc + kRoom + 0x10000, 0x4000) && goes(kInbox1Base, kQueueBase) && goes(kInbox1Size, kQueueBytes) && goes(kInbox1Wptr, 0) && goes(kCntl2, 0);
}
static Result send(uint32_t w0, uint32_t w1 = 0, uint32_t w2 = 0) { const uint32_t w[16] = {w0, w1, w2}; return run(&me, kCommand64, 0, 0, w, 64); }

int main() {
    // who may use it, and when
    fresh();
    ok("nothing without opening it", run(&me, kWrite, 0x5001, 1) == kNotOpen && run(&me, kMemory, 0, 0, "abcd", 4) == kNotOpen && run(nullptr, kWrite, 0x5001, 1) == kNotOpen && !writes && !stores);
    place.ready = false; ok("not before the card is up", run(&me, kOpen) == kNotReady && run(&me, kWrite, 0x5001, 1) == kNotOpen); place.ready = true;
    ok("open", run(&me, kOpen) == kDone && out[0] == kMc && out[1] == kRoom && out[2] == kRoomSize && out[3] == (kSessionVersion | 256ull << 32));
    ok("one at a time", run(&other, kOpen) == kBusy && run(&other, kWrite, 0x5001, 1) == kNotOpen);
    s.leave(&other); ok("somebody else going changes nothing", goes(0x5001, 1));
    ok("closed is closed", run(&me, kClose) == kDone && run(&me, kWrite, 0x5001, 1) == kNotOpen && run(&other, kOpen) == kDone);
    fresh(); run(&me, kOpen); s.leave(&me); ok("a program that dies", run(&other, kOpen) == kDone);

    // registers
    fresh(); run(&me, kOpen);
    ok("display registers", goes(0x0052, 1) && goes(0x0124, 2) && goes(0x4FEA, 3) && goes(0x3ACA, 4) && goes(0x054B + 0x5000, 5) && goes(0x9F5B, 6));
    unsigned open = 0, in = 0;
    for (const Range &r : kRegs) { in += r.last - r.first + 1; if (r.last < r.first || (&r != kRegs && r.first <= (&r)[-1].last)) failed++, printf("FAIL  the table is not sorted\n"); }
    for (uint32_t r = 0; r < 0x40000; r++) open += (r < kRegion5Offset || r > kCntl2) && listed(r);
    ok("the list and nothing else", open == in && in > 1000 && in < 1200);
    // the parts of the card this can never be about: everything beyond the display controller
    bool beyond = true; for (uint32_t r = 0xA000; r < 0x20000; r++) { Processor p{}; beyond &= regWrite(r, 1, p) != kOk; } ok("nothing outside the display controller", beyond);
    for (uint32_t r : {0x0Eu, 0x0Fu, 0x1260u, 0xA900u, 0x16063u, 0x16282u, 0x16600u, 0x168E0u, 0x16840u, 0x16C00u, 0x1A8EEu, 0x3935u, 0x3643u, 0x3660u, 0x3665u, 0x3700u, 0xFFFFFFFFu})
        ok("another block, or another window", refused(r, 0x12345678, kRegister));
    ok("the power controller's mailbox", refused(0x16273, 0, kMailbox) && refused(0x16274, 0, kMailbox) && refused(0x1628A, 9, kMailbox));
    ok("arguments beyond 32 bits", run(&me, kWrite, 0x100005001ull, 1) == kBad && run(&me, kWrite, 0x5001, 1ull << 32) == kBad);

    // the display processor's windows
    fresh(); run(&me, kOpen);
    const uint64_t r0 = kMc + kRoom;
    ok("windows onto its room", window(0, r0, 0x10000) && window(1, r0 + 0x10000, 0x4000) && window(2, r0 + 0x14000, 0x10000) && window(3, r0 + kRoomSize - 0x10001, 0x10000));
    ok("not beyond its end", !window(3, r0 + kRoomSize - 0x10000, 0x10000) && s.why == kWindow && !window(3, r0 + kRoomSize, 0x100));
    ok("nor before its start", !window(0, r0 - 0x100, 0x1000) && !window(0, 0, 0x1000) && !window(0, kMc, 0x1000) && !window(0, r0 + (1ull << 32), 0x1000) && !window(0, ~0xFFFull, 0x2000));
    ok("a window without size", !window(0, r0, 0));
    ok("window addresses are fixed", refused(kCwBase, 0x60000000, kWindow) && refused(kCwBase + 1, 0x65000000, kWindow));
    ok("closing one is fine", goes(kCwTop, 0));
    fresh(); run(&me, kOpen); ok("a window without its address", refused(kCwTop, 0x83001000, kWindow) && goes(kCwOffset, static_cast<uint32_t>(r0)) && goes(kCwOffset + 1, static_cast<uint32_t>(r0 >> 32)) && refused(kCwTop, 0x80000100, kWindow));
    ok("the trace window", goes(kRegion5Offset, static_cast<uint32_t>(r0)) && goes(kRegion5OffsetHigh, static_cast<uint32_t>(r0 >> 32)) && goes(kRegion5Top, 0x8000FFFF) && refused(kRegion5Top, 0x80200000, kWindow) && goes(kRegion5Top, 0));

    // starting it, and its queue
    fresh(); run(&me, kOpen);
    ok("no start without a queue", refused(kCntl2, 0, kQueue) && goes(kCntl2, 1));
    ok("a queue too small", !window(1, r0, 0x3FFF) && s.why == kQueue);
    // an open window that is moved: seen when the processor is to start
    fresh(); run(&me, kOpen); ok("started with its windows in place", window(0, r0, 0x10000) && window(2, r0 + 0x14000, 0x10000) && started() && goes(kCntl2, 1));
    ok("an open window moved away", goes(kCwOffset + 4, 0xFC000000) && goes(kCwOffset + 5, 0x85) && refused(kCntl2, 0, kWindow)); ok("still stopped", !s.cpu.running);
    ok("closed: nobody minds", goes(kCwTop + 2, 0) && goes(kCntl2, 0) && s.cpu.running);
    fresh(); run(&me, kOpen); ok("the trace window moved away", started() && goes(kCntl2, 1) && goes(kRegion5Offset, static_cast<uint32_t>(r0)) && goes(kRegion5OffsetHigh, static_cast<uint32_t>(r0 >> 32)) && goes(kRegion5Top, 0x8000FFFF) && goes(kCntl2, 0) && goes(kCntl2, 1) &&
       goes(kRegion5OffsetHigh, 0x85) && refused(kCntl2, 0, kWindow));
    fresh(); run(&me, kOpen);
    ok("the queue's own place and size", refused(kInbox1Base, 0x64002000, kQueue) && refused(kInbox1Size, 0x4000, kQueue) && refused(kInbox1Wptr, 0x40, kQueue));
    ok("no command before it runs", send(0x0C010006) == kRefused && s.why == kState && !stores);
    ok("memory before it runs", run(&me, kMemory, 0x100, 0, "abcdefgh", 8) == kDone && !memcmp(&vram[kRoom + 0x100], "abcdefgh", 8));
    ok("only its memory", run(&me, kMemory, kRoomSize - 4, 0, "abcdefgh", 8) == kBad && run(&me, kMemory, kRoomSize, 0, "abcd", 4) == kBad && run(&me, kMemory, ~0ull - 3, 0, "abcdefgh", 8) == kBad &&
       run(&me, kMemory, 2, 0, "abcd", 4) == kBad && run(&me, kMemory, 0, 0, "abc", 3) == kBad && run(&me, kMemory, 0, 0, "", 0) == kBad && stores == 1);
    ok("started", started() && s.cpu.running);
    ok("then its memory is its own", run(&me, kMemory, 0x100, 0, "abcd", 4) == kRefused && refused(kCwOffset, 0, kState) && refused(kInbox1Wptr, 0, kState) && refused(kCwTop + 1, 0x84004000, kState));
    ok("a command goes into the queue", send(0x0C010006, 0x11, 0x22) == kDone && out[0] == kRoom + 0x10000 && out[1] == 64 && reg[kInbox1Wptr] == 64 && vram[out[0]] == 6 && vram[out[0] + 4] == 0x11 && vram[out[0] + 8] == 0x22);
    { const unsigned p = stores; ok("a forbidden one does not", send(0x04000003, 0x5001) == kRefused && s.why == kCommand && stores == p && reg[kInbox1Wptr] == 64); }
    reg[kInbox1Wptr] = kQueueBytes - 64; reg[kInbox1Rptr] = 64;
    ok("round the end", send(0x0C010006) == kDone && out[0] == kRoom + 0x10000 + kQueueBytes - 64 && reg[kInbox1Wptr] == 0);
    ok("a full queue", send(0x0C010006) == kFull && reg[kInbox1Wptr] == 0);
    for (uint32_t bad : {~0u, 0x2000u, 0x20u}) { reg[kInbox1Wptr] = bad; const unsigned p = stores; ok("a card that has gone", send(0x0C010006) == kNotReady && stores == p); }
    reg[kInbox1Wptr] = 0;
    { const uint32_t w[16] = {0x0C010006}; ok("one whole command", run(&me, kCommand64, 0, 0, w, 60) == kBad && run(&me, kCommand64, 0, 0, nullptr, 64) == kBad); }
    ok("interrupt commands", goes(kGpint, 0) && goes(kGpint, 0x10010000) && goes(kGpint, 0x10020000) && goes(kGpint, 0x10080003) && refused(kGpint, 0x10090000, kInterrupt) && refused(kGpint, 0x10650000, kInterrupt) &&
       refused(kGpint, 0x00020000, kInterrupt) && refused(kGpint, 0x20010000, kInterrupt));
    ok("stopped, its memory is ours again", goes(kCntl2, 1) && run(&me, kMemory, 0, 0, "abcd", 4) == kDone);
    ok("moving the queue takes it away", goes(kCwOffset + 2, 0) && refused(kCntl2, 0, kQueue));

    // commands
    struct { const char *what; uint32_t w[4]; uint32_t why; } cmd[] = {
        {"feature question", {0x0C010006}, kOk}, {"stream setup, HDMI 148.5 MHz", {0x0C000080, 0x04030F03, 0x3A02}, kOk}, {"stream setup, DisplayPort", {0x0C000080, 0x04000F00, 0x3A02, 0x1E00}, kOk},
        {"transmitter on", {0x3C000180, 0x04030103, 0x3A02, 1}, kOk}, {"transmitter off", {0x3C000180, 0x00030003, 0, 1}, kOk}, {"voltage levels", {0x3C000180, 0x04110B00, 81000, 4}, kOk},
        {"pixel clock", {0x10000280, 0x0016A8C8, 0x00032017}, kOk}, {"power gating", {0x04000380, 3}, kOk}, {"memory clock switch", {0x3400004C}, kOk}, {"cache", {0x0200014B}, kOk}, {"backlight off", {0x08000542, 1, 1}, kOk},
        {"no such type", {0x04000001, 0x5001, ~0u}, kCommand}, {"register writes by the processor", {0x04000003, 0x5001, 1}, kCommand}, {"register wait", {0x04000004}, kCommand}, {"panel power", {0x04000F80}, kCommand},
        {"panel control", {0x0400004A}, kCommand}, {"backlight level", {0x08000242, 1}, kCommand}, {"AUX by the processor", {0x04000046}, kCommand}, {"domain control", {0x04001C80}, kCommand},
        {"a sixth output", {0x3C000180, 0x04030105, 100}, kCommand}, {"a sixth encoder", {0x0C000080, 0x04030F05, 100}, kCommand}, {"panel backlight through the transmitter", {0x3C000180, 0x04030303, 100}, kCommand},
        {"another encoder action", {0x0C000080, 0x04031003, 100}, kCommand}, {"an impossible symbol clock", {0x3C000180, 0x04030103, 81001}, kClock}, {"an impossible pixel clock", {0x10000280, 22000001, 0x17}, kClock},
        {"an impossible stream clock", {0x0C000080, 0x04030F03, 220001}, kClock}, {"chained", {0x0C020006}, kCommand}, {"an answered one", {0x3C010180, 0x04030103, 100}, kCommand}, {"wrong length", {0x38000180, 0x04030103, 100}, kCommand},
        {"nine lanes", {0x3C000180, 0x09030103, 100}, kCommand}, {"reserved bits", {0x8C000080, 0x04030F03, 100}, kCommand},
    };
    for (const auto &c : cmd) { uint32_t w[16] = {}; memcpy(w, c.w, sizeof(c.w)); ok(c.what, command(w) == c.why); }
    unsigned types = 0; for (uint32_t t = 0; t < 256; t++) for (uint32_t sub = 0; sub < 256; sub++) { uint32_t w[16] = {0x3C000000u | sub << 8 | t}; types += command(w) == kOk; w[0] = 0x04000000u | sub << 8 | t; types += command(w) == kOk; }
    ok("few kinds pass at all", types == 2 * (1 + 2 + 3) + 1 + 1);

    // the watermark table has one place
    fresh(); run(&me, kOpen);
    { static uint8_t t[8192]; memset(t, 7, sizeof(t)); ok("watermarks", run(&me, kWatermarks, 0, 0, t, 112) == kDone && vram[kWm] == 7 && vram[kWm + 111] == 7 && run(&me, kWatermarks, 0, 0, t, 4100) == kBad && run(&me, kWatermarks, 0, 0, t, 0) == kBad); }

    { const uint64_t lo = phx_display_room[0].lo; memset(&vram[lo], 9, 8192);
      ok("a dark picture", run(&me, kDark, lo, 5000) == kDone && !vram[lo] && !vram[lo + 4999] && vram[lo + 5000] == 9);
      ok("only where pictures go", run(&me, kDark, 0, 4096) == kBad && run(&me, kDark, kRoom, 4096) == kBad && run(&me, kDark, lo - 4096, 8192) == kBad && run(&me, kDark, phx_display_room[0].hi - 4096, 8192) == kBad &&
         run(&me, kDark, lo, 0) == kBad && run(&me, kDark, lo + 2, 4) == kBad && run(&me, kDark, lo, ~0ull - 3) == kBad && run(&me, kDark, ~0ull - 3, 4) == kBad);
      place.window = 60ull << 20; ok("and the CPU reaches", run(&me, kDark, 59ull << 20, 2ull << 20) == kBad); place.window = 256ull << 20; }

    // the table of lit monitors: only when it is true, and macOS' pictures do not move any more
    static struct phx_displays t; memset(&t, 0, sizeof(t)); t.version = PHX_DISPLAYS_VERSION; t.n = 2;
    t.d[0] = {.pipe = 0, .width = 1920, .height = 1080, .pitch = 7680, .khz = 148500, .hfp = 88, .hsync = 44, .htotal = 2200, .vfp = 4, .vsync = 5, .vtotal = 1125, .flags = 3, .a = 0, .b = 0, .edid_len = 0, .reserved = 0, .edid = {}};
    t.d[1] = {.pipe = 1, .width = 1440, .height = 900, .pitch = 5888, .khz = 106500, .hfp = 80, .hsync = 152, .htotal = 1904, .vfp = 3, .vsync = 6, .vtotal = 934, .flags = 2, .a = 0, .b = 0, .edid_len = 0, .reserved = 0, .edid = {}};
    phx_displays_place(&t, 256ull << 20);
    const auto lit = [&](unsigned n) { return run(&me, kLit, 0, 0, &t, n) == kDone; };
    ok("a card that does nothing of it", !lit(sizeof(t)) && s.notLit && !s.taken);
    reg[0x3935] = 0x8000;
    for (unsigned i = 0; i < 2; i++) { const struct phx_display &d = t.d[i]; const uint32_t o = 0x80 * i, h = 0xDC * i;
        reg[0x5001 + o] = 0x10001; reg[0x4FEA + o] = d.htotal - 1; reg[0x4FEF + o] = d.vtotal - 1; reg[0x3AAA + h] = d.height << 16 | d.width; reg[0x3AC7 + h] = d.pitch / 4 - 1;
        reg[0x3ACA + h] = static_cast<uint32_t>(d.a); reg[0x3ACB + h] = 0x80; }
    ok("a true one", lit(sizeof(t)) && out[0] == 1 && s.lit.n == 2 && !s.notLit); ok("of the right size", !lit(sizeof(t) - 4) && !lit(4096));
    { const struct phx_display &d = t.d[1]; const uint64_t n = phx_display_bytes(&d), end = d.b + phx_display_round(n);
      ok("no darkness where macOS draws", run(&me, kDark, d.a, 4096) == kRefused && run(&me, kDark, d.b, 4096) == kRefused && run(&me, kDark, d.a + n - 4, 4) == kRefused && run(&me, kDark, d.b + n - 4, 8) == kRefused &&
         run(&me, kDark, d.a - 4, 8) != kDone);
      ok("but next to it", run(&me, kDark, end, 4096) == kDone); }
    ok("the same again", lit(sizeof(t)) && out[0] == 2);
    t.d[1].a += 65536; reg[0x3ACA + 0xDC] += 65536; ok("a moved picture", !lit(sizeof(t)) && s.notLit && strstr(s.notLit, "move") && s.lit.d[1].a != t.d[1].a);
    t.d[1].a -= 65536; reg[0x3ACA + 0xDC] -= 65536; t.n = 1; ok("a monitor less", !lit(sizeof(t)));
    t.n = 2; t.d[1].pipe = 2; ok("another pipe", !lit(sizeof(t)) && strstr(s.notLit, "move")); t.d[1].pipe = 1;
    reg[0x3ACA] = 0x01000000; ok("macOS has flipped", lit(sizeof(t)));
    { const unsigned n = stores; ok("and Display Core does not flip back", run(&me, kWrite, 0x3ACA, 0) == kDone && run(&me, kWrite, 0x3ACB, 0x81) == kDone && run(&me, kWrite, 0x3BA6, 0) == kDone && run(&me, kWrite, 0x3BA7, 0x81) == kDone && reg[0x3ACA] == 0x01000000 && reg[0x3ACB] == 0x80 && reg[0x3BA7] == 0x80 && reg[0x3BA6] == static_cast<uint32_t>(t.d[1].a) && stores == n); }
    ok("the address of a pipe macOS does not have", run(&me, kWrite, 0x3C82, 0x1234) == kDone && reg[0x3C82] == 0x1234 && run(&me, kWrite, 0x3AC7, t.d[0].pitch / 4 - 1) == kDone);
    t.n = 3; t.d[2] = t.d[1]; t.d[2].pipe = 2; t.d[2].a = phx_display_find(&t, 2, phx_display_bytes(&t.d[1]), 256ull << 20); t.d[2].b = 0;
    ok("a new monitor that is dark", !lit(sizeof(t)) && s.lit.n == 2);
    { const struct phx_display &d = t.d[2]; reg[0x5101] = 0x10001; reg[0x50EA] = d.htotal - 1; reg[0x50EF] = d.vtotal - 1; reg[0x3AAA + 0x1B8] = d.height << 16 | d.width; reg[0x3AC7 + 0x1B8] = d.pitch / 4 - 1;
      reg[0x3ACA + 0x1B8] = static_cast<uint32_t>(d.a) + 65536; reg[0x3ACB + 0x1B8] = 0x80; ok("with a picture of something else", !lit(sizeof(t)) && s.lit.n == 2); reg[0x3ACA + 0x1B8] -= 65536; }
    ok("a new monitor", lit(sizeof(t)) && s.lit.n == 3); ok("its picture is macOS' now", run(&me, kDark, t.d[2].a, 4) == kRefused);
    // switched off: metadata packets, only 0
    fresh(); run(&me, kOpen);
    unsigned zero = 0; for (uint32_t r = 0x5000; r < 0x6000; r++) zero += zeroOnly(r) && !listed(r);
    ok("eleven registers only take 0", zero == 11);
    for (uint32_t r : {0x5549u, 0x5553u, 0x561Bu, 0x5849u, 0x5853u, 0x5949u, 0x5953u, 0x5A1Bu, 0x5649u, 0x5653u, 0x571Bu}) ok("a metadata register", goes(r, 0) && refused(r, 1, kRegister));
    ok("not of an output that is not there", refused(0x5749, 0, kRegister) && refused(0x5753, 0, kRegister) && refused(0x581B, 0, kRegister) && refused(0x591B, 0, kRegister) && refused(0x5B1B, 0, kRegister) && refused(0x5A49, 0, kRegister) && refused(0x551B, 0, kRegister));
    ok("an unknown operation", run(&me, 0) == kBad && run(&me, 99) == kBad);
    printf("RESULT: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
