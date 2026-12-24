#!/bin/bash
# SPDX-License-Identifier: MIT
# kaudit_low_test.sh (audit K-15, K-16, K-17, K-19 and the other low kernel findings; the cut-off at a restart, kext b130):
# source checks of the fixes, in order where order matters, each failing on the code before its fix. NO hardware, no compiler.
#   bash tests/mock/kaudit_low_test.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${KLOW_SRC:-$HERE/../../src/vermilion-boot}; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
body() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$2"; }
# order <text> <fixed string>...: each found, on a later line than the one before
order() { local f=$1 n=0 l; shift; for p in "$@"; do l=$(printf '%s\n' "$f" | awk -v p="$p" -v n=$n 'NR > n && index($0, p) {print NR; exit}'); [ -n "$l" ] || return 1; n=$l; done; }
IH=$SRC/phx_ih_irq.cpp
# K-15: ihStat reads the ring only under gIhSpin, after checking it is there; ihDisable clears it under the lock first
ST=$(body "int PhxBringup::ihStat(" "$IH"); DI=$(body "void PhxBringup::ihDisable(" "$IH")
ok k15_stat_locked 'order "$ST" "IOSimpleLockLockDisableInterrupt(gIhSpin);" "if (gIhOn && gIhRing) {" "ihDrain();" "gIhRing + kIhRingBytes" "IOSimpleLockUnlockEnableInterrupt(gIhSpin, is);"'
ok k15_stat_no_ring_outside '[ "$(printf "%s\n" "$ST" | grep -v "^ *//" | grep -c "gIhRing")" = 2 ] && ! printf "%s\n" "$ST" | grep -q "const uint8_t \*ring = gIhRing"'
ok k15_disable_locked 'order "$DI" "IOSimpleLockLockDisableInterrupt(gIhSpin);" "gIhRing = nullptr;" "IOSimpleLockUnlockEnableInterrupt(gIhSpin, is);" "OSSafeReleaseNULL(gIhBuf)"'
ok k15_selftest '! order "$DI" "OSSafeReleaseNULL(gIhBuf)" "gIhRing = nullptr;"'
# K-19: the stat sysctls that print physical addresses (and drain the IH ring) are root only, before anything is read
SY=$SRC/phx_sysctl.cpp
for f in phxIhStatSysctl phxIrqStatSysctl phxFaultDefStatSysctl; do
  ok "k19_$f" 'order "$(body "static int $f SYSCTL_HANDLER_ARGS {" "$SY")" "static int $f" "if (proc_suser(req->p)) return EPERM;" "char b["'
done
# K-17: the scanout lock and watchdog are made once in start(), never lazily under a client's own lock
ok k17_in_start 'order "$(body "bool PhxBringup::start(" "$SRC/phx_core.cpp")" "gpuLock = IOLockAlloc();" "scanLock = IOLockAlloc();" "scanWatch = thread_call_allocate(scanWatchFire, this);"'
ok k17_not_lazy '! grep -q "if (!scanLock) scanLock\\|if (!scanWatch) scanWatch" "$SRC"/*.cpp'
# K-16: stop() unregisters every debug.* OID that is registered anywhere, clears gPhx unconditionally, and stops and
# frees the scanout watchdog (console restored first so it does not re-arm)
oids() { grep -oh "sysctl_$1_oid(&sysctl__debug_[a-z0-9_]*)" "$SRC"/*.cpp | sed "s/.*sysctl__debug_//; s/)//" | sort -u; }
ok k16_all_unregistered '[ -n "$(oids register)" ] && [ -z "$(comm -23 <(oids register) <(oids unregister))" ]'
SP=$(body "void PhxBringup::stop(" "$SRC/phx_core.cpp")
ok k16_gphx_always 'printf "%s\n" "$SP" | grep -q "^    gPhx = nullptr;"'
ok k16_watch_stopped 'order "$SP" "if (scan.acquired)" "scanRestoreLocked();" "while (thread_call_cancel_wait(scanWatch) || thread_call_isactive(scanWatch))" "if (thread_call_free(scanWatch))"'
# b130: at a restart or power-off the card loses its access to system memory, whatever came before. The handler is there from
# start() on and gone before stop() takes anything down; nothing in it waits without a limit (after 30 s macOS
# goes down without it)
CO=$SRC/phx_core.cpp; LM=$(body "void PhxBringup::leaveMemory(" "$CO"); FQ=$(body "void PhxBringup::faultDefQuiesce(" "$SRC/phx_vm.cpp")
ok b130_registered 'order "$(body "bool PhxBringup::start(" "$CO")" "gPhx = this;" "gPowerNotifier = registerPrioritySleepWakeInterest(phxPowerHandler, this);" "registerService();"'
ok b130_both_ways 'body "static IOReturn phxPowerHandler(" "$SY" | tr -d "\n" | grep -q "if ((type == kIOMessageSystemWillRestart || type == kIOMessageSystemWillPowerOff) && gPhx) *gPhx->leaveMemory();"'
ok b130_cut_off_last 'order "$LM" "ihDisable();" "faultDefQuiesce();" "if (pci)" "pci->setBusMasterEnable(false);" && ! printf "%s\n" "$LM" | grep -q "return"'
ok b130_stop_first '[ "$(printf "%s\n" "$SP" | grep -v "^ *//" | sed -n 2p)" = "    if (gPowerNotifier) { gPowerNotifier->remove(); gPowerNotifier = nullptr; }" ]'
ok b130_no_endless_wait '! printf "%s\n" "$FQ" | grep -q "IOLockLock(" && order "$FQ" "!IOLockTryLock(gpuLock)" "if (ms >= 1000)" "return;" "IOSleep(1);" "phxfd::disable("'
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
