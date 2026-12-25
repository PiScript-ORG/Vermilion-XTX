// SPDX-License-Identifier: MIT
/*
 * PhxDisplays.h (kext b133): which monitors are lit, by which pipe, and where the picture of each one is. The program that
 * lights them (src/display-core) fills the table in, the boot kext compares it with what the card really does before it
 * believes it, and the accelerator kext makes one framebuffer per entry. No kernel, no hardware, C and C++:
 * tests/mock/displays_test.sh runs it as it is.
 *
 * Entry 0 is the monitor with the boot console: pipe 0, its picture at the start of VRAM. The others follow without a gap.
 */
#ifndef PHX_DISPLAYS_H
#define PHX_DISPLAYS_H
#include <stdbool.h>
#include <stdint.h>

#define PHX_DISPLAYS_VERSION 1u
#define PHX_DISPLAYS_MAX 4u          /* DCN 3.2 has four pipes */
#define PHX_DISPLAY_EDID_MAX 512u

struct phx_display {
   uint32_t pipe;                    // OTG n and HUBP n
   uint32_t width, height, pitch;    // of the picture: pixels, lines, bytes from one line to the next
   uint32_t khz;                     // pixel clock
   uint32_t hfp, hsync, htotal;      // the timing around it, pixels
   uint32_t vfp, vsync, vtotal;      // and lines
   uint32_t flags;                   // PHX_DISPLAY_*
   uint64_t a, b;                    // byte offsets in VRAM of the picture and of its back buffer (0 = has none)
   uint32_t edid_len, reserved;
   uint8_t edid[PHX_DISPLAY_EDID_MAX];
};
#define PHX_DISPLAY_HPOS 1u          /* sync polarity positive */
#define PHX_DISPLAY_VPOS 2u

struct phx_displays {
   uint32_t version, n;
   struct phx_display d[PHX_DISPLAYS_MAX];
};
#ifdef __cplusplus
static_assert(sizeof(struct phx_display) == 584 && sizeof(struct phx_displays) == 8 + 4 * 584, "the layout is part of the interface");
#else
_Static_assert(sizeof(struct phx_display) == 584 && sizeof(struct phx_displays) == 8 + 4 * 584, "the layout is part of the interface");
#endif

static inline uint64_t phx_display_bytes(const struct phx_display *d) { return (uint64_t)d->pitch * d->height; }
static inline uint32_t phx_display_mhz(const struct phx_display *d)      // the refresh rate in millihertz, rounded
{
   const uint64_t px = (uint64_t)d->htotal * d->vtotal;
   return px ? (uint32_t)(((uint64_t)d->khz * 1000000u + px / 2) / px) : 0;
}

// ---- where pictures may be. The CPU copies frames into them, so they have to be inside the window of the video memory it
// can see, 256 MiB on most boards; that window is shared with the firmware's own areas (PhxNativeABI.h).
#define PHX_DISPLAY_MIB (1ull << 20)
#define PHX_DISPLAY_ALIGN (64u * 1024u)
static const struct { uint64_t lo, hi; } phx_display_room[] = {          // free on this driver's map of VRAM
   {49 * PHX_DISPLAY_MIB, 128 * PHX_DISPLAY_MIB},     // after the security processor's ring, before the firmware buffer
   {150 * PHX_DISPLAY_MIB, 160 * PHX_DISPLAY_MIB},    // after the kext's command buffers (PHX_VRAM_SELFTEST_OFF), before mesboot's work area
   {240 * PHX_DISPLAY_MIB, 256 * PHX_DISPLAY_MIB},    // after the page tables
};
#define PHX_DISPLAY_CONSOLE_END (48 * PHX_DISPLAY_MIB)                   // entry 0: the console, its back buffer, the GPU-present slots
#define PHX_DISPLAY_CONSOLE_BACK (16 * PHX_DISPLAY_MIB)

