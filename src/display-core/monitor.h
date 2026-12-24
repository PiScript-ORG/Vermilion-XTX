// SPDX-License-Identifier: MIT
/*
 * monitor.h: what a monitor says about itself (its EDID), and which of its timings to use. No kernel, no hardware:
 * tests/mock/monitor_test.sh runs it as it is.
 *
 * Read: EDID 1.3 / 1.4 with CTA-861 and DisplayID extension blocks. Every read is checked against the length: the bytes come
 * over a cable. The rules and the layouts are those of Linux drivers/gpu/drm/drm_edid.c and drm_displayid_internal.h.
 */
#ifndef PHX_MONITOR_H
#define PHX_MONITOR_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct mon_timing {
   uint32_t khz;                               // pixel clock
   uint16_t hact, hfp, hsync, htotal;          // pixels: active, front porch, sync, whole line
   uint16_t vact, vfp, vsync, vtotal;          // lines
   bool hpos, vpos;                            // sync polarity
   uint8_t vic;                                // CTA-861 code, 0 = none
};

enum { MON_MAX_TIMINGS = 64, MON_BLOCK = 128, MON_MAX_BLOCKS = 4 };

struct monitor {
   char name[14];
   uint16_t mfg, product;                      // as in the EDID, little endian
   uint32_t serial;
   uint8_t week, year, bpc;                    // bpc 0 = not stated
   bool hdmi;                                  // an HDMI sink (it has the HDMI vendor block); false = DVI or DisplayPort
   bool scdc, lte340_scramble;                 // HDMI 2.0: it has the control channel; it wants scrambling below 340 MHz too
   uint32_t max_tmds_khz;                      // 0 = not stated
   unsigned preferred, n;                      // the monitor's own choice, an index into t[]
   struct mon_timing t[MON_MAX_TIMINGS];
};

// Millihertz, rounded
static inline uint32_t mon_mhz(const struct mon_timing *t)
{
   const uint64_t px = (uint64_t)t->htotal * t->vtotal;
   return px ? (uint32_t)(((uint64_t)t->khz * 1000000u + px / 2) / px) : 0;
}

static inline bool mon_block_ok(const uint8_t *b)
{
   uint8_t sum = 0;
   for (int i = 0; i < MON_BLOCK; i++)
      sum = (uint8_t)(sum + b[i]);
   return sum == 0;
}

static inline bool mon_same(const struct mon_timing *a, const struct mon_timing *b)
{
   const uint32_t d = a->khz > b->khz ? a->khz - b->khz : b->khz - a->khz;
   return d <= a->khz / 1000 && a->hact == b->hact && a->htotal == b->htotal && a->vact == b->vact && a->vtotal == b->vtotal &&
          a->hfp == b->hfp && a->hsync == b->hsync && a->vfp == b->vfp && a->vsync == b->vsync;
}

// Adds a timing that a display engine can run; one that is there already only gains its CTA code. The index, or -1
static inline int mon_add(struct monitor *m, const struct mon_timing *t)
{
   if (!t->khz || t->hact < 640 || t->vact < 400 || t->hact > 16384 || t->vact > 16384 || !t->hsync || !t->vsync || !t->vfp ||
       t->hact + t->hfp + t->hsync > t->htotal || t->vact + t->vfp + t->vsync > t->vtotal)
      return -1;
   for (unsigned i = 0; i < m->n; i++)
      if (mon_same(&m->t[i], t)) {
         if (!m->t[i].vic)
            m->t[i].vic = t->vic;
         return (int)i;
      }
   if (m->n == MON_MAX_TIMINGS)
      return -1;
   m->t[m->n] = *t;
   return (int)m->n++;
}

