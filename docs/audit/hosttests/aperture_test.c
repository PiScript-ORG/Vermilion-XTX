/* host test: mesboot gart() system-aperture computation (tools/phxctl/mesboot.c lines 135-146), compared with Linux
 * gfxhub_v3_0_init_system_aperture_regs (AGP off: LOW = fb_start >> 18, HIGH = fb_end >> 18, fb_end = base + memsize - 1). */
#include <stdio.h>
#include <stdint.h>
#define VRAM_MC 0x8000000000ull
static void ap(uint32_t fb_base, uint32_t fb_top, uint32_t *lo, uint32_t *hi) {
   uint32_t ap_lo = 0x00200000, ap_hi = 0x00213fbf;
   fb_base &= 0x00FFFFFFu; fb_top &= 0x00FFFFFFu;
   if (fb_base == (uint32_t)(VRAM_MC >> 24) && fb_top > fb_base && fb_top - fb_base < 0x1000u) {
      ap_lo = (uint32_t)(((uint64_t)fb_base << 24) >> 18);
      ap_hi = (uint32_t)((((uint64_t)fb_top << 24) | 0xFFFFFFull) >> 18);
   }
   *lo = ap_lo; *hi = ap_hi;
}
static uint32_t linux_hi(uint64_t memsize_mb) { return (uint32_t)((VRAM_MC + memsize_mb * 1024 * 1024 - 1) >> 18); }
int main(void) {
   struct { const char *what; uint32_t base, top; uint64_t memsize_mb; } c[] = {
      {"XT  (memsize 20464 MiB, top 0x84FE)", 0x8000, 0x84FE, 20464},
      {"XTX (memsize 24560 MiB, top 0x85FE)", 0x8000, 0x85FE, 24560},
      {"XTX if TOP covered all 24 GiB (0x85FF)", 0x8000, 0x85FF, 24560},
      {"read failed (0)", 0, 0, 24560},
      {"read 0xffffffff", 0xffffffff, 0xffffffff, 24560},
   };
   for (unsigned i = 0; i < sizeof c / sizeof c[0]; i++) {
      uint32_t lo, hi; ap(c[i].base, c[i].top, &lo, &hi);
      printf("%-42s -> LOW 0x%08x HIGH 0x%08x | Linux HIGH 0x%08x %s\n", c[i].what, lo, hi, linux_hi(c[i].memsize_mb),
             hi == linux_hi(c[i].memsize_mb) ? "same" : "differs");
   }
   return 0;
}
