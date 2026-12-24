#!/bin/bash
# SPDX-License-Identifier: MIT
# bringup_test.sh: the start-up of the card. The real navi31_up.sh, bringup_navi31.sh, sdma_idle.sh and gfx_cg.sh with the
# real phxctl, on the simulated card of fakecard/. NO hardware, and nothing in here can switch the machine off.
#   1. a good start: what the card gets, in which order, and what is left behind
#   2. refusals: a card that is not cold, or anything missing: exit 3, and the card got nothing
#   3. every single thing a good start sends to the card fails once: the start-up stops right there, exit 1, and the timer
#      that switches the PC off stays armed
#   4. everything is taken, but the card's answer is wrong, or it gets hot: the same
#   5. mutations of the four scripts, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/bringup_test.sh      (on Linux: SUITE=bringup_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); TOOLS=$REPO/tools/phxctl
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/bringup.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
. "$HERE/fakecard/fakecard.sh"
fc_build "$T"; ok fakecard_builds '[ $? = 0 ]'

# Every check t_<name> runs in a subshell and a world of its own; an export of a knob stays in there.
# what the start-up sent to the card, without the temperature readings (a marker, an HDP flush, the message)
card() { grep -vE '^(kext:|shutdown|killall|smu 0x12 0x5$|vramw 0x9000[0-9a-f]{3} 0xffffffff$|wreg 0xe17 0x0$)|#guard$' "$FAKE/log"; }
slow() { local i; for i in $(seq 1 60); do grep -q "^smu 0x1a 0x1f5 #guard$" "$FAKE/log" && return 0; sleep 0.05; done; return 1; }   # the guard has the brake on
last() { echo "$OUT" | tail -1; }
need() { eval "$2" || { echo "    $1"; return 1; }; }
running() { "$T/phxctl" guard status | grep -q "^guard: running"; }

# --- 1. a good start
UP='navi31 up: compute + gfx queues ready, power saving and temperature guard on'
up() { fc navi31_up.sh; [ $RC = 0 ] && [ "$(last)" = "$UP" ] && [ ! -e "$FAKE/timer" ] && [ ! -e "$FAKE/off" ] && running; }
t_good() {
  fc_world; local r=0; up || { echo "    not up: $(last)"; return 1; }
  need "the timer is armed before anything is sent" '[ "$(head -1 "$FAKE/log")" = "shutdown -h +3" ]' || r=1
  need "the timer is cancelled once, after everything" '[ "$(grep -c "^killall" "$FAKE/log")" = 1 ] && [ "$(grep -n "^killall" "$FAKE/log" | cut -d: -f1)" -gt "$(grep -nxF "$(card | tail -1)" "$FAKE/log" | tail -1 | cut -d: -f1)" ]' || r=1
  # KDB, the KDB again in place of the SPL table, SYS_DRV, SOS, as psp_v13_0.c; each on a cleared buffer
  need "bootloader" '[ "$(awk "\$1 == \"stage\" {z = d; d = \$3} \$2 == \"0x16063\" {printf \"%s:%s:%s \", z, d, \$3}" "$FAKE/log")" = \
    "0x0:0x3f510:0x80000 0x0:0x3f510:0x10000000 0x0:0x100:0x10000 0x0:0x26890:0x20000 " ]' || r=1
  need "PSP commands" '[ "$(awk "\$1 == \"loadfw\" {printf \"%s \", \$2} \$1 == \"raw\" || \$1 == \"ring\" || \$1 == \"autoload\" {printf \"%s:%s \", \$1, \$2}" "$FAKE/log")" = \
    "ring:create raw:0x20 18 raw:0x5 71 72 87 88 89 90 91 92 93 94 95 96 97 33 34 81 82 68 69 20 21 26 48 25 7 8 autoload: " ]' || r=1
  need "power controller, in the order of Linux" '[ "$(card | awk "\$1 == \"smu\" {printf \"%s:%s \", \$2, \$3}")" = \
    "0x3:0x0 0x2:0x0 0xe:0x80 0xf:0x9000000 0x10:0x80 0x11:0x9100000 0x12:0x1 0x36:0x0 0x6:0x0 0xd:0x0 0xc:0x0 0xc:0x0 0x1a:0x1f5 0xc:0x0 0x1a:0xffff " ]' || r=1
  need "the brake is on before anything runs, and off once the power saving is on" '[ "$(card | awk "\$1 \" \" \$2 == \"smu 0x1a\" {printf \"%s \", \$3} \$1 == \"mesboot\" && !m++ || \$2 == \"0xec49\" {printf \"%s \", \$2}")" = "0x1f5 gart 0xec49 0xffff " ]' || r=1
  need "queues, and a look at the temperature after each step" '[ "$(sed "1,/^wreg 0xa803 0x1000000$/d; /^vramw 0xa1e2000 /,\$d" "$FAKE/log" | awk "/^mesboot/ {printf \"%s, \", \$0} /^smu 0x12 0x5$/ {printf \"T, \"}")" = \
    "T, T, T, mesboot gart mc, T, mesboot mes, T, mesboot kiqres mc, T, mesboot schedkiq mc, T, mesboot cs mc ADOPT, T, mesboot gfxq mc, T, " ]' || r=1
  need "then the power saving" '[ "$(sed "1,/^mesboot gfxq/d" "$FAKE/log" | awk "\$2 == \"0xf89a\" || \$2 == \"0xf8ba\" || \$2 == \"0xec49\" {printf \"%s \", \$2}")" = "0xf89a 0xf8ba 0xec49 " ]' || r=1
  need "the guard has the limit of an evening" 'grep -q "on, limit 105 C" "$FAKE/guard.log"' || r=1
  need "the log of the firmware" '[ "$(grep -c "^loadfw" "$W/root/fwaddr.log")" = 27 ] && grep -q "^TMR: the PSP asks for 0x1300000 bytes" "$W/root/fwaddr.log"' || r=1
  return $r; }
