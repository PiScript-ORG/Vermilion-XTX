// SPDX-License-Identifier: MIT
// Host test of the card guard (kext b128, src/vermilion-boot/PhxRegGuard.h) on the simulated card of fakecard/: every
// write goes through the kext's real writeReg / pspRaw / loadIpFw / doDbgSmu (cut out of the source by regguard_test.sh).
// Asked after every refusal: did anything reach the card (its registers, its log)? NO hardware.
//   regguard_test <file with the registers the tools write, one hex number per line>
#include "fakecard/fakecard.cpp"
#include <string>
#include <vector>

static int passed, failed;
static void ok(const char *name, bool c) { c ? passed++ : failed++; if (!c) printf("FAIL  %s\n", name); }
static void okv(const char *name, uint32_t what, bool c) { c ? passed++ : failed++; if (!c) printf("FAIL  %s (0x%x)\n", name, what); }

// The names are Linux's (asic_reg headers, block bases of the card's IP discovery table), so this table is a second
// source next to the header under test: it must not be built from kOpen / kLimiters.
struct Named { uint32_t reg; const char *name; };
static const Named kNever[] = {
    // whole-chip windows
    {0x0, "MM_INDEX"}, {0x1, "MM_DATA"}, {0x6, "MM_INDEX_HI"}, {0xC, "PCIE_INDEX"}, {0xD, "PCIE_DATA"}, {0x10, "PCIE_INDEX_HI"}, {0x11, "PCIE_INDEX2_HI"},
    {0x14, "RSMU_INDEX"}, {0x15, "RSMU_DATA"}, {0xE4D, "REMAP_HDP_MEM_FLUSH_CNTL"},
    // security processor: flash update, USB-C controller, ring
    {0x160B3, "MP0 C2PMSG_115 (flash update command)"}, {0x160B4, "MP0 C2PMSG_116 (flash update address)"}, {0x160BE, "MP0 C2PMSG_126 (flash status)"},
    {0x16089, "MP0 C2PMSG_73 (flash doorbell)"}, {0x16080, "MP0 C2PMSG_64"}, {0x16083, "MP0 C2PMSG_67"}, {0x16091, "MP0 C2PMSG_81"}, {0x16040, "MP0 C2PMSG_0"},
    // power controller mailboxes
    {0x16282, "MP1 C2PMSG_66"}, {0x16292, "MP1 C2PMSG_82"}, {0x1629A, "MP1 C2PMSG_90"}, {0x16273, "MP1 C2PMSG_51"}, {0x16274, "MP1 C2PMSG_52"}, {0x1628A, "MP1 C2PMSG_74"},
    {0x16275, "MP1 C2PMSG_53"}, {0x16276, "MP1 C2PMSG_54"}, {0x1628B, "MP1 C2PMSG_75"}, {0x16263, "MP1 C2PMSG_35"},
    // thermal block and fan
    {0x16601, "THM_TCON_HTC"}, {0x16602, "THM_TCON_THERM_TRIP"}, {0x16605, "THM_GPIO_THERMTRIP_CTRL"}, {0x16606, "THM_GPIO_PWM_CTRL"}, {0x1660B, "THM_THERMAL_INT_CTRL"},
    {0x16682, "CG_MULT_THERMAL_CTRL"}, {0x1668B, "CG_FDO_CTRL0"}, {0x1668C, "CG_FDO_CTRL1"}, {0x1668D, "CG_FDO_CTRL2"}, {0x1668E, "CG_TACH_CTRL"},
    // BIOS chip and voltage regulator bus
    {0x168E0, "ROM_CNTL"}, {0x168E4, "ROM_INDEX"}, {0x168E5, "ROM_DATA"}, {0x168E8, "ROM_SW_CNTL"}, {0x168EA, "ROM_SW_COMMAND"}, {0x168EC, "ROM_SW_DATA_1"}, {0x1692B, "ROM_SW_DATA_64"},
    {0x16840, "CKSVII2C_IC_CON"}, {0x16844, "CKSVII2C_IC_DATA_CMD"}, {0x1685B, "CKSVII2C_IC_ENABLE"}, {0x16880, "CKSVII2C1_IC_CON"},
    // clocks, fuses, memory controller, data fabric
    {0x16C00, "CLK"}, {0x17000, "CLK"}, {0x1B000, "CLK"}, {0x1B400, "CLK"}, {0x17400, "FUSE"}, {0x14000, "UMC"}, {0x7000, "DF"},
    // the graphics core's current limiters, its own power management, power brake
    {0xB900, "DIDT_INDEX_AUTO_INCR_EN"}, {0xB90D, "DIDT_*, the last one"}, {0xBAC0, "SEDC_GL1_GL2_OVERRIDES"}, {0xBAED, "GC_EDC_CTRL"}, {0xBAF2, "GC_THROTTLE_CTRL"}, {0xBBCF, "SE_CAC_IND_DATA"},
    {0xEB06, "GRTAVFS_TARG_FREQ"}, {0xEB07, "GRTAVFS_TARG_VOLT"}, {0xEB47, "GRTAVFS_SE_TARG_VOLT"}, {0xE098, "GFX_IMU_SMUIO_VIDCHG_CTRL"}, {0xE09C, "GFX_IMU_GFXCLK_BYPASS_CTRL"},
    {0xE0A1, "GFX_IMU_RLC_THROTTLE_GFX"}, {0xE0B9, "GFX_IMU_PWROK"}, {0xE0E0, "GFX_IMU_FUSE_CTRL"}, {0xED45, "RLC_CAC_MASK_CNTL"}, {0xEE6D, "RLC_RLCS_DIDT_FORCE_STALL"},
    {0xEE83, "RLC_RLCS_POWER_BRAKE_CNTL"}, {0xEE84, "RLC_RLCS_POWER_BRAKE_CNTL_TH1"}, {0xEECD, "RLC_RLCS_IMU_VIDCHG_CNTL"}, {0xEECE, "RLC_RLCS_EDC_INT_CNTL"}, {0xEC43, "RLC_PG_CNTL"},
    {0xED08, "RLC_SMU_COMMAND"}, {0xEE05, "RLC_SMU_MESSAGE"},
    // monitors and connectors
    {0x5358, "DC_I2C_CONTROL"}, {0x5377, "DC_I2C_*, the last one"}, {0x5410, "DP_AUX0"}, {0x5496, "DP_AUX4, the last one"}, {0x5D90, "DC_GPIO_DDC1_MASK"}, {0x5DAB, "DC_GPIO_DDC*, the last one"},
    {0x5DE8, "DCIO"}, {0x63D4, "PANEL_PWRSEQ"}, {0x63D9, "BL_PWM"},
};
// Every register from here to there stays closed whatever the state of the card (only the named exceptions pass)
static const Named kClosedFrom[] = {{0x0010, "windows, NBIO"}, {0x0DE1, "NBIO, HDP, ATHUB, OSSSYS"}, {0x51E2, "display: I2C, AUX, links, pins, panel"}, {0x7EED, "video, display"},
                                    {0xE000, "IMU, AVFS"}, {0xEC4A, "RLC power, SMU mailboxes"}, {0xF8BB, "GC, NBIO"}, {0x12000, "video 1 .. MMHUB: UMC, MP0, MP1, THM, SMUIO, CLK, FUSE"}, {0x1A8F1, "MMHUB, CLK, GC segment 2 .. end"}};
