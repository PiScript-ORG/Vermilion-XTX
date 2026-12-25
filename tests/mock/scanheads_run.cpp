// SPDX-License-Identifier: MIT
// scanheads_run.cpp: GPU present on four monitors at once, everything but the hardware as it is: the plugin's engines
// (scanheads_plugin.c), the kernel's per-head rules (PhxScanHead.h) on a model of the pipes, the surface table both sides share
// (phxsurfmap.h) and PhxAccel's rule for the frames it did not copy (phxredo.h). A "WindowServer" draws numbered frames on every monitor;
// in the end each monitor has to show its own last one, whatever was broken on the way. Built by scanheads_test.sh.
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "scanheads_pipes.h"
#include "phxredo.h"
#include "phxsurfmap.h"
extern "C" {
#include "nvmtl_headscan.h"
#include "scanheads_status.inc"
void nvmtl_vk_heads_present(const void *, uint32_t, void *, uint32_t, uint32_t, uint32_t, int, int);
void nvmtl_vk_heads_stop(const char *);
int nvmtl_vk_heads_all_on(void);
int nvmtl_vk_screen_size(uint32_t, uint32_t);
int plugin_state(unsigned); uint64_t plugin_presents(unsigned);
extern int fake_import_fails_w, fake_hang_w, fake_no_exports; extern unsigned fake_gpu_us; extern std::atomic<int> fake_bad, fake_gpu_hold;
}
using namespace phxscan;
static int gPass, gFail;
static std::string gLog; static std::mutex gLogLock;
static void check(bool ok, const std::string &what) { if (ok) gPass++; else { gFail++; printf("FAIL  %s\n", what.c_str()); } }
extern "C" void nvlog(const char *f, ...) { char b[400]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); std::lock_guard<std::mutex> l(gLogLock); gLog += b; gLog += '\n'; }
static uint64_t now() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
static void ms(int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); }

// small monitors, so that every pixel can be looked at; lines of the slot longer than the picture on 1 and 2
static Pic gPic[4] = {{0, 640, 400, 2560, 0, 0}, {2, 650, 410, 2816, 64 * kMiB, 80 * kMiB}, {1, 700, 420, 3072, 96 * kMiB, 0}, {3, 640, 480, 2560, 240 * kMiB, 0}};
static std::mutex gPipesLock, gMapLock;
static Pipes gPipes;
static std::map<uint64_t, std::vector<uint32_t>> gVram;             // by offset: slots and the CPU's pictures
static std::map<uint32_t, uint64_t> gBound;                         // handle -> slot offset
static phxsurfmap::Table gMap;
static Head gHead[4]; static std::mutex gHeadLock[4];
static std::atomic<int> gRefusePresent{0}, gTear{0}; static std::atomic<unsigned> gHeads{4};
static const char kPlugin = 0;

