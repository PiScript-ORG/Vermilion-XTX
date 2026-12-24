// SPDX-License-Identifier: MIT
// edidsrc_test.cpp (audit K-18): src/vermilion-boot/PhxDdc.h scanoutSource and src/vermilion-boot/PhxVbios.h parse,
// built from the real headers (edidsrc_test.sh copies them; ALT_BOARD swaps the board table for another wiring).
//   1. scanoutSource over every DIG state of interest: on the reference board it answers exactly as the rule it
//      replaced (DP -> AUX = HPD, HDMI -> DDC1), except for TMDS on a DP connector and DVI (DIG_MODE 2), which that rule
//      got wrong: they read the DDC line of the connector on that pin. With another board table it follows the table.
//   2. PhxVbios parse on a synthesized AtomBIOS display object table of the reference board gives its four connectors
//      and their sources; random corruptions and truncations of the image never read out of bounds (ASan) and never
//      return more than `max` connectors.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "PhxDdc.h"
#include "PhxVbios.h"

static int gPass, gFail;
static void check(bool c, const char *what) { if (c) gPass++; else { gFail++; printf("FAIL  %s\n", what); } }
static uint32_t gRng = 1;
static uint32_t rnd() { gRng = gRng * 1103515245u + 12345u; return gRng >> 8; }

// a register file: DIG d's FE_CNTL / BE_CNTL / BE_EN_CNTL
static uint32_t gFe[5], gBe[5], gEn[5];
static uint32_t rdReg(void *, uint32_t r) {
    for (unsigned d = 0; d < 5; d++) {
        if (r == phxddc::kDig0FeCntl + phxddc::kDigStride * d) return gFe[d];
        if (r == phxddc::kDig0BeCntl + phxddc::kDigStride * d) return gBe[d];
        if (r == phxddc::kDig0BeEnCntl + phxddc::kDigStride * d) return gEn[d];
    }
    return 0;
}
static void wrReg(void *, uint32_t, uint32_t) {}
static void delayUs(void *, uint32_t) {}
// the rule scanoutSource used before K-18
static int oldRule() {
    for (unsigned d = 0; d < 5; d++) {
        if (!(gEn[d] & 1u) || (gFe[d] & 7u)) continue;
        const unsigned hpd = (gBe[d] >> 28) & 7u, mode = (gBe[d] >> 16) & 7u;
        if (mode == 0 && hpd < 5) return static_cast<int>(0x20 + hpd);
        if (mode == 3) return 0x10;
    }
    return -1;
}
// TMDS (DVI, HDMI) on an HPD pin the table lists: where the K-18 answer may differ from the old rule
static bool tmdsListed(unsigned d) {
    unsigned n = 0;
    const phxddc::Connector *t = phxddc::boardConnectors(&n);
    const unsigned hpd = (gBe[d] >> 28) & 7u, mode = (gBe[d] >> 16) & 7u;
    if (mode != 2 && mode != 3) return false;
    for (unsigned i = 0; i < n; i++) if (t[i].hpd == hpd) return true;
    return false;
}
// what a board table says for the first lit DIG (the expected K-18 answer)
static int tableRule() {
    unsigned n = 0;
    const phxddc::Connector *t = phxddc::boardConnectors(&n);
    for (unsigned d = 0; d < 5; d++) {
        if (!(gEn[d] & 1u) || (gFe[d] & 7u)) continue;
        const unsigned hpd = (gBe[d] >> 28) & 7u, mode = (gBe[d] >> 16) & 7u;
        if (mode != 0 && mode != 2 && mode != 3) continue;
        for (unsigned i = 0; i < n; i++) {
            if (t[i].hpd == hpd && mode != 0) return 0x10 + t[i].line;
            if (t[i].hpd == hpd && t[i].type == phxddc::kConnDp) return 0x20 + t[i].line;
        }
        if (mode == 0) return hpd < 5 ? static_cast<int>(0x20 + hpd) : -2;   // -2: the loop goes on (old rule too)
        return mode == 3 ? 0x10 : -2;
    }
    return -1;
}

