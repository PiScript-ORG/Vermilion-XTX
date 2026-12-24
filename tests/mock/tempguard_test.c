// SPDX-License-Identifier: MIT
// Host test of tools/phxctl/gputemp.h, the file itself: which numbers of the power controller are believed, and when the
// temperature guard switches the PC off. The clock is an argument there, so whole evenings take no time. NO hardware.
#include "gputemp.h"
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
static const struct gpu_reading load = {.edge = 54, .hot = 88, .mem = 74, .board = 389, .chip = 327, .fan = 49, .rpm = 1700, .busy = 100};
static void table(uint32_t *w, const struct gpu_reading *r)
{
   memset(w, 0xEE, GPU_METRICS_WORDS * 4);   // what is not used must not matter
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
   printf("RESULT: %d passed, %d failed\n", passed, failed);
   return failed ? 1 : 0;
}