# the same boot, once more: the card runs now
t_twice() { fc_world; up || return 1; card > "$W/a"; fc navi31_up.sh; [ $RC = 3 ] && last | grep -q "^refused: warm card" && card | cmp -s - "$W/a" && running && ! grep -q "^shutdown.*now" "$FAKE/log"; }
t_by_hand() { fc_world; fc bringup_navi31.sh; [ $RC = 0 ] && [ "$(last)" = "gfx up: the card runs at full power, the timer is armed" ] && [ -e "$FAKE/timer" ] && ! grep -q "^killall" "$FAKE/log"; }
t_zero_file_repaired() { fc_world; echo short > "$W/root/fw/navi31/zero-1m.bin"; up && [ "$(wc -c < "$W/root/fw/navi31/zero-1m.bin" | tr -d ' ')" = 1048576 ]; }
t_tmr_bigger() { fc_world; export SIM_TMR=0x1400000; up && grep -q "^raw 0x5 0xfc000000 0x85 0x1400000 0x2 0xfc000000 0x5$" "$FAKE/log"; }
t_tmr_unknown() { fc_world; export SIM_TMR=0; up && grep -q "^raw 0x5 0xfc000000 0x85 0x1300000 0x2 0xfc000000 0x5$" "$FAKE/log"; }
t_other_features() { fc_world; export SIM_FEATURES="0x0 0x71000002"; up; }
t_limits_odd() { fc_world; export SIM_SHUTDOWN=0; up && echo "$OUT" | grep -q "^WARNING: the heat limits"; }
t_cg_readback() { fc_world; export SIM_REG_STUCK=0xec48; up && echo "$OUT" | grep -q "WARNING: clock gating does not read back"; }
# the md5 sums in the script are the ones of tools/firmware/fw.lock
t_sums() {
  local s=${FC_SCRIPTS:-$TOOLS}/bringup_navi31.sh; [ "$(sed -nE '/^[0-9a-f]{32} /p' "$s" | grep -c .)" = 10 ] &&
  [ "$(sed -nE 's/^([0-9a-f]{32}) (.*)$/\2 \1/p' "$s" | sort)" = "$(awk 'NF == 3 && $1 !~ /^#/ {print $1, $2}' "$REPO/tools/firmware/fw.lock" | grep -E "^($(sed -nE 's/^[0-9a-f]{32} (.*)\.bin$/\1/p' "$s" | tr '\n' '|')-)\.bin " | sort)" ]; }