static const uint32_t kClosedTo[] = {0x0DDF, 0x125F, 0x7E01, 0x9FFF, 0xEC47, 0xF899, 0x11FFF, 0x1A8ED, 0x3FFFF};

static const uint32_t kValues[] = {0, 1, 2, 0x00080000, 0x00020000, 0x80080, 0x0141E900, 0x80000000, 0xFFFFFFFF};

static size_t logSize() { char p[400]; snprintf(p, sizeof(p), "%s/log", dir()); FILE *f = fopen(p, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f); return static_cast<size_t>(n); }
// what the last call put into the log, without the kext's own lines
static size_t gLogAt;
static void mark() { gLogAt = logSize(); }
static std::string sent() {
    char p[400]; snprintf(p, sizeof(p), "%s/log", dir());
    FILE *f = fopen(p, "rb"); if (!f) return "";
    fseek(f, static_cast<long>(gLogAt), SEEK_SET);
    std::string out; char b[500];
    while (fgets(b, sizeof(b), f)) if (strncmp(b, "kext: ", 6)) out += b;
    fclose(f);
    return out;
}
static std::vector<uint32_t> gRegs;
static void snap() { gRegs.assign(card->reg, card->reg + kRegs); mark(); }
static bool untouched() { return !memcmp(gRegs.data(), card->reg, sizeof(card->reg)) && sent().empty(); }

