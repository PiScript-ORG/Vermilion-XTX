// SPDX-License-Identifier: MIT
/*
 * gputemp.h: the card's temperatures as its power controller (SMU 13.0.0) reports them, the limits the card has of its own,
 * the rule that slows the card down (the brake) and the one that switches the PC off. No IOKit, no clock, no system call:
 * tests/mock/tempguard_test.sh runs it as it is.
 *
 * Byte offsets: Linux smu13_driver_if_v13_0_0.h (SmuMetrics_t; PPTable_t, which starts at 832) and smu_v13_0_0_pptable.h.
 */
#ifndef PHX_GPUTEMP_H
#define PHX_GPUTEMP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// Written over one word of a table before the SMU is asked for it: still there afterwards = the SMU wrote no table, and
// what is in the memory is an old one. (A card that fell off the bus reads as the same value.)
#define GPU_MARKER 0xFFFFFFFFu

enum {
   GPU_METRICS_MARK = 80, GPU_METRICS_WORDS = 39,    // MetricsCounter; up to the fan speed (the serial number after it stays unread)
   GPU_LIMITS_MARK = 832, GPU_LIMITS_WORDS = 559,    // PPTable_t.Version; up to FwCtfLimit
   GPU_BUSY = 15,                                    // %, SMU_13_0_0_BUSY_THRESHOLD
};

struct gpu_reading {
   int edge, hot, mem;       // C
   int board, chip;          // W
   int fan, rpm, busy;       // %, 1/min, %
   int clock;                // MHz, the graphics core's
};

struct gpu_limits {
   int hot, mem;             // C: above these the card lowers its own clocks
   int soft, firm, hard;     // C: the driver, the firmware, the hardware switches it off
   int fan_start, watts;     // C at the hotspot; W
};

static inline int gpu_u8(const uint32_t *w, unsigned off)
{
   return (int)(w[off / 4] >> (off % 4 * 8) & 0xFFu);
}

static inline int gpu_u16(const uint32_t *w, unsigned off)
{
   return gpu_u8(w, off) | gpu_u8(w, off + 1) << 8;
}

static inline bool gpu_between(int v, int lo, int hi)
{
   return v >= lo && v <= hi;
}

// false = not a table the SMU has just written: the marker is still there, or the numbers cannot be true. The hotspot is
// the hottest of the chip's sensors, so it is not below the edge. A memory temperature of 0 is "not reported".
static inline bool gpu_parse_metrics(const uint32_t *w, struct gpu_reading *r)
{
   r->busy = gpu_u16(w, 104);
   r->clock = gpu_u16(w, r->busy > GPU_BUSY ? 54 : 56);   // before / after deep sleep, as Linux (METRICS_AVERAGE_GFXCLK)
   r->chip = gpu_u16(w, 116);
   r->board = gpu_u16(w, 118);
   r->edge = gpu_u16(w, 120);
   r->hot = gpu_u16(w, 122);
   r->mem = gpu_u16(w, 128);
   r->fan = gpu_u8(w, 150);
   r->rpm = gpu_u16(w, 152);
   return w[GPU_METRICS_MARK / 4] != GPU_MARKER && gpu_between(r->edge, 1, 150) && gpu_between(r->hot, 1, 150) &&
          gpu_between(r->mem, 0, 150) && r->hot + 10 >= r->edge;
}

// The card's power table. false = the marker is still there, or it is not laid out like the RX 7900 series' one.
static inline bool gpu_parse_limits(const uint32_t *w, struct gpu_limits *l)
{
   l->soft = gpu_u16(w, 29);
   l->watts = gpu_u16(w, 848);
   l->hot = gpu_u16(w, 884);
   l->mem = gpu_u16(w, 890);
   l->hard = gpu_u16(w, 908);
   l->fan_start = gpu_u16(w, 2104);
   l->firm = gpu_u16(w, 2210);
   return w[GPU_LIMITS_MARK / 4] != GPU_MARKER && gpu_between(l->hot, 80, 115) && gpu_between(l->mem, 80, 115) &&
          gpu_between(l->soft, 90, 125) && gpu_between(l->firm, 90, 125) && gpu_between(l->hard, 90, 130);
}

enum {
   // An idle card with its power saving on draws 62-70 W (measured on an RX 7900 XTX), without it 250-290 W. The activity
   // value proves neither: the firmware of some cards says 100 % at idle.
   GPU_IDLE_W = 150,
   GPU_START_MAX_C = 95,     // the limit while the start-up runs
   GPU_MAX_C = 105,          // and afterwards. The card slows itself down at 110 (memory 108) and trips at 118
   GPU_NEAR_C = 10,          // this close to the limit, or with anything odd, the card is read more often
   GPU_HOT_READS = 3,        // readings in a row at or above the limit
   GPU_SILENT_READS = 5,     // no temperature this often and for this long: whatever keeps the SMU
   GPU_SILENT_MS = 20000,    //   from answering may have stopped its fan control too
   GPU_FAN_C = 85,           // a fan that stands still on a card this hot, this often and for this long
   GPU_FAN_READS = 3,        //   (on the RX 7900 XTX it starts at a hotspot of 70)
   GPU_FAN_MS = 10000,
};

