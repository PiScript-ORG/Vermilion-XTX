// SPDX-License-Identifier: MIT
// Host test of src/vermilion-boot/PhxDisplays.h, the file itself: where the pictures of several monitors go, which tables
// are not believed, and the comparison with the card (registers made up here). NO hardware.
#include "PhxDisplays.h"
#include <stdio.h>
#include <string.h>

static int passed, failed;
static void ok(const char *name, bool c)
{
   c ? passed++ : failed++;
   if (!c)
      printf("FAIL  %s\n", name);
}
#define MIB PHX_DISPLAY_MIB
#define WINDOW (256 * MIB)

static struct phx_displays t;
static void add(uint32_t w, uint32_t h, uint32_t khz, uint32_t htotal, uint32_t vtotal)
{
   struct phx_display *d = &t.d[t.n];
   memset(d, 0, sizeof *d);
   d->pipe = t.n, d->width = w, d->height = h, d->pitch = (w * 4 + 255) / 256 * 256;
   d->khz = khz, d->hfp = 40, d->hsync = 32, d->htotal = htotal, d->vfp = 3, d->vsync = 5, d->vtotal = vtotal, d->edid_len = 256;
   t.n++;
}
static void none(void) { memset(&t, 0, sizeof t), t.version = PHX_DISPLAYS_VERSION; }
static void fhd(void) { add(1920, 1080, 148500, 2200, 1125); }
static void wxga(void) { add(1440, 900, 106500, 1904, 934); }
static void qhd(void) { add(2560, 1440, 241500, 2720, 1481); }
static void uwqhd(void) { add(3440, 1440, 319750, 3600, 1481); }
static void uhd(void) { add(3840, 2160, 594000, 4400, 2250); }

// the card as it is when it does what the table says
static uint32_t reg[0x6000];
static uint32_t rd(void *ctx, uint32_t dword) { return *(int *)ctx ? 0xFFFFFFFFu : reg[dword]; }
static void lit(void)
{
   memset(reg, 0, sizeof reg);
   reg[0x3935] = 0x8000;
   for (unsigned i = 0; i < t.n; i++) {
      const struct phx_display *d = &t.d[i];
      const uint32_t o = 0x80 * d->pipe, h = 0xDC * d->pipe;
      const uint64_t mc = 0x8000000000ull + d->a;
      reg[0x5001 + o] = 0x00011201, reg[0x4FEA + o] = d->htotal - 1, reg[0x4FEF + o] = d->vtotal - 1;
      reg[0x3AAA + h] = d->height << 16 | d->width, reg[0x3AC7 + h] = d->pitch / 4 - 1;
      reg[0x3ACA + h] = (uint32_t)mc, reg[0x3ACB + h] = (uint32_t)(mc >> 32);
   }
}
static const char *not_lit(bool gone) { int g = gone; return phx_displays_not_lit(&t, 0, rd, &g); }
static bool says(const char *text, const char *part) { return text && strstr(text, part); }

