// SPDX-License-Identifier: MIT
// PhxDisplayGuard.h: what the program that lights the monitors (src/display-core, AMD's own Display Core from Linux) may do
// to the card (kext b133). It runs as root outside the kernel; this is the kernel's side. Deny by default.
//
//   registers   exactly those Display Core writes on an RX 7900 XTX / XT, gathered by running it over some 1500 set-ups of one to
//               four monitors on a simulated card, from cold, with monitors already lit, and with monitors unplugged and plugged in again (tests/mock/dispguard_test.sh
//               runs it again and compares). None of them is outside the display controller, its clock dividers and one scratch register.
//   windows     the display controller's processor (DMCUB) reaches memory through windows. They may only open onto the
//               room this driver keeps for it, and its command queue has one place in there.
//   commands    the DMCUB drives the monitor outputs' transmitters and clock generators itself. Each command goes through
//               here, one by one, and only the kinds Display Core sends, with clocks these outputs can do.
//   messages    to the power controller go through the kext's own DAL function and PhxRegGuard.h dalClock(), not through here.
//
// Kernel-free: tests/mock/dispguard_test.sh runs this exact code.
#pragma once
#include <stdint.h>

namespace phxdisp {

enum Why : uint32_t { kOk = 0, kRegister, kMailbox, kWindow, kQueue, kState, kCommand, kClock, kInterrupt, kWhyCount };
constexpr const char *kWhyText[kWhyCount] = {
    "ok",
    "a register the display code never writes",
    "the power controller's mailbox: messages have their own way",
    "a window of the display processor outside its own memory",
    "the display processor's command queue is not where this driver has it",
    "not while the display processor runs",
    "a command for the display processor that is not on the list",
    "a clock no monitor output has",
    "an interrupt command that is not on the list",
};
constexpr const char *whyText(uint32_t w) { return w < kWhyCount ? kWhyText[w] : "?"; }

struct Range { uint16_t first, last; };   // BAR5 dwords, both included; sorted
constexpr Range kRegs[] = {
    {0x0052, 0x0052},   // BIF
    {0x00CC, 0x00CC},   // D1VGA
    {0x00CE, 0x00CE},   // D2VGA
    {0x00F8, 0x00FB},   // D3VGA
    {0x0100, 0x0101},   // PHYPLLA
    {0x0103, 0x0103},   // PHYPLLD
    {0x010C, 0x010C},   // PHYPLLE
    {0x0124, 0x0125},   // DENTIST
    {0x012F, 0x012F},   // OTG
    {0x0134, 0x0134}, {0x013C, 0x013C},   // DCCG
    {0x0140, 0x0142},   // OTG0
    {0x0144, 0x0146},   // OTG1
    {0x0148, 0x014A},   // OTG2
    {0x014C, 0x014E},   // OTG3
    {0x0159, 0x015C},   // DPPCLK0
    {0x016B, 0x016F},   // DCCG
    {0x0176, 0x0176},   // DPPCLK
    {0x34D8, 0x34DB}, {0x34DF, 0x34E2},   // DTBCLK
    {0x3521, 0x3522},   // DCCG
    {0x3540, 0x3540},   // DOMAIN0
    {0x3542, 0x3542},   // DOMAIN1
    {0x3544, 0x3544},   // DOMAIN2
    {0x3546, 0x3546},   // DOMAIN3
    {0x3549, 0x3549},   // DOMAIN16
    {0x354B, 0x354B},   // DOMAIN17
    {0x354D, 0x354D},   // DOMAIN18
    {0x354F, 0x354F},   // DOMAIN19
    {0x3555, 0x3555},   // DC
    {0x3802, 0x3802},   // MMHUBBUB
    {0x3846, 0x3847},   // AZF0ENDPOINT0
    {0x384C, 0x384D},   // AZF0ENDPOINT1
    {0x3852, 0x3852},   // AZF0ENDPOINT2
    {0x3858, 0x3859},   // AZF0ENDPOINT3
    {0x385E, 0x385F},   // AZF0ENDPOINT4
    {0x38CB, 0x38CB}, {0x38CD, 0x38CD},   // AZALIA
    {0x397A, 0x397E},   // DCHUBBUB
    {0x3984, 0x3985},   // COMPBUF
    {0x39BC, 0x39E1},   // DCHUBBUB
    {0x39EE, 0x39F1},   // VTG0
    {0x39F4, 0x39F4},   // DCFCLK
    {0x3AA5, 0x3AA7}, {0x3AA9, 0x3AB4}, {0x3AB6, 0x3AB6}, {0x3AB8, 0x3AB9},   // HUBP0
    {0x3AC7, 0x3AC7}, {0x3AC9, 0x3ACB}, {0x3ADA, 0x3ADC}, {0x3ADF, 0x3ADF}, {0x3AE8, 0x3AF0}, {0x3AF2, 0x3AF3},   // HUBPREQ0
    {0x3B03, 0x3B1A}, {0x3B1C, 0x3B1C}, {0x3B28, 0x3B28},
    {0x3B2C, 0x3B2C},   // HUBPRET0
    {0x3B38, 0x3B38},   // CURSOR0
    {0x3B81, 0x3B83}, {0x3B85, 0x3B90}, {0x3B92, 0x3B92}, {0x3B94, 0x3B95},   // HUBP1
    {0x3BA3, 0x3BA3}, {0x3BA5, 0x3BA7}, {0x3BB6, 0x3BB8}, {0x3BBB, 0x3BBB}, {0x3BC4, 0x3BCC}, {0x3BCE, 0x3BCF},   // HUBPREQ1
    {0x3BDF, 0x3BF6}, {0x3BF8, 0x3BF8}, {0x3C04, 0x3C04},
    {0x3C08, 0x3C08},   // HUBPRET1
    {0x3C14, 0x3C14},   // CURSOR0
    {0x3C5D, 0x3C5F}, {0x3C61, 0x3C6C}, {0x3C6E, 0x3C6E}, {0x3C70, 0x3C71},   // HUBP2
    {0x3C7F, 0x3C7F}, {0x3C81, 0x3C83}, {0x3C92, 0x3C94}, {0x3C97, 0x3C97}, {0x3CA0, 0x3CA8}, {0x3CAA, 0x3CAB},   // HUBPREQ2
    {0x3CBB, 0x3CD2}, {0x3CD4, 0x3CD4}, {0x3CE0, 0x3CE0},
    {0x3CE4, 0x3CE4},   // HUBPRET2
    {0x3CF0, 0x3CF0},   // CURSOR0
    {0x3D39, 0x3D3B}, {0x3D3D, 0x3D48}, {0x3D4A, 0x3D4A}, {0x3D4C, 0x3D4D},   // HUBP3
    {0x3D5B, 0x3D5B}, {0x3D5D, 0x3D5F}, {0x3D6E, 0x3D70}, {0x3D73, 0x3D73}, {0x3D7C, 0x3D84}, {0x3D86, 0x3D87},   // HUBPREQ3
    {0x3D97, 0x3DAE}, {0x3DB0, 0x3DB0}, {0x3DBC, 0x3DBC},
    {0x3DC0, 0x3DC0},   // HUBPRET3
    {0x3DCC, 0x3DCC},   // CURSOR0
    {0x4185, 0x4185},   // DPP
    {0x418F, 0x4190}, {0x419E, 0x419E}, {0x41AD, 0x41AE},   // CNVC
    {0x41BB, 0x41BB}, {0x41BD, 0x41BD}, {0x41CC, 0x41CC}, {0x41D1, 0x41D5},   // DSCL0
    {0x41E0, 0x41E1}, {0x41EE, 0x41EE}, {0x41FD, 0x41FD}, {0x4247, 0x4247},   // CM0
    {0x42F0, 0x42F0},   // DPP
    {0x42FA, 0x42FB}, {0x4309, 0x4309}, {0x4318, 0x4319},   // CNVC
    {0x4326, 0x4326}, {0x4328, 0x4328}, {0x4337, 0x4337}, {0x433C, 0x4340},   // DSCL1
    {0x434B, 0x434C}, {0x4359, 0x4359}, {0x4368, 0x4368}, {0x43B2, 0x43B2},   // CM1
    {0x445B, 0x445B},   // DPP
    {0x4465, 0x4466}, {0x4474, 0x4474}, {0x4483, 0x4484},   // CNVC
    {0x4491, 0x4491}, {0x4493, 0x4493}, {0x44A2, 0x44A2}, {0x44A7, 0x44AB},   // DSCL2
    {0x44B6, 0x44B7}, {0x44C4, 0x44C4}, {0x44D3, 0x44D3}, {0x451D, 0x451D},   // CM2
    {0x45C6, 0x45C6},   // DPP
    {0x45D0, 0x45D1}, {0x45DF, 0x45DF}, {0x45EE, 0x45EF},   // CNVC
    {0x45FC, 0x45FC}, {0x45FE, 0x45FE}, {0x460D, 0x460D}, {0x4612, 0x4616},   // DSCL3
    {0x4621, 0x4622}, {0x462F, 0x462F}, {0x463E, 0x463E}, {0x4688, 0x4688},   // CM3
    {0x4CFF, 0x4D05},   // FMT0
    {0x4D14, 0x4D1A},   // DPG0
    {0x4D44, 0x4D45},   // OPPBUF0
    {0x4D4C, 0x4D4C},   // OPP
    {0x4D59, 0x4D5F},   // FMT1
    {0x4D6E, 0x4D74},   // DPG1
    {0x4D9E, 0x4D9F},   // OPPBUF1
    {0x4DA6, 0x4DA6},   // OPP
    {0x4DB3, 0x4DB9},   // FMT2
    {0x4DC8, 0x4DCE},   // DPG2
    {0x4DF8, 0x4DF9},   // OPPBUF2
    {0x4E00, 0x4E00},   // OPP
    {0x4E0D, 0x4E13},   // FMT3
    {0x4E22, 0x4E28},   // DPG3
    {0x4E52, 0x4E53},   // OPPBUF3
    {0x4E5A, 0x4E5A},   // OPP
    {0x4F8A, 0x4F8C}, {0x4F8E, 0x4F90},   // ODM0
    {0x4F9A, 0x4F9C}, {0x4F9E, 0x4FA0},   // ODM1
    {0x4FAA, 0x4FAC}, {0x4FAF, 0x4FB0},   // ODM2
    {0x4FBA, 0x4FBC}, {0x4FBF, 0x4FC0},   // ODM3
    {0x4FEA, 0x4FF1}, {0x4FF3, 0x4FF3}, {0x4FF6, 0x4FFA}, {0x4FFD, 0x4FFD}, {0x5001, 0x5001}, {0x5012, 0x5012},   // OTG0
    {0x5014, 0x5014}, {0x501B, 0x501B}, {0x5026, 0x5026}, {0x5041, 0x5042}, {0x5045, 0x5048}, {0x504A, 0x504A},
    {0x5051, 0x5051},
    {0x506A, 0x5071}, {0x5073, 0x5073}, {0x5076, 0x507A}, {0x507D, 0x507D}, {0x5081, 0x5081}, {0x5092, 0x5092},   // OTG1
    {0x5094, 0x5094}, {0x509B, 0x509B}, {0x50A6, 0x50A6}, {0x50C1, 0x50C2}, {0x50C5, 0x50C8}, {0x50CA, 0x50CA},
    {0x50D1, 0x50D1},
    {0x50EA, 0x50F1}, {0x50F3, 0x50F3}, {0x50F6, 0x50FA}, {0x50FD, 0x50FD}, {0x5101, 0x5101}, {0x5112, 0x5112},   // OTG2
    {0x5114, 0x5114}, {0x511B, 0x511B}, {0x5126, 0x5126}, {0x5141, 0x5142}, {0x5145, 0x5148}, {0x514A, 0x514A},
    {0x5151, 0x5151},
    {0x516A, 0x5171}, {0x5173, 0x5173}, {0x5176, 0x517A}, {0x517D, 0x517D}, {0x5181, 0x5181}, {0x5192, 0x5192},   // OTG3
    {0x5194, 0x5194}, {0x519B, 0x519B}, {0x51A6, 0x51A6}, {0x51C1, 0x51C2}, {0x51C5, 0x51C8}, {0x51CA, 0x51CA},
    {0x51D1, 0x51D1},
    {0x52EF, 0x52EF},   // ODM
    {0x5358, 0x5359}, {0x5362, 0x5363}, {0x5366, 0x536B}, {0x536E, 0x536F}, {0x5372, 0x5372},   // DC
    {0x539E, 0x539E},   // DIO
    {0x53D8, 0x53D8},   // HPD0
    {0x53E8, 0x53E8},   // HPD2
    {0x53F0, 0x53F0},   // HPD3
    {0x53F8, 0x53F8},   // HPD4
    {0x5410, 0x5410}, {0x5419, 0x541A}, {0x5448, 0x544B}, {0x544E, 0x544E}, {0x5451, 0x5453}, {0x5464, 0x5467},   // DP
    {0x546A, 0x546A}, {0x546D, 0x546F}, {0x5480, 0x5483}, {0x5486, 0x5486}, {0x5489, 0x548B},
    {0x5528, 0x5529}, {0x552B, 0x552C},   // VPG0
    {0x5535, 0x5535}, {0x5538, 0x5539}, {0x553F, 0x553F}, {0x5542, 0x5543}, {0x5545, 0x5545}, {0x5547, 0x5547},   // AFMT0
    {0x554B, 0x554B}, {0x5551, 0x5551}, {0x5554, 0x5554}, {0x5556, 0x555C}, {0x555E, 0x556D}, {0x5570, 0x5571},   // DIG0
    {0x559F, 0x559F},
    {0x55C8, 0x55D3}, {0x55D7, 0x55D8}, {0x55DD, 0x55DE}, {0x55EB, 0x55EB}, {0x55F0, 0x55F1}, {0x55F5, 0x55F5},   // DP0
    {0x560C, 0x560F},
    {0x5628, 0x5629}, {0x562B, 0x562C},   // VPG1
    {0x5635, 0x5635}, {0x5638, 0x5639}, {0x563F, 0x563F}, {0x5642, 0x5643}, {0x5645, 0x5645}, {0x5647, 0x5647},   // AFMT1
    {0x564B, 0x564B}, {0x5651, 0x5651}, {0x5654, 0x5654}, {0x5656, 0x565C}, {0x565E, 0x566D}, {0x5670, 0x5671},   // DIG1
    {0x569F, 0x569F},
    {0x56C8, 0x56D3}, {0x56D7, 0x56D8}, {0x56DD, 0x56DE}, {0x56EB, 0x56EB}, {0x56F0, 0x56F1}, {0x56F5, 0x56F5},   // DP1
    {0x570C, 0x570F},
    {0x5828, 0x5829}, {0x582B, 0x582C},   // VPG3
    {0x5835, 0x5835}, {0x5838, 0x5839}, {0x583F, 0x583F}, {0x5842, 0x5843}, {0x5845, 0x5845}, {0x5847, 0x5847},   // AFMT3
    {0x584B, 0x584B}, {0x5851, 0x5851}, {0x5854, 0x5854}, {0x5856, 0x585C}, {0x585E, 0x586D}, {0x5870, 0x5871},   // DIG3
    {0x589F, 0x589F},
    {0x5928, 0x5929}, {0x592B, 0x592C},   // VPG4
    {0x5935, 0x5935}, {0x5938, 0x5939}, {0x593F, 0x593F}, {0x5942, 0x5943}, {0x5945, 0x5945}, {0x5947, 0x5947},   // AFMT4
    {0x594B, 0x594B}, {0x5951, 0x5951}, {0x5954, 0x5954}, {0x5956, 0x595C}, {0x595E, 0x596D}, {0x5970, 0x5971},   // DIG4
    {0x599F, 0x599F},
    {0x59C8, 0x59D3}, {0x59D7, 0x59D8}, {0x59DD, 0x59DE}, {0x59EB, 0x59EB}, {0x59F0, 0x59F1}, {0x59F5, 0x59F5},   // DP4
    {0x5A0C, 0x5A0F},
    {0x5D28, 0x5D28}, {0x5D88, 0x5D8A}, {0x5D90, 0x5D92}, {0x5D98, 0x5D9A}, {0x5D9C, 0x5D9E}, {0x5DA0, 0x5DA2},   // DC
    {0x5DB4, 0x5DB6},
    {0x5DBF, 0x5DBF},   // PHY
    {0x5DDD, 0x5DDD},   // DC
    {0x9000, 0x9003}, {0x9005, 0x900D},   // MPCC0
    {0x9015, 0x9018}, {0x901A, 0x9022},   // MPCC1
    {0x902A, 0x902D}, {0x902F, 0x9037},   // MPCC2
    {0x903F, 0x9042}, {0x9044, 0x904C},   // MPCC3
    {0x90A8, 0x90A8}, {0x90F3, 0x90F3}, {0x9106, 0x9106}, {0x9151, 0x9151}, {0x9164, 0x9164}, {0x91AF, 0x91AF},   // MPCC
    {0x91C2, 0x91C2}, {0x920D, 0x920D},
    {0x93D8, 0x93D8}, {0x93DC, 0x93DC}, {0x93E0, 0x93E0}, {0x93E4, 0x93E4}, {0x93F0, 0x93F7}, {0x93FE, 0x9404},   // MPC
    {0x940B, 0x9411}, {0x9418, 0x941E},
    {0x9453, 0x9453}, {0x948A, 0x948A}, {0x9493, 0x9493}, {0x94E3, 0x94E3}, {0x951A, 0x951A}, {0x9523, 0x9523},   // MPCC
    {0x9573, 0x9573}, {0x95AA, 0x95AA}, {0x95B3, 0x95B3}, {0x9603, 0x9603}, {0x963A, 0x963A}, {0x9643, 0x9643},
    {0x9E7B, 0x9E7D}, {0x9E81, 0x9E81}, {0x9E84, 0x9E84}, {0x9E8E, 0x9E8F}, {0x9E94, 0x9E94}, {0x9E97, 0x9E98},   // ABM0
    {0x9EBC, 0x9EBE}, {0x9EC2, 0x9EC2}, {0x9EC5, 0x9EC5}, {0x9ECF, 0x9ED0}, {0x9ED5, 0x9ED5}, {0x9ED8, 0x9ED9},   // ABM1
    {0x9EFD, 0x9EFF}, {0x9F03, 0x9F03}, {0x9F06, 0x9F06}, {0x9F10, 0x9F11}, {0x9F16, 0x9F16}, {0x9F19, 0x9F1A},   // ABM2
    {0x9F3E, 0x9F40}, {0x9F44, 0x9F44}, {0x9F47, 0x9F47}, {0x9F51, 0x9F52}, {0x9F57, 0x9F57}, {0x9F5A, 0x9F5B},   // ABM3
};
inline bool listed(uint32_t reg) {
    unsigned lo = 0, hi = sizeof(kRegs) / sizeof(kRegs[0]);
    while (lo < hi) {
        const unsigned m = (lo + hi) / 2;
        if (reg > kRegs[m].last) lo = m + 1; else hi = m;
    }
    return lo < sizeof(kRegs) / sizeof(kRegs[0]) && reg >= kRegs[lo].first;
}

// ---- the display processor (dcn_3_2_0_offset.h, segment 2 at 0x34C0) ------------------------------------------------------
constexpr uint32_t kRegion5Offset = 0x3658, kRegion5OffsetHigh = 0x3659, kRegion5Top = 0x3662;
constexpr uint32_t kCwBase = 0x3668, kCwTop = 0x3670, kCwOffset = 0x367B;   // CW3..CW6: one, one, and two (low, high) dwords each
constexpr uint32_t kInbox1Base = 0x3694, kInbox1Size = 0x3695, kInbox1Wptr = 0x3696, kInbox1Rptr = 0x3697;
constexpr uint32_t kGpint = 0x36B8, kCntl2 = 0x36C0;
constexpr bool isPlainDmcub(uint32_t r) {   // outboxes, scratch 0 / 14 / 15, DMCUB_CNTL, and the queue's read pointer
    return (r >= 0x3697 && r <= 0x369F) || r == 0x36A3 || r == 0x36B1 || r == 0x36B2 || r == 0x36B6;
}
constexpr uint32_t kQueueBytes = 0x2000, kCommandBytes = 64, kQueueBase = 0x64000000u;   // DMUB_RB_SIZE, DMUB_RB_CMD_SIZE, DMUB_CW4_BASE

struct Processor {
    uint64_t roomMc, roomSize;          // the memory it may use: MC address and size
    uint32_t base[4], low[4], high[4];  // CW3..CW6 as written last
    uint32_t low5, high5;
    uint32_t top[4], top5;              // bit 31 = open. An open window can be moved: looked at again before the processor starts
    uint64_t queueMc;                   // where CW4 put the command queue, 0 = nowhere yet
    bool running;                       // out of reset

