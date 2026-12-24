// SPDX-License-Identifier: MIT
// Host test of tools/phxctl/gputemp.h, the file itself: which numbers of the power controller are believed, when the
// temperature guard slows the card down, and when it switches the PC off. The clock is an argument there, so whole evenings
// take no time. NO hardware.
#include "gputemp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int passed, failed;
static void ok(const char *name, bool c)
{
   c ? passed++ : failed++;
   if (!c)
      printf("FAIL  %s\n", name);
}

static void put(uint32_t *w, unsigned off, unsigned v, unsigned bytes)
{
   for (unsigned i = 0; i < bytes; i++) {
      w[(off + i) / 4] &= ~(0xFFu << (off + i) % 4 * 8);
      w[(off + i) / 4] |= (v >> i * 8 & 0xFF) << (off + i) % 4 * 8;
   }
}

// An RX 7900 XTX under full load, as another owner of one measured it
static const struct gpu_reading load = {.edge = 54, .hot = 88, .mem = 74, .board = 389, .chip = 327, .fan = 49, .rpm = 1700, .busy = 100, .clock = 2411};
static void table(uint32_t *w, const struct gpu_reading *r)
{
   memset(w, 0xEE, GPU_METRICS_WORDS * 4);   // what is not used must not matter
   put(w, 54, (unsigned)(r->busy > 15 ? r->clock : 0xEEEE), 2);
   put(w, 56, (unsigned)(r->busy > 15 ? 0xEEEE : r->clock), 2);
   put(w, 80, 4711, 4);
   put(w, 104, (unsigned)r->busy, 2);
   put(w, 116, (unsigned)r->chip, 2);
   put(w, 118, (unsigned)r->board, 2);
   put(w, 120, (unsigned)r->edge, 2);
   put(w, 122, (unsigned)r->hot, 2);
   put(w, 128, (unsigned)r->mem, 2);
   put(w, 150, (unsigned)r->fan, 1);
   put(w, 152, (unsigned)r->rpm, 2);
}
static bool believed(int edge, int hot, int mem)
{
   uint32_t w[GPU_METRICS_WORDS];
   struct gpu_reading r = load;
   r.edge = edge, r.hot = hot, r.mem = mem;
   table(w, &r);
   return gpu_parse_metrics(w, &r);
}

// One evening: "<hotspot>[/<memory>][*<times>]", + after it = the fan stands still, - = no reading. Every step takes as long
// as phxctl takes: 1 s, 250 ms when asked to look closer, 4 s more for a power controller that does not answer (a "-").
// Returns the number of the reading at which the PC goes off, 0 = it stays on. *took = ms until then.
static char reason[120];
static int evening(int max, const char *temps, uint64_t *took)
{
   struct gpu_guard g = {.max = max};
   uint64_t now = 5;   // the clock may start near 0
   int n = 0;
   char *all = strdup(temps), *rest = all;
   for (char *t; (t = strsep(&rest, " "));) {
      const char *times = strchr(t, '*'), *mem = strchr(t, '/');
      struct gpu_reading r = {.edge = 40, .hot = atoi(t), .mem = mem ? atoi(mem + 1) : 60, .fan = strchr(t, '+') ? 0 : 30};
      for (int i = times ? atoi(times + 1) : 1; i > 0; i--) {
         const bool silent = *t == '-';
         n++;
         now += silent ? 4000 : 1;
         const enum gpu_next next = gpu_guard_step(&g, silent ? NULL : &r, now, reason, sizeof reason);
         if (next == GPU_OFF) {
            if (took)
               *took = now;
            free(all);
            return n;
         }
         now += next == GPU_CLOSER ? 250 : 1000;
      }
   }
   free(all);
   return 0;
}
static bool because(const char *s)
{
   return strstr(reason, s) != NULL;
}

// One change of the brake: the limit it asks for when the last one was `from`, more than a second ago
static int braked(int from, int hot, int mem, int busy, int clock)
{
   const struct gpu_brake b = {.mhz = from, .since = 1000};
   const struct gpu_reading r = {.edge = 40, .hot = hot, .mem = mem, .fan = 40, .busy = busy, .clock = clock};
   return gpu_brake_step(&b, 105, &r, 3000);
}