# what the scripts wait for is what the real mesboot prints
t_mesboot_lines() {
  local l; while IFS= read -r l; do grep -qF -- "$l" "$TOOLS/mesboot.c" || { echo "    mesboot.c has no longer: $l"; return 1; }; done <<'EOS'
printf("gart: ack17=0x%x ctx0=0x%x\n",
printf("mes: CP_MES_CNTL=0x%x\n",
scratch0=0x%08x (want deadbeef) rptr_report=
printf("mes %s: fence=%u (want %llu) status=%u -> %s\n", what, f, (unsigned long long)sch_seq, st, (f == sch_seq && st) ? "OK" : "TIMEOUT");
api_status), "SET_HW_RESOURCES");
api_status), "QUERY_SCHED_STATUS");
testbuf=0x%08x (want feedf00d)
printf("adopt queue -> kr 0x%x\n", kr);
testbuf=0x%08x (want 6f7a6f7a)
printf("adopt gfx queue -> kr 0x%x\n", kr);
setenv("ADOPT_GFX", "1", 1);
EOS
  fc_world; up || return 1
  "$T/mesboot.real" gart mc | grep -Eq '^gart: ack17=0x[0-9a-f]+ ctx0=0x[0-9a-f]+$' && "$T/mesboot.real" mes | grep -Eq '^mes: CP_MES_CNTL=0x[0-9a-f]+$'; }

# --- 2. refusals
refused() {   # refused <its reason, ERE> [<ERE of what may be in the log>]
  fc navi31_up.sh
  [ $RC = 3 ] && last | grep -Eq "^refused: .*$1.*: nothing was written to the card$" && ! grep -Evq "${2:-^$}" "$FAKE/log" && ! running; }
t_no_root() { fc_world; export SIM_UID=501; refused "run this as root"; }
t_tripped() { fc_world; echo "2026-12-24 12:00:00, the card is at or above 105 C. Last reading: hotspot 106 C" > "$FAKE/guard.tripped"; refused "switched this PC off: 2026-12-24 12:00:00, the card is at or above 105 C"; }
t_no_sdma_idle() { fc_world; rm "$W/root/sdma_idle.sh"; refused "missing .*/sdma_idle.sh"; }
t_no_gfx_cg() { fc_world; rm "$W/root/gfx_cg.sh"; refused "missing .*/gfx_cg.sh"; }
t_no_mesboot() { fc_world; rm "$W/sbin/mesboot"; refused "missing .*/mesboot"; }
t_no_phxctl() { fc_world; rm "$W/sbin/phxctl"; refused "missing .*/phxctl"; }
t_no_bringup() { fc_world; rm "$W/root/phxctl/bringup_navi31.sh"; refused "missing .*/bringup_navi31.sh"; }
t_no_firmware() { fc_world; rm "$W/root/fw/navi31/gc_11_0_0_imu.bin"; refused "missing .*/gc_11_0_0_imu.bin"; }
t_other_firmware() { fc_world; local f=$W/root/fw/navi31/sdma_6_0_0.bin; rm "$f"; { cat "$T/fw.bin"; echo; } > "$f"; refused "sdma_6_0_0.bin is not the file this script was written for"; }
t_zero_file() { fc_world; mkdir "$W/root/fw/navi31/zero-1m.bin"; refused "cannot write .*/zero-1m.bin"; }
t_warm() { fc_world; export SIM_SOS=0x0816741e; refused "warm card .its secure OS already runs, C2PMSG_81=0x0816741e.; shut the PC down"; }
t_gone() { fc_world; export SIM_SOS=0xffffffff; refused "the card does not answer"; }
t_unreadable() { fc_world; export SIM_READ_ERROR=1; refused "the card does not answer"; }
t_no_kext() { fc_world; export SIM_NO_KEXT=1; refused "the card does not answer .*service not found"; }
t_bl_busy() { fc_world; export SIM_BL=0; refused "bootloader does not wait for us"; }
t_bl_error() { fc_world; export SIM_BL=0x80000001; refused "bootloader does not wait for us"; }
t_planned() { fc_world; : > "$FAKE/timer"; refused "a shutdown is already planned" && [ -e "$FAKE/timer" ]; }   # and it is still planned
t_no_timer() { fc_world; export SIM_NO_SHUTDOWN=1; refused "the timer did not start" "^(shutdown -h [+]3|killall shutdown)$"; }
t_big_picture() { fc_world; export SIM_BIG_PICTURE=1; refused "boot picture is too large" "^(shutdown -h [+]3|killall shutdown)$" && [ ! -e "$FAKE/timer" ]; }

