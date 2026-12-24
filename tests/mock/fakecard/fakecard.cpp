// SPDX-License-Identifier: MIT
// fakecard.cpp: a simulated RX 7900 XTX behind the real tools/phxctl/phxctl.c, for the tests of the start-up path. NO
// hardware, no IOKit: phxctl.c is compiled unchanged against the IOKitLib.h next to this file and its calls end here.
// The kext code between phxctl and the card (writeReg, pspRaw, pspSubmit, loadIpFw, pspCtl, doDbgSmu, shape, the refusal
// counter) is the real one, cut out of src/vermilion-boot by fakecard.sh into kext_fn.inc, with the real PhxRegGuard.h.
//
// The card model is only as deep as the scripts look. The PSP bootloader takes four commands, then the secure OS runs;
// the power controller answers once its firmware is loaded; the graphics core is up after AUTOLOAD_RLC and
// EnableAllSmuFeatures; it draws little power once clock gating is on and both SDMA engines are idle (their status
// registers; RLC_RLCS_SDMA_INT_STAT stays at 0x300, as on a real RX 7900 XTX). Busy, it runs at 2400 MHz and draws 250 W,
// or as fast as a limit of its core clock lets it, and less then. The state lives in $FAKE (card, vram: mapped files), so
// every phxctl process sees the same card.
//
// Time: phxctl's waits (PHX_NAP) take a fiftieth of what they say, and its clock (PHX_NOW) counts what they say, plus the
// four seconds the kext spends on a power controller that does not answer. No phxctl, a guard left behind included, lives
// longer than SIM_ALARM (120) real seconds.
//
// $FAKE/log gets one line for everything that reached the card, in order:
//   wreg <reg> <value> | smn <dword> <value> | raw <cmd> <6 words> | loadfw <type> <fw_buf offset> <size> | autoload |
//   ring create|destroy | smu <msg> <arg> | dal <msg> <arg> | vramw <offset> <value> | stage <fw_buf offset> <first dword>
// and "kext: ..." for every IOLog line, so a refusal shows as "kext: PhxBringup: refused ...". What the temperature guard's
// own process sends (it leads a session of its own) ends with " #guard".
//
// Knobs (environment; default = a cold card on which everything works):
//   SIM_SOS=<v>              C2PMSG_81 before the start-up (default 0 = cold); SIM_BL=<v> C2PMSG_35 (default: 0x80000000,
//                            ready for a command, until the secure OS runs, then 0); SIM_BL_ERROR=<v> the bootloader
//                            command after which it reads 0x80000005, an error, for good
//   SIM_NO_SOS=1             the secure OS never starts; SIM_HDP_REMAP=<v> the NBIO remap register (0x385C)
//   SIM_NO_KEXT=1            no kext; SIM_READ_ERROR=1: every register read fails
//   SIM_FAIL=<log line>      the call with this log line (a prefix is enough, a $ at the end stands for the line's end)
//                            fails: no answer from the PSP / the power controller, everything else ends with an IOKit error
//   SIM_REG_STUCK=<reg>      a write to this register is taken and changes nothing
//   SIM_BOOTLOAD=<v>         RLC_RLCS_BOOTLOAD_STATUS once the graphics core is up (default 0xc000001f)
//   SIM_FEATURES="<hi> <lo>" running features after EnableAllSmuFeatures (default as measured on the 7900 XTX)
//   SIM_TEMPS="a b c"        hotspot per metrics read in C, the last one repeats (default 45); - = answered OK, but the
//                            card wrote no table; SIM_MEM=<C> memory temperature (default: 8 below the hotspot)
//   SIM_FAN_STUCK=1          the fan never turns (else: 40 % from a hotspot of 70 C on); SIM_WATTS=<W> board power, always
//   SIM_NO_BRAKE=1           a core clock limit is answered OK and changes nothing; SIM_CLOCK=<MHz> the busy card's own clock
//   SIM_SHUTDOWN=<C>         software_shutdown_temp in the card's power table (default 118; 0 = an empty table)
//   SIM_SMU_DEAD_AFTER=<n>   the power controller answers n messages, then never again
//   SIM_SMU_NO=<log line>    the message with this log line (a prefix is enough) is answered, with "Failed"
//   SIM_TMR=<size of the TMR>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include "IOKit/IOKitLib.h"
#include "PhxNativeABI.h"
#include "PhxRegGuard.h"