static void put16(uint8_t *b, size_t o, uint16_t v) { b[o] = v & 0xFF; b[o + 1] = v >> 8; }
// An AtomBIOS image with a display object table v1.5 as an RX 7900 XTX's VBIOS has it (object ids, encoders, I2C and HPD
// records read from a card; the same wiring as the reference XT board): path 0 DP HPD3/AUX3 PHY A, path 1 DP HPD4/AUX4
// PHY E, path 2 DP HPD2/AUX2 PHY B, path 3 HDMI HPD0/DDC1 PHY D (line ids 0x93, 0x94, 0x92, 0x90; HPD pin = index + 1).
static size_t buildImage(uint8_t *b, size_t cap) {
    memset(b, 0, cap);
    const uint16_t rom = 0x100, master = 0x200, dobj = 0x300;
    put16(b, 0x48, rom);
    memcpy(b + rom + 4, "ATOM", 4);
    put16(b, rom + 32, master);
    put16(b, master + 4 + 2 * 22, dobj);
    b[dobj + 2] = 1; b[dobj + 3] = 5; b[dobj + 6] = 4;
    struct P { uint16_t oid, enc; uint8_t line, pin; } ps[4] = {
        {0x3113, 0x211E, 0x93, 4}, {0x3213, 0x2121, 0x94, 5}, {0x3313, 0x221E, 0x92, 3}, {0x340C, 0x2220, 0x90, 1}};
    uint16_t rec = 0x80;   // records, relative to dobj
    for (unsigned i = 0; i < 4; i++) {
        const size_t p = dobj + 8 + 16u * i;
        put16(b, p, ps[i].oid); put16(b, p + 2, rec); put16(b, p + 4, ps[i].enc);
        uint8_t *r = b + dobj + rec;
        r[0] = 1; r[1] = 4; r[2] = ps[i].line; r[3] = 0;   // I2C record
        r[4] = 2; r[5] = 4; r[6] = ps[i].pin; r[7] = 0;    // HPD record
        r[8] = 0xFF;                                       // end
        rec = static_cast<uint16_t>(rec + 16);
    }
    return dobj + rec + 16;
}

