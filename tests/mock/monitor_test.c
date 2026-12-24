// SPDX-License-Identifier: MIT
// Host test of src/display-core/monitor.h, the file itself: monitors built here byte by byte (no real one's data), damaged
// ones and noise. The table of CTA-861 formats was compared with Linux v6.8 drm_edid.c when it was written. NO hardware.
#include "monitor.h"
#include <stdio.h>
#include <stdlib.h>

static int passed, failed;
static void ok(const char *name, bool c)
{
   c ? passed++ : failed++;
   if (!c)
      printf("FAIL  %s\n", name);
}

// ---- a monitor's EDID, put together
static uint8_t e[512];
static void sum(unsigned block)
{
   uint8_t s = 0;
   for (unsigned i = 0; i < 127; i++)
      s = (uint8_t)(s + e[block * 128 + i]);
   e[block * 128 + 127] = (uint8_t)-s;
}
static void base(uint8_t input)
{
   static const uint8_t head[8] = {0, 255, 255, 255, 255, 255, 255, 0};
   memset(e, 0, sizeof e);
   memcpy(e, head, 8);
   e[8] = 0x5A, e[9] = 0x4D, e[10] = 0x34, e[11] = 0x12, e[12] = 1, e[13] = 2, e[14] = 3, e[15] = 4, e[16] = 10, e[17] = 30;
   e[18] = 1, e[19] = input == 0x80 ? 3 : 4, e[20] = input;
   memcpy(e + 72, "\0\0\0\xFC\0Test screen\n ", 18);
   e[90 + 3] = 0xFD, e[108 + 3] = 0x10;
   sum(0);
}
static void dtd(unsigned at, unsigned khz, const int *h, const int *v, int flags)   // h, v: active, front porch, sync, total
{
   uint8_t *d = e + at;
   const int hb = h[3] - h[0], vb = v[3] - v[0];
   d[0] = (uint8_t)(khz / 10), d[1] = (uint8_t)(khz / 10 >> 8);
   d[2] = (uint8_t)h[0], d[3] = (uint8_t)hb, d[4] = (uint8_t)(h[0] >> 8 << 4 | hb >> 8);
   d[5] = (uint8_t)v[0], d[6] = (uint8_t)vb, d[7] = (uint8_t)(v[0] >> 8 << 4 | vb >> 8);
   d[8] = (uint8_t)h[1], d[9] = (uint8_t)h[2], d[10] = (uint8_t)((v[1] & 15) << 4 | (v[2] & 15));
   d[11] = (uint8_t)(h[1] >> 8 << 6 | h[2] >> 8 << 4 | v[1] >> 4 << 2 | v[2] >> 4);
   d[17] = (uint8_t)flags;
}
static const int kWxga[2][4] = {{1440, 80, 152, 1904}, {900, 3, 6, 934}}, kFhd[2][4] = {{1920, 88, 44, 2200}, {1080, 4, 5, 1125}},
                 kFhd144[2][4] = {{1920, 24, 32, 2056}, {1080, 3, 5, 1100}}, kQhd[2][4] = {{2560, 48, 32, 2720}, {1440, 3, 5, 1481}};
static unsigned cta(unsigned at, unsigned p, const uint8_t *d, unsigned n)   // a data block; the next one's place
{
   memcpy(e + at + p, d, n);
   return p + n;
}
static void ext(uint8_t tag)
{
   e[126] = 1, e[128] = tag;
   sum(0), sum(1);
}
static void did(unsigned i, uint8_t type, uint32_t clk, uint8_t flags, const int *h, const int *v, bool pos)
{
   uint8_t *d = e + 128 + 8 + 20 * i;
   const int f[8] = {h[0], h[3] - h[0], h[1], h[2], v[0], v[3] - v[0], v[1], v[2]};
   e[128 + 5] = type, e[128 + 7] = (uint8_t)(20 * (i + 1)), e[128 + 2] = (uint8_t)(3 + 20 * (i + 1));
   d[0] = (uint8_t)(clk - 1), d[1] = (uint8_t)((clk - 1) >> 8), d[2] = (uint8_t)((clk - 1) >> 16), d[3] = flags;
   for (int k = 0; k < 8; k++)
      d[4 + 2 * k] = (uint8_t)(f[k] - 1), d[5 + 2 * k] = (uint8_t)((f[k] - 1) >> 8 | (pos && k == 2 ? 0x80 : 0));
}