// An hour of full load on a card with a cooler: the chip sits `paste` K/W above the heat sink, which sits `air` K/W above the
// room. 390 W at its own clock (`own`, MHz), less with a lower one. Rough, but a healthy card comes out as measured (88 C). What the guard
// would see goes through the guard's own two rules, with its own pauses.
struct hour { double peak, last; int clock, swing; bool off; };
static struct hour cooler(int own, double paste, double air, double room, int fan, bool with_brake)
{
   struct gpu_guard g = {.max = 105};
   struct gpu_brake b = {0};
   struct hour h = {.swing = 0};
   double sink = room + 15, hot = room + 20, seen = own, next = 0;
   int lo = 9999, hi = 0;
   for (double t = 1; t < 3600 && !h.off; t += 0.05) {
      const double clock = b.mhz && b.mhz < own ? b.mhz : own, watts = 70 + 320 * pow(clock / own, 2.5);
      sink += 0.05 * (watts - (sink - room) / air) / 900;
      hot += 0.05 / 0.8 * (sink + paste * (watts - 60) - hot);
      seen += 0.05 / 0.7 * (clock - seen);
      h.peak = hot > h.peak ? hot : h.peak;
      if (t > 2700) {
         lo = clock < lo ? (int)clock : lo;
         hi = clock > hi ? (int)clock : hi;
      }
      if (t < next)
         continue;
      const uint64_t now = (uint64_t)(t * 1000);
      const struct gpu_reading r = {.edge = (int)sink, .hot = (int)hot, .mem = 70, .fan = fan, .rpm = fan * 30, .busy = 100, .clock = (int)seen};
      const enum gpu_next n = gpu_guard_step(&g, &r, now, reason, sizeof reason);
      h.off = n == GPU_OFF;
      const int mhz = with_brake ? gpu_brake_step(&b, 105, &r, now) : GPU_CLOCK_FREE;
      if (mhz != b.mhz)
         b.mhz = mhz, b.since = now;
      next = t + (n == GPU_CLOSER ? 0.25 : 1);
   }
   h.last = hot, h.clock = hi, h.swing = hi - lo;
   return h;
}