static inline bool gpu_is_calm(const struct gpu_reading *r)   // no power at all is no answer
{
   const int w = r->board > r->chip ? r->board : r->chip;
   return w > 0 && w <= GPU_IDLE_W;
}

struct gpu_guard {
   int max;                  // C, hotspot or memory
   int hot_reads, silent_reads, fan_reads;
   uint64_t silent_since, fan_since;
};

enum gpu_next { GPU_FINE, GPU_CLOSER, GPU_OFF };

// One reading (NULL = none to be had) at the time `now` in ms. GPU_CLOSER = read again soon; GPU_OFF = switch the PC off,
// the reason is in why[].
static inline enum gpu_next gpu_guard_step(struct gpu_guard *g, const struct gpu_reading *r, uint64_t now, char *why, size_t size)
{
   if (!r) {
      if (!g->silent_reads++)
         g->silent_since = now;
      if (g->hot_reads)      // it was too hot when it fell silent: it still is
         g->hot_reads++;
   } else {
      g->silent_reads = 0;
      g->hot_reads = r->hot >= g->max || r->mem >= g->max ? g->hot_reads + 1 : 0;
      if (r->hot < GPU_FAN_C || r->fan > 0 || r->rpm >= 250)
         g->fan_reads = 0;
      else if (!g->fan_reads++)
         g->fan_since = now;
   }
   if (g->hot_reads >= GPU_HOT_READS) {
      snprintf(why, size, "the card is at or above %d C%s", g->max, r ? "" : " and has stopped answering");
      return GPU_OFF;
   }
   if (g->silent_reads >= GPU_SILENT_READS && now - g->silent_since >= GPU_SILENT_MS) {
      snprintf(why, size, "no temperature from the card for %d s", (int)((now - g->silent_since) / 1000));
      return GPU_OFF;
   }
   if (g->fan_reads >= GPU_FAN_READS && now - g->fan_since >= GPU_FAN_MS) {
      snprintf(why, size, "the fan stands still although the card is above %d C", GPU_FAN_C);
      return GPU_OFF;
   }
   return g->hot_reads || g->silent_reads || g->fan_reads || r->hot >= g->max - GPU_NEAR_C || r->mem >= g->max - GPU_NEAR_C ? GPU_CLOSER : GPU_FINE;
}

// The brake. Long before the limit the guard lowers the highest clock the graphics core may use, a little every second,
// and gives it back when the card is cooler. It is the message Linux sends for a lower clock level and for "automatic"
// (smu_v13_0_set_soft_freq_limited_range: SetSoftMaxByFreq): it can make the card slower, never faster than it is by itself.
enum {
   GPU_BRAKE_C = 15,         // the brake begins this far below the limit: hotspot, 90 C with the limit of 105
   GPU_BRAKE_MEM_C = 5,      //   memory, 100 C. It is hotter by nature, and the card's own fan control aims at 95 C for it:
                             //   a brake that begins there would fight the fan. A healthy card stays below both
   GPU_BRAKE_SLACK_C = 3,    // and lets go from this far below that. In between the clock stays, or it would go up and down
   GPU_BRAKE_MS = 1000,      // one change a second: the readings are averages over about as long
   GPU_CLOCK_MIN = 500,      // MHz, the lowest level Linux has for this chip
   GPU_CLOCK_TOP = 3300,     // MHz, where the brake starts and ends: above what these cards reach by themselves (3.1 GHz
                             //   measured), or letting go would be a jump, and the clock would go up and down for hours
   GPU_CLOCK_FREE = 0xFFFF,  // no limit from us: the card's own maximum
};

struct gpu_brake {
   int mhz;                  // the limit the card has now, 0 = not known (an earlier guard may have left one)
   bool slow;                // hold the lowest clock however cool the card is (a start-up that failed)
   uint64_t since;           // the last change, ms
};

// The limit the graphics core should have, after this reading. The caller sends it when it is not b->mhz.
static inline int gpu_brake_step(const struct gpu_brake *b, int max, const struct gpu_reading *r, uint64_t now)
{
   const int hot = r->hot - (max - GPU_BRAKE_C), mem = r->mem - (max - GPU_BRAKE_MEM_C), over = hot > mem ? hot : mem;
   const bool free = !b->mhz || b->mhz == GPU_CLOCK_FREE;
   int mhz = free ? GPU_CLOCK_TOP : b->mhz;
   if (b->since && now - b->since < GPU_BRAKE_MS)
      return b->mhz;
   if (b->slow)
      return GPU_CLOCK_MIN;
   if (over >= 0) {
      if (r->busy > GPU_BUSY && r->clock < mhz)   // from the clock it runs at, so that the first step counts already
         mhz = r->clock;
      mhz -= 50 + 25 * over;
      return mhz < GPU_CLOCK_MIN ? GPU_CLOCK_MIN : mhz;
   }
   if (free)
      return GPU_CLOCK_FREE;
   if (over <= -GPU_BRAKE_SLACK_C)
      mhz += 25 + 10 * (-over - GPU_BRAKE_SLACK_C);
   return mhz >= GPU_CLOCK_TOP ? GPU_CLOCK_FREE : mhz;
}
#endif
