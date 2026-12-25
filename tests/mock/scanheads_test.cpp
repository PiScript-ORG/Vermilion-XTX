// SPDX-License-Identifier: MIT
// scanheads_test.cpp: GPU present for several heads, the kernel's rules: PhxScanMap.h (where the slots are and when they may be
// used), PhxScanHead.h against a model of the four pipes, phxredo.h, nvmtl_headscan.h. Built and mutated by scanheads_test.sh.
#include <cstdio>
#include <cstring>
#include <vector>
#include "scanheads_pipes.h"
#include "PhxRegGuard.h"
#include "PhxDisplays.h"
#include "phxhead.h"
#include "phxredo.h"
#include "nvmtl_headscan.h"
using namespace phxscan;

static int gPass, gFail;
static void check(bool ok, const char *what) { if (ok) gPass++; else { gFail++; printf("FAIL  %s\n", what); } }
static constexpr uint64_t kXtx = 24560 * kMiB, kTmr = phxguard::tmrOffset(24560);
static const char kA = 0, kB = 0, kC = 0;            // three clients

// ---- an image with the two tables, everything else empty
static std::vector<uint8_t> bios(int usageRev, uint32_t s0, uint32_t n0, uint32_t s1, uint32_t n1, uint32_t endKb, int infoRev = 5) {
    std::vector<uint8_t> b(1024);
    auto p16 = [&](size_t a, uint32_t v) { b[a] = static_cast<uint8_t>(v); b[a + 1] = static_cast<uint8_t>(v >> 8); };
    auto p32 = [&](size_t a, uint32_t v) { p16(a, v & 0xFFFF); p16(a + 2, v >> 16); };
    p16(0x48, 0x80); memcpy(&b[0x84], "ATOM", 4); p16(0x80 + 32, 0x100);
    p16(0x100 + 4 + 8, 0x200); p16(0x100 + 4 + 22, 0x300);
    p16(0x200, 108); b[0x202] = 3; b[0x203] = static_cast<uint8_t>(infoRev); p32(0x200 + 84, endKb);
    b[0x302] = 2; b[0x303] = static_cast<uint8_t>(usageRev);
    if (usageRev == 1) { p16(0x300, 12); p32(0x304, s0); p16(0x308, n0); p16(0x30A, n1); }
    else { p16(0x300, 48); p32(0x304, s0); p16(0x308, n0); p32(0x30C, s1); p32(0x310, n1); }
    return b;
}
static Facts facts(const Claims &c) { return Facts{0x8000, 0x85FF, Pipes::kFb, kXtx, kTmr, kTmr, c}; }
static void memory() {
    check(kTmr == 0x5FC000000ull, "the protected memory of an RX 7900 XTX");
    std::vector<uint8_t> none = bios(2, 0x40000000, 0, 0x40000000, 0, 0);
    Claims c = claims(none.data(), none.size());
    check(c.known && !c.atEnd && c.r[0].lo == c.r[0].hi && c.r[1].lo == c.r[1].hi, "a BIOS that keeps nothing");
    check(!notFree(facts(c)), "an XTX as the firmware leaves it: the slots may be used");
    check(kSlotsLo == 512 * kMiB && kSlotsEnd == 1536 * kMiB && kPoolMayStart == kSlotsEnd && kSlotsLo >= 256 * kMiB, "512 to 1536 MiB, outside the CPU's window");
    for (unsigned h = 0; h < kHeads; h++) for (unsigned k = 0; k < kSlots; k++) {
        const uint64_t o = slotOffset(h, k);
        check(inOneSlot(o, kSlotBytes) && inOneSlot(o, 1) && inOneSlot(o + kSlotBytes - 4096, 4096), "a whole slot, and any part of it");
        check(!inOneSlot(o, kSlotBytes + 1) && !inOneSlot(o + 1, kSlotBytes) && !inOneSlot(o + kSlotBytes - 4096, 8192) && !inOneSlot(o, 0), "never past its end");
        for (unsigned g = 0; g < kHeads; g++) for (unsigned j = 0; j < kSlots; j++)
            if (g != h || j != k) check(o + kSlotBytes <= slotOffset(g, j) || slotOffset(g, j) + kSlotBytes <= o, "no two slots share a byte");
    }
    check(!inOneSlot(slotOffset(0, 3), 4096) && !inOneSlot(slotOffset(3, 3), 4096), "the empty quarter of a head is nobody's");
    check(!inOneSlot(0, 4096) && !inOneSlot(0xA400000, 4096) && !inOneSlot(kSlotsLo - 4096, 4096) && !inOneSlot(kSlotsEnd, 4096) && !inOneSlot(kTmr, 4096) && !inOneSlot(~0ull - 4095, 4096), "page tables, protected memory, anything else: not mapped");
    // the checks, one by one
    const Facts ok = facts(c); Facts f;
    f = ok; f.fbTop = 0x8000 + 1536 / 16 - 1; check(!notFree(f), "the display's window ends with the last slot");
    f = ok; f.fbTop = 0x8000 + 1536 / 16 - 2; check(notFree(f), "or 16 MiB earlier: none");
    f = ok; f.fbBase = 0x8001; check(notFree(f), "the window starts elsewhere than the GPU's: none");
    f = ok; f.fbBase = f.fbTop = 0xFFFFFFFF; f.vramMc = 0xFFFFFFull << 24; check(notFree(f), "a card that reads as ones: none");
    f = ok; f.vramMc = 0; f.fbBase = 0; check(notFree(f), "no address of the video memory: none");
    f = ok; f.tmrPlace = 0; check(notFree(f), "a memory size that no card has: none");
    f = ok; f.vramBytes = 1536 * kMiB; check(notFree(f), "less memory than the protected memory's place: none");
    f = ok; f.tmrNow = 0; check(notFree(f), "protected memory not set up: none");
    f = ok; f.tmrNow = 96 * kMiB; check(notFree(f), "protected memory at its old place, below: none");
    f = ok; f.tmrNow = kSlotsEnd + kTmrDistance - 1; check(notFree(f), "protected memory nearer than 1 GiB: none");
    f = ok; f.tmrPlace = kSlotsEnd + kTmrDistance - 1; check(notFree(f), "or its place on this card");
    f = ok; f.bios.known = false; check(notFree(f), "no BIOS tables: none");
    auto with = [&](const std::vector<uint8_t> &b) { const Claims k = claims(b.data(), b.size()); return !k.known || notFree(facts(k)) != nullptr; };
    const uint32_t G = 1024 * 1024;                  // KiB
    check(with(bios(2, G, 64, 0, 0, 0)) && with(bios(2, 0, 0, G, 1024, 0)), "the BIOS keeps something inside: none (2.2, both ranges)");
    check(with(bios(2, G | 0x40000000, 64, 0, 0, 0)) && with(bios(2, 0, 0, G | 0x80000000u, 64, 0)), "its flag bits are not part of the address");
    check(with(bios(2, 512 * 1024 - 32, 64, 0, 0, 0)) && !with(bios(2, 512 * 1024 - 64, 64, 0, 0, 0)), "it reaches in, or ends just before");
    check(with(bios(2, 1536 * 1024 - 4, 8, 0, 0, 0)) && !with(bios(2, 1536 * 1024, 8, 0, 0, 0)), "it starts in the last slot, or right after");
    check(with(bios(1, G, 64, 0, 0, 0)) && with(bios(1, 1536 * 1024 + 32, 8, 0, 64, 0)) && !with(bios(1, 24560u * 1024 - 64, 64, 0, 20, 0)), "2.1: the driver's part lies below the firmware's");
    check(!with(bios(2, 0, 0, 0, 0, 512 * 1024)) && with(bios(2, 0, 0, 0, 0, 23100u * 1024)) && with(bios(2, 0, 0, 0, 0, 0xFFFFFFFF)), "what it keeps at the end: far away, or down to the slots");
    check(!with(bios(2, 0, 0, 0, 0, 0, 4)) && with(bios(2, 0, 0, 0, 0, 0, 3)) && with(bios(3, 0, 0, 0, 0, 0)), "tables of a layout not known: none");
    for (size_t n = 0; n < none.size(); n++) { std::vector<uint8_t> cut(none.begin(), none.begin() + static_cast<long>(n)); const Claims k = claims(cut.data(), n); if (n < 0x314 && k.known) { check(false, "a cut image is not known"); break; } }
    { std::vector<uint8_t> b = bios(2, G, 64, 0, 0, 0, 5), e = bios(2, 0, 0, 0, 0, 0xFFFFFFFF), i = none; const size_t m = b[0x80 + 32] | b[0x80 + 33] << 8;   // the ROM header is at 0x80
      b[m + 26] = b[m + 27] = 0; e[m + 26] = e[m + 27] = 0; i[m + 12] = i[m + 13] = 0; i[0] = 108; i[2] = 3; i[3] = 5;
      const Claims k = claims(b.data(), b.size());
      check(k.known && k.r[0].lo == k.r[0].hi && k.r[1].lo == k.r[1].hi && !with(b), "no table of ranges: no range is claimed");
      check(with(e), "but what it keeps at the end counts"); check(with(i), "no firmwareinfo: not known"); }
    none[0x84] = 'X'; check(!claims(none.data(), none.size()).known && !claims(nullptr, 0).known, "no ATOM image: not known");
}