typedef int32_t SInt32;
typedef kern_return_t IOReturn;
typedef int IOInterruptState;
struct IOLock {};
struct IOSimpleLock {};
struct IOExternalMethodArguments {
    const uint64_t *scalarInput; uint32_t scalarInputCount;
    const void *structureInput; uint32_t structureInputSize;
    uint64_t *scalarOutput; uint32_t scalarOutputCount;
    void *structureOutput; uint32_t structureOutputSize;
    void *structureInputDescriptor, *structureOutputDescriptor;
};

// ------------------------------------------------------------------------------------------------- the card
static constexpr uint32_t kRegs = 0x40000;                                  // BAR5: 1 MiB
static constexpr size_t kVram = 0x10000000;                                 // the BAR0 window: 256 MiB
static constexpr uint32_t kRing = 0x3000000, kSmuTable = 0x9000000;
struct Card {
    uint32_t magic, reg[kRegs];
    uint32_t sos, blError, smuUp, smuMsgs, featuresOn, autoload, metricsReads, maxClock;
    uint64_t ringMc;
    // what the kext keeps between calls
    uint32_t smnIndex; phxguard::SmuFirmware smuFw; phxguard::SmuTables smuTables; SInt32 refused; uint32_t why, what, value;
};
static Card *card;
static uint8_t *vram;
static uint64_t fcClock = 1000;                                             // ms, this process' own