static Io io() {   // the pipes, one access at a time, on the real clock
    static const auto rd = [](void *, uint32_t r) { std::lock_guard<std::mutex> l(gPipesLock); return gPipes.reg[r]; };
    static const auto wr = [](void *, uint32_t r, uint32_t v) { std::lock_guard<std::mutex> l(gPipesLock); Pipes::wr(&gPipes, r, v); };
    return Io{nullptr, rd, wr, [](void *, uint32_t n) { std::this_thread::sleep_for(std::chrono::microseconds(n)); }, [](void *) { return now(); }};
}
extern "C" uint32_t *kernel_slot(uint32_t h) {
    std::lock_guard<std::mutex> l(gPipesLock);
    auto i = gBound.find(h); if (i == gBound.end()) return nullptr;
    for (unsigned p = 0; p < 4; p++) if (gPipes.up(p) == Pipes::kFb + i->second) gTear++;      // drawing into what is on the screen
    return gVram[i->second].data();
}
extern "C" void kernel_unbind(uint32_t h) { std::lock_guard<std::mutex> l(gPipesLock); gBound.erase(h); }
extern "C" int kernel_call(uint32_t sel, const uint64_t *in, uint32_t nin, const void *reg, uint64_t *out, uint32_t nout, struct nvmtl_scan_status *st) {   // phx_scan_heads.cpp
    const unsigned h = static_cast<unsigned>(in[0]);
    if (h >= gHeads) return -22;
    std::lock_guard<std::mutex> l(gHeadLock[h]);
    Head &s = gHead[h]; const Io i = io(); Result r = kBad;
    if (sel == 22 && nin == 2 && nout == 3) r = s.acquire(i, &kPlugin, h, gPic[h], Pipes::kFb, true);
    else if (sel == 23 && nin == 1 && nout == 2) {
        const uint32_t *w = static_cast<const uint32_t *>(reg); unsigned k = 0;                 // phxn_scan_reg
        r = w[1] ? kBad : s.allocSlot(i, &kPlugin, w[6], w[5], w[4], w[7], w[2] | static_cast<uint64_t>(w[3]) << 32, &k);
        if (r == kOk) { out[0] = tagOf(h, k); out[1] = s.slotMc(k); std::lock_guard<std::mutex> p(gPipesLock); gBound[w[0]] = slotOffset(h, k); gVram[slotOffset(h, k)].resize(gPic[h].pitch / 4 * gPic[h].height); }
    } else if (sel == 24 && nin == 3 && nout == 3) r = gRefusePresent == static_cast<int>(h) + 1 ? kNotReady : s.present(i, &kPlugin, static_cast<uint32_t>(in[1]), static_cast<uint32_t>(in[2]), true);
    else if (sel == 25 && nin == 1 && nout == 4) {
        out[0] = gPic[h].width | static_cast<uint64_t>(gPic[h].height) << 32; out[1] = gPic[h].pitch; out[2] = 1; out[3] = 1;
        if ((st->acquired = s.holds(&kPlugin))) { s.lastCall = now(); s.poll(i); for (unsigned k = 0; k < 3; k++) st->slot[k].flags = s.used[k] && s.reusable(i, k) ? 4 : 0; }
        r = kOk;
    } else if (sel == 26 && nin == 1 && !nout) { s.release(i, &kPlugin); r = kOk; }
    return r == kOk ? 0 : r == kBusy ? -16 : -22;
}
extern "C" unsigned map_table(void) { return gHeads; }
extern "C" int map_head_of(uint32_t sid) {   // nvmtl_headmap_gate.c
    uint8_t b[phxsurfmap::kBlobMax]; size_t n; nvmtl_hm m;
    { std::lock_guard<std::mutex> l(gMapLock); n = phxsurfmap::exportBlob(gMap, now(), b, sizeof b); }
    return nvmtl_hs_route(nvmtl_hm_parse(&m, b, n) == 0 ? &m : nullptr, sid);
}

struct alignas(4096) Surface {
    std::atomic<int> refs{1}; uint32_t id; unsigned pitch; char *raw; uint32_t *px;
    Surface(uint32_t i, unsigned head) : id(i), pitch(gPic[head].width * 4 + (head == 1 ? 64 : 0)) {
        raw = static_cast<char *>(calloc(1, 64 + pitch * gPic[head].height)); px = reinterpret_cast<uint32_t *>(raw + 64); *reinterpret_cast<int *>(raw) = static_cast<int>(gPic[head].width);
    }
};
static std::vector<Surface *> gSurf[4];
static uint32_t frameWord(unsigned h, uint32_t n) { return 0xFF000000u | h << 20 | n; }
static void draw(Surface &s, unsigned h, uint32_t n) { for (uint32_t y = 0; y < gPic[h].height; y++) for (uint32_t x = 0; x < gPic[h].width; x++) s.px[y * (s.pitch / 4) + x] = frameWord(h, n); }

