#!/bin/bash
# SPDX-License-Identifier: MIT
# vcnstuck_test.sh (audit K-13): a VCN job slower than 200 ms no longer counts as finished for anything that releases
# memory (BOs, page tables, VMIDs); only a fence wait stops counting it (a hung VCN must not stall a wait), and GC-only
# work never waits for VCN.
# NO hardware. gpuRetiredMask and gcQueueMask are extracted from src/vermilion-boot/phx_queue.cpp (not copied) and run
# by vcnstuck_test.cpp against a model of the three queues; then source checks that every lifetime decision passes its
# own queues and that a stuck VCN is not turned off under its work; then mutations of the extracted code, each must be
# CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/vcnstuck_test.sh      (on Linux: SUITE=vcnstuck_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${VCS_SRC:-$HERE/../../src/vermilion-boot}; QU=$SRC/phx_queue.cpp
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/vcnstuck.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
body() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$2"; }
extract() { { body "uint64_t PhxBringup::gpuRetiredMask(" "$1"; body "uint32_t PhxBringup::gcQueueMask(" "$1"; } >"$T/vcnstuck_fn.inc"; }
run() { extract "$1"
  [ "$(grep -c '^[a-z].*PhxBringup::' "$T/vcnstuck_fn.inc")" = 2 ] || return 2
  cp "$HERE/vcnstuck_test.cpp" "$T/" && xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -o "$T/t" "$T/vcnstuck_test.cpp" 2>"$T/cc.log" || { cat "$T/cc.log"; return 2; }
  "$T/t" "${SEEDS:-16}" "${STEPS:-100000}" >"$T/out" 2>&1; }
# 1. the model
run "$QU"; rc=$?; sed 's/^/  /' "$T/out"
ok unit_all_pass '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out"'
# 2. source checks. A lifetime decision uses its owner's own queues: the client's BO frees and unmaps, vmidFree (the
# client's qmask), a hardware VMID's reuse (hwv qmask), a context's parked page tables (ctxQmask). Recovery and the
# fault-default idle check look at the GC queues only. Waits, and what they report back to the shim, are lax (b68).
CL=$SRC/phx_client.cpp; VM=$SRC/phx_vm.cpp; VC=$SRC/phx_vcn_mmhub.cpp; WT=$SRC/phx_wait.cpp; RC=$SRC/phx_recover.cpp; CS=$SRC/phx_classes.cpp
ok client_own_queues '[ "$(grep -c "owner->gpuRetired()" "$CL")" = 1 ] && grep -q "seq_retired = owner->gpuReady() ? owner->gpuRetired()" "$CL" && [ "$(grep -c "owner->gpuRetiredMask(qmask)" "$CL")" -ge 7 ]'
ok client_wait_own_queues '[ "$(grep -c "owner->gpuRetiredMask(qmask) < s" "$CS")" = 1 ] && ! grep -q "owner->gpuRetired() < s" "$CS"'
ok vmidfree_own_queues '[ "$(grep -c "owner->vmidFree(vmid, lastSeq, qmask)" "$CL")" = 2 ] && body "bool PhxBringup::vmidFree(" "$VM" | grep -q "gpuRetiredMask(qmask) < lastSeq" && ! body "bool PhxBringup::vmidFree(" "$VM" | grep -q "gpuRetired()"'
ok hwv_reuse_own_queues 'body "uint32_t PhxBringup::vmBind(" "$VM" | grep -q "hwv\[i\].lastSeq <= gpuRetiredMask(hwv\[i\].qmask)" && body "uint32_t PhxBringup::vmBind(" "$VM" | grep -q "^    h.qmask = 0;"'
ok hwv_qmask_both_submits '[ "$(grep -c "hwv\[vmid - kFirstUserVmid\].qmask |= 1u << static_cast<uint32_t>(&q - gq);" "$QU" "$VC" | grep -c ":1$")" = 2 ]'
ok ctx_qmask_both_submits '[ "$(grep -c "ctxQmask\[handle - 1\] |= 1u << static_cast<uint32_t>(&q - gq);" "$QU" "$VC" | grep -c ":1$")" = 2 ] && body "uint32_t PhxBringup::vmidAlloc(" "$VM" | grep -q "ctxQmask\[i\] = 0;"'
ok tables_own_queues 'grep -q "uint64_t retired() const { return p->gpuRetiredMask(qm); }" "$VM" && [ "$(body "IOReturn PhxBringup::vmMap(" "$VM" | grep -c "vmEnv(handle)")" = 1 ] && [ "$(body "IOReturn PhxBringup::vmUnmap(" "$VM" | grep -c "vmEnv(handle)")" = 1 ] && grep -q "PhxVmEnv e = vmEnv(handle);" "$SRC/phx_scan.cpp"'
ok recover_gc_only '[ "$(grep -c "gpuRetiredMask(gcQueueMask())\|gpuRetiredMask(p->gcQueueMask())" "$RC")" = 3 ] && ! grep -q "gpuRetired()" "$RC"'
ok faultdef_gc_only 'body "int PhxBringup::faultDefCtl(" "$VM" | grep -q "gpuRetiredMask(gcQueueMask()) >= gSeq"'
ok wait_lax '[ "$(grep -c "owner->gpuRetiredMask(qm, true)" "$WT")" = 4 ] && ! grep -q "owner->gpuRetiredMask(qm)" "$WT" && grep -q "^            const uint64_t g = owner->gpuRetiredMask(~0u, true);" "$WT" && ! grep -q "owner->gpuRetired()" "$WT"'
ok lax_only_in_wait '[ -z "$(grep -n "gpuRetiredMask([^)]*, true)" "$SRC"/*.cpp | grep -v "^$WT:")" ]'
ok vcn_off_needs_fence 'body "int PhxBringup::vcnCtl(" "$VC" | grep -q "const bool idle = queueFence(gq\[2\]) >=" && ! body "int PhxBringup::vcnCtl(" "$VC" | grep -q "idle = gVcnStuck"'
ok mmvm_off_needs_idle '! grep -q "gq\[2\].ready && !gVcnStuck && rreg(kVcnRbRptr)" "$VC" && grep -q "if (gq\[2\].ready && rreg(kVcnRbRptr) != rreg(kVcnRbWptr)) {" "$VC"'
ok stuck_refuses_vcn 'body "bool PhxBringup::vcnSubmitReady(" "$VC" | grep -q "!gVcnStuck"'
# 3. mutations of the extracted code: the model must fail each (exit 1); a mutant that does not build is BAD
mut() { # mut <name> <text found exactly once in phx_queue.cpp> <replacement>
  python3 - "$QU" "$T/m.cpp" "$2" "$3" <<'PY' || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
src, dst, a, b = sys.argv[1:]
s = open(src).read()
if s.count(a) != 1: sys.exit(1)
open(dst, 'w').write(s.replace(a, b))
PY
  SEEDS=6 STEPS=40000 run "$T/m.cpp"; case $? in
    1) PASSN=$((PASSN + 1)); echo "PASS  mut_$1 CAUGHT";;
    0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$1 MISSED";;
    *) FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (did not build)";; esac; }
mut strict_skips_stuck 'if (gVcnStuck && lax)' 'if (gVcnStuck)'
mut lax_never_skips 'if (gVcnStuck && lax)' 'if (false)'
mut no_stuck_detect 'if (ns > 200000000ull && OSCompareAndSwap' 'if (false && OSCompareAndSwap'
mut gc_mask_has_vcn 'if (gq[i].ready && !gq[i].vcn)' 'if (gq[i].ready)'
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