int main() {
    phxddc::Io io{nullptr, rdReg, wrReg, delayUs};
    // 1. scanoutSource: every single lit DIG (5 DIGs x 8 HPD x 8 modes x FE 0/1), then random register files
    long same = 0;
    for (unsigned d = 0; d < 5; d++)
        for (unsigned hpd = 0; hpd < 8; hpd++)
            for (unsigned mode = 0; mode < 8; mode++)
                for (unsigned fe = 0; fe < 2; fe++) {
                    memset(gFe, 0, sizeof gFe); memset(gBe, 0, sizeof gBe); memset(gEn, 0, sizeof gEn);
                    gEn[d] = 1; gFe[d] = fe; gBe[d] = (hpd << 28) | (mode << 16);
                    const int got = phxddc::scanoutSource(io);
                    int want = tableRule(); if (want == -2) want = -1;
#ifdef ALT_BOARD
                    if (got != want) { check(false, "alt board: scanoutSource does not follow the board table"); goto rnd_; }
#else
                    if ((got != oldRule() && !(fe == 0 && tmdsListed(d))) || got != want) { check(false, "reference board: scanoutSource differs from the old rule"); goto rnd_; }
#endif
                    same++;
                }
    check(same == 5 * 8 * 8 * 2, "scanoutSource: every single lit DIG");
rnd_:
    for (int t = 0; t < 200000; t++) {
        for (unsigned d = 0; d < 5; d++) { gFe[d] = rnd() & 7u; gBe[d] = rnd() << 8 ^ rnd(); gEn[d] = rnd() & 1u; if (rnd() % 3 == 0) gFe[d] = 0; }
        const int got = phxddc::scanoutSource(io);
        int want = -1;
        bool tmds = false;   // the DIG that answers is one the old rule may get wrong
        for (unsigned d = 0; d < 5 && want == -1; d++) {   // the first DIG that answers, in order
            if (!(gEn[d] & 1u) || (gFe[d] & 7u)) continue;
            uint32_t en[5]; memcpy(en, gEn, sizeof en);
            memset(gEn, 0, sizeof gEn); gEn[d] = 1;
            const int w = tableRule();
            memcpy(gEn, en, sizeof en);
            if (w != -2 && w != -1) { want = w; tmds = tmdsListed(d); }
        }
        if (got != want) { check(false, "random register files: not the board table's answer"); break; }
#ifndef ALT_BOARD
        if (!tmds && got != oldRule()) { check(false, "reference board: random register files differ from the old rule"); break; }
#else
        (void)tmds;
#endif
        if (t == 199999) check(true, "scanoutSource: random register files");
    }
#ifdef ALT_BOARD
    printf("RESULT: %d passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
#endif
    // the case seen on an XTX: a DVI monitor behind a DP -> DVI cable on DP HPD3 (DDC line 3), another monitor on HDMI
    for (unsigned mode = 2; mode < 4; mode++) {
        memset(gFe, 0, sizeof gFe); memset(gBe, 0, sizeof gBe); memset(gEn, 0, sizeof gEn);
        gEn[0] = 1; gBe[0] = (3u << 28) | (mode << 16);
        const int src = phxddc::scanoutSource(io);
        check(src == 0x13 && phxddc::hpdOfSource(0x13) == 3, "adapter on DP HPD3: DDC4, not the HDMI port's DDC1");
        bool sensed = false;
        check(phxddc::otherSource(src, (1u << 3) | (1u << 0), &sensed) == 0x10 && sensed, "adapter on DP HPD3: the other monitor is the HDMI one");
    }
    check(phxddc::hpdOfSource(0x10) == 0 && phxddc::hpdOfSource(0x23) == 3 && phxddc::hpdOfSource(0x11) == -1, "hpdOfSource: the connectors' own sources as before, an unused line none");
    // 2. PhxVbios
    static uint8_t img[4096], cpy[4096];
    const size_t len = buildImage(img, sizeof img);
    phxvbios::Connector cs[8];
    const unsigned n = phxvbios::parse(img, len, cs, 8);
    check(n == 4, "vbios: four display paths");
    unsigned nb = 0;
    const phxddc::Connector *ref = phxddc::boardConnectors(&nb);
    bool match = n == nb;
    for (unsigned i = 0; match && i < n; i++)
        match = cs[i].hpd == ref[i].hpd && cs[i].line == ref[i].line &&
                (cs[i].type == phxvbios::kDP) == (ref[i].type == phxddc::kConnDp) &&
                phxvbios::edidSource(cs[i]) == static_cast<int>(phxddc::connSource(ref[i]));
    check(match, "vbios: the synthesized image gives the board table (types, HPD, lines, sources)");
    check(cs[0].transmitter == 0 && cs[1].transmitter == 4 && cs[2].transmitter == 1 && cs[3].transmitter == 3, "vbios: transmitters A, E, B, D");
    check(phxvbios::parse(img, len, cs, 2) == 2, "vbios: at most max connectors");
    check(phxvbios::parse(nullptr, len, cs, 8) == 0 && phxvbios::parse(img, 0x40, cs, 8) == 0, "vbios: no image, or one cut before the ROM header: 0");
    memcpy(cpy, img, len); cpy[0x100 + 4] = 'X';
    check(phxvbios::parse(cpy, len, cs, 8) == 0, "vbios: no ATOM signature: 0");
    memcpy(cpy, img, len); cpy[0x300 + 3] = 3;
    check(phxvbios::parse(cpy, len, cs, 8) == 0, "vbios: unknown table revision: 0");
    long fuzzed = 0;
    for (int t = 0; t < 300000; t++) {
        memcpy(cpy, img, len);
        const unsigned k = 1 + rnd() % 8;
        for (unsigned j = 0; j < k; j++) cpy[rnd() % len] = static_cast<uint8_t>(rnd());
        const size_t l = rnd() % 4 ? len : rnd() % (len + 1);
        // a heap copy of exactly l bytes, so ASan sees any read past the end
        uint8_t *h = static_cast<uint8_t *>(malloc(l ? l : 1));
        memcpy(h, cpy, l);
        const unsigned m = phxvbios::parse(h, l, cs, 8);
        free(h);
        if (m > 8) { check(false, "vbios fuzz: more than max"); break; }
        fuzzed++;
    }
    check(fuzzed == 300000, "vbios fuzz: 300000 corrupted / truncated images, no fault, never more than max");
    printf("RESULT: %d passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
}