# --- 3. and 4. it stops
stopped() {   # stopped <its reason, ERE>: said so, the timer runs, and once the power controller works, the guard too, which keeps the card slow
  fc navi31_up.sh
  [ $RC = 1 ] && last | grep -Eq "^navi31 NOT up: .*$1.*The PC switches itself off within 3 minutes" && [ -e "$FAKE/timer" ] && ! grep -q "^killall" "$FAKE/log" || return 1
  ! grep -q "^smu 0x6 " "$FAKE/log" || [ -e "$FAKE/off" ] || { running && { [ -n "${SIM_FAIL:-}" ] || slow; }; }; }
no() { ! grep -Eq "$1" "$FAKE/log"; }   # and this did not happen any more
t_step() {   # t_step <log line>: this one fails; what was sent is what a good start sends, and ends there
  local n; fc_world; export SIM_FAIL="$1\$"; stopped . || { echo "    $1: exit $RC, $(last | cut -c1-160)"; return 1; }
  card | sed '$ {/^wreg 0xa980 0x1$/d;}' > "$W/c"   # gfx_cg.sh always ends the RLC's safe mode again
  n=$(wc -l < "$W/c"); head -n $((n)) "$T/good" | cmp -s - "$W/c" || { echo "    $1: sent something else"; return 1; }
  # a register write that failed is not in the log, and the kext writes the index (0xe) once more before the data (0xf)
  n=$(($(grep -nxF -- "$1" "$T/good" | head -1 | cut -d: -f1) - n)); [ $n -ge 0 ] && [ $n -le 2 ] || { echo "    $1: ended $n lines before it"; return 1; }; }
