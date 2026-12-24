// SPDX-License-Identifier: MIT
// PhxEdid.h: EDID validation and the "live or static" choice PhxAMDFB makes (M6 step 2). Kernel-free, so the same
// header builds in PhxBringup (PhxDdc.h::readEdid), in PhxAccel (phxfb.cpp) and in a host test of the development
// tree.
//
// Rules: an EDID is 128 or 256 bytes (block 0, plus block 1 when the read got it), starts with the fixed header
// 00 FF FF FF FF FF FF 00, and every block sums to 0 mod 256. Anything else, or a failed read, serves the fallback
// (kPhxEDID) unchanged.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace phxedid {

constexpr uint8_t kHeader[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

enum : int {
    kLive = 0,              // the live bytes are served
    kWhyReadFailed = 1,     // the read returned an error (its rc is reported separately)
    kWhyLength = 2,         // not 128 or 256 bytes
    kWhyHeader = 3,         // block 0 header wrong
    kWhyChecksum0 = 4,      // block 0 checksum wrong
    kWhyChecksum1 = 5,      // block 1 checksum wrong
    kWhyNoProvider = 6,     // PhxBringup absent or older than b79 (no phxEdidRead platform function)
    kWhyBusy = 7,           // the DDC engine stayed busy (debug.phxedid in use) past the bounded wait
    kWhyDisabled = 8,       // boot-arg -phxedidstatic
};

inline bool blockSumOk(const uint8_t *b) {
    uint8_t s = 0;
    for (int i = 0; i < 128; i++) s = static_cast<uint8_t>(s + b[i]);
    return s == 0;
}

inline bool headerOk(const uint8_t *b) {
    for (int i = 0; i < 8; i++) if (b[i] != kHeader[i]) return false;
    return true;
}

// kLive when `e` is a well-formed EDID of `len` bytes, else the kWhy* reason.
inline int check(const uint8_t *e, size_t len) {
    if (!e || (len != 128 && len != 256)) return kWhyLength;
    if (!headerOk(e)) return kWhyHeader;
    if (!blockSumOk(e)) return kWhyChecksum0;
    if (len == 256 && !blockSumOk(e + 128)) return kWhyChecksum1;
    return kLive;
}

// The bytes to serve. readWhy = kLive when the read itself succeeded, else the kWhy* reason it did not (kept as is).
// Copies the live EDID into out when the read succeeded and the bytes pass check(), else the fallback (at most 256
// bytes). Returns the length copied; *why = kLive or the reason the fallback is served.
inline size_t choose(int readWhy, const uint8_t *live, size_t liveLen, const uint8_t *fallback, size_t fbLen,
                     uint8_t out[256], int *why) {
    int w = readWhy != kLive ? readWhy : check(live, liveLen);
    const uint8_t *src = w == kLive ? live : fallback;
    size_t n = w == kLive ? liveLen : (fbLen > 256 ? 256 : fbLen);
    for (size_t i = 0; i < n; i++) out[i] = src[i];
    if (why) *why = w;
    return n;
}

// ---- an EDID for a monitor that could not be read --------------------------------------------------------------------
// The timing OTG n scans out, as register values (DCN 3.2 OTGn_OTG_*, phxhead::otgRegs): blank and sync are start 14:0,
// end 30:16; a CNTL bit 0 set = negative polarity. Same layout as PhxDpStream.h writes.
struct OtgTiming { uint32_t hTotal, hBlank, hSync, hSyncCntl, vTotal, vBlank, vSync, vSyncCntl; };
constexpr size_t kGenLen = 128;

// Writes a one-block EDID 1.3 whose only timing is the lit one: a neutral name, no serial, no physical size (0 = not
// known), sRGB colours. False (out untouched) when the registers hold no progressive timing a detailed descriptor can
// carry; the caller then keeps its built-in EDID. milliHz: the measured refresh; the pixel clock is computed from it.
inline bool fromOtg(const OtgTiming &t, uint32_t milliHz, uint8_t out[kGenLen]) {
    const uint32_t ht = (t.hTotal & 0x7fff) + 1, vt = (t.vTotal & 0x7fff) + 1;
    const uint32_t hbs = t.hBlank & 0x7fff, hbe = (t.hBlank >> 16) & 0x7fff, vbs = t.vBlank & 0x7fff, vbe = (t.vBlank >> 16) & 0x7fff;
    const uint32_t hss = t.hSync & 0x7fff, hse = (t.hSync >> 16) & 0x7fff, vss = t.vSync & 0x7fff, vse = (t.vSync >> 16) & 0x7fff;
    if (hbs <= hbe || vbs <= vbe || hbs > ht || vbs > vt || hse <= hss || vse <= vss || hse > hbe || vse > vbe) return false;
    const uint32_t w = hbs - hbe, h = vbs - vbe, hb = ht - w, vb = vt - h;
    const uint32_t hfp = ht - hbs + hss, hsw = hse - hss, vfp = vt - vbs + vss, vsw = vse - vss;
    if (w < 640 || h < 400 || w > 4095 || h > 4095 || hb > 4095 || vb > 4095 || hfp > 1023 || hsw > 1023 || vfp > 63 || vsw > 63) return false;
    if (milliHz < 20000 || milliHz > 255000) return false;
    const uint64_t hz = (static_cast<uint64_t>(ht) * vt * milliHz + 500) / 1000;
    const uint32_t clk = static_cast<uint32_t>((hz + 5000) / 10000);   // 10 kHz units
    const uint32_t khz = static_cast<uint32_t>(hz / ht / 1000);        // line rate
    if (!clk || clk > 0xffff || !khz || khz + 1 > 255) return false;

    uint8_t e[kGenLen] = {};
    for (int i = 0; i < 8; i++) e[i] = kHeader[i];
    e[8] = 0x5a; e[9] = 0x4d;                    // manufacturer id "VRM": in no vendor list we know of
    e[16] = 1; e[17] = 34;                       // week 1 of 2024: a date is mandatory
    e[18] = 1; e[19] = 3;
    e[20] = 0x80;                                // digital input
    e[23] = 120;                                 // gamma 2.2
    e[24] = 0x0e;                                // RGB colour, sRGB, the first descriptor is the preferred timing
    static const uint8_t kSrgb[10] = {0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54};
    for (int i = 0; i < 10; i++) e[25 + i] = kSrgb[i];
    for (int i = 38; i < 54; i++) e[i] = 1;      // no standard timings
    uint8_t *d = e + 54;
    const auto b = [](uint32_t v) { return static_cast<uint8_t>(v); };
    d[0] = b(clk); d[1] = b(clk >> 8);
    d[2] = b(w); d[3] = b(hb); d[4] = b(((w >> 8) << 4) | (hb >> 8));
    d[5] = b(h); d[6] = b(vb); d[7] = b(((h >> 8) << 4) | (vb >> 8));
    d[8] = b(hfp); d[9] = b(hsw); d[10] = b(((vfp & 15) << 4) | (vsw & 15));
    d[11] = b(((hfp >> 8) << 6) | ((hsw >> 8) << 4) | ((vfp >> 4) << 2) | (vsw >> 4));
    d[17] = b(0x18 | ((t.vSyncCntl & 1) ? 0 : 4) | ((t.hSyncCntl & 1) ? 0 : 2));   // digital separate sync, polarities
    d = e + 72;                                  // range limits: just this timing
    d[3] = 0xfd; d[5] = b(milliHz / 1000); d[6] = b((milliHz + 999) / 1000); d[7] = b(khz); d[8] = b(khz + 1);
    d[9] = b((clk + 999) / 1000); d[11] = 0x0a;
    for (int i = 12; i < 18; i++) d[i] = 0x20;
    d = e + 90;
    d[3] = 0xfc;
    static const char kName[14] = "Display\n     ";
    for (int i = 0; i < 13; i++) d[5 + i] = static_cast<uint8_t>(kName[i]);
    e[108 + 3] = 0x10;                           // unused descriptor
    uint8_t sum = 0;
    for (size_t i = 0; i < 127; i++) sum = static_cast<uint8_t>(sum + e[i]);
    e[127] = static_cast<uint8_t>(-sum);
    for (size_t i = 0; i < kGenLen; i++) out[i] = e[i];
    return true;
}

}  // namespace phxedid
