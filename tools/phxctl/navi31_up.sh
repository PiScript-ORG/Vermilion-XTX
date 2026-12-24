#!/bin/bash
# SPDX-License-Identifier: MIT
# navi31_up.sh: the one-shot Navi 31 start-up on macOS, once per power-on, as root: GFX power-up, GART, MES, KIQ, MES
# scheduler, the compute and the gfx queue, then the power saving without which the idle card runs at full power, and the
# temperature guard that stays behind (phxctl guard). Until the power saving is on, the graphics core runs at its lowest
# clock (phxctl brake). Stops at the first step that fails.
#
# Exit 0, last line "navi31 up: ...": all of that worked. Exit 3, "refused: ...": nothing was written to the card. Exit 1,
# "navi31 NOT up: ...": the card is half-started, and the PC switches itself off within 3 minutes of the start: the timer
# bringup_navi31.sh armed is cancelled only when everything here worked.
set -u
export PHX_ROOT=${PHX_ROOT:-$HOME/gpu} PHX_SBIN=${PHX_SBIN:-/usr/local/sbin}; export PHXCTL=$PHX_SBIN/phxctl
TRIPPED=${PHX_TRIPPED:-/var/db/phxguard.tripped}
P(){ "$PHXCTL" "$@"; }
M(){ "$PHX_SBIN/mesboot" "$@"; }
no(){ echo "refused: $1: nothing was written to the card"; exit 3; }
fail(){ echo "FAILED: $1"
  P guard 95 slow 2>&1 | tail -1   # nothing else asks the card any more: somebody has to watch how hot it gets, and keep it slow
  pgrep -x shutdown >/dev/null 2>&1 || ( /sbin/shutdown -h +3 >/dev/null 2>&1 & )   # the timer, if somebody cancelled it
  echo "navi31 NOT up: $1. The PC switches itself off within 3 minutes. Start it again from off, not with a restart"; exit 1; }
step(){ echo "== $1"; shift; out=$("$@" 2>&1); rc=$?; echo "$out" | tail -3; }
want(){ echo "$out" | grep -Eq "$1" || fail "$2"; }                          # what the last step has to have printed
cool(){ local t   # after every step: readable, and below 95 C
  t=$(P temps 95 2>&1) || case "$t" in *"TOO HOT"*) fail "$t";; *) fail "the card's temperature cannot be read ($t)";; esac
  echo "   $t"; }

[ "$(id -u)" = 0 ] || no "run this as root (sudo)"
if [ -e "$TRIPPED" ]; then no "the temperature guard switched this PC off: $(head -1 "$TRIPPED"). Find out why (fan, dust, /var/log/phxguard.log), then remove $TRIPPED"; fi
for f in "$PHXCTL" "$PHX_SBIN/mesboot" "$PHX_ROOT/phxctl/bringup_navi31.sh" "$PHX_ROOT/sdma_idle.sh" "$PHX_ROOT/gfx_cg.sh"; do [ -e "$f" ] || no "missing $f"; done
cd "$PHX_ROOT/phxctl" || no "no $PHX_ROOT/phxctl"

echo "== start-up (PSP, SMU, RLC, RS64, doorbells, MEC)"
out=$(bash bringup_navi31.sh 2>&1); rc=$?
if [ $rc = 3 ]; then echo "$out" | tail -4; exit 3; fi
echo "$out" | grep '^WARNING'; echo "$out" | tail -3; [ $rc = 0 ] || fail "$(echo "$out" | sed -n 's/^STOPPED: //p' | tail -1)"
want '^gfx up:' "the start-up ended without a result"; cool
step "brake: the lowest clock until the power saving is on" P brake; brake=$rc
[ $brake = 0 ] || echo "WARNING: the card does not slow down when told to. Its own protection stays, and so does the temperature guard's limit"
step "gart" M gart mc;                                    want 'ack17=0x[0-9a-f]*[13579bdf] ctx0=0x[0-9a-f]*[13579bdf]$' "the GART did not come up"; cool
step "mes" M mes;                                         want 'CP_MES_CNTL=0xc000000$' "the MES did not start"; cool
step "kiq (SET_RESOURCES + ring test)" M kiqres mc;       want 'scratch0=0xdeadbeef' "the KIQ test failed"; cool
step "MES scheduler (MAP_QUEUES, SET_HW_RESOURCES)" M schedkiq mc
want '^mes SET_HW_RESOURCES: .* OK$' "the MES scheduler failed"; want '^mes QUERY_SCHED_STATUS: .* OK$' "the MES scheduler does not answer"; cool
step "compute queue (ADD_QUEUE + WRITE_DATA), then hand it to the kext" M cs mc ADOPT
want 'testbuf=0xfeedf00d' "the compute queue failed"; want '^adopt queue -> kr 0x0$' "the kext did not take the compute queue"; cool
step "gfx queue (clear-state, ADD_QUEUE gfx, ring test), then hand it to the kext" M gfxq mc
want 'testbuf=0x6f7a6f7a' "the gfx queue failed"; want '^adopt gfx queue -> kr 0x0$' "the kext did not take the gfx queue"; cool

step "power saving: both SDMA engines started, with nothing to do" sh "$PHX_ROOT/sdma_idle.sh"; [ $rc = 0 ] || fail "sdma_idle.sh"
step "power saving: clock gating" sh "$PHX_ROOT/gfx_cg.sh" on; [ $rc = 0 ] || fail "gfx_cg.sh"
step "brake off" P brake off; [ $rc = 0 ] || [ $brake != 0 ] || fail "$out"   # a slow card would look calm without any power saving
step "does the card calm down?" P idle; [ $rc = 0 ] || fail "$out"
step "temperature guard" P guard; [ $rc = 0 ] || fail "$out"

# audit fix: say "up" only when no shutdown is left pending (one that is would end the session 3 minutes after every boot)
/usr/bin/killall shutdown 2>/dev/null
for _ in $(seq 1 25); do pgrep -x shutdown >/dev/null 2>&1 || break; sleep 0.2; done   # its TERM handler unlinks /etc/nologin first
if pgrep -x shutdown >/dev/null 2>&1; then fail "the timer cannot be cancelled"; fi
echo "navi31 up: compute + gfx queues ready, power saving and temperature guard on"