static IOReturn wr(uint32_t reg, uint32_t v) { uint32_t rb = 0xDEAD; return gKext.writeReg(reg, v, &rb); }
static bool refused(uint32_t reg, uint32_t v, uint32_t why) {   // refused for this reason, counted, and nothing reached the card
    snap(); const SInt32 n = card->refused; uint32_t rb = 0x5A5A5A5A;
    const IOReturn r = gKext.writeReg(reg, v, &rb);
    return r == kIOReturnNotPermitted && rb == 0x5A5A5A5A && card->refused == n + 1 && card->why == why && card->what == reg && card->value == v && untouched();
}
static bool written(uint32_t reg, uint32_t v) {
    mark(); char want[60]; snprintf(want, sizeof(want), "wreg 0x%x 0x%x\n", reg, v);
    return wr(reg, v) == kIOReturnSuccess && card->reg[reg] == v && sent() == want;
}
static void cold() {   // a fresh card: nothing started
    memset(card, 0, sizeof(*card)); gKext.ringMc = 0; unsetenv("SIM_BL"); unsetenv("SIM_NO_SOS"); unsetenv("SIM_HDP_REMAP"); unsetenv("SIM_NO_DEBUG");
}
static bool raw(uint32_t cmd, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) {   // true = it went to the PSP
    const uint32_t w[6] = {a, b, c, d, e, f}; uint64_t out[4]; snap();
    const IOReturn r = gKext.pspRaw(cmd, w, out);
    const bool went = sent().compare(0, 4, "raw ") == 0;
    ok("raw: refused means nothing was sent", went ? r == kIOReturnSuccess : r == kIOReturnNotPermitted && untouched());
    return went;
}
static bool loadfw(uint32_t type) { uint64_t out[4]; snap(); const IOReturn r = gKext.loadIpFw(type, 0, 4096, out); const bool went = sent().compare(0, 7, "loadfw ") == 0;
    ok("loadfw: refused means nothing was sent", went ? r == kIOReturnSuccess : r == kIOReturnNotPermitted && untouched()); return went; }
