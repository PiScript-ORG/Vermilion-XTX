// SPDX-License-Identifier: MIT
// card_sim.cpp: struct card on the simulated card (dcx_fake.c), through the boot kext's own code: PhxDisplaySession.h decides what
// gets there, exactly as in the kernel. Then the real program runs on it (phxdisplay.c).
//   phxdisplay_sim CASE BOOT_SNAPSHOT [--fail NAME] [phxdisplay's own options]
// CASE says which monitors are plugged in (dcx_case.c); the snapshot is the card as the firmware left it.
#include "PhxDisplaySession.h"
#include "PhxRegGuard.h"
#include "PhxNativeABI.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../card.h"
extern "C" {
int phxdisplay_main(int argc, char **argv);
void sim_start(const char *kase, const char *snapshot);          // sim_glue.c
uint32_t sim_read(uint32_t reg);
void sim_write(uint32_t reg, uint32_t value);
void sim_queue(uint8_t *(*where)(void));
int sim_wait_hint(uint32_t reg, uint32_t mask, uint32_t want);
void sim_end(void);
void sim_events(bool start, unsigned taken);
int sim_files(const char *vbios, const char *fw);
}
static constexpr uint64_t kMc = 0x8000000000ull;
static std::vector<uint8_t> vram(256u << 20);
static uint64_t cw4;
static std::string failing;
static unsigned long writes, commands, dals;
static bool fails(const char *n) { return failing == n; }
static phxdisp::Session session;
// From the first table on macOS draws on the pipes in it: nobody but macOS sets their picture address, and they do not stop.
// Looks at what the kext lets through to the card.
static unsigned long touched_pipes;
static void macos_owns(uint32_t r, uint32_t v) {
    for (unsigned i = 0; session.taken && i < session.lit.n; i++) {
        const uint32_t p = session.lit.d[i].pipe, h = 0xDC * p, o = 0x80 * p;
        if (r == 0x3ACA + h || r == 0x3ACB + h || (r == 0x3AC7 + h && v != session.lit.d[i].pitch / 4 - 1) || (r == 0x3AAA + h && v != (session.lit.d[i].height << 16 | session.lit.d[i].width)) || (r == 0x5001 + o && (v & 1) == 0) || (r == 0x3AB3 + h && (v & 1)) || r == 0x4FEA + o || r == 0x4FEF + o) {
            touched_pipes++; printf("sim: touches pipe %u of macOS: 0x%x = 0x%x\n", p, r, v);
        }
    }
}
static const phxdisp::Io io{nullptr, [](void *, uint32_t r) { return sim_read(r); },
    [](void *, uint32_t r, uint32_t v) { if (r == 0x367D) cw4 = v; if (r == 0x367E) cw4 |= static_cast<uint64_t>(v) << 32; macos_owns(r, v); sim_write(r, v); },
    [](void *, uint64_t off, const void *p, uint32_t n) { if (off + n > vram.size()) abort(); memcpy(&vram[off], p, n); }};
