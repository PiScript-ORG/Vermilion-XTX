#!/bin/bash
# SPDX-License-Identifier: MIT
# ptcap_test.sh (audit K-07, the page-table pool): one process cannot take more than half the VRAM page-table pool.
# NO hardware. ptTablePhys and ptPidChunks are extracted from src/vermilion-boot/phx_vm.cpp (not copied) and run by
# ptcap_test.cpp with the real PhxVmTables.h and pool size; then source checks of the glue, and mutations, each must
# be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/ptcap_test.sh      (on Linux: SUITE=ptcap_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${PTC_SRC:-$HERE/../../src/vermilion-boot}; VM=$SRC/phx_vm.cpp
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/ptcap.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
body() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$2"; }
run() { { body "uint32_t PhxBringup::ptPidChunks(" "$1"; body "uint64_t PhxBringup::ptTablePhys(" "$1"; } >"$T/ptcap_fn.inc"
  [ "$(grep -c '^[a-z].*PhxBringup::' "$T/ptcap_fn.inc")" = 2 ] || return 2
  cp "$HERE/ptcap_test.cpp" "$SRC/PhxVmTables.h" "$T/" && xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$T" -o "$T/t" "$T/ptcap_test.cpp" 2>"$T/cc.log" || { cat "$T/cc.log"; return 2; }
  "$T/t" >"$T/out" 2>&1; }
run "$VM"; rc=$?; sed 's/^/  /' "$T/out"
ok unit_all_pass '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out"'
CS=$SRC/phx_classes.cpp
ok cap_half_pool 'grep -q "kPtChunksPerPid = static_cast<uint32_t>(PHX_VRAM_PT_SIZE / phxvm::kChunkBytes / 2);" "$CS"'
ok counter_declared 'grep -q "gCtxPerPidRefused, gPtPidRefused;" "$SRC/phx_globals.cpp"'
ok counter_shown 'grep -q "table chunks refused %d (cap %u)" "$CS" && grep -q "gPtPidRefused, kPtChunksPerPid);" "$CS"'
ok one_allocator '[ "$(grep -c "ptPoolNext++" "$SRC"/*.cpp | grep -v ":0$" | wc -l | tr -d " ")" = 1 ] && body "uint64_t PhxBringup::ptTablePhys(" "$VM" | grep -q "ptPoolNext++"'
mut() { # mut <name> <text found exactly once in phx_vm.cpp> <replacement>
  python3 - "$VM" "$T/m.cpp" "$2" "$3" <<'PY' || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
src, dst, a, b = sys.argv[1:]
s = open(src).read()
if s.count(a) != 1: sys.exit(1)
open(dst, 'w').write(s.replace(a, b))
PY
  run "$T/m.cpp"; case $? in
    1) PASSN=$((PASSN + 1)); echo "PASS  mut_$1 CAUGHT";;
    0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$1 MISSED";;
    *) FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (did not build)";; esac; }
mut no_cap 'if (k && ci < kMaxCtx && c.busy && ptPidChunks(ctxPid[ci]) >= kPtChunksPerPid) {' 'if (false) {'
mut root_capped 'if (k && ci < kMaxCtx && c.busy && ptPidChunks(ctxPid[ci]) >= kPtChunksPerPid) {' 'if (ci < kMaxCtx && ptPidChunks(ctxPid[ci]) >= kPtChunksPerPid) {'
mut off_by_one 'ptPidChunks(ctxPid[ci]) >= kPtChunksPerPid) {' 'ptPidChunks(ctxPid[ci]) > kPtChunksPerPid) {'
mut count_all_pids 'if (!vm[i].busy || ctxPid[i] != pid)' 'if (!vm[i].busy)'
mut count_idle 'if (!vm[i].busy || ctxPid[i] != pid)' 'if (ctxPid[i] != pid)'
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