// ---- PhxAccel: performTransaction, copyFrame and hfFire of nvrm-accel.cpp, on phxredo.h
struct Accel { std::mutex copy, lock; Surface *s = nullptr; uint64_t behind = 0, frames = 0, seq = 0; int late = 0, takes = 0, left = 0; };
static Accel gAccel[4];
static bool gpuHas(unsigned h, uint32_t *surface, uint64_t *frames = nullptr) { std::lock_guard<std::mutex> l(gHeadLock[h]); Head &s = gHead[h]; if (frames) *frames = s.presents; *surface = s.own != kGpu ? 0 : s.pending != kNone ? s.wanted : s.shown; return s.own == kGpu; }
static bool cpuCopy(unsigned h, Surface &s) {
    uint64_t at; { std::lock_guard<std::mutex> l(gHeadLock[h]); if (gHead[h].own == kGpu) return false; at = gHead[h].plane(io()); }
    const uint64_t a = gPic[h].a, b = gPic[h].b, to = at == Pipes::kFb + a && b ? b : a;
    std::vector<uint32_t> &v = gVram.at(to);
    for (uint32_t y = 0; y < gPic[h].height; y++) for (uint32_t x = 0; x < gPic[h].width; x++) v[y * (gPic[h].pitch / 4) + x] = s.px[y * (s.pitch / 4) + x];
    if (at == Pipes::kFb + to) return true;
    std::lock_guard<std::mutex> l(gHeadLock[h]);
    return gHead[h].cpuFlip(io(), Pipes::kFb + to, false) == kOk;
}
static void transaction(unsigned h, Surface &s) {
    { std::lock_guard<std::mutex> l(gMapLock); phxsurfmap::learn(gMap, s.id, h, now()); }
    Accel &x = gAccel[h]; uint64_t seq; uint32_t sur;
    { std::lock_guard<std::mutex> l(x.lock); x.s = &s; seq = ++x.seq; }
    if (gpuHas(h, &sur)) { x.left++; return; }
    std::lock_guard<std::mutex> c(x.copy);
    if (cpuCopy(h, s)) { std::lock_guard<std::mutex> l(x.lock); if (x.seq == seq) { x.s = nullptr; x.behind = 0; } }
}
static void accelTick(unsigned h) {
    Accel &x = gAccel[h]; uint32_t sur; uint64_t fr = 0; const bool gpu = gpuHas(h, &sur, &fr); Surface *s; uint64_t seq; phxredo::Step step;
    { std::lock_guard<std::mutex> l(x.lock); s = x.s; seq = x.seq; const uint32_t id = s ? s->id : 0;
      x.behind = gpu ? phxredo::behindSince(x.behind, id, sur, fr != x.frames, now()) : 0; x.frames = fr; step = phxredo::next(id, gpu, sur, x.behind ? now() - x.behind : 0); }
    if (step == phxredo::kDrop || step == phxredo::kWait) return;
    if (step == phxredo::kTake) { std::lock_guard<std::mutex> l(gHeadLock[h]); gHead[h].take(io()); x.takes++; }
    std::lock_guard<std::mutex> c(x.copy);
    if (cpuCopy(h, *s)) { x.late++; std::lock_guard<std::mutex> l(x.lock); if (x.seq == seq) { x.s = nullptr; x.behind = 0; } }
}
static std::atomic<bool> gRun{true};
static void clockwork() {   // a vblank every 4 ms, PhxAccel's and the kext's 50 ms calls
    for (unsigned n = 0; gRun; n++) {
        ms(4); { std::lock_guard<std::mutex> l(gPipesLock); gPipes.vblank(); }
        if (n % 12) continue;
        for (unsigned h = 0; h < 4; h++) { accelTick(h); std::lock_guard<std::mutex> l(gHeadLock[h]); gHead[h].watch(io(), true, true); }
    }
}
// what the monitor shows: the number of the whole frame, or -1
static long shows(unsigned h) {
    std::lock_guard<std::mutex> l(gPipesLock);
    const std::vector<uint32_t> &v = gVram.at(gPipes.up(gPic[h].pipe) - Pipes::kFb); const uint32_t w = v[0];
    for (uint32_t y = 0; y < gPic[h].height; y++) for (uint32_t x = 0; x < gPic[h].width; x++) if (v[y * (gPic[h].pitch / 4) + x] != w) return -1;
    return (w >> 20 & 15) == h ? static_cast<long>(w & 0xFFFFF) : -1;
}
static uint32_t gFrame;
// `count` frames on the heads of `mask`, then the desktop stands still
static void desktop(unsigned count, unsigned mask, bool early) {
    for (unsigned n = 0; n < count; n++) {
        gFrame++;
        for (unsigned h = 0; h < 4; h++) {
            if (!(mask >> h & 1)) continue;
            Surface &s = *gSurf[h][gFrame % gSurf[h].size()];
            draw(s, h, gFrame);
            // macOS hands the frame over before or after the GPU's work on it is noticed
            if (early) transaction(h, s);
            nvmtl_vk_heads_present(&s, s.id, s.px, gPic[h].width, gPic[h].height, s.pitch, 0, 1);
            if (!early) transaction(h, s);
        }
        ms(6);
    }
}
static bool all(uint32_t n, unsigned mask, int wait) { for (int i = 0; i < wait; i += 10) { bool ok = true; for (unsigned h = 0; h < 4; h++) if (mask >> h & 1) ok &= shows(h) == static_cast<long>(n); if (ok) return true; ms(10); } for (unsigned h = 0; h < 4; h++) if (mask >> h & 1) printf("      monitor %u shows frame %ld of %u\n", h, shows(h), n); return false; }