static const phxdisp::Place place{kMc, PHX_VRAM_DISP_OFF, PHX_VRAM_DISP_SIZE, PHX_VRAM_DALWM_OFF, 256ull << 20, 4096, true};
static int run(uint32_t op, uint64_t a, uint64_t b, const void *p, uint32_t n, uint64_t out[4]) {
    const phxdisp::Result r = session.run(&session, op, a, b, p, n, out, io, place);
    if (r == phxdisp::kRefused) printf("sim: refused 0x%x 0x%x: %s\n", session.whyReg, session.whyValue, op == phxdisp::kLit ? session.notLit : phxdisp::whyText(session.why));
    return r == phxdisp::kFull ? ENOSPC : r ? 1000 + static_cast<int>(r) : 0;
}
static uint64_t o[4];
static int s_open(uint64_t *mc, uint64_t *off, uint64_t *size, uint64_t *window) { const int e = fails("open") ? 1000 : run(phxdisp::kOpen, 0, 0, nullptr, 0, o); *mc = o[0]; *off = o[1]; *size = o[2]; *window = (o[3] >> 32) << 20; return e; }
static uint32_t s_read(uint32_t r) { sim_events(false, session.taken); return r == PHX_NBIO_CONFIG_MEMSIZE ? (fails("gone") ? ~0u : 24560) : sim_read(r); }
static int s_write(uint32_t r, uint32_t v) { writes++; if (getenv("SIM_COLLECT") && phxdisp::regWrite(r, v, session.cpu) == phxdisp::kRegister) { printf("collect 0x%05x 0x%08x\n", r, v); sim_write(r, v); return 0; } if (fails("write") && writes == 1000) return 1001; return run(phxdisp::kWrite, r, v, nullptr, 0, o); }
static int s_command(const uint32_t w[16], uint64_t *off) { commands++; const int e = run(phxdisp::kCommand64, 0, 0, w, 64, o); *off = o[0]; return e; }
static int s_memory(uint64_t off, const void *p, uint32_t n) { return fails("memory") ? 1001 : run(phxdisp::kMemory, off, 0, p, n, o); }
static int s_watermarks(const void *p, uint32_t n) { return run(phxdisp::kWatermarks, 0, 0, p, n, o); }
static int s_vram_read(uint64_t off, uint32_t *w, uint32_t n) { if (off + 4ull * n > vram.size()) return 1002; memcpy(w, &vram[off], 4 * n); return 0; }
static int s_dal(uint32_t id, uint32_t arg, uint32_t *answer, uint32_t *after) {   // phx_debug.cpp doDbgSmu, the DAL half
    dals++;
    bool ok = false;
    switch (id) {
    case 2: case 3: case 4: case 0xD: case 0xE: case 0x10: case 0x11: case 0x15: ok = true; break;
    case 0x14: ok = session.cpu.running && arg <= 1; break;
    case 5: ok = arg == static_cast<uint32_t>((kMc + PHX_VRAM_DALWM_OFF) >> 32); break;
    case 6: ok = arg == static_cast<uint32_t>(kMc + PHX_VRAM_DALWM_OFF); break;
    case 8: ok = arg == 2; break;
    case 9: case 0xA: case 0xB: case 0xC: ok = phxguard::dalClock(id, arg) == phxguard::kOk; break;
    }
    if (!ok) { printf("sim: refused message 0x%x 0x%x\n", id, arg); return 1001; }
    if (fails("smu") && dals == 30) { *answer = 0; return 1003; }
    sim_write(0x16274, 0); sim_write(0x16273, arg); sim_write(0x1628A, id);
    *answer = sim_read(0x16274); *after = sim_read(0x16273);
    return 0;
}
static int s_firmware(uint32_t type, const void *, uint32_t n) { return fails("firmware") || type != 51 || n < 1024 ? 1001 : 0; }
static int s_dark(uint64_t off, uint64_t n) { return run(phxdisp::kDark, off, n, nullptr, 0, o); }
static int s_lit(const void *t, uint32_t n) { if (fails("otg")) sim_write(0x4FEF, 1); return run(phxdisp::kLit, 0, 0, t, n, o); }
static void s_close() { uint64_t x[4]; session.run(&session, phxdisp::kClose, 0, 0, nullptr, 0, x, io, place); }
[[maybe_unused]] static const char *s_error(int e) { static char b[32]; snprintf(b, sizeof(b), "error %d", e); return b; }
#ifndef SIM_IOKIT
static const struct card sim{false, s_open, s_read, s_write, s_command, s_memory, s_watermarks, s_vram_read, s_dal, s_firmware, s_dark, s_lit, nullptr, s_close, s_error, sim_wait_hint, nullptr};
const struct card *card = &sim;
#else
// card_iokit.c itself runs, and these are its calls: the shapes phx_client.cpp / phx_debug.cpp / phx_display.cpp insist on
#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>
#include <sys/sysctl.h>
int sysctlbyname(const char *n, void *old, size_t *len, void *v, size_t) {   // the accelerator kext: a screen for every monitor of the table
    static int heads = 1;
    if (strcmp(n, "debug.phxheads")) return -1;
    if (v) heads = static_cast<int>(session.lit.n);
    if (old) { if (*len != sizeof(int)) return -1; memcpy(old, &heads, sizeof(int)); }
    return 0;
}
static kern_return_t kr(int e) { return !e ? 0 : e == ENOSPC ? kIOReturnNoSpace : e == 1000 + phxdisp::kRefused ? kIOReturnNotPermitted : e == 1000 + phxdisp::kBad ? kIOReturnBadArgument : e == 1000 + phxdisp::kNotOpen ? kIOReturnNotOpen : kIOReturnNotReady; }
io_service_t IOServiceGetMatchingService(int, const char *n) { return !strcmp(n, "PhxBringup") ? (fails("kext") ? 0 : 1) : !strcmp(n, "AppleACPIPlatformExpert") ? 2 : 0; }
kern_return_t IOServiceOpen(io_service_t s, int, uint32_t type, io_connect_t *c) { *c = 7; return s == 1 && type == PHXN_UC_TYPE ? 0 : kIOReturnBadArgument; }
kern_return_t IOServiceClose(io_connect_t c) { s_close(); return c == 7 ? 0 : kIOReturnBadArgument; }
static const int kDictionary = 1;
const void *IORegistryEntryCreateCFProperty(io_service_t s, const char *key, const void *, unsigned) { return s == 2 && !strcmp(key, "ACPI Tables") ? &kDictionary : nullptr; }
CFDataRef sim_vfct(CFTypeRef, const char *key) {   // a table with another card's image first, then ours (SIM_VBIOS)
    static std::vector<uint8_t> t; static struct sim_cfdata d;
    const char *path = getenv("SIM_VBIOS"); FILE *f = path && !strcmp(key, "VFCT") ? fopen(path, "rb") : nullptr;
    if (!f) return nullptr;
    std::vector<uint8_t> img(1 << 20); img.resize(fread(img.data(), 1, img.size(), f)); fclose(f);
    const auto w = [](size_t at, uint32_t v) { if (t.size() < at + 4) t.resize(at + 4); memcpy(&t[at], &v, 4); };
    w(76 - 4, 0); memcpy(&t[0], "VFCT", 4); w(52, 76);
    w(76 + 24, 100); w(76 + 12, 0x164E1002); w(76 + 28 + 96, 0);
    const size_t at = 76 + 28 + 100; w(at + 12, 0x744C1002); w(at + 24, static_cast<uint32_t>(img.size())); t.insert(t.end(), img.begin(), img.end());
    w(4, static_cast<uint32_t>(t.size())); d = {2, t.data(), static_cast<long>(t.size())};
    return &d;
}
kern_return_t IOConnectCallMethod(io_connect_t c, uint32_t sel, const uint64_t *in, uint32_t nin, const void *sin, size_t n, uint64_t *out, uint32_t *nout, void *so, size_t *son) {
    static bool hello, staged;
    const uint32_t no = nout ? *nout : 0; const size_t sn = son ? *son : 0;
    if (c != 7) return kIOReturnBadArgument;
    if (sel == PHXN_SEL_HELLO) { hello = nin == 2 && no == 4 && in[0] == PHXN_ABI_VERSION && !in[1]; return hello ? 0 : kIOReturnBadArgument; }
    if (!hello) return kIOReturnNotReady;
    switch (sel) {
    case PHXN_SEL_READREGS: if (nin != 3 || no || n || in[1] != 1 || in[2] != 0xFFFFFFFFull || sn != 4) return kIOReturnBadArgument; { const uint32_t v = s_read(static_cast<uint32_t>(in[0])); memcpy(so, &v, 4); } return 0;
    case PHXN_SEL_DISPLAY: {
        if (nin != 3 || no != 4 || sn || n > 4096 || (n && !sin)) return kIOReturnBadArgument;
        if (in[0] == phxdisp::kOpen) { uint64_t a, b, d, w; const int e = s_open(&a, &b, &d, &w); memcpy(out, o, 32); return kr(e); }
        writes += in[0] == phxdisp::kWrite; commands += in[0] == phxdisp::kCommand64;
        return kr(run(static_cast<uint32_t>(in[0]), in[1], in[2], sin, static_cast<uint32_t>(n), out)); }
    case PHXN_SEL_DBG_VRAM_READ: return nin != 2 || no || n || sn != in[1] * 4 || (in[0] & 3) ? kIOReturnBadArgument : kr(s_vram_read(in[0], static_cast<uint32_t *>(so), static_cast<uint32_t>(in[1])));
    case PHXN_SEL_DBG_SMU: { if (nin != 2 || no != 2 || n || sn || !(in[0] & 0x10000)) return kIOReturnBadArgument;
        uint32_t r = 0, a = 0; const int e = s_dal(static_cast<uint32_t>(in[0] & 0xFFFF), static_cast<uint32_t>(in[1]), &r, &a); out[0] = r; out[1] = a; return kr(e); }
    case PHXN_SEL_DBG_FW_STAGE: staged = nin == 1 && !no && !sn && n && n <= 4096; return staged ? 0 : kIOReturnBadArgument;
    case PHXN_SEL_DBG_PSP_LOADIPFW: if (nin != 3 || no != 4 || n || sn || !staged || !session.owner) return kIOReturnBadArgument; out[0] = fails("firmware") ? 0xFFFF0006 : 0; return s_firmware(static_cast<uint32_t>(in[0]), nullptr, static_cast<uint32_t>(in[2])) && !fails("firmware") ? kIOReturnNotPermitted : 0;
    default: return kIOReturnBadArgument;
    }
}
#endif

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--files")) return sim_files(argv[2], argv[3]);
    if (argc < 3) return 2;
    sim_start(argv[1], argv[2]);
    sim_events(true, 0);
    memset(vram.data(), 0x5A, vram.size());
    sim_queue([]() -> uint8_t * { return &vram[cw4 - kMc]; });
    std::vector<char *> a{argv[0]};
    for (int i = 3; i < argc; i++) { if (!strcmp(argv[i], "--fail") && i + 1 < argc) failing = argv[++i]; else a.push_back(argv[i]); }
    a.push_back(nullptr);
    atexit([] { printf("sim: %lu writes, %lu commands, %lu messages, table taken %u times\n", writes, commands, dals, session.taken); sim_end(); });
    return phxdisplay_main(static_cast<int>(a.size()) - 1, a.data());
}
