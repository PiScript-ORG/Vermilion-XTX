#!/bin/bash
# SPDX-License-Identifier: MIT
# vmflush_test.sh (audit K-11, K-08): no submission runs on a hardware VMID whose TLB invalidation was not
# acknowledged; no submission busy-waits with gpuLock held.
# NO hardware. vmBind and vmFlushUser are extracted from src/vermilion-boot/phx_vm.cpp (not copied) and run by
# vmflush_test.cpp against a model with flaky acks; then source checks that every flush of a lent VMID records its
# result, and mutations of the extracted code, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/vmflush_test.sh      (on Linux: SUITE=vmflush_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${VMF_SRC:-$HERE/../../src/vermilion-boot}; VM=$SRC/phx_vm.cpp
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/vmflush.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
body() { awk "/^$1/,/^}/" "$2"; }
extract() { { body "bool PhxBringup::vmFlushUser" "$1"; body "uint32_t PhxBringup::vmBind" "$1"; } >"$T/vmflush_fn.inc"; }
run() { extract "$1"
  [ "$(grep -c '^[a-z].*PhxBringup::' "$T/vmflush_fn.inc")" = 2 ] || return 2
  cp "$HERE/vmflush_test.cpp" "$T/" && xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -o "$T/t" "$T/vmflush_test.cpp" 2>"$T/cc.log" || { cat "$T/cc.log"; return 2; }
  "$T/t" "${SEEDS:-20}" "${STEPS:-200000}" >"$T/out" 2>&1; }
# 1. the model
run "$VM"; rc=$?; sed 's/^/  /' "$T/out"
ok unit_all_pass '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out"'
# 2. source checks: every flush of a lent VMID goes through vmFlushUser (records an unacknowledged one), outside vmFlushUser
ok no_bare_flush '[ -z "$(grep -n "vmFlushTlb(" "$SRC"/*.cpp | grep -v "bool PhxBringup::vmFlushTlb\|bool vmFlushTlb\|const bool ok = vmFlushTlb(vmid);")" ]'
ok bind_callers_refuse '[ "$(grep -c "(vmid = vmBind(handle)) != 0)" "$SRC/phx_queue.cpp")" = 1 ] && [ "$(grep -c "(vmid = vmBind(handle)) != 0)" "$SRC/phx_vcn_mmhub.cpp")" = 1 ]'
# K-08: no busy-wait under gpuLock. vmBind does not wait at all; the two submit loops sleep with gpuLock dropped
# (unlock, IOSleep, lock, the queue checked again), bounded by kSubmitWaitMs
QU=$SRC/phx_queue.cpp; VC=$SRC/phx_vcn_mmhub.cpp
sub() { awk -v f="IOReturn PhxBringup::$1(" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$2"; }
ok k08_vmbind_no_wait '! body "uint32_t PhxBringup::vmBind" "$VM" | grep -q "IODelay\\|IOSleep\\|spin"'
for f in "gpuSubmit $QU" "gpuSubmitVcn $VC"; do FN=${f%% *}; FF=${f#* }
  ok "k08_${FN}_found" '[ "$(sub $FN $FF | wc -l)" -gt 20 ]'
  ok "k08_${FN}_no_spin" '! sub $FN $FF | grep -q "IODelay\\|spin > 40000"'
  ok "k08_${FN}_sleeps_unlocked" 'sub $FN $FF | tr -d " " | tr "\\n" "|" | grep -q "IOLockUnlock(gpuLock);|IOSleep(1);|IOLockLock(gpuLock);|if(!"'
  ok "k08_${FN}_bounded" 'sub $FN $FF | grep -q "if (spin >= kSubmitWaitMs) {"'
done
ok k08_bound_2s 'grep -q "^static constexpr int kSubmitWaitMs = 2000;" "$SRC/phx_globals.cpp"'
ok counted 'grep -q "gVmInvRefused" "$SRC/phx_classes.cpp" && grep -q "gVmInvRefused" "$SRC/phx_globals.cpp"'
# 3. mutations of the extracted code: the model must fail each (exit 1); a mutant that does not build is BAD
mut() { # mut <name> <text found exactly once in phx_vm.cpp> <replacement>
  python3 - "$VM" "$T/m.cpp" "$2" "$3" <<'PY' || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
src, dst, a, b = sys.argv[1:]
s = open(src).read()
if s.count(a) != 1: sys.exit(1)
open(dst, 'w').write(s.replace(a, b))
PY
  SEEDS=6 STEPS=50000 run "$T/m.cpp"; case $? in
    1) PASSN=$((PASSN + 1)); echo "PASS  mut_$1 CAUGHT";;
    0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$1 MISSED";;
    *) FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (did not build)";; esac; }
mut fast_path_no_retry 'if (hwv[c.hw - kFirstUserVmid].flushPending && !vmFlushUser(c.hw)) {' 'if (false) {'
mut fast_path_no_refuse '            return 0;   // K-11: stale translations' '            (void)0;   // K-11: stale translations'
mut new_bind_ignored 'if (!vmFlushUser(vmid)) {   // K-11: bound' 'if (false) {   // K-11: bound'
mut flag_never_set 'hwv[vmid - kFirstUserVmid].flushPending = !ok;' 'hwv[vmid - kFirstUserVmid].flushPending = false;'
mut flag_sticky_ignored 'if (hwv[c.hw - kFirstUserVmid].flushPending && !vmFlushUser(c.hw)) {' 'if (hwv[c.hw - kFirstUserVmid].flushPending && !vmFlushUser(c.hw) && false) {'
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