// Progressive CTA-861 formats by code (drm_edid.c edid_cea_modes_1 / _193)
static inline bool mon_vic(uint8_t vic, struct mon_timing *t)
{
   static const struct { uint8_t vic; uint32_t khz; uint16_t h[4], v[4]; bool pos; } tab[] = {
      {1, 25175, {640, 16, 96, 800}, {480, 10, 2, 525}, false},        {2, 27000, {720, 16, 62, 858}, {480, 9, 6, 525}, false},
      {3, 27000, {720, 16, 62, 858}, {480, 9, 6, 525}, false},         {4, 74250, {1280, 110, 40, 1650}, {720, 5, 5, 750}, true},
      {16, 148500, {1920, 88, 44, 2200}, {1080, 4, 5, 1125}, true},    {17, 27000, {720, 12, 64, 864}, {576, 5, 5, 625}, false},
      {18, 27000, {720, 12, 64, 864}, {576, 5, 5, 625}, false},        {19, 74250, {1280, 440, 40, 1980}, {720, 5, 5, 750}, true},
      {31, 148500, {1920, 528, 44, 2640}, {1080, 4, 5, 1125}, true},   {32, 74250, {1920, 638, 44, 2750}, {1080, 4, 5, 1125}, true},
      {33, 74250, {1920, 528, 44, 2640}, {1080, 4, 5, 1125}, true},    {34, 74250, {1920, 88, 44, 2200}, {1080, 4, 5, 1125}, true},
      {63, 297000, {1920, 88, 44, 2200}, {1080, 4, 5, 1125}, true},    {64, 297000, {1920, 528, 44, 2640}, {1080, 4, 5, 1125}, true},
      {93, 297000, {3840, 1276, 88, 5500}, {2160, 8, 10, 2250}, true}, {94, 297000, {3840, 1056, 88, 5280}, {2160, 8, 10, 2250}, true},
      {95, 297000, {3840, 176, 88, 4400}, {2160, 8, 10, 2250}, true},  {96, 594000, {3840, 1056, 88, 5280}, {2160, 8, 10, 2250}, true},
      {97, 594000, {3840, 176, 88, 4400}, {2160, 8, 10, 2250}, true},  {117, 1188000, {3840, 1056, 88, 5280}, {2160, 8, 10, 2250}, true},
      {118, 1188000, {3840, 176, 88, 4400}, {2160, 8, 10, 2250}, true},
   };
   for (unsigned i = 0; i < sizeof tab / sizeof tab[0]; i++)
      if (tab[i].vic == vic) {
         *t = (struct mon_timing){tab[i].khz, tab[i].h[0], tab[i].h[1], tab[i].h[2], tab[i].h[3],
                                  tab[i].v[0], tab[i].v[1], tab[i].v[2], tab[i].v[3], tab[i].pos, tab[i].pos, vic};
         return true;
      }
   return false;
}

// An 18-byte detailed timing. false = another descriptor, interlaced, or stereo
static inline bool mon_dtd(const uint8_t *d, struct mon_timing *t)
{
   const unsigned clk = d[0] | (unsigned)d[1] << 8, hb = d[3] | (d[4] & 15u) << 8, vb = d[6] | (d[7] & 15u) << 8;
   if (!clk || d[17] & 0xE0)
      return false;
   memset(t, 0, sizeof *t);
   t->khz = clk * 10;
   t->hact = (uint16_t)(d[2] | (d[4] >> 4) << 8), t->vact = (uint16_t)(d[5] | (d[7] >> 4) << 8);
   t->htotal = (uint16_t)(t->hact + hb), t->vtotal = (uint16_t)(t->vact + vb);
   t->hfp = (uint16_t)(d[8] | (d[11] >> 6 & 3) << 8), t->hsync = (uint16_t)(d[9] | (d[11] >> 4 & 3) << 8);
   t->vfp = (uint16_t)(d[10] >> 4 | (d[11] >> 2 & 3) << 4), t->vsync = (uint16_t)((d[10] & 15) | (d[11] & 3) << 4);
   if ((d[17] & 0x18) == 0x18)                 // separate digital sync, as every monitor of today has it
      t->vpos = d[17] & 4, t->hpos = d[17] & 2;
   return true;
}

