#!/bin/bash
# SPDX-License-Identifier: MIT
# deferred_free_mut.sh (audit K-12): each mutation below breaks one rule of the deferred free / unmap code in a copy of
# phx_client.cpp (or phx_classes.cpp); deferred_free_sim.sh must report violations on every one (exit 1). The
# unmutated tree runs first and must pass (exit 0), and a mutant the simulator cannot extract or build (exit 2) is BAD,
# never CAUGHT. Not here: turning the deferred free back into the blocking wait (doBoFree without its b52 branch),
# which is slower but safe, so the simulator rightly passes it; and a scanout BO taking the deferred path (no
# scanRelease / scanUnbind: the console side is not modelled).
#   bash docs/audit/repro/deferred_free_mut.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../../../src/vermilion-boot
M=$(mktemp -d); trap 'rm -rf "$M"' EXIT
SEEDS=${SEEDS:-6}; STEPS=${STEPS:-100000}
bash "$HERE/deferred_free_sim.sh" "$SRC" "$SEEDS" "$STEPS" >"$M/base.out" 2>&1; rc=$?
if [ $rc != 0 ]; then tail -5 "$M/base.out"; echo "deferred-free mutations: the unmutated code does not pass (rc $rc): not run"; exit 2; fi
caught=0; missed=0; bad=0
mut(){ # mut <name> <file> <text found exactly once in it> <replacement>
  rm -rf "$M/s"; mkdir -p "$M/s"; cp "$SRC"/{phx_client.cpp,phx_classes.cpp,phx_globals.cpp,PhxNativeABI.h} "$M/s/"
  if ! python3 - "$M/s/$2" "$3" "$4" <<'PY'
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  then bad=$((bad + 1)); echo "BAD     $1 (text not found exactly once in $2)"; return; fi
  bash "$HERE/deferred_free_sim.sh" "$M/s" "$SEEDS" "$STEPS" >"$M/out" 2>&1
  case $? in
    0) missed=$((missed + 1)); echo "MISSED  $1";;
    1) caught=$((caught + 1)); echo "CAUGHT  $1: $(grep -m1 VIOLATION "$M/out" | cut -d: -f2- | cut -c1-90)";;
    *) bad=$((bad + 1)); echo "BAD     $1 (the simulator could not extract or build it)";;
  esac; }
C=phx_client.cpp
# the two phases
mut release_now        $C 'if (owner->gpuRetired() >= lastSeq) {   // nothing' 'if (true) {   // nothing'
mut rel_off_by_one     $C 'b.relSeq && b.relSeq <= r)' 'b.relSeq && b.relSeq <= r + 1)'
mut rel_freeseq        $C 'bos[h].relSeq = lastSeq;' 'bos[h].relSeq = bos[h].freeSeq;'
mut rel_never          $C 'bos[h].relSeq = lastSeq;' 'bos[h].relSeq = lastSeq + 1;'
mut rearm_relseq       $C 'if (!b.relSeq && b.freeSeq <= r) {' 'if (b.freeSeq <= r) {'
mut reap_no_immediate  $C '            clearFreed(h);
        } else if' '            dropMaps(h); bos[h].relSeq = lastSeq;
        } else if'
mut clear_before_retire $C '!b.relSeq && b.freeSeq <= r)' '!b.relSeq && b.freeSeq <= r + 1)'
mut findbo_freed       $C '|| !bos[h].md || bos[h].freeSeq)' '|| !bos[h].md)'
# the count of pending work
mut dropmaps_no_dec    $C 'if (maps[i].unmapSeq) { maps[i].unmapSeq = 0; deferred--; }' 'if (maps[i].unmapSeq) { maps[i].unmapSeq = 0; }'
mut late_no_dec        $C '            deferred--;
            releasePages(h);
        }
    }' '            releasePages(h);
        }
    }'
# a new map over a released VA
mut settle_finish      $C 'clearFreed(m.handle);' 'deferred--; finishFree(m.handle);'
mut settle_no_wait     $C 'if (!waitRetired(s, "remap"))' 'if (false)'
mut settle_ignore_timeout $C 'if (!waitRetired(s, "remap"))
            return false;' '(void)waitRetired(s, "remap");'
mut map_overlap_exact  $C '            if (va < maps[i].va + maps[i].size && maps[i].va < va + v->map_size) {' '            if (va == maps[i].va) {'
# unmaps (b52)
mut unmap_immediate    $C 'if (vmid && owner->gpuRetired() < lastSeq) {   // b52: cleared' 'if (false) {   // b52: cleared'
mut reap_unmap_early   $C 'maps[i].unmapSeq && maps[i].unmapSeq <= r) {' 'maps[i].unmapSeq && maps[i].unmapSeq <= r + 1) {'
# the immediate free (scanout BOs, an idle GPU) and its wait
mut bofree_ignore_wait $C 'if (!waitGpuPastLast("BO free"))
        return kIOReturnTimeout;' '(void)waitGpuPastLast("BO free");'
mut wait_past_last_true phx_classes.cpp '        if (d >= s) return true;
        OSIncrementAtomic(&gVmUnmapTimeouts);' '        (void)d; return true;
        OSIncrementAtomic(&gVmUnmapTimeouts);'
# pools and the close
mut pool_gtt_as_hi     $C '    else if (b->domain == 2)
        gttUsed -= b->size;' '    else if (b->domain == 2)
        hiUsed -= b->size;'
mut pool_host_index    $C 'const int pi = b->host ? 3 :' 'const int pi = b->host ? 2 :'
mut freeall_skips_freed $C '    for (uint32_t h = 1; h < PHXN_MAX_BOS; h++)
        if (bos[h].md) {
            const Bo &b = bos[h];' '    for (uint32_t h = 1; h < PHXN_MAX_BOS; h++)
        if (bos[h].md && !bos[h].freeSeq) {
            const Bo &b = bos[h];'
echo "deferred-free mutations: $caught caught, $missed missed, $bad bad (baseline: $(tail -1 "$M/base.out"))"
[ $missed = 0 ] && [ $bad = 0 ]
