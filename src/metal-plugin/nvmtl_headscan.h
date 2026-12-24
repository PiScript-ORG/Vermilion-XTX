// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* nvmtl_headscan.h: GPU present on every monitor of the kernel's table (nvmtl_scanout_heads.c), the rules without Vulkan or
   threads. Pure C, host-tested by tests/mock/scanheads_test.sh. The kernel's half is src/vermilion-boot/PhxScanHead.h. */
#ifndef NVMTL_HEADSCAN_H
#define NVMTL_HEADSCAN_H
#include "nvmtl_headmap.h"

#define NVMTL_HS_SLOTS       3u
#define NVMTL_HS_RESTARTS    50u              /* tries to get the head back before this process leaves it to the CPU copy */
#define NVMTL_HS_RETRY_NS    2000000000ull
#define NVMTL_HS_REUSABLE    4u               /* PHXN_SCANSLOT_REUSABLE */

/* Whose frame is it: the head (0..3), or -1 - verdict: UNKNOWN (no transaction has named the surface yet: ask again a little
   later), AMBIGUOUS (two heads at once), NOMAP. Never a guess: what is not known is not shown. */
static inline int nvmtl_hs_route(const nvmtl_hm *m, uint32_t sid) {
    if (!m) return -1 - NVMTL_HM_NOMAP;
    for (uint32_t i = 0; i < m->n && i < NVMTL_HM_MAX; i++) {
        if (m->e[i].id != sid) continue;
        return m->e[i].flags & NVMTL_HM_AMBIG || m->e[i].head >= NVMTL_HM_HEADS ? -1 - NVMTL_HM_AMBIGUOUS : (int)m->e[i].head;
    }
    return -1 - NVMTL_HM_UNKNOWN;
}

/* A head as the kernel describes it (selector 25). */
typedef struct { uint32_t w, h, pitch; uint64_t gen; int allowed; } nvmtl_hs_geo;
static inline nvmtl_hs_geo nvmtl_hs_geometry(const uint64_t o[4]) {
    nvmtl_hs_geo g = { (uint32_t)o[0], (uint32_t)(o[0] >> 32), (uint32_t)o[1], o[2], o[3] == 1 };
    return g;
}
static inline int nvmtl_hs_same(const nvmtl_hs_geo *a, const nvmtl_hs_geo *b) { return a->w == b->w && a->h == b->h && a->pitch == b->pitch; }
/* Can this surface be shown there as it is? Its own line length may differ: the copy takes both. A turned monitor's surface has
   width and height swapped and is left to the CPU copy, which turns it. */
static inline int nvmtl_hs_fits(const nvmtl_hs_geo *g, uint32_t w, uint32_t h, uint32_t pitch) {
    return g->w && g->h && g->pitch >= g->w * 4 && !(g->pitch & 3) && w == g->w && h == g->h && pitch >= w * 4 && !(pitch & 3);
}

/* The slot to draw into: free by the kernel's word and with no copy of ours still running. `next` = the one after the last used. */
static inline int nvmtl_hs_slot(const uint32_t flags[NVMTL_HS_SLOTS], const int busy[NVMTL_HS_SLOTS], unsigned next) {
    for (unsigned n = 0; n < NVMTL_HS_SLOTS; n++) {
        const unsigned k = (next + n) % NVMTL_HS_SLOTS;
        if ((flags[k] & NVMTL_HS_REUSABLE) && !busy[k]) return (int)k;
    }
    return -1;
}

/* Frames nobody claims, that look like this head's: after this many in a row the head goes to the CPU copy (as
   NVMTL_HM_STALL_REFUSALS). One presented frame starts over. */
static inline int nvmtl_hs_refused(uint32_t *in_a_row) { return nvmtl_hm_stalled(++*in_a_row); }
#endif
