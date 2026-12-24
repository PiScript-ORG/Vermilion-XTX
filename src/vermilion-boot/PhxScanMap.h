// SPDX-License-Identifier: MIT
/*
 * PhxScanMap.h (kext b136): where in video memory the GPU puts the frames it shows itself (GPU present), for up to four heads,
 * and whether that memory is free on this card. No kernel, no hardware: tests/mock/scanheads_test.sh runs it as it is.
 *
 * Three slots per head, above the 256 MiB the CPU sees: only the GPU writes them and only the display reads them. The place
 * depends on the head's number only, so no monitor, mode or plug ever moves a slot. Nothing is handed out before notFree()
 * found nothing against it.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace phxscan {

constexpr uint64_t kMiB = 1ull << 20;
constexpr unsigned kHeads = 4, kSlots = 3;
constexpr uint64_t kSlotBytes = 64 * kMiB;            // 7680x2160 (63.3 MiB) fits
constexpr uint64_t kHeadBytes = 256 * kMiB;           // three slots; the fourth 64 MiB stay empty
constexpr uint64_t kSlotsLo = 512 * kMiB, kSlotsEnd = kSlotsLo + kHeads * kHeadBytes;   // 512 to 1536 MiB
// A pool for graphics memory in VRAM, should this driver get one, may start here and not lower: 256 to 512 MiB is kept for
// pictures the CPU writes on boards with a larger window.
constexpr uint64_t kPoolMayStart = kSlotsEnd;
constexpr uint64_t kTmrDistance = 1024 * kMiB;        // the slots end at least this far below the PSP's protected memory

constexpr uint64_t slotOffset(unsigned head, unsigned slot) { return kSlotsLo + head * kHeadBytes + slot * kSlotBytes; }

// Whether [off, off + size) lies in ONE slot of one head: the only video memory above the CPU's window a client may map.
constexpr bool inOneSlot(uint64_t off, uint64_t size) {
    if (!size || size > kSlotBytes || off < kSlotsLo || off >= kSlotsEnd) return false;
    const uint64_t in = (off - kSlotsLo) % kHeadBytes;
    return in / kSlotBytes < kSlots && in % kSlotBytes + size <= kSlotBytes;
}

// ---- what the card's own BIOS keeps for itself (Linux: amdgpu_atomfirmware.c, atomfirmware.h). Two tables of the image:
// vram_usagebyfirmware names ranges in KiB, firmwareinfo 3.4 / 3.5 an amount at the end of the memory. An image that does not
// have the first one claims no range (Linux reads it so too). No firmwareinfo, or a layout not known here, is an answer nobody
// can read: known = false.
struct Claims {
    struct { uint64_t lo, hi; } r[2];                 // bytes, empty when lo == hi
    uint64_t atEnd;
    bool known;
};
inline bool get16(const uint8_t *b, size_t n, size_t at, uint32_t *v) {
    if (at + 2 > n) return false;
    *v = b[at] | static_cast<uint32_t>(b[at + 1]) << 8;
    return true;
}
inline bool get32(const uint8_t *b, size_t n, size_t at, uint32_t *v) {
    uint32_t lo = 0, hi = 0;
    if (!get16(b, n, at, &lo) || !get16(b, n, at + 2, &hi)) return false;
    *v = lo | hi << 16;
    return true;
}
inline Claims claims(const uint8_t *b, size_t n) {
    Claims c{};
    uint32_t rom = 0, master = 0, usage = 0, info = 0, len = 0;
    if (!b || !get16(b, n, 0x48, &rom) || rom + 8 > n || memcmp(b + rom + 4, "ATOM", 4)) return c;
    if (!get16(b, n, rom + 32, &master) || !master) return c;
    if (!get16(b, n, master + 4 + 2 * 4, &info) || !get16(b, n, master + 4 + 2 * 11, &usage) || !info) return c;
    // firmwareinfo: format 3, content 4 or 5: fw_reserved_size_in_kb at 84 in both
    uint32_t kb = 0;
    if (!get16(b, n, info, &len) || len < 88 || !get32(b, n, info + 84, &kb) || b[info + 2] != 3 || (b[info + 3] != 4 && b[info + 3] != 5)) return c;
    c.atEnd = static_cast<uint64_t>(kb) << 10;
    if (!usage) { c.known = true; return c; }
    // vram_usagebyfirmware 2.1: start, 16 bit firmware, 16 bit driver (the driver's lies below the start, or at the end: the
    // comment in atomfirmware.h). 2.2: a start and a size for each. The top two bits of a start are flags.
    if (!get16(b, n, usage, &len) || usage + 4 > n || b[usage + 2] != 2) return c;
    uint32_t a0 = 0, s0 = 0, a1 = 0, s1 = 0;
    if (b[usage + 3] == 1) {
        if (len < 12 || !get32(b, n, usage + 4, &a0) || !get16(b, n, usage + 8, &s0) || !get16(b, n, usage + 10, &s1)) return c;
        a0 &= 0x3FFFFFFFu;
        a1 = a0 >= s1 ? a0 - s1 : 0;
    } else if (b[usage + 3] == 2) {
        if (len < 20 || !get32(b, n, usage + 4, &a0) || !get16(b, n, usage + 8, &s0) || !get32(b, n, usage + 12, &a1) || !get32(b, n, usage + 16, &s1)) return c;
        a0 &= 0x3FFFFFFFu; a1 &= 0x3FFFFFFFu;
    } else {
        return c;
    }
    c.r[0].lo = static_cast<uint64_t>(a0) << 10; c.r[0].hi = c.r[0].lo + (static_cast<uint64_t>(s0) << 10);
    c.r[1].lo = static_cast<uint64_t>(a1) << 10; c.r[1].hi = c.r[1].lo + (static_cast<uint64_t>(s1) << 10);
    c.known = true;
    return c;
}

struct Facts {
    uint32_t fbBase, fbTop;       // DCN_VM_FB_LOCATION_BASE / _TOP as read: 16 MiB units, the top one included
    uint64_t vramMc;              // the GPU's address of the first byte of video memory
    uint64_t vramBytes;           // RCC_CONFIG_MEMSIZE
    uint64_t tmrPlace;            // phxguard::tmrOffset: where Linux has the protected memory, 0 = this size is none of our cards'
    uint64_t tmrNow;              // where this boot put it, 0 = not set up
    Claims bios;
};
// NULL = the slots may be used; else why not.
inline const char *notFree(const Facts &f) {
    if (f.fbBase == 0xFFFFFFFFu || f.fbTop == 0xFFFFFFFFu) return "the card does not answer";
    const uint64_t lo = static_cast<uint64_t>(f.fbBase & 0xFFFFFFu) << 24, hi = (static_cast<uint64_t>(f.fbTop & 0xFFFFFFu) + 1) << 24;
    if (!f.vramMc || lo != f.vramMc) return "the display does not see the video memory where the GPU has it";
    if (hi < f.vramMc + kSlotsEnd) return "the display does not see the slots' memory";
    if (!f.tmrPlace || f.vramBytes < f.tmrPlace) return "the size of the video memory does not read right";
    if (f.tmrPlace < kSlotsEnd + kTmrDistance || !f.tmrNow || f.tmrNow < kSlotsEnd + kTmrDistance) return "the slots would be near the PSP's protected memory";
    if (!f.bios.known) return "what the card's BIOS keeps for itself is not known";
    for (const auto &r : f.bios.r)
        if (r.lo < r.hi && r.lo < kSlotsEnd && r.hi > kSlotsLo) return "the card's BIOS keeps memory where the slots are";
    if (f.bios.atEnd > f.vramBytes || f.vramBytes - f.bios.atEnd < kSlotsEnd) return "the card's BIOS keeps memory where the slots are";
    return nullptr;
}

}  // namespace phxscan