// Entry 0's back buffer, which the table does not name: at 16 MiB, or right after a larger picture (in steps of 2 MiB), when it
// ends before 48 MiB; 0 = there is none. Both kexts ask here: the accelerator, which draws into it, and the boot kext, which
// lets no pipe show anything it does not know.
static inline uint64_t phx_display_console_back(uint64_t size)
{
   const uint64_t step = 2 * PHX_DISPLAY_MIB;
   if (!size || size > PHX_DISPLAY_CONSOLE_END)
      return 0;
   const uint64_t after = (size + step - 1) / step * step, at = after > PHX_DISPLAY_CONSOLE_BACK ? after : PHX_DISPLAY_CONSOLE_BACK;
   return size <= PHX_DISPLAY_CONSOLE_END - at ? at : 0;
}

static inline bool phx_display_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) { return a < b + bn && b < a + an; }
static inline uint64_t phx_display_round(uint64_t v) { return (v + PHX_DISPLAY_ALIGN - 1) / PHX_DISPLAY_ALIGN * PHX_DISPLAY_ALIGN; }

// Finds room for `size` bytes that touches none of the `n` pictures placed so far; 0 = none
static inline uint64_t phx_display_find(const struct phx_displays *t, unsigned n, uint64_t size, uint64_t window)
{
   for (unsigned r = 0; r < sizeof phx_display_room / sizeof phx_display_room[0]; r++)
      for (uint64_t at = phx_display_room[r].lo; at + size <= phx_display_room[r].hi && at + size <= window;) {
         uint64_t next = 0;
         for (unsigned i = 0; i < n; i++) {
            const struct phx_display *d = &t->d[i];
            if (d->a && phx_display_overlap(at, size, d->a, phx_display_bytes(d)))
               next = d->a + phx_display_bytes(d);
            else if (d->b && phx_display_overlap(at, size, d->b, phx_display_bytes(d)))
               next = d->b + phx_display_bytes(d);
         }
         if (!next)
            return at;
         at = phx_display_round(next);
      }
   return 0;
}

// Places the pictures of the entries after the first: all fronts first, then back buffers as far as they fit (a screen
// without one tears, but works). false = a front did not fit; the table is then not usable.
static inline bool phx_displays_place(struct phx_displays *t, uint64_t window)
{
   for (unsigned i = 1; i < t->n; i++)
      t->d[i].a = t->d[i].b = 0;
   for (unsigned i = 1; i < t->n; i++)
      if (!(t->d[i].a = phx_display_find(t, t->n, phx_display_bytes(&t->d[i]), window)))
         return false;
   for (unsigned i = 1; i < t->n; i++)
      t->d[i].b = phx_display_find(t, t->n, phx_display_bytes(&t->d[i]), window);
   return true;
}