t_unwatchable() { fc_world; export SIM_FAIL="smu 0x12 0x5"; fc navi31_up.sh; [ $RC = 1 ] && last | grep -q "cannot be read" && [ -e "$FAKE/timer" ] && no "^(killall|mesboot)"; }   # and so no guard
t_smu_failed() { fc_world; export SIM_SMU_NO="smu 0x36"; stopped "SMU message 0x36 failed" && no "^smu 0x6 "; }
t_bl_dies() { fc_world; export SIM_BL_ERROR=0x80000; stopped "the PSP bootloader did not take the step before SPL" && no "^wreg 0x16063 0x10000000"; }
t_no_sos() { fc_world; export SIM_NO_SOS=1; stopped "the sOS did not start" && no "^(ring|loadfw)"; }
t_tmr_too_big() { fc_world; export SIM_TMR=0x1500000; stopped "the TMR does not fit" && no "^(loadfw|raw 0x5)"; }
t_no_throttlers() { fc_world; export SIM_FEATURES="0x0003ebb8 0x70ffffff"; stopped "heat protection or fan control is not on" && no "^mesboot"; }
t_no_vr0hot() { fc_world; export SIM_FEATURES="0x0003ebb8 0x61ffffff"; stopped "heat protection or fan control is not on" && no "^mesboot"; }
t_no_fw_ctf() { fc_world; export SIM_FEATURES="0x0003ebb8 0x51ffffff"; stopped "heat protection or fan control is not on" && no "^mesboot"; }
t_no_fan_control() { fc_world; export SIM_FEATURES="0x0003ebb8 0x31ffffff"; stopped "heat protection or fan control is not on" && no "^mesboot"; }
t_no_bootload() { fc_world; export SIM_BOOTLOAD=0x4000001f; stopped "the RLC autoload did not complete" && no "^wreg 0xa900"; }
mes() { fc_world; export SIM_MES="$1"; stopped "$2" && no "^mesboot $3"; }   # mes <sed command> <reason> <the next step>
t_gart_ack() { mes 's/ack17=0x1 /ack17=0x0 /' "the GART did not come up" mes; }
t_gart_ctx() { mes 's/ctx0=0x1fffe01/ctx0=0x1fffe00/' "the GART did not come up" mes; }
t_mes_halted() { mes 's/=0xc000000$/=0x40000000/' "the MES did not start" kiqres; }
t_kiq() { mes 's/scratch0=0xdeadbeef/scratch0=0x00000000/' "the KIQ test failed" schedkiq; }
t_sched_hw() { mes '/SET_HW/s/OK/TIMEOUT/' "the MES scheduler failed" cs; }
t_sched_query() { mes '/QUERY/s/OK/TIMEOUT/' "the MES scheduler does not answer" cs; }
t_cs() { mes 's/testbuf=0xfeedf00d/testbuf=0x00000000/' "the compute queue failed" gfxq; }
t_cs_adopt() { mes 's/adopt queue -> kr 0x0/adopt queue -> kr 0xe00002c2/' "the kext did not take the compute queue" gfxq; }
t_gfx() { mes 's/testbuf=0x6f7a6f7a/testbuf=0x00000000/' "the gfx queue failed" none && no "^wreg 0xec49"; }
t_gfx_adopt() { mes 's/adopt gfx queue -> kr 0x0/adopt gfx queue -> kr 0xe00002c2/' "the kext did not take the gfx queue" none && no "^wreg 0xec49"; }
t_hot() { fc_world; export SIM_TEMPS="45 45 95"; stopped "TOO HOT: hotspot 95 C" && no "^mesboot kiqres"; }
t_hot_memory() { fc_world; export SIM_MEM=95; stopped "TOO HOT: .* memory 95 C" && no "^mesboot"; }
t_hot_at_last() { fc_world; export SIM_TEMPS="45 45 45 45 45 45 45 45 96"; stopped "TOO HOT"; }
t_hot_goes_off() { t_hot || return 1; local i; for i in $(seq 1 100); do [ -e "$FAKE/off" ] && break; sleep 0.1; done; grep -q "^shutdown -h now" "$FAKE/log"; }   # it does not wait for the timer
t_no_brake() { fc_world; export SIM_NO_BRAKE=1; up && echo "$OUT" | grep -q "^WARNING: the card does not slow down when told to"; }
t_brake_refused() { fc_world; export SIM_SMU_NO="smu 0x1a"; up && echo "$OUT" | grep -q "^WARNING: the card does not slow down when told to"; }
t_brake_silent() { fc_world; export SIM_FAIL="smu 0x1a 0x1f5"; up && echo "$OUT" | grep -q "^WARNING: the card does not slow down when told to"; }
t_brake_stuck() { fc_world; export SIM_SMU_NO="smu 0x1a 0xffff"; stopped "phxctl brake: the power controller did not answer OK" && no "^killall" && ! grep -q "calm down" <<< "$OUT"; }
t_sdma_fails() { fc_world; export SIM_FAIL='wreg 0xf8ba 0x8084000$'; stopped "sdma_idle.sh" && no "^wreg 0xa980"; }
t_cg_fails() { fc_world; export SIM_FAIL='wreg 0x18bc 0x400002$'; stopped "gfx_cg.sh"; }
t_still_full_power() { fc_world; export SIM_WATTS=250; stopped "NOT idle, the card still draws full power" && no "^killall"; }
t_cg_stuck() { fc_world; export SIM_REG_STUCK=0xec49; stopped "NOT idle"; }
t_no_guard() { fc_world; mkdir "$FAKE/guard.lock"; fc navi31_up.sh; [ $RC = 1 ] && last | grep -q "^navi31 NOT up: guard: NOT running" && [ -e "$FAKE/timer" ] && no "^killall"; }
t_timer_stuck() { fc_world; export SIM_TIMER_STUCK=1; fc navi31_up.sh; [ $RC = 1 ] && last | grep -q "^navi31 NOT up: the timer cannot be cancelled" && [ -e "$FAKE/timer" ] && running; }
t_timer_lost() { fc_world; export SIM_TIMER_LOST=1 SIM_MES='s/ack17=0x1 /ack17=0x0 /'; stopped "the GART did not come up" && [ "$(grep -c "^shutdown -h +3" "$FAKE/log")" = 2 ]; }

one() { local r; "$@"; r=$?; [ -z "${W:-}" ] || { fc_end; rm -rf "$W"; }; return $r; }   # one check, and nothing of it left behind
NAMES=
start() {   # start <name> <command...>: up to five at a time
  local n=$1; shift; NAMES="$NAMES $n"
  ( one "$@" > "$T/out.$n" 2>&1; echo $? > "$T/rc.$n" ) &
  room 5; }
finish() {
  local n; wait
  for n in $NAMES; do ok "$n" '[ "$(cat "$T/rc.$n" 2>/dev/null)" = 0 ]'; [ "$(cat "$T/rc.$n")" = 0 ] || sed 's/^/    /' "$T/out.$n"; done; NAMES=; }
ALL=$(sed -nE 's/^t_([a-z0-9_]+)\(\).*/\1/p' "$0" | grep -vx step)
for n in $ALL; do start "$n" "t_$n"; done; finish