    bool inRoom(uint32_t hi, uint32_t lo, uint64_t size) const {
        const uint64_t mc = static_cast<uint64_t>(hi) << 32 | lo;
        return roomSize && mc >= roomMc && mc - roomMc < roomSize && size <= roomSize - (mc - roomMc);
    }
    bool window(unsigned n, uint32_t end) const {    // CW3 + n, up to `end` (as in its TOP register), in the room
        const uint32_t last = end & 0x1FFFFFFFu, first = base[n] & 0x1FFFFFFFu;
        return last > first && base[n] && inRoom(high[n], low[n], last - first + 1ull);
    }
    bool window5(uint32_t end) const { return inRoom(high5, low5, (end & 0x1FFFFFFFu) + 1ull); }
    bool windowsStand() const {
        for (unsigned n = 0; n < 4; n++)
            if (top[n] >> 31 && !window(n, top[n]))
                return false;
        return !(top5 >> 31) || window5(top5);
    }
};

// Written only when an output's signal is switched off (a monitor came back and gets it anew), and only with 0: "send no
// metadata packets" for DIG 0, 1, 3 and 4. DP_SEC_METADATA_TRANSMISSION not for DIG 3, the HDMI socket.
constexpr bool zeroOnly(uint32_t reg) {
    const uint32_t dig = (reg - 0x5500u) >> 8, r = reg & 0xFFu;
    if (r == 0x1B)                                             // DPn_DP_SEC_METADATA_TRANSMISSION, 0x561B + 0x100 n
        return dig >= 1 && dig <= 5 && dig != 3 && dig != 4;
    return dig <= 4 && dig != 2 && (r == 0x49 || r == 0x53);   // DMEn_DME_CONTROL, DIGn_HDMI_METADATA_PACKET_CONTROL
}

// May this register get this value? With kOk the caller writes it; `p` then already counts it as written.
inline Why regWrite(uint32_t reg, uint32_t v, Processor &p) {
    if (reg == 0x16273 || reg == 0x16274 || reg == 0x1628A)
        return kMailbox;
    if (reg < kRegion5Offset || reg > kCntl2)
        return listed(reg) || (!v && zeroOnly(reg)) ? kOk : kRegister;
    if (isPlainDmcub(reg))
        return kOk;
    if (reg == kCntl2) {                // bit 0: soft reset
        if (!(v & 1u) && !p.queueMc)
            return kQueue;
        if (!(v & 1u) && !p.windowsStand())
            return kWindow;
        p.running = !(v & 1u);
        return kOk;
    }
    if (reg == kGpint) {                // status 1 << 28 | command << 16 | parameter; 0 clears it
        const uint32_t cmd = v >> 16 & 0xFFFu;
        return !v || (v >> 28 == 1 && (cmd == 1 || cmd == 2 || cmd == 8)) ? kOk : kInterrupt;   // version, stop, streams for idle
    }
    if (p.running)
        return kState;
    if (reg == kInbox1Wptr)
        return v ? kQueue : kOk;        // commands are put there by the kext
    if (reg == kInbox1Base)
        return v == kQueueBase ? kOk : kQueue;
    if (reg == kInbox1Size)
        return v == kQueueBytes ? kOk : kQueue;
    if (reg == kRegion5Offset) { p.low5 = v; return kOk; }
    if (reg == kRegion5OffsetHigh) { p.high5 = v; return kOk; }
    if (reg == kRegion5Top) {
        if (v >> 31 && !p.window5(v))
            return kWindow;
        p.top5 = v;
        return kOk;
    }
    if (reg >= kCwBase && reg < kCwBase + 4) {
        const unsigned n = reg - kCwBase;
        if (v != 0x63000000u + (n << 24))   // DMUB_CW3_BASE..CW6
            return kWindow;
        p.base[n] = v;
        return kOk;
    }
    if (reg >= kCwOffset && reg < kCwOffset + 8) {
        const unsigned n = (reg - kCwOffset) / 2;
        ((reg - kCwOffset) & 1u ? p.high : p.low)[n] = v;
        if (n == 1)
            p.queueMc = 0;
        return kOk;
    }
    if (reg >= kCwTop && reg < kCwTop + 4) {   // the end, and bit 31 opens it
        const unsigned n = reg - kCwTop;
        const uint32_t end = v & 0x1FFFFFFFu, begin = p.base[n] & 0x1FFFFFFFu;
        if (!(v >> 31)) {
            p.top[n] = v;
            return kOk;
        }
        if (!p.window(n, v))
            return kWindow;
        if (n == 1) {
            if (end - begin < 2 * kQueueBytes)
                return kQueue;
            p.queueMc = static_cast<uint64_t>(p.high[n]) << 32 | p.low[n];
        }
        p.top[n] = v;
        return kOk;
    }
    return kRegister;
}

// ---- its commands (dmub_cmd.h: type, sub type, payload bytes in the header; atomfirmware.h for the VBIOS ones) ------------
constexpr uint32_t kMaxPixel100Hz = 22000000;   // 2.2 GHz: more than one pipe of this display controller can draw
constexpr uint32_t kMaxSymbol10kHz = 81000;     // 810 MHz: DisplayPort HBR3; HDMI 2.0 needs 600

inline Why command(const uint32_t w[16]) {
    const uint32_t type = w[0] & 0xFFu, sub = w[0] >> 8 & 0xFFu, bytes = w[0] >> 24 & 0x3Fu;
    const auto b = [w](unsigned i) { return w[1 + i / 4] >> (i % 4 * 8) & 0xFFu; };   // payload byte i
    if (w[0] & 0xC0FE0000u || (w[0] & 0x10000u && type != 6))   // chained, reserved; only the question asks for an answer
        return kCommand;
    switch (type) {
    case 6:                                     // what can you do?
        return sub == 0 ? kOk : kCommand;
    case 66:                                    // ABM_SET_PIPE: no backlight control
        return sub == 5 && bytes == 8 && w[1] < 4 ? kOk : kCommand;
    case 75:                                    // CAB_FOR_SS: no action, or none any more
        return sub <= 1 ? kOk : kCommand;
    case 76:                                    // FW_ASSISTED_MCLK_SWITCH
        return sub <= 2 ? kOk : kCommand;
    case 128:
        break;                                  // the VBIOS functions
    default:
        return kCommand;
    }
    switch (sub) {
    case 0:                                     // DIGX_ENCODER_CONTROL: digid, action STREAM_SETUP, mode DP / DVI / HDMI, lanes, clock
        if (bytes != 12 || b(0) > 4 || b(1) != 0x0F || (b(2) != 0 && b(2) != 2 && b(2) != 3) || b(3) > 8)
            return kCommand;
        return w[2] <= kMaxPixel100Hz / 100 ? kOk : kClock;
    case 1:                                     // DIG1_TRANSMITTER_CONTROL: phy, action, mode or levels, lanes, clock
        if (bytes != 60 || b(0) > 4 || (b(1) != 0 && b(1) != 1 && b(1) != 7 && b(1) != 11) || b(3) > 8)
            return kCommand;                    // DISABLE, ENABLE, INIT, SETUP_VSEMPH
        return w[2] <= kMaxSymbol10kHz ? kOk : kClock;
    case 2:                                     // SET_PIXEL_CLOCK
        return bytes != 16 ? kCommand : w[1] <= kMaxPixel100Hz ? kOk : kClock;
    case 3:                                     // ENABLE_DISP_POWER_GATING
        return bytes == 4 ? kOk : kCommand;
    default:
        return kCommand;
    }
}

}  // namespace phxdisp