static inline void mon_cta(struct monitor *m, const uint8_t *b)
{
   const unsigned end = b[2];                  // where the detailed timings begin
   if (b[1] >= 3 && end >= 4 && end <= 127)
      for (unsigned p = 4; p < end;) {
         const unsigned tag = b[p] >> 5, len = b[p] & 31;
         const uint8_t *d = b + p + 1;
         if (p + 1 + len > end)
            break;
         if (tag == 2)                         // video: one code a byte; above 192 without a native flag
            for (unsigned i = 0; i < len; i++) {
               struct mon_timing t;
               const uint8_t vic = d[i] >= 129 && d[i] <= 192 ? d[i] & 127 : d[i];
               if (mon_vic(vic, &t))
                  mon_add(m, &t);
            }
         if (tag == 3 && len >= 5 && d[0] == 0x03 && d[1] == 0x0C && d[2] == 0x00) {   // HDMI
            m->hdmi = true;
            if (len >= 7 && d[6] * 5000u > m->max_tmds_khz)
               m->max_tmds_khz = d[6] * 5000u;
         }
         if (tag == 3 && len >= 6 && d[0] == 0xD8 && d[1] == 0x5D && d[2] == 0xC4) {   // HDMI Forum
            if (d[4] * 5000u > m->max_tmds_khz)
               m->max_tmds_khz = d[4] * 5000u;
            m->scdc = d[5] & 0x80;
            m->lte340_scramble = m->scdc && d[5] & 0x08;
         }
         p += 1 + len;
      }
   for (unsigned p = end; p >= 4 && p + 18 <= 127; p += 18) {
      struct mon_timing t;
      if (!b[p] && !b[p + 1])
         break;
      if (mon_dtd(b + p, &t))
         mon_add(m, &t);
   }
}

static inline void mon_displayid(struct monitor *m, const uint8_t *b)   // the section starts at byte 1: version, length, type, count
{
   const unsigned end = 5u + b[2];
   if (end > 127)
      return;
   for (unsigned p = 5; p + 3 <= end;) {
      const unsigned tag = b[p], len = b[p + 2];
      if (p + 3 + len > end || (!tag && !len))
         break;
      if (tag == 0x03 || tag == 0x22)          // type I (10 kHz) and type VII (1 kHz) timings, 20 bytes each
         for (unsigned o = p + 3; o + 20 <= p + 3 + len; o += 20) {
            const uint8_t *d = b + o;
            const uint32_t clk = (d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16) + 1;
            unsigned v[8];
            for (unsigned i = 0; i < 8; i++)
               v[i] = (d[4 + 2 * i] | (unsigned)d[5 + 2 * i] << 8);
            if (d[3] & 0x10 || clk > 4000000u)   // interlaced, or no pixel clock of this world
               continue;
            struct mon_timing t = {tag == 0x22 ? clk : clk * 10, (uint16_t)(v[0] + 1), (uint16_t)((v[2] & 0x7FFF) + 1), (uint16_t)(v[3] + 1),
                                   (uint16_t)(v[0] + 1 + v[1] + 1), (uint16_t)(v[4] + 1), (uint16_t)((v[6] & 0x7FFF) + 1), (uint16_t)(v[7] + 1),
                                   (uint16_t)(v[4] + 1 + v[5] + 1), (v[2] & 0x8000) != 0, (v[6] & 0x8000) != 0, 0};
            if (v[0] + v[1] + 2 > 0xFFFF || v[4] + v[5] + 2 > 0xFFFF)
               continue;
            const int i = mon_add(m, &t);      // the monitor's choice when it is a larger one than the base block's
            if (i >= 0 && d[3] & 0x80 && (uint32_t)t.hact * t.vact > (uint32_t)m->t[m->preferred].hact * m->t[m->preferred].vact)
               m->preferred = (unsigned)i;
         }
      p += 3 + len;
   }
}

