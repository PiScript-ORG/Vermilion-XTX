/* SPDX-License-Identifier: MIT */
/*
 * vbios.h: the card's own video BIOS out of the ACPI table VFCT, where the PC's firmware leaves a copy, as amdgpu reads it
 * (amdgpu_bios.c amdgpu_acpi_vfct_bios); and whether an image is one of a Navi 31. No macOS, no hardware:
 * tests/mock/monitor_test.sh runs it as it is. The image never leaves this PC: Display Core and the display processor read it.
 */
#ifndef DCX_VBIOS_H
#define DCX_VBIOS_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint32_t vb16(const uint8_t *b, size_t at) { return b[at] | (uint32_t)b[at + 1] << 8; }
static inline uint32_t vb32(const uint8_t *b, size_t at) { return vb16(b, at) | vb16(b, at + 2) << 16; }

/* signature, length, check sum, the ATOM header, and the PCI ids of an RX 7900 XT / XTX: its length, or 0 */
static inline size_t vbios_ok(const uint8_t *b, size_t n)
{
   const size_t len = n > 0x4A ? b[2] * 512u : 0;
   uint8_t sum = 0;
   if (len < 0x200 || len > n || b[0] != 0x55 || b[1] != 0xAA)
      return 0;
   for (size_t i = 0; i < len; i++)
      sum += b[i];
   const uint32_t rom = vb16(b, 0x48), pci = vb16(b, 0x18);
   if (sum || rom + 0x24 > len || memcmp(b + rom + 4, "ATOM", 4) || pci + 8 > len || memcmp(b + pci, "PCIR", 4) || vb32(b, pci + 4) != 0x744C1002u)
      return 0;
   return len;
}

/* The image in a VFCT table (header 36 bytes, UUID 16, offset of the first image at 52; each image: 28 bytes, the device's ids at 12, its
 * length at 24). NULL = none for this card. */
static inline const uint8_t *vfct_image(const uint8_t *t, size_t n, size_t *len)
{
   if (n < 76 || memcmp(t, "VFCT", 4) || vb32(t, 4) > n)
      return NULL;
   n = vb32(t, 4);
   for (size_t at = n < 76 ? n : vb32(t, 52); at + 28 <= n && at >= 60;) {
      const uint32_t size = vb32(t, at + 24);
      if (size > n - at - 28)
         return NULL;
      if (vb32(t, at + 12) == 0x744C1002u && (*len = vbios_ok(t + at + 28, size)))
         return t + at + 28;
      at += 28 + (size_t)size;
   }
   return NULL;
}
#endif
