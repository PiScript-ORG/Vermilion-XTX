#!/bin/bash
# SPDX-License-Identifier: MIT
# pidcap_test.sh (audit K-06, K-07): the per-process caps. NO hardware. 1) phxPidAttach / Detach / Charge / Uncharge
# and phxPidCap, extracted from src/vermilion-boot/phx_globals.cpp (not copied), run by pidcap_test.cpp. 2) Source
# checks of the kext glue: every BO allocation charged before it and uncharged on its failure, every release
# uncharged, connections attach and detach, vmidAlloc counts the process's contexts under gpuLock. 3) Mutations of
# the extracted code, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/pidcap_test.sh       (on Linux: SUITE=pidcap_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${PIDCAP_SRC:-$HERE/../../src/vermilion-boot}
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/pidcap.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
# the table and its functions: from "struct PhxPidUse" to the end of phxPidUncharge
extract() { awk '/^struct PhxPidUse/ {p = 1} p {print} p && /^static void phxPidUncharge/ {q = 1} q && /^}/ {exit}' "$1" >"$T/pidcap_fn.inc"; }
run() { extract "$1"
  [ "$(grep -c '^static [a-z0-9_ ]*phxPid[A-Za-z]*(' "$T/pidcap_fn.inc")" = 5 ] || return 2
  cp "$HERE/pidcap_test.cpp" "$T/" && xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -o "$T/t" "$T/pidcap_test.cpp" 2>"$T/cc.log" || { cat "$T/cc.log"; return 2; }
  "$T/t" >"$T/out" 2>&1; }
run "$SRC/phx_globals.cpp"; rc=$?; sed 's/^/  /' "$T/out"
ok unit_all_pass '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out"'
CL=$SRC/phx_client.cpp; VM=$SRC/phx_vm.cpp; CO=$SRC/phx_core.cpp; CS=$SRC/phx_classes.cpp
body() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$2"; }
ok lock_alloc 'grep -q "if (!gPidLock) gPidLock = IOLockAlloc();" "$CO"'
ok attach_at_open 'body "bool IOAccelPhxNativeClient::initWithTask(" "$CL" | grep -q "if ((pidSlot = phxPidAttach(proc_selfpid())) < 0)"'
ok detach_at_free 'body "void IOAccelPhxNativeClient::free(" "$CL" | grep -q "phxPidDetach(pidSlot);"'
# BOCREATE: charged after the global check and before the allocation, uncharged when the allocation fails
# order <file-body> <fixed string>...: each string found, on a later line than the one before
order() { local f=$1 n=0 l; shift; for p in "$@"; do l=$(printf '%s\n' "$f" | awk -v p="$p" -v n=$n 'NR > n && index($0, p) {print NR; exit}'); [ -n "$l" ] || return 1; n=$l; done; }
ok create_charged 'order "$(body "IOReturn IOAccelPhxNativeClient::doBoCreate(" "$CL")" "if (!phxWiredRoom(size))" "if (!phxPidCharge(pidSlot, size))" "return boRefused(5," "inTaskWithOptions(" "if (!md) {" "phxPidUncharge(pidSlot, size);" "return boRefused(4,"'
ok import_charged 'order "$(body "IOReturn IOAccelPhxNativeClient::doBoImportHost(" "$CL")" "if (!phxPidCharge(pidSlot, size))" "return kIOReturnNoMemory;" "IOMemoryDescriptor::withAddressRange(" "if (!md) {" "phxPidUncharge(pidSlot, size);" "md->release();" "phxPidUncharge(pidSlot, size);" "return r;"'
ok order_selftest '! order "$(body "IOReturn IOAccelPhxNativeClient::doBoImportHost(" "$CL")" "md->release();" "if (!phxPidCharge(pidSlot, size))"'
# every release: as many uncharges as gBoBytes decrements
ok release_uncharged '[ "$(grep -c "OSAddAtomic64(-static_cast<SInt64>(b[.>-]*size), &gBoBytes" "$CL")" = 2 ] && [ "$(grep -c "phxPidUncharge(pidSlot, b[.>-]*size);" "$CL")" = 2 ]'
# K-07
ok ctx_cap_16 'grep -q "static constexpr uint32_t kCtxPerPid = 16;" "$CS"'
ok ctx_counted_locked 'body "uint32_t PhxBringup::vmidAlloc(" "$VM" | tr -d " " | tr "\n" "|" | grep -q "IOLockLock(gpuLock);|.*if(vm\[i\].busy&&ctxPid\[i\]==pid)|mine++;|if(mine>=kCtxPerPid){|IOLockUnlock(gpuLock);"'
ok ctx_tagged_locked 'body "uint32_t PhxBringup::vmidAlloc(" "$VM" | grep -q "vmTag(i + 1, pid, name);"'
ok ensure_passes_pid 'grep -q "return (vmid = owner->vmidAlloc(proc_selfpid(), n)) != 0; }" "$CS"'
# mutations of the extracted code
mut() { python3 - "$SRC/phx_globals.cpp" "$T/m.cpp" "$2" "$3" <<'PY' || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
src, dst, a, b = sys.argv[1:]
s = open(src).read()
if s.count(a) != 1: sys.exit(1)
open(dst, 'w').write(s.replace(a, b))
PY
  run "$T/m.cpp"; case $? in
    1) PASSN=$((PASSN + 1)); echo "PASS  mut_$1 CAUGHT";;
    0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$1 MISSED";;
    *) FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (did not build or extract)";; esac; }
mut cap_half       'return max_mem / 2 - max_mem / 8;' 'return max_mem / 2;'
mut cap_off_by_one 'gPidUse[slot].bytes <= cap - size;' 'gPidUse[slot].bytes < cap - size + 4096;'
mut overflow       'const bool ok = size <= cap && gPidUse' 'const bool ok = gPidUse'
mut no_share       'if (gPidUse[i].pid == pid && (gPidUse[i].conns || gPidUse[i].bytes)) { r = static_cast<int>(i); break; }' ''
mut leak_forgotten 'if (freeSlot < 0 && !gPidUse[i].conns && !gPidUse[i].bytes)' 'if (freeSlot < 0 && !gPidUse[i].conns)'
mut uncharge_noop  'gPidUse[slot].bytes = gPidUse[slot].bytes > size ? gPidUse[slot].bytes - size : 0;' '(void)size;'
mut full_ok        'if (r < 0) OSIncrementAtomic(&gPidSlotsFull);' ''
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