// ---- the heads: 1080p console on pipe 0, 1440p on pipe 2, 3440x1440 on pipe 1, 1080p on pipe 3 without a back buffer
static const Pic kPic[4] = {{0, 1920, 1080, 7680, 0, 0}, {2, 2560, 1440, 10240, 64 * kMiB, 80 * kMiB}, {1, 3440, 1440, 13824, 96 * kMiB, 0}, {3, 1920, 1080, 7680, 240 * kMiB, 0}};
struct Rig {
    Pipes p; Head h[4]; Io io;
    Rig() : h{}, io(p.io()) { for (unsigned i = 0; i < 4; i++) { p.light(kPic[i]); h[i].head = i; h[i].pic = kPic[i]; h[i].fb = Pipes::kFb; h[i].front = h[i].pending = h[i].ghost = kNone; } }
    Result get(unsigned i, const void *who, bool free = true) { return h[i].acquire(io, who, i, kPic[i], Pipes::kFb, free); }
    Result three(unsigned i, const void *who) {
        Result r = kOk; unsigned k = 9;
        for (unsigned n = 0; n < 3 && r == kOk; n++) { r = h[i].allocSlot(io, who, kPic[i].width, kPic[i].height, kPic[i].pitch, 8, 0, &k); if (k != n) r = kBad; }
        return r;
    }
    uint64_t a(unsigned i) const { return Pipes::kFb + kPic[i].a; }
};
static void owners() {
    { Rig r;
      check(r.get(1, &kA) == kOk && r.get(1, &kB) == kBusy && r.get(1, &kA) == kBusy, "one owner per head");
      check(r.get(2, &kB) == kOk && r.get(0, &kA) == kOk && r.get(3, &kC) == kOk, "each head has its own");
      for (unsigned i = 0; i < 4; i++) check(r.three(i, r.h[i].who) == kOk, "three slots each");
      unsigned k; check(r.h[1].allocSlot(r.io, &kA, 2560, 1440, 10240, 8, 0, &k) == kFull, "no fourth slot");
      check(!memcmp(r.p.writes, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16), "nothing written yet");
      for (unsigned i = 0; i < 4; i++) check(r.h[i].present(r.io, r.h[i].who, tagOf(i, 1), 50 + i, true) == kOk, "a frame on every head");
      r.p.vblank();
      for (unsigned i = 0; i < 4; i++) { r.h[i].poll(r.io); check(r.p.up(kPic[i].pipe) == Pipes::kFb + slotOffset(i, 1) && r.h[i].shown == 50 + i && r.p.writes[kPic[i].pipe] == 3, "each on its own pipe, from its own slot"); }
      for (unsigned i = 0; i < 4; i++) for (unsigned g = 0; g < 4; g++) if (g != i) check(r.h[i].present(r.io, r.h[i].who, tagOf(g, 1), 1, true) == kBad, "another head's slot: refused");
      check(r.h[1].present(r.io, &kA, tagOf(1, 3), 1, true) == kBad && r.h[1].present(r.io, &kA, 0x111, 1, true) == kBad, "no such slot: refused");
      check(r.h[1].present(r.io, &kB, tagOf(1, 0), 1, true) == kNotYours && r.h[1].present(r.io, nullptr, tagOf(1, 0), 1, true) == kNotYours, "another client: refused");
      check(r.h[1].present(r.io, &kA, tagOf(1, 0), 1, false) == kNotReady, "a pipe that is being set up: refused");
      for (unsigned i = 0; i < 4; i++) check(r.p.writes[i] == 3, "a refusal writes nothing");
      check(!r.p.foreign, "only the three flip registers are ever written"); }
    { Rig r; r.get(1, &kA); check(r.h[1].present(r.io, &kA, tagOf(1, 0), 1, true) == kBad && !r.p.writes[2], "a slot that was not registered: refused"); }
    { Rig r; unsigned k; r.get(2, &kA);
      check(r.h[2].allocSlot(r.io, &kB, 3440, 1440, 13824, 8, 0, &k) == kNotYours && r.h[2].allocSlot(r.io, &kA, 3440, 1440, 13760, 8, 0, &k) == kBad && r.h[2].allocSlot(r.io, &kA, 3440, 1441, 13824, 8, 0, &k) == kBad &&
            r.h[2].allocSlot(r.io, &kA, 3456, 1440, 13824, 8, 0, &k) == kBad && r.h[2].allocSlot(r.io, &kA, 3440, 1440, 13824, 10, 0, &k) == kBad && r.h[2].allocSlot(r.io, &kA, 3440, 1440, 13824, 8, 4096, &k) == kBad, "a slot of another size, format or place: refused");
      check(r.three(2, &kA) == kOk, "the right one"); }
}
static void pipes() {
    const auto refuses = [](void (*spoil)(Rig &), Result want) { Rig r; spoil(r); const uint32_t before = r.p.writes[2]; const bool ok = r.get(1, &kA) == want && r.h[1].own == kCpu && r.p.writes[2] == before && !r.h[1].holds(&kA); return ok; };
    static const Regs q = regs(2);
    check(q.config == 0x3AA5 + 0x1B8 && q.flip == 0x3C93 && q.addrLo == 0x3C82 && q.inuseLo == 0x3C9C && q.otg == 0x5101 && q.frame == 0x510C, "pipe 2's registers");
    for (unsigned n = 0; n < 4; n++) { const Regs x = regs(n); const phxhead::FlipRegs f = phxhead::flipRegs(n); const phxhead::PipeRegs g = phxhead::pipeRegs(n);
        check(x.flip == f.flipCtl && x.addrLo == g.addrLo && x.addrHi == g.addrHi && x.pitch == f.pitch && x.inuseLo == f.inuseLo && x.inuseHi == f.inuseHi && x.otg == g.otgControl && x.frame == g.frame && x.cntl == g.hubpCntl, "both kexts name the same registers"); }
    check(refuses([](Rig &r) { r.p.reg[q.otg] = 0; }, kRefused) && refuses([](Rig &r) { r.p.reg[q.otg] = 1; }, kRefused) && refuses([](Rig &r) { r.p.reg[q.cntl] = 1; }, kRefused), "a dark pipe: refused");
    check(refuses([](Rig &r) { r.p.reg[q.config] = 10; }, kRefused) && refuses([](Rig &r) { r.p.reg[q.tiling] = 3; }, kRefused) && refuses([](Rig &r) { r.p.reg[q.control] = 1; }, kRefused), "another format, tiled, compressed: refused");
    check(refuses([](Rig &r) { r.p.reg[q.pitch]++; }, kRefused) && refuses([](Rig &r) { r.p.reg[q.dimension]--; }, kRefused) && refuses([](Rig &r) { r.p.reg[q.start] = 1 << 16; }, kRefused), "another size: refused");
    check(refuses([](Rig &r) { r.p.reg[q.addrLo] += 4096; r.p.reg[q.inuseLo] += 4096; }, kNotReady), "an unknown picture: not now");
    { Rig r; r.h[1].cpuFlip(r.io, Pipes::kFb + kPic[1].b, false);
      check(r.get(1, &kA) == kOk && r.three(1, &kA) == kOk && r.h[1].present(r.io, &kA, tagOf(1, 0), 3, true) == kOk, "a flip of the CPU's double buffer is still on its way: taken all the same");
      r.p.vblank(); r.h[1].poll(r.io); check(r.p.up(2) == Pipes::kFb + slotOffset(1, 0) && r.h[1].front == 0, "and the client's frame comes after it"); }
    { Rig r; r.get(1, &kA); r.three(1, &kA);         // let go with one frame up, one replaced and one on its way
      r.h[1].present(r.io, &kA, tagOf(1, 0), 1, true); r.p.vblank(); r.h[1].present(r.io, &kA, tagOf(1, 1), 2, true); r.p.reg[q.flip] &= ~kPending; r.h[1].present(r.io, &kA, tagOf(1, 2), 3, true);
      r.h[1].release(r.io, &kA); check(r.get(1, &kB) == kOk && r.three(1, &kB) == kOk && !r.h[1].reusable(r.io, 0) && !r.h[1].reusable(r.io, 1) && !r.h[1].reusable(r.io, 2), "the next client waits for all three");
      r.p.vblank(); check(r.h[1].reusable(r.io, 0) && !r.h[1].reusable(r.io, 2), "until the pipe has moved on"); }
    { Rig r; check(r.get(1, &kA, false) == kRefused && r.h[1].own == kCpu, "no memory for slots: refused"); }
    { Rig r; Pic big = kPic[1]; big.height = 7000; r.p.light(big); check(r.h[1].acquire(r.io, &kA, 1, big, Pipes::kFb, true) == kRefused, "larger than a slot: refused"); }
    { Rig r; r.h[1].cpuFlip(r.io, Pipes::kFb + kPic[1].b, false); r.p.vblank(); check(r.get(1, &kA) == kOk, "from the back buffer as well"); }
}
static void flips() {
    Rig r; r.get(1, &kA); r.three(1, &kA);
    Head &h = r.h[1];
    check(h.reusable(r.io, 0) && h.reusable(r.io, 1) && h.reusable(r.io, 2), "all free at first");
    h.present(r.io, &kA, tagOf(1, 0), 7, true);
    check(!h.reusable(r.io, 0) && h.reusable(r.io, 1), "on its way: not free");
    r.p.vblank(); h.poll(r.io);
    check(h.front == 0 && h.latched == 1 && !h.reusable(r.io, 0), "on the screen: not free");
    h.present(r.io, &kA, tagOf(1, 1), 8, true);
    // the pipe takes slot 1 just before slot 2 replaces it; EARLIEST_INUSE follows a little late (seen on hardware, b74)
    const Regs q = regs(2);
    r.p.reg[q.flip] &= ~kPending;
    h.present(r.io, &kA, tagOf(1, 2), 9, true);
    check(h.replaced == 1 && !h.reusable(r.io, 0) && !h.reusable(r.io, 1) && !h.reusable(r.io, 2), "a replaced flip may be on the screen: not free");
    r.p.vblank(); h.poll(r.io);
    check(h.front == 2 && h.reusable(r.io, 0) && h.reusable(r.io, 1) && h.shown == 9, "the next vblank frees both");
    // a register that shows the new address already while the flip is still pending counts as pending
    h.present(r.io, &kA, tagOf(1, 0), 10, true); h.poll(r.io); check(h.pending == 0 && h.front == 2, "not before the pipe has taken it");
    r.p.reg[q.flip] &= ~kPending; h.poll(r.io); check(h.pending == 0, "nor before EARLIEST_INUSE says so");
    r.p.reg[q.flip] |= kPending; r.p.reg[q.inuseLo] = r.p.reg[q.addrLo]; r.p.reg[q.inuseHi] = r.p.reg[q.addrHi]; h.poll(r.io); check(h.pending == 0, "nor while it says pending");
    check((r.p.reg[q.flip] & kImmediate) == 0, "always at the vblank");
    check(h.frames(r.io) == 2, "frames counted from the start");
}
static void cpuSide() {
    Rig r;
    check(r.h[1].cpuFlip(r.io, Pipes::kFb + kPic[1].b, false) == kOk && r.p.writes[2] == 3, "PhxAccel's double buffer");
    r.p.vblank(); check(r.p.up(2) == Pipes::kFb + kPic[1].b, "is on the screen");
    check(r.h[1].cpuFlip(r.io, Pipes::kFb + kPic[2].a, false) == kBad && r.h[1].cpuFlip(r.io, Pipes::kFb + slotOffset(1, 0), false) == kBad && r.h[1].cpuFlip(r.io, Pipes::kFb, false) == kBad && r.h[1].cpuFlip(r.io, 0, false) == kBad && r.p.writes[2] == 3, "another head's picture, a slot, anything else: refused");
    check(r.h[2].cpuFlip(r.io, Pipes::kFb, false) == kBad, "no back buffer is not address 0");
    check(r.h[0].cpuFlip(r.io, Pipes::kFb + 16 * kMiB, false) == kOk && r.h[1].cpuFlip(r.io, Pipes::kFb + 16 * kMiB, false) == kBad && PHX_DISPLAY_CONSOLE_BACK == phxhead::flipBRange(0).lo && PHX_DISPLAY_CONSOLE_END == phxhead::flipBRange(0).hi, "the console's back buffer at 16 MiB is head 0's");
    { Rig s; s.h[0].pic.height = 2200; check(s.h[0].cpuFlip(s.io, Pipes::kFb + 16 * kMiB, false) == kBad, "which a larger console does not have"); }
    // every size of a boot picture: the one place for its back buffer is taken, no other
    { bool right = true; unsigned with = 0;
      for (uint32_t pitch = 2560; pitch <= 32768; pitch += 1024)
          for (uint32_t lines = 480; lines <= 4320; lines += 120) {
              Rig s; s.h[0].pic.pitch = pitch; s.h[0].pic.height = lines;
              const uint64_t b = phx_display_console_back(static_cast<uint64_t>(pitch) * lines);
              with += b != 0;
              for (uint64_t at = 2 * kMiB; at < 64 * kMiB; at += 2 * kMiB) right &= s.h[0].cpuPicture(Pipes::kFb + at) == (at == b);
              right &= s.h[0].cpuPicture(Pipes::kFb) && !s.h[1].cpuPicture(Pipes::kFb + 20 * kMiB);
          }
      check(right && with > 300, "the console's back buffer, for every size of the picture");
      { Rig n; const uint64_t b = phx_display_console_back(static_cast<uint64_t>(kPic[2].pitch) * kPic[2].height); check(!kPic[2].b && !n.h[2].cpuPicture(Pipes::kFb + (b ? b : PHX_DISPLAY_CONSOLE_BACK)), "another head without a back buffer does not get the console's"); }
      Rig s; s.h[0].pic.pitch = 13824; s.h[0].pic.height = 1440; check(s.h[0].cpuFlip(s.io, Pipes::kFb + 20 * kMiB, false) == kOk, "3440x1440: at 20 MiB"); }
    r.p.vblank(); r.get(1, &kA); r.three(1, &kA);
    check(r.h[1].cpuFlip(r.io, r.a(1), false) == kBusy && r.h[1].cpuFlip(r.io, r.a(1), true) == kBusy && r.p.writes[2] == 3, "while a client has the head: never both");
    // the hand-over back: the last frame stays until a whole new one is there
    r.h[1].present(r.io, &kA, tagOf(1, 0), 5, true); r.p.vblank();
    r.h[1].release(r.io, &kB); check(r.h[1].own == kGpu, "nobody else can release it");
    const uint32_t w = r.p.writes[2];
    r.h[1].release(r.io, &kA);
    check(r.h[1].own == kBack && r.p.writes[2] == w && r.p.up(2) == Pipes::kFb + slotOffset(1, 0), "release: the last frame stays on the screen");
    check(r.h[1].present(r.io, &kA, tagOf(1, 1), 6, true) == kNotYours, "and the old client shows nothing more");
    check(r.h[1].watch(r.io, true, true) && r.p.writes[2] == w, "within a second PhxAccel copies a frame");
    check(r.h[1].cpuFlip(r.io, r.a(1), false) == kOk && r.h[1].own == kCpu, "and flips to it"); r.p.vblank();
    check(r.p.up(2) == r.a(1) && !r.h[1].watch(r.io, true, true), "then nobody watches any more");
    // nobody copies: the kext puts the picture back
    r.get(1, &kB); r.three(1, &kB); r.h[1].present(r.io, &kB, tagOf(1, 2), 5, true); r.p.vblank(); r.h[1].release(r.io, &kB);
    r.p.now += kBackNs; check(r.h[1].watch(r.io, true, true), "not yet"); r.p.now += 1;
    check(!r.h[1].watch(r.io, true, true), "after a second"); r.p.vblank(); check(r.p.up(2) == r.a(1) && r.h[1].own == kCpu, "release puts the picture back");
    // a new client while the last one's frame is up: that slot is not free for it
    r.get(1, &kA); r.three(1, &kA); r.h[1].present(r.io, &kA, tagOf(1, 1), 5, true); r.p.vblank(); r.h[1].release(r.io, &kA);
    check(r.get(1, &kC) == kOk && r.three(1, &kC) == kOk && r.h[1].reusable(r.io, 0) && !r.h[1].reusable(r.io, 1), "the next client does not draw into the frame that is up");
}
static void watchdogs() {
    Rig r;
    for (unsigned i = 0; i < 4; i++) { r.get(i, &kA); r.three(i, &kA); r.h[i].present(r.io, &kA, tagOf(i, 0), 1, true); }
    r.p.vblank();
    for (unsigned i = 0; i < 4; i++) check(r.h[i].watch(r.io, true, true) && r.h[i].own == kGpu && r.h[i].front == 0, "a healthy head is left alone");
    r.p.now += kIdleNs - 1; for (unsigned i = 0; i < 4; i++) if (i != 2) r.h[i].lastCall = r.p.now;
    r.p.now += 2;
    for (unsigned i = 0; i < 4; i++) r.h[i].watch(r.io, true, true);
    check(r.h[2].own == kBack && r.h[2].watchdog == 1 && r.h[0].own == kGpu && r.h[1].own == kGpu && r.h[3].own == kGpu, "5 s without a call: that head, and only that one");
    check(r.p.up(1) == Pipes::kFb + slotOffset(2, 0), "its last frame stays up");
    check(r.h[2].present(r.io, &kA, tagOf(2, 1), 1, true) == kNotYours, "the stale owner is refused");
    r.h[2].cpuFlip(r.io, r.a(2), false); r.p.vblank(); check(r.get(2, &kB) == kOk, "and another one may have it");
    r.h[2].release(r.io, &kA); check(r.h[2].holds(&kB), "which the stale owner cannot release");
    r.h[1].watch(r.io, false, true); check(r.h[1].own == kBack && r.h[0].own == kGpu, "debug.phxscan=0");
    // moved by somebody else
    const Regs q = regs(3); r.p.reg[q.addrLo] = 0x123000; r.p.latch(3);
    r.h[3].watch(r.io, true, true); r.p.vblank(); check(r.h[3].own == kCpu && r.p.up(3) == r.a(3), "a pipe that points elsewhere: the head's picture goes back up");
    // the program that sets up monitors has the pipe
    const uint32_t w = r.p.writes[0]; check(!r.h[0].watch(r.io, true, false) && r.h[0].own == kCpu && !r.h[0].holds(&kA) && r.p.writes[0] == w, "a pipe that is being set up: let go without a write");
    // taken by PhxAccel
    Rig s; s.get(1, &kA); s.three(1, &kA); check(!s.h[0].take(s.io) && s.h[1].take(s.io) && s.h[1].own == kBack && s.h[1].taken == 1, "PhxAccel takes a head back");
    // power-off
    Rig t; t.get(2, &kA); t.three(2, &kA); t.h[2].present(t.io, &kA, tagOf(2, 0), 1, true); t.p.vblank();
    check(t.h[2].home(t.io, true) && t.p.up(1) == t.a(2) && t.h[2].own == kCpu && t.p.slept < 50000, "the end: the picture is back when it returns");
    t.p.vblank(); t.get(2, &kA); t.three(2, &kA); t.h[2].present(t.io, &kA, tagOf(2, 0), 1, true); t.p.vblank(); t.p.dead[1] = true;
    check(!t.h[2].home(t.io, true) && (t.p.reg[regs(1).flip] & kImmediate), "a pipe that takes no flip: said so, after a bounded wait");
    check(!t.p.foreign && !r.p.foreign, "only flip registers written");
}
static void late() {
    using namespace phxredo;
    check(next(0, true, 5, 0) == kDrop && next(0, false, 0, 0) == kDrop, "nothing remembered");
    check(next(7, false, 0, 0) == kCopy, "the GPU's side let go: the CPU copies the last frame");
    check(next(7, true, 7, 1ull << 40) == kWait, "it is up, for however long the desktop stands still");
    check(next(7, true, 6, kLateNs - 1) == kWait && next(7, true, 6, kLateNs) == kTake && next(7, true, 0, kLateNs) == kTake, "it never came up: the head is taken back");
    check(behindSince(0, 7, 6, false, 100) == 100 && behindSince(100, 7, 6, false, 200) == 100 && behindSince(100, 7, 7, false, 200) == 0 && behindSince(100, 0, 6, false, 200) == 0, "how long it has been behind");
}
static void moving() {   // a video: every look finds the next frame remembered and the last one shown
    uint64_t b = 0; for (uint64_t t = 0; t < 100; t++) b = phxredo::behindSince(b, 7, 6, true, 1 + t * 50000000);
    check(!b, "not behind while frames keep coming up");
}
static void routes() {
    nvmtl_hm m = {}; m.n = 4; m.e[0] = {10, 0, 0, 0}; m.e[1] = {11, 3, 0, 0}; m.e[2] = {12, 1, NVMTL_HM_AMBIG, 0}; m.e[3] = {13, 2, 0, 0};
    check(nvmtl_hs_route(&m, 10) == 0 && nvmtl_hs_route(&m, 11) == 3 && nvmtl_hs_route(&m, 13) == 2, "a surface goes to its own head");
    check(nvmtl_hs_route(&m, 12) == -1 - NVMTL_HM_AMBIGUOUS && nvmtl_hs_route(&m, 99) == -1 - NVMTL_HM_UNKNOWN && nvmtl_hs_route(nullptr, 10) == -1 - NVMTL_HM_NOMAP, "two heads, unknown, no table: nowhere");
    const uint64_t o[4] = {3440 | 1440ull << 32, 13824, 7, 1};
    const nvmtl_hs_geo g = nvmtl_hs_geometry(o);
    check(g.w == 3440 && g.h == 1440 && g.pitch == 13824 && g.gen == 7 && g.allowed, "the kernel's geometry");
    check(nvmtl_hs_fits(&g, 3440, 1440, 13760) && nvmtl_hs_fits(&g, 3440, 1440, 13824) && nvmtl_hs_fits(&g, 3440, 1440, 14336), "the surface may have lines of another length");
    check(!nvmtl_hs_fits(&g, 1440, 3440, 13824) && !nvmtl_hs_fits(&g, 3440, 1440, 13000) && !nvmtl_hs_fits(&g, 3440, 1440, 13762) && !nvmtl_hs_fits(&g, 1920, 1080, 7680), "but not another size");
    nvmtl_hs_geo h = g; h.gen = 8; check(nvmtl_hs_same(&g, &h), "a table that grew: the same head"); h.pitch = 14080; check(!nvmtl_hs_same(&g, &h), "another line length is another size");
    const uint32_t f[3] = {4, 0, 4}; const int none[3] = {0, 0, 0}, b0[3] = {1, 0, 0}, b2[3] = {1, 0, 1};
    check(nvmtl_hs_slot(f, none, 0) == 0 && nvmtl_hs_slot(f, none, 1) == 2 && nvmtl_hs_slot(f, none, 3) == 0 && nvmtl_hs_slot(f, b0, 0) == 2 && nvmtl_hs_slot(f, b2, 0) == -1, "a slot that is free on both sides");
    uint32_t row = 0; int gone = 0; for (int i = 0; i < 119; i++) gone |= nvmtl_hs_refused(&row); check(!gone && nvmtl_hs_refused(&row), "120 frames nobody claims");
}
int main() {
    memory(); owners(); pipes(); flips(); cpuSide(); watchdogs(); late(); moving(); routes();
    printf("RESULT: %d passed, %d failed\n", gPass, gFail);
    return gFail != 0;
}