static uint32_t envHex(const char *name, uint32_t dflt) { const char *v = getenv(name); return v && *v ? static_cast<uint32_t>(strtoul(v, nullptr, 0)) : dflt; }
static const char *dir() { const char *d = getenv("FAKE"); if (!d || !*d) { fprintf(stderr, "fakecard: FAKE is not set\n"); exit(99); } return d; }
static void logLine(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vlogLine(const char *pre, const char *fmt, va_list ap) {
    static const bool guard = getsid(0) == getpid();
    char b[400], p[400];
    int n = snprintf(b, sizeof(b) - 10, "%s", pre);
    n += vsnprintf(b + n, sizeof(b) - static_cast<size_t>(n) - 10, fmt, ap);
    if (b[n - 1] == '\n') n--;
    n += snprintf(b + n, 10, guard ? " #guard\n" : "\n");
    snprintf(p, sizeof(p), "%s/log", dir());
    int f = open(p, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (f < 0 || write(f, b, static_cast<size_t>(n)) != n) { fprintf(stderr, "fakecard: cannot write %s\n", p); exit(99); }
    close(f);
}
static void logLine(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlogLine("", fmt, ap); va_end(ap); }
static bool fcQuiet;   // regguard_test.cpp sweeps a quarter of a million refusals
static void IOLog(const char *fmt, ...) { if (fcQuiet) return; va_list ap; va_start(ap, fmt); vlogLine("kext: ", fmt, ap); va_end(ap); }
static bool simFail(const char *line) { const char *f = getenv("SIM_FAIL"); return f && *f && !strncmp((std::string(line) + "$").c_str(), f, strlen(f)); }

static void *mapFile(const char *name, size_t size, bool *fresh) {
    char p[400];
    snprintf(p, sizeof(p), "%s/%s", dir(), name);
    int f = open(p, O_RDWR | O_CREAT, 0644);
    off_t have = f < 0 ? -1 : lseek(f, 0, SEEK_END);
    if (fresh) *fresh = have == 0;
    if (f < 0 || (have < static_cast<off_t>(size) && ftruncate(f, static_cast<off_t>(size)))) { fprintf(stderr, "fakecard: cannot create %s\n", p); exit(99); }
    void *m = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    close(f);
    if (m == MAP_FAILED) { fprintf(stderr, "fakecard: cannot map %s\n", p); exit(99); }
    return m;
}
static void cardOpen() {
    if (card) return;
    bool fresh = false;
    card = static_cast<Card *>(mapFile("card", sizeof(Card), &fresh));
    vram = static_cast<uint8_t *>(mapFile("vram", kVram, nullptr));
    if (fresh) card->sos = envHex("SIM_SOS", 0);
}
static void put16(uint32_t off, uint32_t v) { vram[off] = static_cast<uint8_t>(v); vram[off + 1] = static_cast<uint8_t>(v >> 8); }

static uint32_t cardRead(uint32_t r) {
    const bool gfxUp = card->autoload && card->featuresOn;
    switch (r) {
    case 0x16091: return card->sos;                                         // C2PMSG_81
    case 0x16063: return card->blError ? 0x80000005u : envHex("SIM_BL", card->sos ? 0 : 0x80000000u);     // C2PMSG_35
    case 0x1607A: return card->sos ? 0x00310035u : 0;                       // C2PMSG_58
    case 0x16080: return card->sos ? 0x80000000u : 0;                       // C2PMSG_64
    case 0x00E4D: return envHex("SIM_HDP_REMAP", 0x385Cu);                  // where the HDP flush register is
    case 0x021A0: return 0;                                                 // CP_STAT
    case 0x0EE82: return gfxUp ? envHex("SIM_BOOTLOAD", 0xC000001Fu) : 0;                           // RLC_RLCS_BOOTLOAD_STATUS
    case 0x0E068: return gfxUp ? 0x0B1F4B00u : 0;                           // IMU firmware version
    case 0x01285: return (card->reg[0x12E0] & 1) && card->reg[0xF89A] == 0x08084000u ? 0x46DEE557u : 0;   // SDMA0_STATUS_REG, bit 0 idle
    case 0x01885: return (card->reg[0x18E0] & 1) && card->reg[0xF8BA] == 0x08084000u ? 0x46DEE557u : 0;   // SDMA1_STATUS_REG
    case 0x0EEF5: return 0x300u;                                            // RLC_RLCS_SDMA_INT_STAT
    case 0x0A980: return card->reg[r] & ~1u;                                // RLC_SAFE_MODE: taken at once
    default: return card->reg[r];
    }
}
static void cardWrite(uint32_t r, uint32_t v) {
    logLine("wreg 0x%x 0x%x", r, v);
    if (r != envHex("SIM_REG_STUCK", ~0u)) card->reg[r] = v;
    if (r == 0x16063 && v == envHex("SIM_BL_ERROR", ~0u)) card->blError = 1;
    if (r == 0x0F) logLine("smn 0x%x 0x%x", card->reg[0x0E] >> 2, v);
    if (r == 0x16063 && v == 0x00020000u && !getenv("SIM_NO_SOS")) card->sos = 0x000EB03Fu;
}
static void metrics() {   // SmuMetrics_t, smu13_driver_if_v13_0_0.h
    std::string word = "45", list = getenv("SIM_TEMPS") ? getenv("SIM_TEMPS") : "";
    uint32_t n = card->metricsReads++;
    for (char *w = strtok(&list[0], " "); w; w = strtok(nullptr, " ")) { word = w; if (!n--) break; }
    if (word == "-") return;
    const int t = atoi(word.c_str());
    const bool idle = (card->reg[0xEC49] & 1) && (cardRead(0x1285) & cardRead(0x1885) & 1), fan = t >= 70 && !getenv("SIM_FAN_STUCK");
    const uint32_t own = envHex("SIM_CLOCK", 2400), clock = card->maxClock && card->maxClock < own && !getenv("SIM_NO_BRAKE") ? card->maxClock : own;
    const uint32_t watts = idle ? 66 : 70 + clock * 180 / 2400;
    memset(vram + kSmuTable, 0, 392);
    put16(kSmuTable + 54, clock);                                           // AverageGfxclkFrequencyPreDs, PostDs: before and
    put16(kSmuTable + 56, idle ? 31 : clock);                               //   after deep sleep
    put16(kSmuTable + 80, card->metricsReads);                              // MetricsCounter
    put16(kSmuTable + 104, idle ? 1 : 100);                                 // AverageGfxActivity
    put16(kSmuTable + 116, idle ? 54 : watts - 20);                         // AverageSocketPower
    put16(kSmuTable + 118, envHex("SIM_WATTS", watts));                     // AverageTotalBoardPower
    for (uint32_t i = 0; i < 13; i++) put16(kSmuTable + 120 + 2 * i, static_cast<uint32_t>(i == 1 ? t : t > 8 ? t - 8 : 0));
    put16(kSmuTable + 128, envHex("SIM_MEM", static_cast<uint32_t>(t > 8 ? t - 8 : 0)));
    vram[kSmuTable + 150] = fan ? 40 : 0;                                   // AvgFanPwm
    put16(kSmuTable + 152, fan ? 1450 : 0);                                 // AvgFanRpm
}
static void powerTable() {   // smu_v13_0_0_pptable.h with PPTable_t from byte 832
    const uint32_t shut = envHex("SIM_SHUTDOWN", 118);
    memset(vram + kSmuTable, 0, 4804);
    if (!shut) return;
    put16(kSmuTable, 4804); vram[kSmuTable + 2] = 15;
    put16(kSmuTable + 29, shut);
    put16(kSmuTable + 832, 0x2B);                                           // Version; the values are a real RX 7900 XTX's
    static const uint32_t lim[13] = {100, 110, 110, 110, 108, 115, 115, 115, 115, 115, 0, 0, 0}, trip[13] = {105, 118, 118, 118, 113, 125, 125, 125, 125, 125, 0, 0, 0};
    for (uint32_t i = 0; i < 13; i++) { put16(kSmuTable + 882 + 2 * i, lim[i]); put16(kSmuTable + 2208 + 2 * i, trip[i]); }   // TemperatureLimit, FwCtfLimit
    put16(kSmuTable + 848, 290); put16(kSmuTable + 908, 120);               // SocketPowerLimitAc, HwCtfTempLimit
    put16(kSmuTable + 2102, 60); put16(kSmuTable + 2104, 70);               // FanStartTemp: edge, hotspot
}

// ------------------------------------------------------------------------------------- the kext around the card
static void IOLockLock(IOLock *) {}
static void IOLockUnlock(IOLock *) {}
static IOInterruptState IOSimpleLockLockDisableInterrupt(IOSimpleLock *) { return 0; }
static void IOSimpleLockUnlockEnableInterrupt(IOSimpleLock *, IOInterruptState) {}
static void OSIncrementAtomic(SInt32 *p) { ++*p; }
static IOSimpleLock gSimpleLock, *gMmIdxLock = &gSimpleLock;
#define gSmnIndex card->smnIndex
#define gSmuFw card->smuFw
#define gSmuTables card->smuTables
#define gGuardRefused card->refused
#define gGuardWhy card->why
#define gGuardWhat card->what
#define gGuardValue card->value

struct PhxBringup {
    struct Map { uint64_t getLength() const { return kRegs * 4ull; } } map, *mmio{&map}, *fbAper{&map};
    IOLock lock, *smuLock{&lock};
    uint64_t fbMcBase{0x8000000000ull}, fbPhys{0};
    uint64_t fwBufMc{fbMcBase + PHX_VRAM_FWBUF_OFF}, fwBufSize{PHX_VRAM_FWBUF_SIZE};
    uint64_t tmrOff{phxguard::tmrOffset(24560)}, tmrMc{fbMcBase + tmrOff}, tmrSize{0};
    uint64_t ringMc{0};
    bool tmrSetUp{false};
    bool displaySession() const { return getenv("SIM_DISPLAY") != nullptr; }     // b133, phx_display.cpp
    bool displayProcessor() const { return getenv("SIM_DISPLAY") != nullptr; }
    bool debugEnabled() const { return !getenv("SIM_NO_DEBUG"); }
    uint64_t vramMcBase() const { return fbMcBase; }
    uint32_t rreg(uint32_t r) const { return cardRead(r); }
    void wreg(uint32_t r, uint32_t v) const { cardWrite(r, v); }
    IOReturn writeReg(uint32_t reg, uint32_t value, uint32_t *readback);
    IOReturn pspSubmit(uint32_t cmdId, uint64_t out[4]);
    IOReturn loadIpFw(uint32_t fwType, uint32_t fwBufOffset, uint32_t size, uint64_t out[4]);
    IOReturn pspCtl(uint32_t op, uint32_t arg, uint64_t out[4]);
    IOReturn pspRaw(uint32_t cmdId, const uint32_t words[6], uint64_t out[4]);
    IOReturn pspRunCmd(uint32_t cmdId, const uint32_t *u, uint32_t n, uint64_t out[4]) {
        char line[160];
        if (cmdId == PHX_PSP_GFX_CMD_LOAD_IP_FW)
            snprintf(line, sizeof(line), "loadfw %u 0x%x %u", u[3], static_cast<uint32_t>(((static_cast<uint64_t>(u[1]) << 32) | u[0]) - fwBufMc), u[2]);
        else if (cmdId == PHX_PSP_GFX_CMD_AUTOLOAD_RLC)
            snprintf(line, sizeof(line), "autoload");
        else
            snprintf(line, sizeof(line), "raw 0x%x 0x%x 0x%x 0x%x 0x%x 0x%x 0x%x", cmdId, n > 0 ? u[0] : 0, n > 1 ? u[1] : 0, n > 2 ? u[2] : 0, n > 3 ? u[3] : 0,
                     n > 4 ? u[4] : 0, n > 5 ? u[5] : 0);
        logLine("%s", line);
        out[0] = 0; out[1] = 1000; out[2] = out[3] = 0;
        if (simFail(line)) { out[0] = 0xFFFFFFFFu; out[1] = 5000000; return kIOReturnSuccess; }   // the fence never came
        if (cmdId == 0x20) { const uint32_t t = envHex("SIM_TMR", 0x1300000); memcpy(vram + kRing + 0x4000 + 864 + 16, &t, 4); }
        if (cmdId == PHX_PSP_GFX_CMD_LOAD_IP_FW && u[3] == phxguard::kFwSmu) card->smuUp = 1;
        if (cmdId == PHX_PSP_GFX_CMD_AUTOLOAD_RLC) card->autoload = 1;
        return kIOReturnSuccess;
    }
    IOReturn pspRing(uint32_t op, uint64_t off, uint64_t out[4]) {   // the parts of the kext's that the scripts see
        IOReturn r = kIOReturnSuccess;
        if (op == 1) {
            if (!card->sos) r = kIOReturnNotReady;
            else if (card->ringMc) r = kIOReturnBusy;
            else if (off != kRing) r = kIOReturnBadArgument;
            else if (logLine("ring create"); simFail("ring create")) r = kIOReturnTimeout;
            else card->ringMc = fbMcBase + off;
        } else if (op == 2) { card->ringMc = 0; logLine("ring destroy"); }
        out[0] = cardRead(0x16080); out[1] = card->ringMc;
        return r;
    }
    IOReturn answer(const char *kind, uint32_t msg, uint32_t arg, uint32_t *resp, uint32_t *after) {
        char line[80];
        snprintf(line, sizeof(line), "%s 0x%x 0x%x", kind, msg, arg);
        logLine("%s", line);
        *resp = 0; *after = 0;
        const char *dead = getenv("SIM_SMU_DEAD_AFTER"), *no = getenv("SIM_SMU_NO");
        card->smuMsgs++;
        if (!card->smuUp || simFail(line) || (dead && *dead && card->smuMsgs > strtoul(dead, nullptr, 0))) { fcClock += 4000; return kIOReturnTimeout; }
        *resp = no && *no && !strncmp(line, no, strlen(no)) ? 0xFF : 1;
        return kIOReturnSuccess;
    }
    IOReturn dalMessage(uint32_t msg, uint32_t arg, uint32_t *resp, uint32_t *after) { return answer("dal", msg, arg, resp, after); }
    IOReturn smuMessage(uint32_t msg, uint32_t arg, uint32_t *resp, uint32_t *after) {
        IOReturn r = answer("smu", msg, arg, resp, after);
        if (r || *resp != 1) return r;
        unsigned hi = 0x0003EBB8u, lo = 0x71FFFFFFu;                        // read on a 7900 XTX, SMU 78.130.0
        const char *f = getenv("SIM_FEATURES");
        if (f && *f) sscanf(f, "%x %x", &hi, &lo);
        switch (msg) {
        case 0x01: *after = arg + 1; break;
        case 0x02: *after = 0x004E8200u; break;
        case 0x03: *after = 0x40u; break;
        case 0x06: card->featuresOn = 1; break;
        case 0x0C: *after = card->featuresOn ? lo : 0; break;
        case 0x0D: *after = card->featuresOn ? hi : 0; break;
        case 0x12: if (arg == 5) metrics(); else if (arg == 1) powerTable(); break;
        case 0x1A: if (arg >> 16 == 0) card->maxClock = arg - 1; break;     // SetSoftMaxByFreq, the graphics core: rounded down
        }
        return r;
    }
};
static PhxBringup gKext;
struct IOAccelPhxNativeClient {
    PhxBringup *owner{&gKext};
    bool privileged{true};
    IOReturn doDbgSmu(IOExternalMethodArguments *a);
};
#include "kext_fn.inc"

// ------------------------------------------------------------------------------------------------ IOKit's side
extern "C" {
CFMutableDictionaryRef_ IOServiceMatching(const char *name) { return name; }
io_service_t IOServiceGetMatchingService(mach_port_t, CFMutableDictionaryRef_) { return getenv("SIM_NO_KEXT") ? 0 : 1; }
kern_return_t IOServiceOpen(io_service_t, mach_port_t, uint32_t, io_connect_t *c) { cardOpen(); alarm(envHex("SIM_ALARM", 120)); *c = 1; return 0; }
const char *fc_path(const char *name) {
    static char p[4][400]; static int n;
    char *b = p[n++ % 4];
    snprintf(b, sizeof(p[0]), "%s/%s", dir(), name);
    return b;
}
void fc_nap(unsigned ms) { fcClock += ms; usleep(ms * 20); }
uint64_t fc_now(void) { return fcClock; }
kern_return_t IOServiceClose(io_connect_t) { return 0; }
kern_return_t IOObjectRelease(io_object_t) { return 0; }
kern_return_t IOConnectCallMethod(io_connect_t, uint32_t sel, const uint64_t *in, uint32_t nin, const void *sin, size_t sinsz, uint64_t *out,
                                  uint32_t *nout, void *sout, size_t *soutsz) {
    cardOpen();
    gKext.ringMc = card->ringMc;
    uint64_t none[4] = {0, 0, 0, 0}, *o = out ? out : none;
    char line[120] = "";
    switch (sel) {
    case PHXN_SEL_HELLO: return 0;
    case PHXN_SEL_READREGS:
        if (getenv("SIM_READ_ERROR")) return kIOReturnError;
        if (in[0] >= kRegs || in[1] != 1 || *soutsz != 4) return kIOReturnBadArgument;
        *static_cast<uint32_t *>(sout) = cardRead(static_cast<uint32_t>(in[0]));
        return 0;
    case PHXN_SEL_DBG_SMU: {
        IOExternalMethodArguments a{};
        a.scalarInput = in; a.scalarInputCount = nin; a.scalarOutput = o; a.scalarOutputCount = nout ? *nout : 0;
        IOAccelPhxNativeClient c;
        return c.doDbgSmu(&a);
    }
    case PHXN_SEL_DBG_PSP_RING: return gKext.pspRing(static_cast<uint32_t>(in[0]), in[1], o);
    case PHXN_SEL_DBG_VRAM_READ:
        if (in[0] + in[1] * 4 > kVram || *soutsz != in[1] * 4) return kIOReturnBadArgument;
        memcpy(sout, vram + in[0], in[1] * 4);
        return 0;
    case PHXN_SEL_DBG_VRAM_WRITE: {
        if (in[0] + 4 > kVram) return kIOReturnBadArgument;
        const uint32_t v = static_cast<uint32_t>(in[1]);
        snprintf(line, sizeof(line), "vramw 0x%x 0x%x", static_cast<uint32_t>(in[0]), v);
        logLine("%s", line);
        if (simFail(line)) return kIOReturnError;
        memcpy(vram + in[0], &v, 4);
        return 0;
    }
    case PHXN_SEL_DBG_FW_STAGE:
        if (in[0] + sinsz > PHX_VRAM_FWBUF_SIZE) return kIOReturnBadArgument;
        if (getenv("SIM_BIG_PICTURE")) return kIOReturnNotPermitted;        // PhxBringup::consoleFits
        if (static bool first = true; first) {                              // a phxctl process stages one piece
            uint32_t v;
            memcpy(&v, sin, 4);
            snprintf(line, sizeof(line), "stage 0x%x 0x%x", static_cast<uint32_t>(in[0]), v);
            logLine("%s", line);
            if (simFail(line)) return kIOReturnError;
            first = false;
        }
        memcpy(vram + PHX_VRAM_FWBUF_OFF + in[0], sin, sinsz);
        return 0;
    case PHXN_SEL_DBG_PSP_SUBMIT: return gKext.pspSubmit(static_cast<uint32_t>(in[0]), o);
    case PHXN_SEL_DBG_PSP_LOADIPFW: return gKext.loadIpFw(static_cast<uint32_t>(in[0]), static_cast<uint32_t>(in[1]), static_cast<uint32_t>(in[2]), o);
    case PHXN_SEL_DBG_PSP_CTL: return gKext.pspCtl(static_cast<uint32_t>(in[0]), static_cast<uint32_t>(in[1]), o);
    case PHXN_SEL_DBG_PSP_RAW: {
        uint32_t w[6];
        for (int i = 0; i < 6; i++) w[i] = static_cast<uint32_t>(in[i + 1]);
        return gKext.pspRaw(static_cast<uint32_t>(in[0]), w, o);
    }
    case PHXN_SEL_DBG_WRITE_REG: {
        snprintf(line, sizeof(line), "wreg 0x%x 0x%x", static_cast<uint32_t>(in[0]), static_cast<uint32_t>(in[1]));
        if (simFail(line)) return kIOReturnError;
        uint32_t rb = 0;
        IOReturn r = gKext.writeReg(static_cast<uint32_t>(in[0]), static_cast<uint32_t>(in[1]), &rb);
        o[0] = rb;
        return r;
    }
    }
    logLine("fakecard: selector %u is not modelled", sel);
    return kIOReturnUnsupported;
}
kern_return_t IOConnectCallScalarMethod(io_connect_t c, uint32_t sel, const uint64_t *in, uint32_t nin, uint64_t *out, uint32_t *nout) {
    return IOConnectCallMethod(c, sel, in, nin, nullptr, 0, out, nout, nullptr, nullptr);
}
#ifndef __APPLE__
int sysctlbyname(const char *, void *, size_t *, void *, size_t) { return -1; }
#endif
}