int main(void)
{
   uint32_t w[GPU_METRICS_WORDS], big[GPU_LIMITS_WORDS];
   struct gpu_reading r;
   struct gpu_limits l;
   uint64_t ms = 0;

   // the metrics table
   table(w, &load);
   ok("all values where they belong", gpu_parse_metrics(w, &r) && !memcmp(&r, &load, sizeof r));
   put(w, 80, GPU_MARKER, 4);
   ok("the marker is still there: an old table", !gpu_parse_metrics(w, &r));
   memset(w, 0xFF, sizeof w);
   ok("a card that reads all ones", !gpu_parse_metrics(w, &r));
   memset(w, 0, sizeof w);
   ok("an empty table", !gpu_parse_metrics(w, &r));
   ok("cold and hot ends of what is believed", believed(1, 1, 0) && believed(20, 25, 30) && believed(150, 150, 150));
   ok("nothing beyond them", !believed(0, 40, 40) && !believed(5, 0, 40) && !believed(151, 151, 40) && !believed(40, 151, 40) && !believed(40, 50, 151));
   ok("a hotspot below the edge", believed(50, 40, 60) && !believed(51, 40, 60));
   {
      struct gpu_reading lazy = load;
      lazy.busy = 15, lazy.clock = 31;
      table(w, &lazy);
      ok("the clock of an idle card is the one after deep sleep", gpu_parse_metrics(w, &r) && r.clock == 31);
      lazy.busy = 16;
      table(w, &lazy);
      ok("and that of a busy one the one before", gpu_parse_metrics(w, &r) && r.clock == 31);
   }

   // the power table
   memset(big, 0, sizeof big);
   ok("limits: an empty table", !gpu_parse_limits(big, &l));
   put(big, 29, 118, 2), put(big, 832, 0x2B, 4), put(big, 848, 290, 2), put(big, 884, 110, 2), put(big, 890, 108, 2), put(big, 908, 120, 2), put(big, 2104, 70, 2), put(big, 2210, 118, 2);
   ok("limits: a real card's", gpu_parse_limits(big, &l) && l.soft == 118 && l.watts == 290 && l.hot == 110 && l.mem == 108 && l.hard == 120 && l.fan_start == 70 && l.firm == 118);
   put(big, 832, GPU_MARKER, 4);
   ok("limits: an old table", !gpu_parse_limits(big, &l));
   put(big, 832, 0x2B, 4);
   for (unsigned i = 0; i < 5; i++) {
      static const unsigned at[] = {29, 884, 890, 908, 2210}, real[] = {118, 110, 108, 120, 118};
      put(big, at[i], 60, 2);
      ok("limits: too low to be one", !gpu_parse_limits(big, &l));
      put(big, at[i], 200, 2);
      ok("limits: too high to be one", !gpu_parse_limits(big, &l));
      put(big, at[i], real[i], 2);
   }
   ok("limits: and back", gpu_parse_limits(big, &l));

   // idle, by the power it draws
   {
      static const struct { int board, chip; bool calm; } at[] = {{66, 54, true}, {150, 54, true}, {151, 54, false}, {250, 230, false}, {0, 54, true}, {0, 151, false}, {66, 151, false}, {0, 0, false}};
      for (unsigned i = 0; i < sizeof at / sizeof *at; i++) {
         const struct gpu_reading p = {.edge = 40, .hot = 45, .mem = 60, .board = at[i].board, .chip = at[i].chip};
         ok("idle or not", gpu_is_calm(&p) == at[i].calm);
      }
   }

   // the guard: evenings on which nothing may happen
   ok("a quiet evening", !evening(105, "45*10000", NULL));
   ok("a long game", !evening(105, "45*5 70*5 88/92*20000 50*100", NULL));
   ok("right below the limit", !evening(105, "104/104*20000", NULL));
   ok("two hot readings", !evening(105, "80 105*2 104 105*2 104 106 90*10", NULL));
   ok("a reading lost now and then", !evening(105, "50 - 50 -*2 50*100 -*4 50", NULL));
   ok("lost, but not when it was hot", !evening(105, "104 - - 104 - - 104", NULL));
   ok("a silent start of the fan", !evening(105, "60+*1000 84+*1000 90+*5 90*1000", NULL));
   ok("a fan that starts late, again and again", !evening(105, "88+*9 80+ 88+*9 80+ 88+*9 80+ 88+*9 80", NULL));

   // and those on which the PC goes off
   ok("too hot three times", evening(105, "100 105 105 105 105", &ms) == 4 && because("at or above 105 C") && !because("stopped"));
   ok("within a second of the first one", ms <= 5 + 4 + 3 * 250);
   ok("too hot, and rising", evening(95, "80 90 96 101 107", NULL) == 5 && because("95 C"));
   ok("the memory alone", evening(105, "80/105*5", NULL) == 3);
   ok("the start-up's limit", evening(95, "95*5", NULL) == 3 && !evening(95, "94/94*5000", NULL));
   ok("hot, then silent", evening(105, "90 106 -*9", &ms) == 4 && because("stopped answering") && ms < 10000);
   ok("hot, silent, hot", evening(105, "106 - 106", NULL) == 3);
   ok("silent", evening(105, "50 -*99", &ms) == 7 && because("no temperature") && ms >= 20000 && ms < 27000);
   ok("silent from the start", evening(105, "-*99", NULL) == 6);
   {  // answered at once, but never with a table: many quick readings, still 20 s
      struct gpu_guard g = {.max = 105};
      uint64_t t = 1000;
      while (t < 100000 && gpu_guard_step(&g, NULL, t, reason, sizeof reason) != GPU_OFF)
         t += 250;
      ok("no table for 20 s", t == 21000 && because("for 20 s"));
      g = (struct gpu_guard){.max = 105};
      ok("a clock that jumps (the PC slept)", gpu_guard_step(&g, NULL, 1000, reason, sizeof reason) == GPU_CLOSER && gpu_guard_step(&g, NULL, 90000000, reason, sizeof reason) == GPU_CLOSER);
   }
   ok("the fan stands still", evening(105, "80+*50 88+*99", &ms) > 53 && because("fan"));
   ok("for ten seconds", ms >= 50 * 1001 + 10000 && ms < 50 * 1001 + 11500);
   {
      struct gpu_guard g = {.max = 105};
      struct gpu_reading slow = {.edge = 60, .hot = 90, .mem = 60, .fan = 0, .rpm = 250};
      int off = 0;
      for (uint64_t t = 1000; t < 100000; t += 1000)
         off += gpu_guard_step(&g, &slow, t, reason, sizeof reason) == GPU_OFF;
      ok("turning, whatever the percentage says", !off);
      slow.rpm = 249;
      for (uint64_t t = 1000; t < 100000 && !off; t += 1000)
         off += gpu_guard_step(&g, &slow, t, reason, sizeof reason) == GPU_OFF;
      ok("not turning", off);
      g = (struct gpu_guard){.max = 105};
      slow.rpm = 0;
      ok("the fan rule needs three readings too", gpu_guard_step(&g, &slow, 1000, reason, sizeof reason) == GPU_CLOSER && gpu_guard_step(&g, &slow, 90000000, reason, sizeof reason) == GPU_CLOSER &&
         gpu_guard_step(&g, &slow, 90000001, reason, sizeof reason) == GPU_OFF);
   }
   {  // how closely it looks
      struct gpu_guard g = {.max = 105};
      struct gpu_reading a = {.edge = 40, .hot = 94, .mem = 60, .fan = 30};
      ok("far away: once a second", gpu_guard_step(&g, &a, 1, reason, sizeof reason) == GPU_FINE);
      a.hot = 95;
      ok("near: closer", gpu_guard_step(&g, &a, 2, reason, sizeof reason) == GPU_CLOSER);
      a.hot = 50, a.mem = 95;
      ok("near, the memory: closer", gpu_guard_step(&g, &a, 3, reason, sizeof reason) == GPU_CLOSER);
      a.mem = 94;
      ok("and back", gpu_guard_step(&g, &a, 4, reason, sizeof reason) == GPU_FINE);
      a.hot = 86, a.fan = 0;
      ok("the fan stands still: closer", gpu_guard_step(&g, &a, 5, reason, sizeof reason) == GPU_CLOSER);
   }
   ok("the limits are below the card's own", GPU_START_MAX_C < GPU_MAX_C && GPU_MAX_C < 108 && GPU_FAN_C > 70);

   // the brake, one change at a time
   ok("brake: begins at 90 C", braked(GPU_CLOCK_FREE, 89, 60, 100, 2400) == GPU_CLOCK_FREE && braked(GPU_CLOCK_FREE, 90, 60, 100, 2400) == 2350);
   ok("brake: and at a memory of 100 C, not at the 95 C the fan aims at", braked(GPU_CLOCK_FREE, 60, 99, 100, 2400) == GPU_CLOCK_FREE && braked(GPU_CLOCK_FREE, 60, 100, 100, 2400) == 2350);
   ok("brake: harder when it is hotter", braked(GPU_CLOCK_FREE, 100, 60, 100, 2400) == 2100 && braked(2000, 60, 104, 100, 2400) == 1850);
   ok("brake: from the clock it runs at, or the last limit", braked(2300, 90, 60, 100, 1800) == 1750 && braked(1800, 90, 60, 100, 2300) == 1750);
   ok("brake: an idle card's clock says nothing", braked(GPU_CLOCK_FREE, 90, 60, 15, 31) == 3250 && braked(1800, 90, 60, 15, 31) == 1750 && braked(1800, 90, 60, 16, 1000) == 950);
   ok("brake: a fast card from its own clock too, or from the top", braked(GPU_CLOCK_FREE, 90, 60, 100, 3100) == 3050 && braked(GPU_CLOCK_FREE, 90, 60, 100, 3400) == 3250);
   ok("brake: not below the lowest level", braked(520, 90, 60, 100, 520) == 500 && braked(500, 104, 60, 100, 500) == 500 && braked(GPU_CLOCK_FREE, 90, 60, 100, 0) == 500);
   ok("brake: stays a little below 90 C", braked(1800, 89, 60, 100, 1800) == 1800 && braked(1800, 88, 60, 100, 1800) == 1800);
   ok("brake: lets go slowly from 87 C on", braked(1800, 87, 60, 100, 1800) == 1825 && braked(1800, 80, 60, 100, 1800) == 1895 && braked(1800, 40, 97, 100, 1800) == 1825);
   ok("brake: and is off at the top", braked(3274, 87, 60, 100, 2400) == 3299 && braked(3275, 87, 60, 100, 2400) == GPU_CLOCK_FREE && braked(GPU_CLOCK_FREE, 40, 40, 0, 31) == GPU_CLOCK_FREE);
   ok("brake: what an earlier guard left is taken back", braked(0, 50, 50, 0, 31) == GPU_CLOCK_FREE && braked(0, 90, 60, 100, 1500) == 1450);
   {
      struct gpu_brake b = {.mhz = 2000, .since = 5000};
      struct gpu_reading a = {.edge = 60, .hot = 100, .mem = 60, .fan = 40, .busy = 100, .clock = 2000};
      ok("brake: one change a second", gpu_brake_step(&b, 105, &a, 5999) == 2000 && gpu_brake_step(&b, 105, &a, 6000) == 1700);
      b = (struct gpu_brake){.slow = true};
      a.hot = 30;
      ok("brake: a start-up that failed stays slow", gpu_brake_step(&b, 95, &a, 1) == 500);
      b.mhz = 500, b.since = 1;
      ok("brake: for good", gpu_brake_step(&b, 95, &a, 1000000) == 500);
      b = (struct gpu_brake){.mhz = GPU_CLOCK_FREE};
      a.hot = 80;
      ok("brake: moves with the limit", gpu_brake_step(&b, 95, &a, 1) == 1950 && gpu_brake_step(&b, 96, &a, 1) == GPU_CLOCK_FREE);
   }
   {  // whatever it reads: a limit the kext lets through, never a higher one on a warm card, always a lower one until the end
      bool legal = true, lower = true;
      for (int from = 500; from <= 3300; from += 7)
         for (int t = 1; t <= 150; t++)
            for (int clock = 0; clock <= 3500; clock += 500) {
               const int hot = braked(from, t, 40, 100, clock), mem = braked(from, 40, t, 100, clock);
               legal &= (gpu_between(hot, 500, 3300) || hot == GPU_CLOCK_FREE) && (gpu_between(mem, 500, 3300) || mem == GPU_CLOCK_FREE);
               lower &= (t < 90 || hot < from || hot == 500) && (t < 100 || mem < from || mem == 500);
            }
      ok("brake: only limits that exist", legal);
      ok("brake: warm is always slower", lower);
   }

   // and an hour of it
   {
      struct hour h = cooler(2450, 0.10, 0.075, 25, 50, true), n;
      ok("a healthy card keeps its full speed", !h.off && h.peak < 90 && h.peak > 85 && h.clock == 2450 && !h.swing);
      static const struct { const char *what; double paste, air, room, peak; int least; } bad[] = {
         {"a room of 35 C", 0.10, 0.075, 35, 92, 2200}, {"a dusty cooler", 0.10, 0.15, 25, 92, 2000}, {"paste that dried out", 0.20, 0.075, 25, 101, 1950},
         {"dust and dry paste in summer", 0.20, 0.15, 32, 103, 1600}, {"a fan that hardly turns", 0.10, 0.45, 25, 92, 1100},
      };
      for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
         h = cooler(2450, bad[i].paste, bad[i].air, bad[i].room, 50, true);
         n = cooler(2450, bad[i].paste, bad[i].air, bad[i].room, 50, false);
         if (h.off || h.peak > bad[i].peak || h.last < 85 || h.last > 91 || h.clock < bad[i].least || h.swing > 150)
            printf("      %s: peak %.1f C, then %.1f C at %d MHz, swing %d, off %d\n", bad[i].what, h.peak, h.last, h.clock, h.swing, h.off);
         ok(bad[i].what, !h.off && h.peak <= bad[i].peak && h.last > 85 && h.last < 91 && h.clock >= bad[i].least && h.swing <= 150);
         ok("which would have been hotter without the brake", i == 0 ? n.peak > 95 : n.off);
      }
      // whatever clock the card has by itself: where the brake is only just needed, it settles, and does not let go again
      for (int own = 2450; own <= 3250; own += 100) {
         struct hour worst = {0};
         for (int room = 26; room <= 34; room++) {
            h = cooler(own, 0.10, 0.075, room, 50, true);
            worst.swing = h.swing > worst.swing ? h.swing : worst.swing, worst.peak = h.peak > worst.peak ? h.peak : worst.peak;
         }
         if (worst.peak > 92 || worst.swing > 60)
            printf("      a card of %d MHz: peak %.1f C, swing %d\n", own, worst.peak, worst.swing);
         ok("a fast card settles too", worst.peak <= 92 && worst.swing <= 60);
      }
      h = cooler(2450, 0.10, 1.2, 25, 0, true);
      ok("a fan that stands still: the PC goes off, brake or not", h.off && because("fan") && h.peak < 95);
   }
   printf("RESULT: %d passed, %d failed\n", passed, failed);
   return failed ? 1 : 0;
}