int main(int argc, char **argv) {
    const std::string what = argc > 1 ? argv[1] : "good";
    for (unsigned h = 0; h < 4; h++) {
        gPipes.light(gPic[h]); gHead[h].head = h; gHead[h].pic = gPic[h]; gHead[h].fb = Pipes::kFb; gHead[h].front = gHead[h].pending = gHead[h].ghost = kNone;
        const size_t px = gPic[h].pitch / 4 * gPic[h].height; gVram[gPic[h].a].resize(px); if (gPic[h].b) gVram[gPic[h].b].resize(px);
        for (unsigned k = 0; k < 3; k++) { gSurf[h].push_back(new Surface(10 * (h + 1) + k, h)); gVram[slotOffset(h, k)].resize(px); }
    }
    if (what == "one") gHeads = 1;
    std::thread t(clockwork);
    const unsigned M = what == "one" ? 1 : 15;
    if (what == "exports") fake_no_exports = 1;
    if (what == "import") fake_import_fails_w = 700;
    desktop(30, M, false);
    if (what == "good" || what == "one") {
        check(all(gFrame, M, 400), "every monitor shows its own last frame");
        for (unsigned h = 0; h < 4; h++) if (M >> h & 1) check(plugin_state(h) == 1 && plugin_presents(h) >= 20 && gAccel[h].left >= 20 && !gAccel[h].takes, "the GPU does it, and the CPU copies nothing meanwhile (" + std::to_string(h) + ")");
        check(nvmtl_vk_heads_all_on(), "all heads on");
        check(nvmtl_vk_screen_size(640, 400) && !nvmtl_vk_screen_size(641, 400), "the monitors' sizes are known");
        desktop(20, 1, true); check(all(gFrame, 1, 400), "a video on one monitor");
        if (M == 15) check(shows(3) == static_cast<long>(gFrame - 20), "next to three still ones");
        // faster than the screens, and then nothing: the last frame has to come up. The GPU stands still for the last five, so they find
        // no free slot however slow this machine is
        for (int k = 0; k < 40; k++) { if (k == 35) fake_gpu_hold = 1; gFrame++; for (unsigned h = 0; h < 4; h++) if (M >> h & 1) { Surface &s = *gSurf[h][gFrame % 3]; draw(s, h, gFrame); nvmtl_vk_heads_present(&s, s.id, s.px, gPic[h].width, gPic[h].height, s.pitch, 0, 1); transaction(h, s); } }
        fake_gpu_hold = 0; check(all(gFrame, M, 150), "frames faster than the screen: the last one is shown");
        for (unsigned h = 0; h < 4; h++) if (M >> h & 1) check(!gAccel[h].takes && plugin_state(h) == 1, "and nobody gave up");
        const uint64_t before = plugin_presents(0);
        ms(1300); { std::lock_guard<std::mutex> l(gHeadLock[0]); check(now() - gHead[0].lastCall < 1200000000ull, "a still desktop: the engine keeps calling"); } check(plugin_presents(0) == before, "and presents nothing");
        // a surface of nobody: refused, and no harm
        Surface stray(77, 0); draw(stray, 0, 999); nvmtl_vk_heads_present(&stray, 77, stray.px, 640, 400, 2560, 0, 1); ms(150);
        check(shows(0) == static_cast<long>(gFrame) && plugin_state(0) == 1, "a surface nobody claims is not shown"); check(stray.refs == 1, "and not kept");
        // the kernel takes one head back
        { std::lock_guard<std::mutex> l(gHeadLock[0]); gHead[0].take(io()); } desktop(5, M, false); check(all(gFrame, M, 400), "a head the kernel takes back: the CPU copies there");
        check(plugin_state(0) == 0 && (M == 1 || plugin_state(1) == 1), "only that one"); ms(2050); desktop(10, M, false); check(all(gFrame, M, 400) && plugin_state(0) == 1, "and gets it again later");
        // turned to portrait: another size of surface
        nvmtl_vk_heads_stop("the switch is off");
        for (unsigned h = 0; h < 4; h++) { std::lock_guard<std::mutex> l(gHeadLock[h]); check(gHead[h].own != kGpu, "switched off: the kernel has the head at once"); }
        desktop(5, M, false); check(all(gFrame, M, 600), "switched off: the CPU copies"); check(plugin_state(0) == -1, "for the life of the process");
    } else if (what == "late") {   // the transaction names a new surface only after the frame is done
        for (unsigned h = 0; h < 4; h++) { gSurf[h].assign(1, new Surface(50 + h, h)); draw(*gSurf[h][0], h, ++gFrame); nvmtl_vk_heads_present(gSurf[h][0], 50 + h, gSurf[h][0]->px, gPic[h].width, gPic[h].height, gSurf[h][0]->pitch, 0, 1); ms(20); transaction(h, *gSurf[h][0]); }
        ms(60); for (unsigned h = 0; h < 4; h++) check(shows(h) == static_cast<long>(gFrame - 3 + h) && !gAccel[h].takes, "a new surface's first frame waits for its name");
    } else if (what == "size") {   // a surface turned to portrait: the CPU copy turns it, the GPU leaves the head
        desktop(3, 15, false); Surface &s = *gSurf[3][0]; nvmtl_vk_heads_present(&s, s.id, s.px, 480, 640, 1920, 0, 1); ms(30);
        check(plugin_state(3) == 0 && plugin_state(0) == 1 && plugin_state(1) == 1 && plugin_state(2) == 1, "a surface of another size: only its head goes to the CPU copy");
        desktop(3, 15, false); check(all(gFrame, 15, 400), "without a black or an old picture");
        // the monitor itself gets another size: that head's engine starts again, the others run on
        const uint64_t p0 = plugin_presents(0);
        { std::lock_guard<std::mutex> l(gHeadLock[1]); std::lock_guard<std::mutex> q(gPipesLock); gPic[1].pitch = 3072; gPipes.reg[regs(2).pitch] = 3072 / 4 - 1; for (auto &v : gVram) v.second.resize(3072 / 4 * 480); gHead[1].pic = gPic[1]; }
        desktop(10, 15, false); check(all(gFrame, 15, 600), "a monitor with another line length: its engine starts again"); check(plugin_state(1) == 1 && plugin_presents(0) >= p0 + 8, "at once, the others run on");
    } else {
        // one thing broken on monitor 2 (700 wide): the others do not notice, and monitor 2 still shows its last frame
        if (what == "hang") fake_hang_w = 700;
        if (what == "refuse") gRefusePresent = 3;
        if (what == "hang") { gFrame++; Surface &s = *gSurf[2][gFrame % 3]; draw(s, 2, gFrame); nvmtl_vk_heads_present(&s, s.id, s.px, 700, 420, s.pitch, 0, 1); transaction(2, s); check(all(gFrame, 4, 1200), "a copy that never ends: the CPU takes over"); }
        else { desktop(10, 15, false); check(all(gFrame, 15, 700), what + ": every monitor shows its last frame"); }
        for (int i = 0; i < 100 && what == "hang" && plugin_state(2) == 1; i++) ms(10);   // its own time limit comes after PhxAccel's
        check(what == "exports" ? plugin_state(0) == -1 : plugin_state(2) != 1, what + ": that head left the GPU");
        if (what != "exports") check(plugin_state(0) == 1 && plugin_state(1) == 1 && plugin_state(3) == 1, what + ": the others stay");
    }
    gRun = false; t.join();
    check(!gTear, "no copy ever ran into a slot that was on the screen (" + std::to_string(gTear) + ")");
    check(!fake_bad, "nothing freed or released too early (" + std::to_string(fake_bad) + ")");
    check(!gPipes.foreign, "no other register written");
    if (gFail) printf("%s", gLog.c_str());
    printf("RESULT: %s: %d passed, %d failed\n", what.c_str(), gPass, gFail);
    fflush(stdout); _Exit(gFail != 0);
}
