#!/bin/bash
# SPDX-License-Identifier: MIT
# deferred_free_sim.sh [src/vermilion-boot dir] [seeds] [steps] (audit K-12): builds deferred_free_sim.cpp around the
# client code extracted from that kext source tree (default: this checkout's) and runs it with seeds 1..N.
# Exit 0: every seed ok; 1: violations; 2: the code could not be extracted or built.
#   bash docs/audit/repro/deferred_free_sim.sh                          the fixed code: every seed ok
#   git show 20bc9c7:src/vermilion-boot/... > /tmp/old/...; bash docs/audit/repro/deferred_free_sim.sh /tmp/old
#                                                                       the code before K-12: violations
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
S=${1:-$HERE/../../../src/vermilion-boot}; N=${2:-20}; STEPS=${3:-300000}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
# fn <regex of the definition line> <file>: the definition through its closing brace in column 0
fn(){ awk -v re="$1" '$0 ~ re {p=1} p {print} p && /^}/ {exit}' "$2"; }
fn '^static bool vaCanonical\(' "$S/phx_globals.cpp" >"$T/sim_globals.inc"
grep -E '^static constexpr (uint64_t kVaMask|int kMaxMaps) ' "$S/phx_globals.cpp" >>"$T/sim_globals.inc"
awk '/^    struct (Bo|Map) \{/ {p=1} p {print} p && /^    \};/ {p=0}' "$S/phx_classes.cpp" >"$T/sim_structs.inc"
# waitGpuPastLast is defined in the class (phx_classes.cpp): through its `return false; }`
awk '/^    bool waitGpuPastLast\(/ {p=1} p {print} p && /return false; }$/ {exit}' "$S/phx_classes.cpp" >"$T/sim_cls.inc"
# the K-12 functions are required when the Bo struct has relSeq (the fixed code); the code before K-12 has none of
# them (then built with -DNO_RELSEQ)
FNS="findBo doBoFree doGemVa finishFree reap waitRetired settleOverlaps boRelease freeAll"; DEFS=""
if grep -q 'relSeq' "$T/sim_structs.inc"; then FNS="$FNS dropMaps releasePages clearFreed"; else DEFS=-DNO_RELSEQ; fi
{ fn '^static bool shape\(' "$S/phx_client.cpp"
  for f in $FNS; do fn "^[A-Za-z:* ]*IOAccelPhxNativeClient::$f\\(" "$S/phx_client.cpp"; done; } >"$T/sim_fns.inc"
# kVaMask before vaCanonical's use; the structs and every function must have been found (a truncated one fails to
# compile: exit 2 below)
ok=1; grep -q 'kVaMask' "$T/sim_globals.inc" && [ "$(grep -c '^    struct' "$T/sim_structs.inc")" = 2 ] &&
  grep -q 'return false; }$' "$T/sim_cls.inc" || ok=0
for f in $FNS; do grep -q "IOAccelPhxNativeClient::$f(" "$T/sim_fns.inc" || ok=0; done
[ $ok = 1 ] || { echo "deferred_free_sim: extraction failed from $S" >&2; exit 2; }
{ grep '^static constexpr' "$T/sim_globals.inc"; grep -v '^static constexpr' "$T/sim_globals.inc"; } >"$T/g" && mv "$T/g" "$T/sim_globals.inc"
g++ -std=c++17 -O1 -Wall -Wno-unused-function $DEFS -I"$T" -I"$S" -o "$T/sim" "$HERE/deferred_free_sim.cpp" || exit 2
bad=0
for seed in $(seq 1 "$N"); do "$T/sim" "$seed" "$STEPS" || bad=$((bad + 1)); done
echo "deferred_free_sim: $((N - bad)) of $N seeds ok"
[ $bad = 0 ]