static struct monitor m;
static const struct mon_timing *find(int w, int h, uint32_t hz)
{
   for (unsigned i = 0; i < m.n; i++)
      if (m.t[i].hact == w && m.t[i].vact == h && (mon_mhz(&m.t[i]) + 500) / 1000 == hz)
         return &m.t[i];
   return NULL;
}
static bool is(const struct mon_timing *t, uint32_t khz, const int *h, const int *v, bool hp, bool vp)
{
   return t && t->khz == khz && t->hact == h[0] && t->hfp == h[1] && t->hsync == h[2] && t->htotal == h[3] && t->vact == v[0] &&
          t->vfp == v[1] && t->vsync == v[2] && t->vtotal == v[3] && t->hpos == hp && t->vpos == vp;
}
static bool picks(uint32_t max_khz, uint32_t max_w, uint32_t mhz, int w, uint32_t hz)
{
   const struct mon_limits l = {max_khz, max_w, 0};
   const int i = mon_pick(&m, &l, mhz);
   return i < 0 ? !w : m.t[i].hact == w && (mon_mhz(&m.t[i]) + 500) / 1000 == hz;
}

int main(int argc, char **argv)
{
   const int noise = argc > 1 ? atoi(argv[1]) : 300000;
   // an old DVI monitor: one timing, no extension
   base(0x80), dtd(54, 106500, kWxga[0], kWxga[1], 0x1C), sum(0);
   ok("dvi: read", mon_parse(e, 128, &m) && m.n == 1 && !m.preferred && !m.hdmi && !m.max_tmds_khz && !m.bpc);
   ok("dvi: its timing", is(&m.t[0], 106500, kWxga[0], kWxga[1], false, true) && mon_mhz(&m.t[0]) == 59887);
   ok("dvi: who it is", !strcmp(m.name, "Test screen") && m.mfg == 0x4D5A && m.product == 0x1234 && m.serial == 0x04030201 && m.week == 10 && m.year == 30);
   ok("dvi: picked", picks(165000, 0, 60000, 1440, 60) && picks(165000, 0, 144000, 1440, 60));
   ok("dvi: too fast for the way there", picks(100000, 0, 60000, 0, 0));
   dtd(54, 106500, kWxga[0], kWxga[1], 0x1A), sum(0);
   ok("the other polarity", mon_parse(e, 128, &m) && m.t[0].hpos && !m.t[0].vpos);
   dtd(54, 106500, kWxga[0], kWxga[1], 0x0E), sum(0);
   ok("no separate sync: no polarity", mon_parse(e, 128, &m) && !m.t[0].hpos && !m.t[0].vpos);
   dtd(54, 106500, kWxga[0], kWxga[1], 0x9C), sum(0);
   ok("interlaced: not that one; the timing every monitor has", mon_parse(e, 128, &m) && m.n == 1 && find(640, 480, 60));
   dtd(54, 106500, kWxga[0], kWxga[1], 0x3C), sum(0);
   ok("stereo: neither", mon_parse(e, 128, &m) && m.n == 1 && find(640, 480, 60));
   base(0x00), dtd(54, 106500, kWxga[0], kWxga[1], 0x1C), sum(0);
   ok("an analogue monitor", !mon_parse(e, 128, &m));
   base(0x80), dtd(54, 106500, kWxga[0], kWxga[1], 0x1C), e[3] = 0, sum(0);
   ok("not an EDID at all", !mon_parse(e, 128, &m));
   {
      static const int wide[2][4] = {{1920, 528, 300, 2800}, {1080, 20, 25, 1200}};   // more than a byte, or half a one, of each
      base(0x80), dtd(54, 148500, wide[0], wide[1], 0x1E), sum(0);
      ok("a wide blanking", mon_parse(e, 128, &m) && is(&m.t[0], 148500, wide[0], wide[1], true, true));
   }
   base(0xB5), dtd(54, 148500, kFhd[0], kFhd[1], 0x1E), sum(0);
   ok("ten bits", mon_parse(e, 128, &m) && m.bpc == 10);

   // an HDMI monitor: codes, a second and faster timing, how fast its input is
   base(0x80), dtd(54, 148500, kFhd[0], kFhd[1], 0x1E);
   {
      static const uint8_t video[] = {0x45, 0x90, 0x04, 0x1F, 0x3F, 0x61}, hdmi[] = {0x67, 0x03, 0x0C, 0x00, 0x10, 0x00, 0x00, 0x44};
      unsigned p = cta(128, 4, video, sizeof video);
      p = cta(128, p, hdmi, sizeof hdmi);
      e[129] = 3, e[130] = (uint8_t)p;
      dtd(128 + p, 325670, kFhd144[0], kFhd144[1], 0x1E);
   }
   ext(0x02);
   ok("hdmi: read", mon_parse(e, 256, &m) && m.hdmi && m.max_tmds_khz == 340000 && !m.scdc && m.n == 6);
   ok("hdmi: the base block's timing got its code", m.t[0].vic == 16 && is(&m.t[0], 148500, kFhd[0], kFhd[1], true, true));
   ok("hdmi: the codes", find(1280, 720, 60) && find(1920, 1080, 50) && find(1920, 1080, 120) && find(3840, 2160, 60)->vic == 97);
   ok("hdmi: the extension's timing", is(find(1920, 1080, 144), 325670, kFhd144[0], kFhd144[1], true, true));
   ok("hdmi: 60 is 60", picks(0, 0, 60000, 1920, 60));
   ok("hdmi: as fast as it goes", picks(0, 0, 999000, 1920, 144));
   ok("hdmi: through a slower adapter", picks(165000, 0, 999000, 1920, 60) && picks(300000, 0, 999000, 1920, 120));
   ok("hdmi: its own size is too large for us", picks(0, 1600, 60000, 1280, 60));
   ok("hdmi: not above what its input takes", !mon_fits(&m, find(3840, 2160, 60), &(struct mon_limits){0, 0, 0}));
   ok("only the base block arrived", mon_parse(e, 128, &m) && m.n == 1 && !m.hdmi);
   e[200] ^= 1;
   ok("a damaged extension is left out", mon_parse(e, 256, &m) && m.n == 1 && !m.hdmi);
   e[200] ^= 1, e[60] ^= 1;
   ok("a damaged base block is none", !mon_parse(e, 256, &m));

   // HDMI 2.0
   base(0x80), dtd(54, 148500, kFhd[0], kFhd[1], 0x1E);
   {
      static const uint8_t video[] = {0x42, 0x10, 0x61}, hdmi[] = {0x67, 0x03, 0x0C, 0x00, 0x10, 0x00, 0x00, 0x3C}, forum[] = {0x66, 0xD8, 0x5D, 0xC4, 0x01, 0x78, 0x88};
      unsigned p = cta(128, 4, video, sizeof video);
      p = cta(128, p, hdmi, sizeof hdmi);
      p = cta(128, p, forum, sizeof forum);
      e[129] = 3, e[130] = (uint8_t)p;
   }
   ext(0x02);
   ok("hdmi 2.0", mon_parse(e, 256, &m) && m.hdmi && m.max_tmds_khz == 600000 && m.scdc && m.lte340_scramble && find(3840, 2160, 60));
   ok("its own size, though it takes a larger one", picks(0, 0, 60000, 1920, 60));
   e[128 + 4 + 3 + 8 + 6] = 0x80, sum(1);
   ok("hdmi 2.0 without scrambling below 340 MHz", mon_parse(e, 256, &m) && m.scdc && !m.lte340_scramble);
   e[128 + 4 + 3 + 8 + 6] = 0x08, sum(1);
   ok("no control channel, no scrambling", mon_parse(e, 256, &m) && !m.scdc && !m.lte340_scramble);

   // DisplayPort, its fast timings in a DisplayID block
   for (int v2 = 0; v2 < 2; v2++) {
      base(0xA5), dtd(54, 148500, kFhd[0], kFhd[1], 0x1E);
      e[129] = v2 ? 0x20 : 0x12;
      did(0, v2 ? 0x22 : 0x03, v2 ? 241500 : 24150, 0x80, kQhd[0], kQhd[1], true);
      did(1, v2 ? 0x22 : 0x03, v2 ? 580035 : 58003, 0, kQhd[0], kQhd[1], false);
      ext(0x70);
      ok("displayid: read", mon_parse(e, 256, &m) && m.n == 3 && m.bpc == 8);
      ok("displayid: its timings", is(find(2560, 1440, 60), 241500, kQhd[0], kQhd[1], true, false) && is(find(2560, 1440, 144), v2 ? 580035 : 580030, kQhd[0], kQhd[1], false, false));
      ok("displayid: the larger one it prefers", m.t[m.preferred].hact == 2560 && picks(0, 0, 60000, 2560, 60) && picks(0, 0, 144000, 2560, 144));
      did(0, v2 ? 0x22 : 0x03, v2 ? 241500 : 24150, 0x10, kQhd[0], kQhd[1], true), did(1, v2 ? 0x22 : 0x03, v2 ? 580035 : 58003, 0, kQhd[0], kQhd[1], false), sum(1);
      ok("displayid: interlaced is not taken", mon_parse(e, 256, &m) && m.n == 2 && !m.preferred);
   }

   // equally near: the one that needs less
   base(0x80), dtd(54, 148500, kFhd[0], kFhd[1], 0x1E);
   {
      static const int rb[2][4] = {{1920, 48, 32, 2080}, {1080, 3, 5, 1111}};
      e[129] = 3, e[130] = 4;
      dtd(132, 138650, rb[0], rb[1], 0x1A);
   }
   ext(0x02);
   ok("the lower pixel clock of two", mon_parse(e, 256, &m) && m.n == 2 && mon_pick(&m, &(struct mon_limits){0, 0, 0}, 60000) == 1);
   ok("no monitor, no timing", mon_pick(&(struct monitor){.n = 0}, &(struct mon_limits){0, 0, 0}, 60000) == -1);

   // noise: broken monitors whose checksums are right. Nothing outside the bytes is read (the sanitizer looks), and
   // whatever comes out can be put on a screen
   {
      bool sane = true;
      unsigned read = 0;
      srand(1);
      for (int i = 0; i < noise && sane; i++) {
         base(rand() & 1 ? 0x80 : 0xA5), dtd(54, 148500, kFhd[0], kFhd[1], 0x1E);
         e[126] = (uint8_t)(rand() % 5);
         for (unsigned b = 1; b < 4; b++) {
            for (unsigned k = 0; k < 127; k++)
               e[128 * b + k] = (uint8_t)rand();
            e[128 * b] = rand() & 1 ? 0x02 : 0x70;
            if (rand() & 1)
               e[128 * b + 1] = 3, e[128 * b + 2] = (uint8_t)(rand() % 128);
            sum(b);
         }
         for (int k = rand() % 12; k > 0; k--)
            e[20 + rand() % 106] = (uint8_t)rand();
         sum(0);
         const unsigned len = rand() % 4 ? 512 : (unsigned)rand() % 513;
         uint8_t *copy = malloc(len ? len : 1);
         memcpy(copy, e, len);
         if (mon_parse(copy, len, &m)) {
            read++;
            sane = m.n > 0 && m.n <= MON_MAX_TIMINGS && m.preferred < m.n && strlen(m.name) < sizeof m.name;
            for (unsigned k = 0; k < m.n && sane; k++) {
               const struct mon_timing *t = &m.t[k];
               sane = t->khz && t->hact >= 640 && t->vact >= 400 && t->hsync && t->vsync && t->vfp && t->hact + t->hfp + t->hsync <= t->htotal &&
                      t->vact + t->vfp + t->vsync <= t->vtotal;
            }
            const struct mon_limits l = {(uint32_t)(rand() % 700000), (uint32_t)(rand() % 5000), (uint32_t)(rand() % 3000)};
            const int p = mon_pick(&m, &l, (uint32_t)(rand() % 300000));
            sane = sane && (p < 0 || ((unsigned)p < m.n && mon_fits(&m, &m.t[p], &l)));
         }
         free(copy);
      }
      ok("noise", sane && read > (unsigned)noise / 4);
   }
   printf("RESULT: %d passed, %d failed\n", passed, failed);
   return failed ? 1 : 0;
}
