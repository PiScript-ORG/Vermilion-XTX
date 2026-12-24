// SPDX-License-Identifier: MIT
// PhxRegGuard.h: which raw register writes (debug selector 108), raw PSP commands (107) and power-controller firmware
// loads (105) the kext passes on to the card (kext b128). Deny by default, whoever asks, without an off switch.
//
// The start-up scripts and display tools need raw writes, and those selectors are open to root while phxdebug=1 is set.
// Before b128 any register in BAR5 could be written, so one typo in a script could reach the parts of the card that a
// power-off does not repair or that keep it cool. Now only what the tools really write is open: tests/mock/regguard_test.sh
// reads the addresses out of the tools and checks every one. A tool that needs another register adds it to kOpen, with a
// look at what else sits next to it. Never to be opened on Navi 31 (BAR5 dword offsets; block bases: the card's IP
// discovery table, registers: Linux asic_reg headers):
//   0x00000-0x00016  index / data windows onto the whole chip (MM_INDEX, PCIE_INDEX, PCIE_INDEX2, RSMU_INDEX)
//   0x05358, 0x05D88, 0x063D4  the monitors' I2C lines, connector pins, panel power
//   0x07000          data fabric; 0x14000 memory controllers (UMC)
//   0x0B900, 0x0BAC0 fast current limiters of the graphics core (DIDT, EDC, THROTTLE, PCC, PWRBRK, CAC)
//   0x0E000-0x0EBFF  the graphics core's own power management: GFX_IMU (voltage changes, clock bypass, power good) and
//                    GRTAVFS (target voltage and frequency); 0x0EE00 on: the RLC's power brake and its mailboxes to both
//   0x16000-0x165FF  security processor and power controller mailboxes: BIOS chip update (C2PMSG_115 / 116), USB-C
//                    controller update (C2PMSG_35), power limits, overclocking, fan and I2C tables
//   0x16600          thermal sensors, trip points and the fan (THM)
//   0x16800-0x16BFF  SMUIO: the BIOS chip's SPI port (ROM_SW_*, 0x168E0) and the voltage regulator bus (CKSVII2C, 0x16840)
//   0x16C00-0x173FF, 0x1B000-0x1B5FF  clock generators; 0x17400 fuses
//
// The C2PMSG_35 / 36 pair is open for exactly the four commands that start the secure OS from the driver's own staging
// buffer, and only while the bootloader waits for one (Linux psp_v13_0_bootloader_load_component checks the same: the
// register has to read exactly 0x80000000).
//
// What this is not: a wall against a program that runs as root and wants to do harm. Such a program can write command
// packets into VRAM and let the GPU execute them. The guard is there for typos, wrong scripts and wrong cards.
//
// Kernel-free on purpose: tests/mock/regguard_test.sh runs this exact code.
#pragma once
#include <stdint.h>