// Fills m. false = not an EDID of a digital monitor; m then holds nothing usable. A block that arrived damaged is left out,
// with every one after it. Without any usable timing a monitor gets 640x480 at 60 Hz, which every one has to show.
static inline bool mon_parse(const uint8_t *e, unsigned len, struct monitor *m)
{
   static const uint8_t head[8] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
   memset(m, 0, sizeof *m);
   if (len < MON_BLOCK || memcmp(e, head, 8) || !mon_block_ok(e) || e[18] != 1 || !(e[20] & 0x80))
      return false;
   m->mfg = (uint16_t)(e[8] | e[9] << 8), m->product = (uint16_t)(e[10] | e[11] << 8);
   m->serial = e[12] | (uint32_t)e[13] << 8 | (uint32_t)e[14] << 16 | (uint32_t)e[15] << 24;
   m->week = e[16], m->year = e[17];
   if (e[19] >= 4 && (e[20] >> 4 & 7) >= 1 && (e[20] >> 4 & 7) <= 6)
      m->bpc = (uint8_t)(4 + 2 * (e[20] >> 4 & 7));
   for (unsigned p = 54; p <= 108; p += 18) {
      struct mon_timing t;
      if (mon_dtd(e + p, &t))
         mon_add(m, &t);                       // the first one is the monitor's choice: index 0
      else if (!e[p] && !e[p + 1] && e[p + 3] == 0xFC)
         for (unsigned i = 0; i < 13 && e[p + 5 + i] != '\n'; i++)
            m->name[i] = e[p + 5 + i] >= ' ' && e[p + 5 + i] < 127 ? (char)e[p + 5 + i] : '?';
   }
   for (unsigned b = 1; b <= e[126] && b < MON_MAX_BLOCKS && (b + 1) * MON_BLOCK <= len; b++) {
      const uint8_t *x = e + b * MON_BLOCK;
      if (!mon_block_ok(x))
         break;
      if (x[0] == 0x02)
         mon_cta(m, x);
      else if (x[0] == 0x70)
         mon_displayid(m, x);
   }
   struct mon_timing t;
   if (!m->n && mon_vic(1, &t))
      mon_add(m, &t);
   return m->n > 0;
}

// What the way to the monitor and this driver can carry
struct mon_limits {
   uint32_t max_khz;                           // the cable's or the adapter's pixel clock; 0 = no limit known
   uint32_t max_w, max_h;                      // 0 = none
};

static inline bool mon_fits(const struct monitor *m, const struct mon_timing *t, const struct mon_limits *l)
{
   return (!l->max_khz || t->khz <= l->max_khz) && (!m->max_tmds_khz || t->khz <= m->max_tmds_khz) &&
          (!l->max_w || t->hact <= l->max_w) && (!l->max_h || t->vact <= l->max_h);
}

// The timing to use, or -1: the monitor's own size (or the largest that fits), there the rate nearest to `mhz`, and of
// two that are equally near the one with the lower pixel clock
static inline int mon_pick(const struct monitor *m, const struct mon_limits *l, uint32_t mhz)
{
   int best = -1;
   const struct mon_timing *pref = m->n ? &m->t[m->preferred] : NULL;
   uint32_t bw = 0, bh = 0, bd = 0;
   for (int pass = 0; pass < 2 && best < 0; pass++)
      for (unsigned i = 0; i < m->n; i++) {
         const struct mon_timing *t = &m->t[i];
         const uint32_t r = mon_mhz(t), d = r > mhz ? r - mhz : mhz - r;
         if (!mon_fits(m, t, l) || (!pass && (t->hact != pref->hact || t->vact != pref->vact)))
            continue;
         const uint64_t area = (uint64_t)t->hact * t->vact, barea = (uint64_t)bw * bh;
         if (best < 0 || area > barea || (area == barea && (d + 50 < bd || (d <= bd + 50 && t->khz < m->t[best].khz))))
            best = (int)i, bw = t->hact, bh = t->vact, bd = d;
      }
   return best;
}
#endif