# every single step: all different lines of a good start
fc_world; up; ok good_start_recorded '[ $? = 0 ]'; card > "$T/good"; fc_end; rm -rf "$W"
awk '$1 != "smn" && $0 != "smu 0x1a 0x1f5" && !seen[$0]++' "$T/good" > "$T/steps"   # the brake may fail: t_brake_*
ok steps_found '[ "$(wc -l < "$T/steps")" -gt 130 ]'
i=0; while IFS= read -r l; do i=$((i + 1)); start "step_$(echo "$l" | tr -c 'a-z0-9\n' _)" t_step "$l"; done < "$T/steps"; finish

# --- 5. mutations
MUTS=
mut() {   # mut <name> <script> <checks, one of them must fail> <text found exactly once> <replacement>
  local d=$T/mut.$1 f; mkdir -p "$d"; MUTS="$MUTS $1"
  for f in navi31_up.sh bringup_navi31.sh sdma_idle.sh gfx_cg.sh uclk.sh; do cp "$TOOLS/$f" "$d/"; done
  python3 -I - "$d/$2" "$4" "$5" <<'PY' || { echo BAD > "$d.rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( export FC_SCRIPTS=$d; r=MISSED; for c in $3; do case "$c" in step:*) set -- t_step "$(echo "${c#step:}" | tr , ' ')";; *) set -- "t_$c";; esac
      [ "$(type -t "$1")" = function ] || { r="BAD (there is no $1)"; break; }
      ( one "$@" ) > /dev/null 2>&1 || { r="CAUGHT ($c)"; break; }; done; echo "$r" > "$d.rc" ) &
  room 5; }