// Whether the table can be true at all. NULL, or what is wrong with it. `window` = how much of the video memory the CPU sees
static inline const char *phx_displays_wrong(const struct phx_displays *t, uint64_t window)
{
   if (t->version != PHX_DISPLAYS_VERSION || t->n < 1 || t->n > PHX_DISPLAYS_MAX)
      return "not a display table of this version";
   uint32_t pipes = 0;
   for (unsigned i = 0; i < t->n; i++) {
      const struct phx_display *d = &t->d[i];
      if (d->pipe >= 4 || pipes >> d->pipe & 1)
         return "a pipe that does not exist, or used twice";
      pipes |= 1u << d->pipe;
      if (d->width < 640 || d->width > 8192 || d->height < 400 || d->height > 8192)
         return "a picture of impossible size";
      if (d->pitch < d->width * 4 || d->pitch % 256 || d->pitch > 4 * 16384u)
         return "a line length the display cannot fetch";
      if (d->khz < 20000 || d->khz > 2200000 || !d->hsync || !d->vsync || d->htotal > 0x8000 || d->vtotal > 0x8000 ||
          (uint64_t)d->width + d->hfp + d->hsync > d->htotal || (uint64_t)d->height + d->vfp + d->vsync > d->vtotal)
         return "an impossible timing";
      if (phx_display_mhz(d) < 20000 || phx_display_mhz(d) > 500000)
         return "an impossible refresh rate";
      if (d->edid_len > PHX_DISPLAY_EDID_MAX || d->edid_len % 128)
         return "an EDID of impossible length";
      const uint64_t size = phx_display_bytes(d);
      if (!i) {
         if (d->pipe || d->a || size > window || size > PHX_DISPLAY_CONSOLE_END)
            return "the boot console's monitor has to be on pipe 0, with its picture at the start of video memory";
         if (d->b)
            return "the boot console's back buffer is not placed here";
         continue;
      }
      for (unsigned k = 0; k < 2; k++) {
         const uint64_t at = k ? d->b : d->a;
         if (k && !at)
            continue;
         bool room = false;
         for (unsigned r = 0; r < sizeof phx_display_room / sizeof phx_display_room[0]; r++)
            room |= at >= phx_display_room[r].lo && at < phx_display_room[r].hi && size <= phx_display_room[r].hi - at;   // at + size could wrap
         if (!room || at % PHX_DISPLAY_ALIGN || at + size > window)
            return "a picture outside the room for pictures";
         for (unsigned j = 1; j <= i; j++) {
            const struct phx_display *o = &t->d[j];
            if ((j < i && phx_display_overlap(at, size, o->a, phx_display_bytes(o))) || (j < i && o->b && phx_display_overlap(at, size, o->b, phx_display_bytes(o))) ||
                (j == i && k && phx_display_overlap(at, size, d->a, size)))
               return "two pictures in the same place";
         }
      }
   }
   return (const char *)0;
}

// ---- and whether the card does what the table says. rd reads a register (BAR5 dword); offsets: DCN 3.2 segment 2 (0x34C0)
// + dcn_3_2_0_offset.h, the same as phxhead.h pipeRegs / otgRegs. The first `drawn` entries belong to macOS already: which
// of its pictures such a pipe shows at the moment is macOS' business.
static inline const char *phx_displays_not_lit(const struct phx_displays *t, unsigned drawn, uint32_t (*rd)(void *ctx, uint32_t dword), void *ctx)
{
   const uint64_t fb = (uint64_t)(rd(ctx, 0x3935) & 0xFFFFFFu) << 24;    // DCN_VM_FB_LOCATION_BASE
   for (unsigned i = 0; i < t->n; i++) {
      const struct phx_display *d = &t->d[i];
      const uint32_t o = 0x80u * d->pipe, h = 0xDCu * d->pipe;
      if ((rd(ctx, 0x5001 + o) & 0x10001u) != 0x10001u)                  // OTG_CONTROL: on, and running
         return "a pipe of the table does not run";
      if ((rd(ctx, 0x4FEA + o) & 0x7FFFu) + 1 != d->htotal || (rd(ctx, 0x4FEF + o) & 0x7FFFu) + 1 != d->vtotal)
         return "a pipe runs another timing";
      if (rd(ctx, 0x3AB3 + h) & 1u)                                      // DCHUBP_CNTL: blanked
         return "a pipe fetches no picture";
      if ((rd(ctx, 0x3AA9 + h) & 0x3FFF3FFFu) != 0 ||
          (rd(ctx, 0x3AAA + h) & 0x3FFF3FFFu) != (d->height << 16 | d->width))   // PRI_VIEWPORT_START, _DIMENSION
         return "a pipe shows another part of memory";
      if ((rd(ctx, 0x3AC7 + h) & 0x3FFFu) + 1 != d->pitch / 4)           // SURFACE_PITCH
         return "a pipe uses another line length";
      if (i >= drawn && ((uint64_t)(rd(ctx, 0x3ACB + h) & 0xFFFFu) << 32 | rd(ctx, 0x3ACA + h)) != fb + d->a)
         return "a pipe shows another picture";
   }
   return (const char *)0;
}
#endif