static bool smuPriv(uint64_t msg, uint64_t arg, bool root) {
    uint64_t in[2] = {msg, arg}, o[2] = {0, 0}; IOExternalMethodArguments a{}; a.scalarInput = in; a.scalarInputCount = 2; a.scalarOutput = o; a.scalarOutputCount = 2;
    IOAccelPhxNativeClient c; c.privileged = root; snap(); const IOReturn r = c.doDbgSmu(&a);
    const std::string s = sent(); const bool went = s.compare(0, 4, "smu ") == 0 || s.compare(0, 4, "dal ") == 0;
    if (r == kIOReturnNotPermitted) ok("smu: a refusal has its reason", (card->why == phxguard::kSmuMessage || card->why == phxguard::kSmuNoAddress) && card->what == static_cast<uint32_t>(msg) && card->value == static_cast<uint32_t>(arg));
    ok("smu: refused means nothing was sent", went || (r != kIOReturnSuccess && untouched())); return went;
}
static bool smu(uint64_t msg, uint64_t arg) { return smuPriv(msg, arg, true); }

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    cardOpen(); cold();

    // 1. every register the tools write goes through, on a cold and on a running card, with its value
    FILE *f = fopen(argv[1], "r"); char line[64]; int n = 0;
    std::vector<uint32_t> tools;
    while (f && fgets(line, sizeof(line), f)) if (uint32_t r = static_cast<uint32_t>(strtoul(line, nullptr, 16))) { tools.push_back(r); n++; }
    if (f) fclose(f);
    ok("the list of the tools' registers was read", n > 250);
    for (uint32_t sos : {0u, 0x000EB03Fu}) { card->sos = sos; for (uint32_t r : tools) okv("a register the tools write", r, written(r, 0x12345678u ^ r)); }

    // 2. the named ones never, and no other register of the closed blocks, in any state of the card. The three pairs
    // with a rule of their own (SMN window, bootloader mailbox, HDP flush) are tested below.
    for (uint32_t sos : {0u, 0x000EB03Fu}) {
        cold(); card->sos = sos;
        for (const Named &x : kNever) for (uint32_t v : kValues) { const bool g = refused(x.reg, v, inAny(phxguard::kLimiters, x.reg) ? phxguard::kLimiter : phxguard::kNotListed); g ? passed++ : failed++; if (!g) printf("FAIL  %s 0x%x = 0x%x got through\n", x.name, x.reg, v); }
    }
    // the sweeps look at the return value only (one snapshot for the whole range, or it would take minutes)
    for (size_t i = 0; i < sizeof(kClosedFrom) / sizeof(kClosedFrom[0]); i++) {
        cold(); snap(); uint32_t through = 0, bad = 0; fcQuiet = true;
        for (uint32_t r = kClosedFrom[i].reg; r <= kClosedTo[i]; r++) {
            if (r == phxguard::kC2pmsg35 || r == phxguard::kC2pmsg36) continue;
            for (uint32_t v : {0u, 0xFFFFFFFFu}) if (!(r == 0xE17 && v == 0) && wr(r, v) != kIOReturnNotPermitted && !through++) bad = r;
        }
        fcQuiet = false;
        if (through) printf("      %s: %u writes got through, the first at 0x%x\n", kClosedFrom[i].name, through, bad);
        okv("a closed block stays closed", kClosedFrom[i].reg, !through && untouched());
    }
    {   // the size of kOpen without kLimiters: whoever changes those also changes this number, on purpose
        cold(); uint32_t open = 0; fcQuiet = true;
        for (uint32_t r = 0; r < kRegs; r++) if (wr(r, 1) == kIOReturnSuccess) open++;
        fcQuiet = false;
        printf("      %u of %u registers can be written\n", open, kRegs);
        ok("the open part has the known size", open == 26645);
    }
    ok("behind the end of the register window", wr(kRegs, 0) == kIOReturnBadArgument && wr(0xFFFFFFFFu, 0) == kIOReturnBadArgument);

    // 3. the SMN window: the six doorbell entries, nothing else, and the data follows the checked index
    cold();
    ok("smn data without an index", refused(0xF, 1, phxguard::kSmnTarget));
    for (uint32_t e = 0; e < 6; e++) {
        mark(); char want[120]; const uint32_t ix = (0x507A40u + e) * 4;
        snprintf(want, sizeof(want), "wreg 0xe 0x%x\nwreg 0xe 0x%x\nwreg 0xf 0x77\nsmn 0x%x 0x77\n", ix, ix, 0x507A40u + e);
        okv("smn doorbell entry", ix, wr(0xE, ix) == 0 && wr(0xF, 0x77) == 0 && sent() == want);
    }
    for (uint32_t ix : {0u, 4u, 0x59800u /* THM */, 0x5A380u /* ROM_CNTL */, 0x5A100u /* CKSVII2C */, 0x582CCu /* C2PMSG_115 */, 0x3B10528u /* a MP1 SRAM */, 0x141E8FCu, 0x141E918u, 0x141E901u, 0x141E902u, 0xFFFFFFFFu}) {
        card->reg[0xE] = 0; ok("smn: a good index first", wr(0xE, 0x141E900u) == 0);
        okv("smn index", ix, refused(0xE, ix, phxguard::kSmnTarget));
        okv("smn: no data after a refused index", ix, refused(0xF, 1, phxguard::kSmnTarget));
    }
    ok("smn: a good index again", wr(0xE, 0x141E904u) == 0);
    card->reg[0xE] = 0x59800u;   // somebody else (the power controller, another driver) moved the shared index in between
    mark();
    ok("smn: the data goes to the checked index", wr(0xF, 5) == 0 && sent() == "wreg 0xe 0x141e904\nwreg 0xf 0x5\nsmn 0x507a41 0x5\n");

    // 4. the bootloader mailbox: four commands, our buffer, only while the bootloader of a cold card waits
    cold();
    ok("boot: another buffer", refused(0x16064, 0x80081, phxguard::kBootCommand) && refused(0x16064, 0, phxguard::kBootCommand));
    ok("boot: our buffer", written(0x16064, 0x80080));
    for (uint32_t c : {0x00080000u, 0x10000000u, 0x00010000u}) okv("boot command", c, written(0x16063, c));
    // 0x04800000: USB-C controller update; the others: Linux's remaining bootloader commands (psp_v13_0.h, amdgpu_psp.h) and nonsense
    for (uint32_t c : {0x04800000u, 0x000D0000u, 0x000B0000u, 0x000E0000u, 0x000A0000u, 0x00030000u, 0x00000000u, 0x80000000u, 0xFFFFFFFFu, 0x00080001u, 0x00020001u}) okv("boot: other command", c, refused(0x16063, c, phxguard::kBootCommand));
    ok("boot: secure OS", written(0x16063, 0x00020000u) && card->sos);
    for (uint32_t c : {0x00080000u, 0x10000000u, 0x00010000u, 0x00020000u, 0x04800000u}) okv("boot: with the secure OS running", c, refused(0x16063, c, phxguard::kBootloader));
    ok("boot: address with the secure OS running", refused(0x16064, 0x80080, phxguard::kBootloader));
    setenv("SIM_BL", "0x80000000", 1);   // the mailbox alone does not tell a running card from a waiting one
    ok("boot: running, with the ready bit set", refused(0x16063, 0x00080000u, phxguard::kBootloader) && refused(0x16064, 0x80080, phxguard::kBootloader));
    cold(); setenv("SIM_BL", "0x00080000", 1);
    ok("boot: bootloader busy", refused(0x16063, 0x00080000u, phxguard::kBootloader) && refused(0x16064, 0x80080, phxguard::kBootloader));
    for (const char *v : {"0xFFFFFFFF", "0x80000001", "0x800000FF", "0x80080000", "0xC0000000"}) {   // all ones; ready, but an error or something else with it
        setenv("SIM_BL", v, 1);
        okv("boot: not exactly ready", static_cast<uint32_t>(strtoul(v, nullptr, 0)), refused(0x16063, 0x00080000u, phxguard::kBootloader) && refused(0x16064, 0x80080, phxguard::kBootloader));
    }
    cold(); card->sos = 0xFFFFFFFFu;
    ok("boot: C2PMSG_81 reads all ones", refused(0x16063, 0x00080000u, phxguard::kBootloader));
    cold(); gKext.fwBufMc = 0;
    ok("boot: driver has no buffer", refused(0x16064, 0, phxguard::kBootCommand));
    gKext.fwBufMc = gKext.fbMcBase + PHX_VRAM_FWBUF_OFF;

    // 5. the HDP flush: value 0 where the remap register points, if that is inside the bus interface
    cold();
    ok("hdp flush", written(0xE17, 0));
    ok("hdp: another value or place", refused(0xE17, 1, phxguard::kNotListed) && refused(0xE16, 0, phxguard::kNotListed) && refused(0x11000, 0, phxguard::kNotListed));
    setenv("SIM_HDP_REMAP", "0x44000", 1);
    ok("hdp flush where Linux leaves it", written(0x11000, 0) && refused(0xE17, 0, phxguard::kNotListed));
    for (uint32_t reg : {0x168E0u, 0x16682u, 0x160B3u, 0xB900u, 0x0u, 0xEu}) {   // a remap that points elsewhere opens nothing
        char v[20]; snprintf(v, sizeof(v), "0x%x", reg * 4); setenv("SIM_HDP_REMAP", v, 1);
        snap(); okv("hdp: remap into another block", reg, wr(reg, 0) == kIOReturnNotPermitted && untouched());
    }
    cold();

    // 6. raw PSP commands: only LOAD_TOC, from the staging buffer
    ok("raw without a ring", [] { const uint32_t w[6] = {0x08F00000, 0x80, 0x900, 0, 0, 0}; uint64_t o[4]; snap(); return gKext.pspRaw(0x20, w, o) == kIOReturnNotReady && untouched(); }());
    gKext.ringMc = 1;
    ok("LOAD_TOC", raw(0x20, 0x08F00000, 0x80, 0x900, 0, 0, 0) && raw(0x20, 0x08000000, 0x80, 0x1000000, 0, 0, 0));
    ok("LOAD_TOC from elsewhere", !raw(0x20, 0x06000000, 0x80, 0x900, 0, 0, 0) && !raw(0x20, 0x08F00000, 0, 0x900, 0, 0, 0) && !raw(0x20, 0x07FFFFFF, 0x80, 0x900, 0, 0, 0) &&
        !raw(0x20, 0x09000000, 0x80, 0x900, 0, 0, 0) && !raw(0x20, 0x08F00000, 0x80, 0, 0, 0, 0) && !raw(0x20, 0x08FFFFFF, 0x80, 0x900, 0, 0, 0) &&
        !raw(0x20, 0x08F00000, 0x80, 0x900, 1, 0, 0) && !raw(0x20, 0x08F00000, 0x80, 0x900, 0, 0, 1) && !raw(0x20, 0x08F00000, 0x80, 0xFFFFFFFF, 0, 0, 0));
    ok("SETUP_TMR is not among them", !raw(0x5, 0xFC000000, 0x85, 0x1300000, 2, 0xFC000000, 5) && !raw(0x5, 0x06000000, 0x80, 0x1300000, 2, 0x06000000, 0));
    {   // the kext sends it by itself: its own place, a whole number of pages, at most the room there is
        const auto tmr = [](uint32_t size) { uint64_t o[4]; snap(); return gKext.pspCtl(1, size, o) == kIOReturnSuccess; };
        ok("SETUP_TMR", tmr(0x1300000) && sent() == "raw 0x5 0xfc000000 0x85 0x1300000 0x2 0xfc000000 0x5\n" && tmr(0x1400000) && tmr(0x1000));
        ok("SETUP_TMR of a wrong size", !tmr(0) && untouched() && !tmr(0x1300800) && untouched() && !tmr(0x1401000) && untouched() && !tmr(~0u) && untouched());
        // where Linux puts it: the highest whole 32 MiB block with another one above its start
        ok("TMR where Linux has it", phxguard::tmrOffset(24560) == 0x5FC000000ull && phxguard::tmrOffset(20464) == 0x4FC000000ull && phxguard::tmrOffset(16368) == 0x3FC000000ull);
        ok("no TMR for a size that cannot be", !phxguard::tmrOffset(0) && !phxguard::tmrOffset(~0u) && !phxguard::tmrOffset(24561) && !phxguard::tmrOffset(256) && !phxguard::tmrOffset(24592));
        bool inside = true;
        for (uint32_t m = 8000; m <= 24576; m += 16) { const uint64_t t = phxguard::tmrOffset(m), end = static_cast<uint64_t>(m) << 20; inside &= t && !(t & 0x1FFFFFF) && t + PHX_VRAM_TMR_CAP <= end && t > 512ull << 20; }
        ok("the TMR ends inside the card's memory", inside);
    }
    for (uint32_t c = 0; c < 0x200; c++) if (c != 0x20) okv("another PSP command", c, !raw(c, 0x08F00000, 0x80, 0x900, 0, 0, 0) && card->why == phxguard::kPspCommand);
    ok("another PSP command, high bits", !raw(0x80000020u, 0x08F00000, 0x80, 0x900, 0, 0, 0) && !raw(0x10020u, 0x08F00000, 0x80, 0x900, 0, 0, 0));

    // 7. firmware: the types of the start-up and video scripts; the power controller's once, after we started a cold card
    cold(); gKext.ringMc = 1;
    static const uint32_t types[] = {7, 8, 13, 20, 21, 25, 26, 33, 34, 48, 49, 68, 69, 71, 72, 81, 82, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97};
    for (uint32_t t = 0; t < 300; t++) {
        bool want = false; for (uint32_t x : types) want |= x == t;
        if (t != 18) okv("firmware type", t, loadfw(t) == want);
    }
    setenv("SIM_DISPLAY", "1", 1);   // the display controller's firmware and one message, only for the program that lights the monitors
    ok("display firmware, then", loadfw(51) && !loadfw(50) && !loadfw(52) && !loadfw(73));
    ok("display message 0x14, then", smu(0x10014, 0) && smu(0x10014, 1) && !smu(0x10014, 2) && !smu(0x10012, 0) && !smu(0x10013, 0) && !smu(0x1000F, 0));
    unsetenv("SIM_DISPLAY");
    ok("and not otherwise", !loadfw(51) && !smu(0x10014, 0));
    ok("no power table (type 73)", !loadfw(73) && card->why == phxguard::kFirmware);
    ok("smu firmware into a card we did not start", !loadfw(18) && card->why == phxguard::kSmuFirmware);
    ok("the secure OS command", wr(0x16063, 0x00020000u) == 0);
    ok("smu firmware after our cold start, once", loadfw(18) && !loadfw(18) && !loadfw(18));
    cold(); setenv("SIM_BL", "0", 1); gKext.ringMc = 1;
    ok("a refused start command does not count", wr(0x16063, 0x00020000u) == kIOReturnNotPermitted && !loadfw(18));

    // 8. power controller messages (smu_v13_0_0_ppsmc.h, dalsmc.h); first: no table before both halves of its address were taken
    const auto early = [] { return !smu(0x12, 1) && card->why == phxguard::kSmuNoAddress && !smu(0x12, 5) && card->why == phxguard::kSmuNoAddress && !smu(0x12, 9) && card->why == phxguard::kSmuMessage; };
    cold(); card->smuUp = 1; ok("table without an address", early());
    ok("table with half an address: high", smu(0x0E, 0x80) && early());
    cold(); card->smuUp = 1; ok("table with half an address: low", smu(0x0F, 0x09000000) && early());
    for (const char *how : {"SIM_FAIL", "SIM_SMU_NO"}) {   // no answer; the answer "Failed"
        cold(); card->smuUp = 1; ok("the high half", smu(0x0E, 0x80));
        setenv(how, "smu 0xf", 1); ok("the low half was not taken", smu(0x0F, 0x09000000)); unsetenv(how);
        ok("table with an address that was not taken", early() && smu(0x0F, 0x09000000) && smu(0x12, 5));
    }
    cold(); card->smuUp = 1; ok("tools table address only", smu(0x10, 0x80) && smu(0x11, 0x09100000) && early());
    cold(); card->smuUp = 1;
    static const struct { uint32_t msg, arg; } send[] = {{1, 0x1234}, {2, 0}, {3, 0}, {6, 0}, {0xC, 0}, {0xD, 0}, {0xE, 0x80}, {0xF, 0x09000000}, {0x10, 0x80}, {0x11, 0x09100000}, {0x12, 1}, {0x12, 5}, {0x36, 0}, {0x2A, 0}, {0x2A, 0x10000},
        {0x2B, 0}, {0x1B, 2 << 16 | 456}, {0x1B, 2 << 16}, {0x1B, 2 << 16 | 1300}, {0x1F, 2 << 16 | 0xFF}, {0x1F, 3 << 16}, {0x1D, 2 << 16}, {0x10009, 8 << 16 | 0x14B}, {0x10009, 9 << 16 | 0x187}, {0x10011, 0}, {0x10011, 1}, {0x10002, 0},
        {0x1000B, 2 << 16 | 0xFF}, {0x1000B, 1 << 16 | 0xFF}, {0x1000C, 1 << 16}, {0x10009, 2 << 16 | 1300}, {0x10009, 3 << 16 | 2500}, {0x10009, 8 << 16 | 1950}, {0x10009, 9 << 16 | 2200}, {0x10008, 2}, {0x1000E, 1}, {0x1A, 500}, {0x1A, 2350}, {0x1A, 3300}, {0x1A, 0xFFFF}};
    for (const auto &m : send) okv("a message the tools use", m.msg, smu(m.msg, m.arg));
    static const struct { uint32_t msg, arg; const char *what; } never[] = {
        {0x32, 500, "SetPptLimit"}, {0x13, 9, "TransferTableDram2Smu"}, {0x13, 0, "TransferTableDram2Smu"}, {0x14, 0, "TransferTableDram2SmuWithAddr"}, {0x38, 0, "SetTemperatureInputSelect"}, {0x3A, 0, "SetThrottlerMask"},
        {0x3C, 0, "SetMGpuFanBoostLimitRpm"}, {0x04, 0, "SetAllowedFeaturesMaskLow"}, {0x05, 0, "SetAllowedFeaturesMaskHigh"}, {0x07, 0, "DisableAllSmuFeatures"}, {0x08, 0, "EnableSmuFeaturesLow"}, {0x09, 0, "EnableSmuFeaturesHigh"},
        {0x0A, 0x71000000, "DisableSmuFeaturesLow"}, {0x0B, 0, "DisableSmuFeaturesHigh"}, {0x28, 0, "AllowGfxOff"}, {0x29, 0, "DisallowGfxOff"}, {0x2F, 0, "Mode1Reset"}, {0x4F, 0, "Mode2Reset"}, {0x12, 9, "table 9, the I2C one"},
        {0x12, 0xFFFFFFFF, "a table number that does not exist"}, {0x1B, 2 << 16 | 1301, "memory clock limit above the card's"}, {0x1B, 0x2FFFF, "memory clock limit 65535"}, {0x1B, 0 << 16 | 3000, "graphics clock limit"},
        {0x1A, 0 << 16 | 200, "graphics clock limit"}, {0x19, 3 << 16 | 2500, "fabric clock limit"}, {0x1B, 1 << 16 | 1000, "SoC clock limit"}, {0x1D, 0, "graphics clock question"}, {0x0E, 0x81, "table address elsewhere"}, {0x0F, 0x08000000, "table address elsewhere"},
        {0x0F, 0x09200000, "table address elsewhere"}, {0x11, 0x06000000, "table address elsewhere"}, {0x2A, 0x20000, "a third video decoder"}, {0x10008, 1, "power table through the display mailbox"}, {0x10008, 9, "I2C table through the display mailbox"},
        {0x10009, 2 << 16 | 1301, "memory clock"}, {0x10009, 3 << 16 | 2501, "fabric clock"}, {0x10009, 8 << 16 | 1951, "display clock"}, {0x10009, 9 << 16 | 2201, "display clock"}, {0x1000A, 9 << 16 | 0xFFFF, "display clock"}, {0x10009, 11 << 16 | 1601, "display clock"}, {0x10009, 0 << 16 | 2000, "graphics clock"},
        {0x10009, 4 << 16 | 1000, "video clock"}, {0x1000B, 0, "graphics clock question"}, {0x10009, 1 << 16, "SoC clock, display side"}, {0x1000A, 1 << 16 | 500, "SoC clock, display side"}, {0x10014, 1, "SetAlwaysWaitDmcubResp"}, {0x10012, 0, "SetCabForUclkPstate"}, {0x10007, 0, "TransferTableSmu2Dram, display"}, {0x20002, 0, "a third mailbox"},
        {0x10005, 0x81, "display table address elsewhere"}, {0x10006, 0, "display table address elsewhere"}};
    for (const auto &m : never) { const bool g = !smu(m.msg, m.arg); g ? passed++ : failed++; if (!g) printf("FAIL  smu 0x%x 0x%x (%s) was sent\n", m.msg, m.arg, m.what); }
    {   // the graphics core's clock: only its soft maximum, from 500 to 3300 MHz or none; no other message, no other clock
        uint32_t through = 0, wrong = 0;
        for (uint32_t id = 0x19; id <= 0x1F; id++) for (uint32_t mhz = 0; mhz <= 0xFFFF; mhz++) {
            const bool sent = phxguard::smuClock(id, mhz) == phxguard::kOk, want = id == 0x1A && ((mhz >= 500 && mhz <= 3300) || mhz == 0xFFFF);
            through += sent; wrong += sent != want;
        }
        okv("the brake and nothing else", through, through == 2802 && !wrong);
        for (uint32_t clk = 1; clk <= 0xFFFF; clk++) wrong += clk != 2 && phxguard::smuClock(0x1A, static_cast<uint64_t>(clk) << 16 | 1000) == phxguard::kOk;
        okv("no soft maximum of another clock but the memory's", wrong, !wrong);
        ok("a clock beyond 32 bits", phxguard::smuClock(0x1A, 0x100000000ull | 1000) != phxguard::kOk);
    }
    {   // nothing outside the known ids, whatever the argument
        static const uint32_t known[] = {1, 2, 3, 6, 0xC, 0xD, 0xE, 0xF, 0x10, 0x11, 0x12, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x2A, 0x2B, 0x36};
        static const uint32_t dal[] = {2, 3, 4, 5, 6, 8, 9, 0xA, 0xB, 0xC, 0xD, 0xE, 0x10, 0x11, 0x15};
        uint32_t extra = 0;
        for (uint32_t id = 0; id < 0x400; id++) for (uint32_t arg : {0u, 1u, 2u, 0x80u, 0x20100u, 0x80100u}) {
            bool k = false, d = false; for (uint32_t x : known) k |= x == id; for (uint32_t x : dal) d |= x == id;
            if (!k && smu(id, arg)) extra = id;
            if (!d && smu(0x10000u | id, arg)) extra = 0x10000u | id;
        }
        okv("a message id outside the list", extra, !extra);
    }
    ok("messages need root and phxdebug", !smuPriv(2, 0, false) && [] { setenv("SIM_NO_DEBUG", "1", 1); const bool r = !smu(2, 0); unsetenv("SIM_NO_DEBUG"); return r; }());
    {   // the boot picture: every usual size fits below the PSP ring, 5120x2880 does not
        static constexpr uint64_t ring = 48ull << 20;
        const auto fits = [](uint64_t row, uint64_t h) { return phxguard::console(row, h, ring) == phxguard::kOk; };
        ok("boot pictures that fit", fits(0, 0) && fits(0, 1080) && fits(7680, 1080) && fits(13824, 1440) && fits(15360, 2160) && fits(20480, 1440) && fits(20480, 2160));
        ok("boot pictures that do not", !fits(20480, 2880) && !fits(30720, 4320) && !fits(~0ull, ~0ull) && !fits(1ull << 40, 1ull << 40));
        ok("to the byte", fits(4096, 12288) && !fits(4096, 12289) && !fits(4097, 12288));
    }
    ok("message arguments above 32 bits", !smu(1, 0x100000000ull) && !smu(0x100000002ull, 0));

    printf("RESULT: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