U=navi31_up.sh; B=bringup_navi31.sh
mut root_ignored $U no_root '[ "$(id -u)" = 0 ] || no "run this as root (sudo)"' ':'
mut trip_ignored $U tripped 'if [ -e "$TRIPPED" ]; then no' 'if false; then no'
mut missing_ignored $U no_sdma_idle '[ -e "$f" ] || no "missing $f"' ':'
mut refusal_is_failure $U warm 'if [ $rc = 3 ]; then echo "$out" | tail -4; exit 3; fi' ''
mut reason_lost $U no_sos '[ $rc = 0 ] || fail "$(echo "$out" | sed' 'true || fail "$(echo "$out" | sed'
mut warning_hidden $U limits_odd "echo \"\$out\" | grep '^WARNING'; " ''
mut gart_ack $U gart_ack 'ack17=0x[0-9a-f]*[13579bdf] ' 'ack17=0x[0-9a-f]* '
mut gart_ctx $U gart_ctx 'ctx0=0x[0-9a-f]*[13579bdf]$' 'ctx0=0x[0-9a-f]*$'
mut mes_unchecked $U mes_halted 'CP_MES_CNTL=0xc000000$' 'CP_MES_CNTL='
mut kiq_unchecked $U kiq 'scratch0=0xdeadbeef' 'deadbeef'
mut sched_hw_unchecked $U sched_hw '^mes SET_HW_RESOURCES: .* OK$' '^mes SET_HW_RESOURCES: '
mut sched_query_unchecked $U sched_query '^mes QUERY_SCHED_STATUS: .* OK$' '^mes QUERY_SCHED_STATUS: '
mut cs_unchecked $U cs 'testbuf=0xfeedf00d' 'feedf00d'
mut cs_adopt_unchecked $U cs_adopt '^adopt queue -> kr 0x0$' '^adopt queue -> kr 0x'
mut gfx_unchecked $U gfx 'testbuf=0x6f7a6f7a' '6f7a6f7a'
mut gfx_adopt_unchecked $U gfx_adopt '^adopt gfx queue -> kr 0x0$' '^adopt gfx queue -> kr 0x'
mut heat_ignored $U hot '*"TOO HOT"*) fail "$t";;' '*"TOO HOT"*) ;;'
mut unreadable_ignored $U unwatchable '*) fail "the card' '*) : "the card'
mut heat_100 $U hot 'P temps 95' 'P temps 100'
mut no_look_after_gart $U good '"the GART did not come up"; cool' '"the GART did not come up"'
mut no_look_after_start $U good 'the start-up ended without a result"; cool' 'the start-up ended without a result"'
mut no_look_after_gfx $U good '"the kext did not take the gfx queue"; cool' '"the kext did not take the gfx queue"'
mut sdma_rc_ignored $U sdma_fails '[ $rc = 0 ] || fail "sdma_idle.sh"' ':'
mut cg_rc_ignored $U cg_fails '[ $rc = 0 ] || fail "gfx_cg.sh"' ':'
mut no_sdma $U good 'step "power saving: both SDMA engines started, with nothing to do" sh "$PHX_ROOT/sdma_idle.sh"; [ $rc = 0 ] || fail "sdma_idle.sh"' ''
mut no_cg $U good 'step "power saving: clock gating" sh "$PHX_ROOT/gfx_cg.sh" on; [ $rc = 0 ] || fail "gfx_cg.sh"' ''
mut full_power_ignored $U still_full_power 'P idle; [ $rc = 0 ] || fail "$out"' 'P idle'
mut guard_ignored $U no_guard 'P guard; [ $rc = 0 ] || fail "$out"' 'P guard'
mut no_guard $U good 'step "temperature guard" P guard; [ $rc = 0 ] || fail "$out"' ''
mut timer_kept $U good '/usr/bin/killall shutdown 2>/dev/null' ':'
mut timer_unchecked $U timer_stuck 'if pgrep -x shutdown >/dev/null 2>&1; then fail' 'if false; then fail'
mut failure_unwatched $U hot '  P guard 95 slow 2>&1 | tail -1 ' '  : '
mut failure_fast $U gart_ack 'P guard 95 slow' 'P guard 95'
mut no_brake $U good 'P brake; brake=$rc' 'P temps; brake=$rc'
mut brake_warning_hidden $U no_brake 'echo "WARNING: the card does not slow down' 'true "the card does not slow down'
mut brake_left_on $U cg_stuck 'step "brake off" P brake off;' 'rc=0;'
mut brake_off_unchecked $U brake_stuck '[ $brake != 0 ] || fail "$out"' 'true'
mut brake_off_needed $U brake_refused '[ $brake != 0 ] || fail "$out"' 'fail "$out"'
mut failure_watched_late $U hot_goes_off 'P guard 95' 'P guard'
mut failure_cancels $U hot 'fail(){ echo "FAILED: $1"' 'fail(){ echo "FAILED: $1"; /usr/bin/killall shutdown'
mut lost_timer_ignored $U timer_lost '  pgrep -x shutdown >/dev/null 2>&1 || ( /sbin/shutdown -h +3' '  true || ( /sbin/shutdown -h +3'
mut failure_exit_0 $U hot 'not with a restart"; exit 1; }' 'not with a restart"; exit 0; }'
mut firmware_unchecked $B other_firmware '[ "$(md5of "$FW/$f")" = "$sum" ] || no' 'true || no'
mut firmware_missing $B no_firmware '[ -f "$FW/$f" ] || no "missing $FW/$f"' ':'
mut firmware_sum $B sums 'e03d47119f712a80619a656766d9c8d8' 'e03d47119f712a80619a656766d9c8d9'
mut zero_not_made $B good ' || head -c 1048576 /dev/zero > "$ZERO" || no "cannot write $ZERO"' ''
mut zero_unchecked $B zero_file ' || no "cannot write $ZERO"' ''
mut zero_half $B zero_file_repaired '[ -n "$(find "$ZERO" -size 1048576c 2>/dev/null)" ]' '[ -f "$ZERO" ]'
mut warm_ok $B "warm twice" '  0x00000000) ;;' '  0x[0-9a-e]*) ;;'
mut dead_is_warm $B "gone unreadable" "  ''|0xffffffff) no" '  xx) no'
mut bl_unchecked $B "bl_busy" 'bl_wait || no "the card' 'true || no "the card'
mut bl_error_ok $B "bl_error" '[ "$v" = 0x80000000 ] && return 0' '[ $((v >> 31)) = 1 ] && return 0'
mut bl_step_unchecked $B bl_dies 'bl_wait || die "the PSP bootloader' 'true || die "the PSP bootloader'
mut planned_ignored $B planned 'pgrep -x shutdown >/dev/null 2>&1 && no' 'false && no'
mut timer_restarts $B good '/sbin/shutdown -h +3' '/sbin/shutdown -r +3'
mut timer_longer $B good '/sbin/shutdown -h +3' '/sbin/shutdown -h +30'
mut big_picture_goes_on $B big_picture 'if ! out=$(P stage "$ZERO" 0 4 0 2>&1); then' 'if false; then'
mut big_picture_timer_runs $B big_picture '*0xe00002e2*) $SUDO /usr/bin/killall shutdown 2>/dev/null;' '*0xe00002e2*)'
mut timer_assumed $B no_timer 'if ! { timer && sleep 1 && timer; }; then' 'if false; then'
mut spl_table $B good 'bl_load SPL     259344   5888' 'bl_load SPL     265232    672'
mut spl_left_out $B good 'bl_load SPL     259344   5888 0x10000000
' ''
mut not_cleared $B good '  Q stage "$ZERO" 0 1048576 0
' ''
mut sos_unchecked $B no_sos '[ "$SOS" = up ] || die' 'true || die'
mut psp_no_answer $B step:raw,0x20,0x8f00000,0x80,0x900,0x0,0x0,0x0 '*"status 0xffffffff"*) return 1;;' '*"status 0xffffffff"*) return 0;;'
mut psp_error $B step:ring,create 'return 0;; esac; return 1; }' 'return 0;; esac; return 0; }'
mut quiet_failure $B "step:wreg,0xa900,0x0 step:stage,0xf00000,0x3ec10" 'out=$(P "$@" 2>&1) || die' 'out=$(P "$@" 2>&1) || true || die'
mut autoload_unchecked $B step:autoload 'psp_ok "$out" || psp_die AUTOLOAD_RLC "$out"' ':'
mut tmr_unchecked $B tmr_too_big 'toc_tmr || die "the TMR does not fit"' 'toc_tmr'
mut tmr_ignored $B tmr_bigger '    TMR_SIZE=$(printf' '    : $(printf'
mut smu_unchecked $B "smu_failed step:smu,0x36,0x0" 'grep -q "(OK)" || die "SMU message $1 failed"' 'grep -q "(OK)"'
mut limits_unread $B step:smu,0x12,0x1 'out=$(P limits 2>&1) || die' 'out=$(P limits 2>&1) || true || die'
mut limits_silent $B limits_odd 'case "$out" in *"NOT AS EXPECTED"*)' 'case "$out" in xx)'
mut features_unchecked $B no_fw_ctf '[ $(( low & 0x71000000 )) -eq $((0x71000000)) ] || die' 'true || die'
mut throttlers_unchecked $B no_throttlers '(( low & 0x71000000 )) -eq $((0x71000000))' '(( low & 0x70000000 )) -eq $((0x70000000))'
mut vr0hot_unchecked $B no_vr0hot '(( low & 0x71000000 )) -eq $((0x71000000))' '(( low & 0x61000000 )) -eq $((0x61000000))'
mut fw_ctf_unchecked $B no_fw_ctf '(( low & 0x71000000 )) -eq $((0x71000000))' '(( low & 0x51000000 )) -eq $((0x51000000))'
mut fan_control_unchecked $B no_fan_control '(( low & 0x71000000 )) -eq $((0x71000000))' '(( low & 0x31000000 )) -eq $((0x31000000))'
mut any_feature_will_do $B no_fw_ctf '(( low & 0x71000000 )) -eq $((0x71000000))' '(( low & 0x71000000 )) -ne 0'
mut features_high_word $B other_features 'S 0x0D 0; S 0x0C 0 ' 'S 0x0C 0; S 0x0D 0 '
mut bootload_unchecked $B no_bootload '[ $ok = 1 ] || die' 'true || die'
mut bootload_any $B no_bootload '0x"[89a-f]???????)' '0x"????????)'
mut sdma_write_ignored sdma_idle.sh step:wreg,0xf8ba,0x8084000 '|| { echo "sdma_idle.sh: register $1 not written"; exit 1; }' '|| :'
mut sdma_vram_ignored sdma_idle.sh step:vramw,0xa1e2000,0x0 '|| { echo "sdma_idle.sh: VRAM at $1 not written"; exit 1; }' '|| :'
mut sdma_one_engine sdma_idle.sh good 'for N in 0 1; do' 'for N in 0; do'
mut cg_write_ignored gfx_cg.sh step:wreg,0x21c2,0x900100 'w() { "$P" wreg "$1" "$2" >/dev/null; }' 'w() { "$P" wreg "$1" "$2" >/dev/null || :; }'
mut cg_not_read_back gfx_cg.sh cg_readback '= "0x000600c1 0x0000363f" ] ||' '= "0x000600c1 0x0000363f" ] || true ||'
wait
for n in $MUTS; do r=$(cat "$T/mut.$n.rc" 2>/dev/null); case "$r" in CAUGHT*) PASSN=$((PASSN + 1)); echo "PASS  mut_$n $r";; *) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n ${r:-no result}";; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