namespace phxguard {

enum Why : uint32_t {
    kOk = 0,
    kNotListed,     // a register no tool writes
    kLimiter,       // the graphics core's current limiters, in the middle of an open range
    kSmnTarget,     // the SMN window with anything but the doorbell routing registers behind it
    kBootloader,    // a bootloader command while the bootloader is not waiting for one (running or unreadable card)
    kBootCommand,   // not one of the four start-up commands, or not our staging buffer
    kPspCommand,    // a raw PSP command other than LOAD_TOC
    kPspArgs,       // LOAD_TOC with an address or size outside the driver's own buffer
    kFirmware,      // a firmware type the scripts never load
    kSmuFirmware,   // power controller firmware for a card this driver did not start cold, or a second time
    kSmuMessage,    // a power controller message the tools never send, or an argument they never use
    kSmuNoAddress,  // a table from the power controller before this driver told it where to put one
    kConsole,       // the firmware's picture is so large that it reaches the PSP's command ring
    kWhyCount
};
constexpr const char *kWhyText[kWhyCount] = {
    "ok",
    "a register no tool writes",
    "current limiter of the graphics core",
    "SMN window: only the doorbell routing registers",
    "PSP bootloader is not waiting for a command",
    "not one of the four start-up commands from the driver's buffer",
    "PSP command not on the list",
    "PSP command with an address or size outside the driver's layout",
    "a firmware type the scripts never load",
    "power controller firmware into a card not started cold by this driver, or a second time",
    "a power controller message or argument the tools never use",
    "the power controller has no address for a table yet: the card was not started in this boot",
    "the boot picture is too large (5120x2880?): it reaches the memory the start-up needs. Start with a smaller resolution",
};
constexpr const char *whyText(uint32_t w) { return w < kWhyCount ? kWhyText[w] : "?"; }

struct Range {
    uint32_t first, last;   // BAR5 dword offsets, both included
};
template <unsigned N> constexpr bool inAny(const Range (&r)[N], uint32_t reg) {
    for (unsigned i = 0; i < N; i++)
        if (reg >= r[i].first && reg <= r[i].last)
            return true;
    return false;
}

constexpr Range kOpen[] = {
    {0x00DE0, 0x00DE0},   // NBIO RCC_DOORBELL_APER_EN
    {0x01260, 0x034BF},   // graphics, GC segment 0: SDMA, address translation, interrupts, queues
    {0x0397A, 0x039F1},   // display memory arbiter (DCHUBBUB): buffer sizes, stutter, watermarks; VTG0-3_CONTROL
    {0x03AA5, 0x03DDC},   // display image fetch, pipes 0-3 (HUBP, HUBPREQ, HUBPRET, CURSOR)
    {0x04F8A, 0x04FC1},   // ODM0-3: underflow state
    {0x04FEA, 0x051E1},   // OTG0-3: picture timing
    {0x07E02, 0x07EEC},   // video decoder 0: power status and its ring (UVD_*)
    {0x0A000, 0x0DFFF},   // graphics, GC segment 1: command processors, GRBM, RLC safe mode; without kLimiters
    {0x0EC48, 0x0EC49},   // RLC_CGTT_MGCG_OVERRIDE, RLC_CGCG_CGLS_CTRL: clock gating
    {0x0F89A, 0x0F89A},   // SDMA0_F32_CNTL
    {0x0F8BA, 0x0F8BA},   // SDMA1_F32_CNTL
    {0x1A8EE, 0x1A8F0},   // MMHUB AGP window
};
// Inside those, closed again (gc_11_0_0_offset.h):
constexpr Range kLimiters[] = {
    {0x0B900, 0x0B90D},   // DIDT_*: current-step limiter and its index window
    {0x0BAC0, 0x0BBCF},   // SEDC_GL1_GL2_OVERRIDES .. SE_CAC_IND_DATA: GC_EDC_*, GC_THROTTLE_*, PCC_*, PWRBRK_*, *_CAC_*
};

// The SMN window PCIE_INDEX2 / PCIE_DATA2 reaches every register of the chip, also those BAR5 does not map. The tools use
// it for S2A_DOORBELL_ENTRY_0..5_CTRL only (nbio_4_3_0_offset.h 0x4F7640 + segment 3 at 0x10400); the index is in bytes.
constexpr uint32_t kSmnIndexReg = 0x0000E, kSmnDataReg = 0x0000F;
constexpr uint32_t kDoorbellEntry0 = 0x507A40u, kDoorbellEntries = 6;
constexpr bool isSmnWindow(uint32_t reg) { return reg == kSmnIndexReg || reg == kSmnDataReg; }
constexpr bool isDoorbellEntry(uint32_t smnBytes) {
    return !(smnBytes & 3u) && (smnBytes >> 2) >= kDoorbellEntry0 && (smnBytes >> 2) < kDoorbellEntry0 + kDoorbellEntries;
}

// HDP_MEM_FLUSH_CNTL (write 0 = push CPU writes on to VRAM) sits where the NBIO remap register points: 0x385C bytes from
// the card's own firmware, 0x44000 after Linux (MMIO_REG_HOLE_OFFSET). Only the firmware can change that register (it is
// not on the list), and a target outside the bus interface's own blocks is not believed.
constexpr Range kHdpFlushRoom[] = {{0x00D20, 0x00F1F}, {0x10400, 0x11FFF}};
constexpr bool mayBeHdpFlush(uint32_t reg) { return inAny(kHdpFlushRoom, reg); }

// PSP bootloader mailbox (psp_v13_0.c): C2PMSG_36 takes the buffer's address >> 20, C2PMSG_35 the command
constexpr uint32_t kC2pmsg35 = 0x16063, kC2pmsg36 = 0x16064;
constexpr uint32_t kBlReady = 0x80000000u;            // C2PMSG_35: the bootloader waits for a command, the last one went well
constexpr uint32_t kBlLoadKdb = 0x00080000u, kBlLoadSpl = 0x10000000u, kBlLoadSysDrv = 0x00010000u, kBlLoadSos = 0x00020000u;
constexpr bool isBootMailbox(uint32_t reg) { return reg == kC2pmsg35 || reg == kC2pmsg36; }

// What a decision needs besides the register and the value; the kext reads it right before
struct State {
    uint32_t hdpRemap;      // the NBIO remap register (bytes) if mayBeHdpFlush(reg)
    uint32_t stageBuf1M;    // MC address of the driver's firmware buffer >> 20 (0 = unknown)
    uint32_t smnIndex;      // the last index this guard let through (0 = none), if isSmnWindow(reg)
    uint32_t sosAlive;      // C2PMSG_81, 0 until the secure OS runs, if isBootMailbox(reg)
    uint32_t bootMailbox;   // C2PMSG_35 as it reads now, if isBootMailbox(reg)
};

inline Why regWrite(uint32_t reg, uint32_t value, const State &s) {
    if (reg == kSmnIndexReg)
        return isDoorbellEntry(value) ? kOk : kSmnTarget;
    if (reg == kSmnDataReg)
        return isDoorbellEntry(s.smnIndex) ? kOk : kSmnTarget;
    if (isBootMailbox(reg)) {
        if (s.sosAlive != 0 || s.bootMailbox != kBlReady)   // b129: exactly, as Linux; an error bit used to pass
            return kBootloader;
        if (reg == kC2pmsg36)
            return s.stageBuf1M && value == s.stageBuf1M ? kOk : kBootCommand;
        return value == kBlLoadKdb || value == kBlLoadSpl || value == kBlLoadSysDrv || value == kBlLoadSos ? kOk : kBootCommand;
    }
    if (mayBeHdpFlush(reg) && s.hdpRemap == reg * 4 && value == 0)
        return kOk;
    if (!inAny(kOpen, reg))
        return kNotListed;
    return inAny(kLimiters, reg) ? kLimiter : kOk;
}

// psp_gfx_if.h. Everything else is refused, among it LOAD_TA / INVOKE_CMD (code inside the PSP), PROG_REG (registers
// written by the PSP) and BOOT_CFG (settings the card keeps); the kext sends LOAD_IP_FW, SETUP_TMR and AUTOLOAD_RLC by itself.
constexpr uint32_t kPspLoadToc = 0x20;

struct Layout {
    uint64_t stageMc, stageSize;   // the driver's firmware buffer
};

inline Why pspCommand(uint32_t cmd, const uint32_t w[6], const Layout &l) {
    const uint64_t mc = (static_cast<uint64_t>(w[1]) << 32) | w[0];
    if (cmd == kPspLoadToc) {   // toc_phy_addr, toc_size
        const bool inside = w[2] && mc >= l.stageMc && mc - l.stageMc < l.stageSize && w[2] <= l.stageSize - (mc - l.stageMc);
        return inside && l.stageMc && !w[3] && !w[4] && !w[5] ? kOk : kPspArgs;
    }
    return kPspCommand;
}

// Firmware types (psp_gfx_if.h GFX_FW_TYPE_*) the start-up and video scripts load. Not among them: 73 PPTABLE, a power
// table of its own; Linux never sends it to this chip either (smu_v13_0_init_pptable_microcode).
constexpr Range kFwTypes[] = {
    {7, 8},     // RLC_V, RLC_G
    {13, 13},   // VCN
    {18, 18},   // SMU
    {20, 21},   // RLC restore lists
    {25, 26},   // RLC_P, RLC_IRAM
    {33, 34},   // MES
    {48, 49},   // RLC_DRAM_BOOT, VCN0_RAM
    {68, 69},   // IMU
    {71, 72},   // SDMA
    {81, 82},   // MES KIQ
    {87, 97},   // PFP, ME, MEC and their stacks
};
// Linux never loads the power controller's firmware into a running one. The kext may do it once, after it has itself
// sent the command that starts the secure OS of a cold card.
constexpr uint32_t kFwSmu = 18;
// b133: the display controller's (DMCUB), only for the program that lights the monitors, which starts it right after
constexpr uint32_t kFwDmcub = 51;
struct SmuFirmware {
    bool allowed;   // the secure OS was started here and no power controller firmware sent since
    void bootCommandSent(uint32_t reg, uint32_t value) { if (reg == kC2pmsg35 && value == kBlLoadSos) allowed = true; }
    Why load(uint32_t fwType, bool display) const {
        if (fwType == kFwDmcub)
            return display ? kOk : kFirmware;
        if (!inAny(kFwTypes, fwType))
            return kFirmware;
        return fwType != kFwSmu || allowed ? kOk : kSmuFirmware;
    }
    void sent(uint32_t fwType) { if (fwType == kFwSmu) allowed = false; }   // whatever the PSP answered
};

// The boot picture starts at VRAM 0, and macOS writes its text console into it at any time: it must end before the PSP's
// command ring, or the console could write into commands while the PSP reads them. 48 MiB hold 3840x2160 (32), not 5120x2880.
constexpr Why console(uint64_t rowBytes, uint64_t rows, uint64_t ringOff) {
    return !rowBytes || rows <= ringOff / rowBytes ? kOk : kConsole;
}

// Where the PSP's own memory (TMR) goes, as a VRAM offset: where Linux has it. amdgpu's memory manager hands out blocks of a
// power of two from the top down; the TMR of this chip (0x1300000 bytes) gets the highest free 32 MiB one, below what the
// firmware keeps at the very end. Seen on an RX 7900 XTX (24560 MiB): 0x5fc000000. It matters for the display controller's
// firmware (DMCUB), which the PSP puts next to the TMR: on an RX 7800 XT it only ran with the TMR up there.
// memMiB: RCC_CONFIG_MEMSIZE. 0 = not a size such a card has.
constexpr uint64_t tmrOffset(uint32_t memMiB) {
    return memMiB >= 8000 && memMiB <= 24576 && !(memMiB & 15u) ? static_cast<uint64_t>(memMiB / 32 - 1) << 25 : 0;
}

// Arguments of the power controller messages that take a table or a clock (phx_debug.cpp doDbgSmu lists the messages).
// 0x12 TransferTableSmu2Dram: the tables below 9 of smu13_driver_if_v13_0_0.h; 9 is the I2C command table. The controller
// writes the table to the address 0x0E and 0x0F gave it (the kext lets only its own buffer through). b129: before both
// were answered OK in this boot that address is unknown, so the message waits for them.
constexpr uint32_t kSmuAddrHigh = 0x0E, kSmuAddrLow = 0x0F;
struct SmuTables {
    bool high, low;
    void answered(uint32_t msg) { if (msg == kSmuAddrHigh) high = true; if (msg == kSmuAddrLow) low = true; }   // with OK
    Why ask(uint64_t table) const { return table >= 9 ? kSmuMessage : high && low ? kOk : kSmuNoAddress; }
};
// 0x19-0x1C set a soft or hard clock limit, 0x1D-0x1F only ask; argument = clock << 16 | MHz. Set: the memory clock only,
// up to just above the top level of these cards (1249 MHz). Ask: memory and fabric clock.
// b131, the temperature guard's brake (tools/phxctl/gputemp.h): the soft maximum of the graphics core's clock, from the
// lowest level Linux has for this chip to a little above what the card reaches by itself, or 0xFFFF, with which Linux gives the
// choice back to the card. A soft maximum can only make the card slower. Its minimum and its hard limits stay closed.
constexpr uint32_t kClkGfx = 0, kClkUclk = 2, kClkFclk = 3, kUclkMaxMHz = 1300;
constexpr uint32_t kSetSoftMax = 0x1A, kGfxMinMHz = 500, kGfxTopMHz = 3300, kNoLimit = 0xFFFF;
inline Why smuClock(uint64_t msg, uint64_t arg) {
    const uint64_t clk = arg >> 16, mhz = arg & 0xFFFFu;
    if (msg >= 0x1D && msg <= 0x1F)
        return clk == kClkUclk || clk == kClkFclk ? kOk : kSmuMessage;
    if (clk == kClkGfx)
        return msg == kSetSoftMax && ((mhz >= kGfxMinMHz && mhz <= kGfxTopMHz) || mhz == kNoLimit) ? kOk : kSmuMessage;
    return msg >= 0x19 && msg <= 0x1C && clk == kClkUclk && mhz <= kUclkMaxMHz ? kOk : kSmuMessage;
}
// The display mailbox (dalsmc.h): 0x09 / 0x0A set a hard limit, 0x0B / 0x0C ask, for the clocks the display side owns, up
// to the top values Linux plans with on this chip (dcn32_fpu.c dcn3_2_soc), rounded up a little. DISPCLK: the limit Linux
// has for every DCN 3.2 ("HW recommends limit of 1950 MHz", dcn32_clk_mgr.c dcn32_init_clocks).
struct ClockMax { uint32_t clk, mhz; };
constexpr ClockMax kDalClocks[] = {
    {kClkUclk, kUclkMaxMHz}, {kClkFclk, 2500}, {8 /* DISPCLK */, 1950}, {9 /* DPPCLK */, 2200}, {11 /* DCFCLK */, 1600}, {12 /* DTBCLK */, 1600},
};
inline Why dalClock(uint32_t id, uint64_t arg) {
    if (arg >> 16 == 1)   // SOCCLK: Display Core asks for its levels (b133), nobody sets it
        return id == 0x0B || id == 0x0C ? kOk : kSmuMessage;
    for (const ClockMax &c : kDalClocks)
        if (arg >> 16 == c.clk)
            return id == 0x0B || id == 0x0C || ((id == 0x09 || id == 0x0A) && (arg & 0xFFFFu) <= c.mhz) ? kOk : kSmuMessage;
    return kSmuMessage;
}

}  // namespace phxguard