int main(void)
{
   // places
   none(), fhd();
   ok("one monitor: nothing to place", phx_displays_place(&t, WINDOW) && !t.d[0].a && !t.d[0].b && !phx_displays_wrong(&t, WINDOW));
   none(), fhd(), wxga();
   ok("a second one", phx_displays_place(&t, WINDOW) && t.d[1].a == 49 * MIB && t.d[1].b > t.d[1].a && !phx_displays_wrong(&t, WINDOW));
   ok("its refresh rate", phx_display_mhz(&t.d[1]) == 59887 && phx_display_mhz(&t.d[0]) == 60000);
   none(), fhd(), fhd(), fhd(), fhd();
   ok("four with back buffers", phx_displays_place(&t, WINDOW) && t.d[1].b && t.d[2].b && t.d[3].b && !phx_displays_wrong(&t, WINDOW));
   none(), fhd(), qhd(), qhd();
   ok("two large ones, with back buffers", phx_displays_place(&t, WINDOW) && t.d[1].b && t.d[2].b && !phx_displays_wrong(&t, WINDOW));
   none(), fhd(), uwqhd(), uwqhd(), uwqhd();
   ok("three wide ones: room for one back buffer", phx_displays_place(&t, WINDOW) && t.d[1].b && !t.d[2].b && !t.d[3].b && !phx_displays_wrong(&t, WINDOW));
   none(), fhd(), uhd();
   ok("a 4K one", phx_displays_place(&t, WINDOW) && t.d[1].a && t.d[1].b && !phx_displays_wrong(&t, WINDOW));
   uhd();
   ok("two of those have no back buffers", phx_displays_place(&t, WINDOW) && t.d[1].a && t.d[2].a && !t.d[1].b && !t.d[2].b && !phx_displays_wrong(&t, WINDOW));
   uhd();
   ok("three do not fit", !phx_displays_place(&t, WINDOW));
   none(), fhd(), fhd(), fhd();
   ok("a smaller window", phx_displays_place(&t, 66 * MIB) && t.d[2].a && !t.d[1].b && !phx_displays_wrong(&t, 66 * MIB));
   ok("too small a window", !phx_displays_place(&t, 60 * MIB));

   // what cannot be true
#define WRONG(name, change, part) none(), fhd(), fhd(), wxga(), phx_displays_place(&t, WINDOW), ok("the table", !phx_displays_wrong(&t, WINDOW)); \
   change; ok(name, says(phx_displays_wrong(&t, WINDOW), part))
   WRONG("another version", t.version = 2, "version");
   WRONG("no entry", t.n = 0, "version");
   WRONG("five", t.n = 5, "version");
   WRONG("a fifth pipe", t.d[1].pipe = 4, "pipe that does not exist");
   WRONG("one pipe twice", t.d[2].pipe = 1, "used twice");
   WRONG("too narrow", t.d[1].width = 639, "size");
   WRONG("too wide", t.d[1].width = 8193, "size");
   WRONG("too low", t.d[1].height = 399, "size");
   WRONG("too high", t.d[1].height = 8193, "size");
   WRONG("lines that overlap", t.d[1].pitch = 7424, "line length");
   WRONG("lines the display cannot fetch", t.d[1].pitch = 7681, "line length");
   WRONG("lines that are too long", t.d[1].pitch = 65792, "line length");
   WRONG("no pixel clock", t.d[1].khz = 0, "timing");
   WRONG("no sync", t.d[1].hsync = 0, "timing");
   WRONG("no vertical sync", t.d[1].vsync = 0, "timing");
   WRONG("a line without room for its sync", t.d[1].hfp = 300, "timing");
   WRONG("a frame without room for its sync", t.d[1].vfp = 50, "timing");
   WRONG("more than the counters hold", t.d[1].htotal = 0x8001, "timing");
   WRONG("ten hertz", t.d[1].vtotal = 7000, "refresh");
   WRONG("a thousand hertz", t.d[1].khz = 2200000, "refresh");
   WRONG("an EDID that is too long", t.d[1].edid_len = 640, "EDID");
   WRONG("half an EDID block", t.d[1].edid_len = 64, "EDID");
   WRONG("the console on another pipe", (t.d[0].pipe = 3), "console");
   WRONG("the console somewhere else", t.d[0].a = 49 * MIB, "console");
   WRONG("a back buffer for the console", t.d[0].b = 16 * MIB, "console");
   WRONG("in the console", t.d[1].a = 8 * MIB, "outside the room");
   WRONG("no place", t.d[1].a = 0, "outside the room");
   WRONG("over the security processor's ring", t.d[1].a = 48 * MIB, "outside the room");
   WRONG("into the firmware buffer", t.d[1].a = 127 * MIB, "outside the room");
   WRONG("in the firmware buffer", t.d[1].b = 128 * MIB, "outside the room");
   WRONG("in the display controller's firmware", t.d[2].b = 146 * MIB, "outside the room");
   WRONG("in the page tables", t.d[2].b = 164 * MIB, "outside the room");
   WRONG("not aligned", t.d[2].b = 116 * MIB + 4096, "outside the room");
   WRONG("two in one place", t.d[2].a = t.d[1].a, "same place");
   WRONG("one half over the other", t.d[2].a = t.d[1].a + 4 * MIB, "same place");
   WRONG("over the other's back buffer", t.d[2].a = t.d[1].b, "same place");
   WRONG("its own back buffer over it", t.d[2].b = t.d[2].a, "same place");
   none(), fhd(), fhd(), phx_displays_place(&t, WINDOW);
   ok("beyond the window", says(phx_displays_wrong(&t, 56 * MIB), "outside the room") && says(phx_displays_wrong(&t, 4 * MIB), "console"));

   // and what the card says about it
#define CARD(name, change, part) none(), fhd(), fhd(), wxga(), phx_displays_place(&t, WINDOW), t.d[1].pipe = 3, lit(), ok("the card", !not_lit(false)); \
   change; ok(name, says(not_lit(false), part))
   CARD("a pipe is off", reg[0x5001 + 3 * 0x80] = 0x00011200, "does not run");
   CARD("a pipe was switched on, but does not count", reg[0x5001 + 2 * 0x80] = 0x00001201, "does not run");
   CARD("another line length", reg[0x4FEA + 3 * 0x80]++, "another timing");
   CARD("another frame length", reg[0x4FEF]++, "another timing");
   CARD("blanked", reg[0x3AB3 + 2 * 0xDC] = 0x000F001B, "no picture");
   CARD("a part of the picture", reg[0x3AA9 + 3 * 0xDC] = 8, "another part");
   CARD("another size", reg[0x3AAA + 3 * 0xDC]--, "another part");
   CARD("another pitch", reg[0x3AC7 + 3 * 0xDC]++, "line length");
   CARD("another address", reg[0x3ACA + 2 * 0xDC] += 0x10000, "another picture");
   CARD("another address, high", reg[0x3ACB + 2 * 0xDC] = 0x81, "another picture");
   CARD("the card has moved its memory", reg[0x3935] = 0x8001, "another picture");
   ok("a card that is gone", not_lit(true) != NULL);
   none(), fhd(), wxga(), phx_displays_place(&t, WINDOW), t.d[1].b = 0ull - 4 * MIB; ok("a back buffer below the memory", says(phx_displays_wrong(&t, WINDOW), "outside the room"));
   none(), fhd(), wxga(), phx_displays_place(&t, WINDOW), t.d[1].a = ~0ull - PHX_DISPLAY_ALIGN + 1; ok("a picture around the end of all numbers", says(phx_displays_wrong(&t, WINDOW), "outside the room"));
   ok("the console's back buffer", phx_display_console_back(1920 * 4 * 1080) == 16 * MIB && phx_display_console_back(16 * MIB) == 16 * MIB && phx_display_console_back(16 * MIB + 1) == 18 * MIB && phx_display_console_back(13824 * 1440) == 20 * MIB &&
      phx_display_console_back(24 * MIB) == 24 * MIB && !phx_display_console_back(24 * MIB + 1) && !phx_display_console_back(3840 * 4 * 2160) && !phx_display_console_back(0) && !phx_display_console_back(~0ull) && !phx_display_console_back(48 * MIB));
   { int g = 0;
     none(), fhd(), fhd(), wxga(), phx_displays_place(&t, WINDOW), t.d[1].pipe = 3, lit();
     reg[0x3ACA] = 0x01000000, reg[0x3ACA + 3 * 0xDC] = (uint32_t)t.d[1].b;
     ok("macOS shows other pictures on its pipes", !phx_displays_not_lit(&t, 2, rd, &g) && says(phx_displays_not_lit(&t, 1, rd, &g), "another picture") && says(phx_displays_not_lit(&t, 0, rd, &g), "another picture"));
     reg[0x3ACA + 2 * 0xDC] += 0x10000; ok("but not on the new one", says(phx_displays_not_lit(&t, 2, rd, &g), "another picture"));
     lit(); reg[0x4FEA + 3 * 0x80]++; ok("and with their timing", says(phx_displays_not_lit(&t, 3, rd, &g), "another timing")); }
   printf("RESULT: %d passed, %d failed\n", passed, failed);
   return failed ? 1 : 0;
}
