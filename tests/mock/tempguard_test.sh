#!/bin/bash
# SPDX-License-Identifier: MIT
# tempguard_test.sh: `phxctl temps | idle | limits | guard`, the watch over the card's heat. NO hardware, and nothing in here
# can switch a PC off (fakecard/fakecard.sh builds phxctl with recorders in place of shutdown and halt).
#   1. tempguard_test.c: the rules themselves (tools/phxctl/gputemp.h), whole evenings of readings without the time they
#      take, and the brake on cards with good and bad coolers
#   2. the real phxctl on the simulated card, through the kext's real message code: too hot, silent, old tables, a fan that
#      stands still, the brake; the guard as the process of its own that it is
#   3. mutations, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/tempguard_test.sh      (on Linux: SUITE=tempguard_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); CTL=$REPO/tools/phxctl
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/tempguard.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
. "$HERE/fakecard/fakecard.sh"

unit() {   # unit <tools/phxctl> <work dir> <compiler flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local src=$1 d=$2; shift 2; mkdir -p "$d"
  xcrun clang -O1 -D_GNU_SOURCE -D_DARWIN_C_SOURCE "$@" -I"$src" -o "$d/unit" "$HERE/tempguard_test.c" -lm 2> "$d/cc.log" || return 2
  "$d/unit" > "$d/unit.out" 2>&1; }

# --- 2. on the simulated card; $T/phxctl is the build under test
started() {   # a new world with a card on which the secure OS and the power controller run and know the table address
  fc_world; local c
  for c in "wreg 0x16064 0x80080" "wreg 0x16063 0x20000" "psp create 0x3000000" "loadfw $T/fw.bin 0 4096 18 0" "smu 0xe 0x80" "smu 0xf 0x9000000" "smu 0x6 0"; do
    fc_ctl $c; [ $RC = 0 ] || { echo "FAIL  the simulated card did not start: $c: $OUT"; return 1; }; done; : > "$FAKE/log"; }
count() { grep -c "$1" "$FAKE/log"; }
readings() { count "^smu 0x12 0x5"; }
limits() { sed -nE 's/^smu 0x1a ([^ ]*).*/\1/p' "$FAKE/log" | tr '\n' ' ' | sed 's/ $//'; }   # the core clock limits the card got
until_() { local i; for i in $(seq 1 400); do eval "$1" && return 0; /bin/sleep 0.02; done; return 1; }   # 8 s at most
glog() { cat "$FAKE/guard.log" 2>/dev/null; }
alive() { case "$(ps -o stat= -p "$1" 2>/dev/null)" in ''|Z*) return 1;; esac; }   # a zombie is not (a container's init may not reap)
checks() {
  # a card that was not started: no question may go out, the power controller has no address for the answer
  fc_world; fc_ctl temps; ok cold_not_asked '[ $RC = 1 ] && echo "$OUT" | grep -q "refused by the kext" && [ $(count "^smu") = 0 ]'
  fc_ctl guard; ok cold_no_guard '[ $RC = 1 ] && echo "$OUT" | grep -q "NOT running" && [ $(count "^smu\|^shutdown") = 0 ]'
  fc_ctl guard status; ok cold_status '[ $RC = 1 ] && [ "$OUT" = "guard: not running" ]'

  started || { ok started false; return; }
  fc_ctl temps; ok temps '[ $RC = 0 ] && [ "$OUT" = "temps: hotspot 45 C, edge 37 C, memory 37 C, board 250 W, chip 230 W, fan 0 % (0 rpm), busy 100 %, core 2400 MHz" ]'
  ok marker_first '[ "$(head -3 "$FAKE/log" | tr "\n" "|")" = "vramw 0x9000050 0xffffffff|wreg 0xe17 0x0|smu 0x12 0x5|" ]'
  fc_ctl temps 46; ok temps_below '[ $RC = 0 ]'
  fc_ctl temps 45; ok temps_at '[ $RC = 3 ] && echo "$OUT" | grep -q "TOO HOT"'
  SIM_MEM=90 fc_ctl temps 90; ok temps_memory '[ $RC = 3 ]'
  SIM_TEMPS=- fc_ctl temps; ok temps_old_table '[ $RC = 1 ] && echo "$OUT" | grep -q "table is missing" && ! echo "$OUT" | grep -q "hotspot"'
  SIM_TEMPS=200 fc_ctl temps; ok temps_nonsense '[ $RC = 1 ] && ! echo "$OUT" | grep -q "hotspot"'
  SIM_SMU_NO="smu 0x12" fc_ctl temps; ok temps_answer_no '[ $RC = 1 ] && echo "$OUT" | grep -q "did not answer OK"'
  SIM_FAIL="smu 0x12" fc_ctl temps; ok temps_no_answer '[ $RC = 1 ] && echo "$OUT" | grep -q "phxctl temps: failed"'
  SIM_READ_ERROR=1 fc_ctl temps; ok temps_no_flush '[ $RC = 1 ]'
  started; SIM_TEMPS="- 0 52" fc_ctl temps; ok temps_third_try '[ $RC = 0 ] && echo "$OUT" | grep -q "hotspot 52 C"'
  started; SIM_TEMPS="- - - 52" fc_ctl temps; ok temps_no_fourth '[ $RC = 1 ]'

  fc_ctl limits; ok limits '[ $RC = 0 ] && [ "$OUT" = "limits: the card slows itself down at hotspot 110 C, memory 108 C; its firmware switches it off at 118 C, its hardware at 120 C, the driver should at 118 C; fan from 70 C, 290 W" ]'
  ok limits_asked_once '[ $(count "^smu 0x12 0x1") = 1 ] && grep -q "^vramw 0x9000340 0xffffffff" "$FAKE/log"'
  SIM_SHUTDOWN=0 fc_ctl limits; ok limits_unknown '[ $RC = 0 ] && echo "$OUT" | grep -q "NOT AS EXPECTED"'
  SIM_FAIL="smu 0x12" fc_ctl limits; ok limits_no_answer '[ $RC = 1 ] && ! echo "$OUT" | grep -q "slows"'

  # idle: full power until both SDMA engines run and clock gating is on
  fc_ctl idle 5; ok idle_not_yet '[ $RC = 1 ] && echo "$OUT" | grep -q "NOT idle.*board 250 W"'
  fc sdma_idle.sh; fc gfx_cg.sh on
  : > "$FAKE/log"; fc_ctl idle; ok idle_now '[ $RC = 0 ] && echo "$OUT" | grep -q "idle: ok: .*board 66 W" && [ $(readings) = 2 ]'
  SIM_TEMPS="60 95" fc_ctl idle; ok idle_too_hot '[ $RC = 3 ] && echo "$OUT" | grep -q "TOO HOT"'
  SIM_WATTS=150 fc_ctl idle; ok idle_watts_ok '[ $RC = 0 ]'
  SIM_WATTS=151 fc_ctl idle; ok idle_watts_too_many '[ $RC = 1 ]'
  SIM_FAIL="smu 0x12" fc_ctl idle; ok idle_no_answer '[ $RC = 1 ] && echo "$OUT" | grep -q "phxctl idle: failed"'

  # the brake by hand, as the start-up puts it on
  started; fc_ctl brake; ok brake_on '[ $RC = 0 ] && [ "$OUT" = "brake: ok: core clock 2400 -> 500 MHz, board 250 -> 107 W, hotspot 45 C" ] && [ "$(limits)" = "0x1f5" ]'
  fc_ctl brake; ok brake_twice '[ $RC = 0 ] && echo "$OUT" | grep -q "^brake: on, but the card was slow before: core clock 500 -> 500 MHz"'
  fc_ctl brake off; ok brake_off '[ $RC = 0 ] && [ "$OUT" = "brake: off" ] && [ "$(limits)" = "0x1f5 0x1f5 0xffff" ]'
  SIM_NO_BRAKE=1 fc_ctl brake; ok brake_no_effect '[ $RC = 1 ] && [ "$OUT" = "brake: NO EFFECT: core clock 2400 -> 2400 MHz, board 250 -> 250 W, hotspot 45 C" ] && [ $(readings) -gt 10 ]'
  SIM_SMU_NO="smu 0x1a" fc_ctl brake; ok brake_refused '[ $RC = 1 ] && echo "$OUT" | grep -q "phxctl brake: the power controller did not answer OK"'
  SIM_SMU_NO="smu 0x1a" fc_ctl brake off; ok brake_off_refused '[ $RC = 1 ] && echo "$OUT" | grep -q "did not answer OK"'
  started; SIM_FEATURES="0x0003ebb8 0x71fffffd" fc_ctl brake; ok brake_not_managed '[ $RC = 1 ] && echo "$OUT" | grep -q "does not manage the core clock" && [ -z "$(limits)" ]'
  SIM_SMU_NO="smu 0xc" fc_ctl brake; ok brake_no_features '[ $RC = 1 ] && echo "$OUT" | grep -q "did not answer OK" && [ -z "$(limits)" ]'
  started; SIM_FAIL="smu 0x12" fc_ctl brake; ok brake_blind '[ $RC = 1 ] && echo "$OUT" | grep -q "phxctl brake: failed" && [ -z "$(limits)" ]'

  # and by the guard: from the clock the card runs at, further down while it is warm, back when it is cool
  started; SIM_TEMPS="50 50 90 94 89 88 87 50" fc_ctl guard; until_ '[ "$(limits | tr " " "\n" | grep -c 0xffff)" = 2 ]'
  ok guard_brakes 'limits | grep -Eq "^0xffff 0x92f 0x89[0-9a-f] 0x8[0-9a-f]* .*0xffff$"'
  ok guard_brake_log 'glog | grep -q "brake: core clock at most 2350 MHz: hotspot 90 C" && glog | grep -Eq "brake off after [0-9]* s, the lowest limit was 2350 MHz: hotspot 50 C"'
  ok guard_brake_quiet '[ "$(glog | grep -c brake)" = 2 ] && ! grep -q "^shutdown" "$FAKE/log"'; fc_end
  started; SIM_TEMPS="50 50 100" fc_ctl guard; until_ '[ "$(limits | sed "s/.* //")" = 0x1f5 ]'; ok guard_brakes_to_the_end '[ "$(limits | sed "s/.* //")" = 0x1f5 ] && ! limits | grep -q "0x1f5 0x1f5"'
  ok guard_brake_steps '[ "$(glog | grep -c "brake: core clock at most")" -ge 6 ] && glog | tail -1 | grep -q "brake: core clock at most 500 MHz"'
  fc_ctl guard stop; ok guard_stays_slow 'glog | tail -1 | grep -q "told to stop; the core clock stays at 500 MHz at most" && ! limits | grep -q "0xffff$"'
  fc_ctl guard; until_ 'limits | grep -q "0xffff$"'; ok guard_after_a_slow_one 'limits | grep -q "0x1f5 0xffff$"'; fc_end
  started; SIM_MEM=100 fc_ctl guard; until_ '[ "$(limits | wc -w)" -ge 3 ]'; ok guard_brakes_for_memory '[ "$(limits | cut -d" " -f1)" = 0x92f ] && [ "$(limits | wc -w)" -ge 3 ]'; fc_end
  started; SIM_TEMPS="50 92" SIM_SMU_NO="smu 0x1a" fc_ctl guard; until_ '[ $(count "^smu 0x1a") -ge 4 ]'
  ok guard_brake_broken '[ "$(glog | grep -c "the brake does NOT work")" = 1 ] && [ $(count "^smu 0x1a") -ge 4 ] && ! grep -q "^shutdown" "$FAKE/log"'; fc_end
  started; fc_ctl guard 95 slow; ok guard_slow '[ $RC = 0 ] && echo "$OUT" | grep -q "^guard: on, the card slows down at once, the PC goes off at 95 C" && until_ "[ \$(readings) -ge 12 ]" && [ "$(limits)" = 0x1f5 ]'
  fc_ctl guard; ok guard_slow_no_more 'until_ "[ \"\$(limits)\" = \"0x1f5 0xffff\" ]"'; fc_end

  # the guard: a process of its own
  started; fc_ctl guard; ok guard_on '[ $RC = 0 ] && echo "$OUT" | grep -q "^guard: on, the card slows down from 90 C (memory 100 C), the PC goes off at 105 C. Now: hotspot 45 C"'
  fc_ctl guard status; p=$(echo "$OUT" | sed -n "s/^guard: running, pid //p"); ok guard_status '[ $RC = 0 ] && alive "$p"'
  ok guard_keeps_reading 'until_ "[ \$(readings) -ge 20 ]" && ! grep -q "^shutdown" "$FAKE/log"'
  fc_ctl guard 95; ok guard_replaced '[ $RC = 0 ] && echo "$OUT" | grep -q "at 95 C" && ! alive "$p" && glog | grep -q "told to stop"'
  fc_ctl guard status; q=$(echo "$OUT" | sed -n "s/^guard: running, pid //p"); ok guard_one_of_them '[ $RC = 0 ] && [ "$q" != "$p" ]'
  SIM_FAIL="smu 0x12" fc_ctl guard 60; ok guard_new_one_blind '[ $RC = 1 ] && alive "$q"'
  fc_ctl guard stop; ok guard_stop '[ $RC = 0 ] && [ "$OUT" = "guard: stopped" ] && ! alive "$q"'
  fc_ctl guard stop; ok guard_stop_twice '[ $RC = 0 ] && [ "$OUT" = "guard: was not running" ]'
  ok guard_stopped_quietly '! grep -q "^shutdown\|^halt" "$FAKE/log"'
  for a in 49 109 0 -5 hot; do fc_ctl guard $a; ok "guard_limit_$a" '[ $RC = 2 ] && echo "$OUT" | grep -q "from 50 to 108"'; done
  # started from a job whose whole process group is killed afterwards, as launchd does with the boot service's
  python3 -c 'import os,signal,subprocess,sys
p = subprocess.Popen(sys.argv[1:], stdout=subprocess.DEVNULL, start_new_session=True); p.wait(); os.killpg(p.pid, signal.SIGKILL)' sh -c "'$T/phxctl' guard; sleep 100 & " 2>/dev/null
  fc_ctl guard status; ok guard_outlives_its_job '[ $RC = 0 ]'; fc_end
  # and it keeps nothing open that it was started with: the boot service reads the start-up's output until all writers are gone
  python3 -c 'import os,select,subprocess,sys
r, w = os.pipe(); subprocess.run([sys.argv[1], "guard"], stdout=subprocess.DEVNULL, pass_fds=(w,)); os.close(w)
sys.exit(0 if select.select([r], [], [], 3)[0] and not os.read(r, 1) else 1)' "$T/phxctl"; rc=$?
  ok guard_lets_go '[ $rc = 0 ]'; fc_end

  # too hot: off, and asked again until it is
  started; SIM_TEMPS="50 60 96 97 98" fc_ctl guard 95; until_ '[ $(count "^shutdown") -ge 1 ]'
  ok guard_hot '[ "$(grep "^shutdown" "$FAKE/log" | head -1)" = "shutdown -h now" ] && [ $(readings) = 5 ] && glog | grep -q "SWITCHING THE PC OFF: the card is at or above 95 C. Last reading: hotspot 98 C"'
  ok guard_hot_slow '[ "$(grep -v "^vramw\|^wreg\|^smu 0x12" "$FAKE/log" | grep -B1 "^shutdown" | head -1)" = "smu 0x1a 0x1f5 #guard" ]'
  ok guard_new_maximum 'glog | grep -q "new maximum: hotspot 60 C"'
  ok guard_note 'grep -Eq "^20[0-9-]* [0-9:]*, the card is at or above 95 C\. Last reading: hotspot 98 C, edge" "$FAKE/guard.tripped"'
  fc_ctl guard stop; fc_ctl guard status; ok guard_off_means_off '[ $RC = 0 ]'
  ok guard_asks_again 'until_ "[ \$(count ^halt) -ge 1 ]" && [ $(count "^shutdown -h now") = 4 ] && grep -q "^halt -q$" "$FAKE/log"'; fc_end
  started; SIM_TEMPS="50 96 60 97 98 60" fc_ctl guard 95; until_ '[ $(readings) -ge 12 ]'; ok guard_two_hot_ones_pass '! grep -q "^shutdown" "$FAKE/log" && [ ! -e "$FAKE/guard.tripped" ]'; fc_end
  started; SIM_MEM=105 fc_ctl guard; ok guard_memory 'until_ "[ \$(count ^shutdown) -ge 1 ]"'; fc_end

  # silent (three messages of the start, two for the guard's brake, ten readings, then nothing): each try takes the kext 4 s,
  # the sixth is the last
  started; SIM_SMU_DEAD_AFTER=15 fc_ctl guard; ok guard_silent '[ $RC = 0 ] && until_ "[ \$(count ^shutdown) -ge 1 ]" && [ $(readings) = 16 ] && glog | grep -q "the card does not answer. Before: hotspot 45 C" && glog | grep -q "OFF: no temperature from the card for 2[0-9] s"'; fc_end
  started; SIM_TEMPS="50 - - 51 - - - - 52" fc_ctl guard; until_ '[ $(readings) -ge 14 ]'; ok guard_some_lost '! grep -q "^shutdown" "$FAKE/log" && ! glog | grep -q "does not answer"'; fc_end
  started; SIM_TEMPS="50 - - - - - - 52" fc_ctl guard; until_ '[ $(readings) -ge 14 ]'; ok guard_answers_again '! grep -q "^shutdown" "$FAKE/log" && glog | grep -q "answers again: hotspot 52 C"'; fc_end

  # the fan
  started; SIM_FAN_STUCK=1 SIM_TEMPS="50 88" fc_ctl guard; ok guard_fan 'until_ "[ \$(count ^shutdown) -ge 1 ]" && glog | grep -q "the fan stands still"'; fc_end
  started; SIM_TEMPS="50 88" fc_ctl guard; until_ '[ $(readings) -ge 60 ]'; ok guard_fan_turns '! grep -q "^shutdown" "$FAKE/log"'; fc_end; }

unit "$CTL" "$T/u" -g -Wall -Wextra -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/unit.out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/u/unit.out"'
fc_build "$T"; ok fakecard_builds '[ $? = 0 ]'
checks
ok real_commands 'grep -q "^#define PHX_SHUTDOWN \"/sbin/shutdown\"$" "$CTL/phxctl.c" && grep -q "^#define PHX_HALT \"/sbin/halt\"$" "$CTL/phxctl.c"'

# --- 3. mutations, several at a time, each in its own copy. A change of gputemp.h has to be caught by the unit test, one of
# phxctl.c by the checks on the simulated card (the first that fails ends them).
NAMES=
on_card() (   # on_card <work dir>: builds the copy there onto the simulated card built above, runs the checks on it
  xcrun clang $FC_ARCH -O1 -w $FC_WORLD -I"$FC_DIR" -c -o "$1/phxctl.o" "$1/src/phxctl.c" 2> "$1/cc.log" &&
    xcrun clang++ $FC_ARCH -o "$1/phxctl" "$T/fakecard.o" "$1/phxctl.o" 2>> "$1/cc.log" || exit 2
  T=$1; ok() { eval "$2" || { echo "$1" > "$T/by"; fc_end; exit 1; }; }; export SIM_ALARM=20
  checks > /dev/null 2>&1 )
mut() {   # mut <name> <file> <text found exactly once> <replacement>
  local d=$T/mut.$1; mkdir -p "$d/src"; NAMES="$NAMES $1"; cp "$CTL/gputemp.h" "$CTL/phxctl.c" "$d/src/"
  python3 - "$d/src/$2" "$3" "$4" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( if [ "$2" = gputemp.h ]; then unit "$d/src" "$d" -w; else on_card "$d"; fi; echo $? > "$d/rc"; rm -rf "$d"/w.* ) &
  room 20; }   # most of the time they only wait
G=gputemp.h; C=phxctl.c
mut nothing $C '#include "gputemp.h"' '#include "gputemp.h" '   # the unchanged program has to pass in the same crowd
mut marker_ignored $G 'return w[GPU_METRICS_MARK / 4] != GPU_MARKER && ' 'return '
mut limits_marker_ignored $G 'return w[GPU_LIMITS_MARK / 4] != GPU_MARKER && ' 'return '
mut wrong_sensor $G 'r->hot = gpu_u16(w, 122);' 'r->hot = gpu_u16(w, 120);'
mut wrong_memory_sensor $G 'r->mem = gpu_u16(w, 128);' 'r->mem = gpu_u16(w, 130);'
mut chip_as_board $G 'r->board = gpu_u16(w, 118);' 'r->board = gpu_u16(w, 116);'
mut one_byte_only $G '| gpu_u8(w, off + 1) << 8' ''
mut cold_zero $G 'gpu_between(r->hot, 1, 150)' 'gpu_between(r->hot, 0, 150)'
mut hot_nonsense $G 'gpu_between(r->hot, 1, 150)' 'r->hot'
mut memory_nonsense $G 'gpu_between(r->mem, 0, 150) && ' ''
mut below_edge $G ' && r->hot + 10 >= r->edge' ''
mut limit_not_reached $G 'r->hot >= g->max || r->mem >= g->max ? g->hot_reads' 'r->hot > g->max || r->mem >= g->max ? g->hot_reads'
mut memory_forgotten $G 'r->hot >= g->max || r->mem >= g->max ? g->hot_reads' 'r->hot >= g->max ? g->hot_reads'
mut hot_adds_up $G '? g->hot_reads + 1 : 0;' '? g->hot_reads + 1 : g->hot_reads;'
mut hot_two $G 'GPU_HOT_READS = 3,' 'GPU_HOT_READS = 2,'
mut hot_four $G 'GPU_HOT_READS = 3,' 'GPU_HOT_READS = 4,'
mut hot_then_silent $G '         g->hot_reads++;' '         g->hot_reads = 0;'
mut silent_forever $G 'g->silent_reads >= GPU_SILENT_READS && now' 'false && now'
mut silent_no_time $G 'g->silent_reads >= GPU_SILENT_READS && now - g->silent_since >= GPU_SILENT_MS' 'g->silent_reads >= GPU_SILENT_READS'
mut silent_no_count $G 'g->silent_reads >= GPU_SILENT_READS && now' 'g->silent_reads && now'
mut silent_adds_up $G '      g->silent_reads = 0;
' ''
mut silent_since_last $G 'if (!g->silent_reads++)' 'if (g->silent_reads++ >= 0)'
mut fan_ignored $G 'g->fan_reads >= GPU_FAN_READS && now' 'false && now'
mut fan_no_time $G 'g->fan_reads >= GPU_FAN_READS && now - g->fan_since >= GPU_FAN_MS' 'g->fan_reads >= GPU_FAN_READS'
mut fan_no_count $G 'g->fan_reads >= GPU_FAN_READS && now' 'g->fan_reads && now'
mut fan_cold_too $G 'r->hot < GPU_FAN_C || r->fan > 0' 'r->fan > 0'
mut fan_percent_only $G '|| r->rpm >= 250' ''
mut fan_adds_up $G '         g->fan_reads = 0;' '         ;'
mut not_closer $G '? GPU_CLOSER : GPU_FINE;' '? GPU_FINE : GPU_FINE;'
mut calm_board_only $G 'r->board > r->chip ? r->board : r->chip' 'r->board'
mut calm_no_power $G 'return w > 0 && w <=' 'return w <='
mut calm_more $G 'GPU_IDLE_W = 150,' 'GPU_IDLE_W = 151,'
mut near_memory $G ' || r->mem >= g->max - GPU_NEAR_C ?' ' ?'
mut limit_above_the_cards $G 'GPU_MAX_C = 105,' 'GPU_MAX_C = 108,'
mut clock_of_the_other_kind $G '54 : 56' '56 : 54'
mut brake_later $G 'GPU_BRAKE_C = 15,' 'GPU_BRAKE_C = 14,'
mut brake_memory_later $G 'GPU_BRAKE_MEM_C = 5,' 'GPU_BRAKE_MEM_C = 4,'
mut brake_fights_the_fan $G 'GPU_BRAKE_MEM_C = 5,' 'GPU_BRAKE_MEM_C = 10,'
mut brake_memory_forgotten $G 'over = hot > mem ? hot : mem;' 'over = mem < hot || hot >= mem ? hot : hot;'
mut brake_no_slack $G 'GPU_BRAKE_SLACK_C = 3,' 'GPU_BRAKE_SLACK_C = 1,'
mut brake_restless $G 'GPU_BRAKE_MS = 1000,' 'GPU_BRAKE_MS = 990,'
mut brake_always $G 'if (b->since && now - b->since < GPU_BRAKE_MS)' 'if (0)'
mut brake_lowest $G 'GPU_CLOCK_MIN = 500,' 'GPU_CLOCK_MIN = 450,'
mut brake_top $G 'GPU_CLOCK_TOP = 3300,' 'GPU_CLOCK_TOP = 3400,'
mut brake_no_floor $G 'return mhz < GPU_CLOCK_MIN ? GPU_CLOCK_MIN : mhz;' 'return mhz;'
mut brake_faster $G 'mhz -= 50 + 25 * over;' 'mhz += 50 + 25 * over;'
mut brake_gently_only $G 'mhz -= 50 + 25 * over;' 'mhz -= 50;'
mut brake_from_the_top $G '         mhz = r->clock;' '         ;'
mut brake_idle_clock $G 'if (r->busy > GPU_BUSY && r->clock < mhz)' 'if (r->clock < mhz)'
mut brake_not_slow $G 'if (b->slow)' 'if (0)'
mut brake_never_off $G 'return mhz >= GPU_CLOCK_TOP ? GPU_CLOCK_FREE : mhz;' 'return mhz >= GPU_CLOCK_TOP ? GPU_CLOCK_TOP : mhz;'
mut brake_off_at_once $G 'mhz += 25 + 10 * (-over - GPU_BRAKE_SLACK_C);' 'mhz = GPU_CLOCK_FREE;'
mut brake_left_over $G 'const bool free = !b->mhz || b->mhz == GPU_CLOCK_FREE;' 'if (!b->mhz) return 0; const bool free = b->mhz == GPU_CLOCK_FREE;'

mut no_marker $C 'put[2] = {SMU_TABLE_OFF + mark, GPU_MARKER}' 'put[2] = {SMU_TABLE_OFF + mark, 0}'
mut no_flush $C 'if (!kr && remap && remap' 'if (0 && remap'
mut answer_ignored $C '   if (!kr && resp != 1)
      kr = -1;
' ''
mut table_two $C 'smu_table(5, GPU_METRICS_MARK' 'smu_table(2, GPU_METRICS_MARK'
mut nonsense_believed $C 'if (!kr && !gpu_parse_metrics(w, &now))' 'if (!gpu_parse_metrics(w, &now) && kr)'
mut one_try $C 'const int kr = read_temps(&r, 3), max' 'const int kr = read_temps(&r, 1), max'
mut temps_never_hot $C '      if (hot)
         return 3;' ''
mut temps_memory $C 'const bool hot = r.hot >= max || r.mem >= max;' 'const bool hot = r.hot >= max;'
mut idle_at_once $C 'calm = gpu_is_calm(&r) ? calm + 1 : 0;' 'calm++;'
mut idle_one_reading $C 'if (hot || calm == 2 ||' 'if (hot || (calm && (calm = 2)) ||'
mut idle_hot $C 'const bool hot = r.hot >= GPU_START_MAX_C;' 'const bool hot = false;'
mut idle_never_ends $C ' || PHX_NOW() >= end) {' ') {'
mut limits_twice $C 'const int kr = smu_table(1, GPU_LIMITS_MARK, w, GPU_LIMITS_WORDS);' 'const int kr = smu_table(1, GPU_LIMITS_MARK, w, GPU_LIMITS_WORDS) | smu_table(1, GPU_LIMITS_MARK, w, GPU_LIMITS_WORDS);'
mut only_logged $C '         power_off();
' ''
mut brake_not_sent $C '   const int kr = limit_clock(mhz);' '   const int kr = 0;'
mut brake_by_minimum $C 'smu(0x1A, ' 'smu(0x19, '
mut brake_rounded_down $C '      mhz++; ' '      ; '
mut brake_answer_ignored $C 'return kr ? kr : resp == 1 ? 0 : -1;' 'return kr;'
mut brake_before_dpm $C 'after & 2u ? 0 : NO_DPM' '0'
mut brake_other_feature $C 'after & 2u ? 0 : NO_DPM' 'after & 4u ? 0 : NO_DPM'
mut brake_features_unread $C 'kr = resp != 1 ? -1 : after' 'kr = after'
mut brake_untested $C 'const bool slow = r.clock <= GPU_CLOCK_MIN + 100;' 'const bool slow = true;'
mut brake_off_is_on $C 'limit_clock(GPU_CLOCK_FREE) : brake()' 'limit_clock(GPU_CLOCK_MIN) : brake()'
mut brake_not_at_the_end $C '            limit_clock(GPU_CLOCK_MIN);
' '            ;
'
mut brake_slow_lost $C 'slow ? "slow" : "-", "run"' '"-", "run"'
mut brake_log_flood $C 'mhz <= lowest - 250' 'mhz != lowest'
mut brake_broken_flood $C '      broken = true;
' ''
mut brake_forgets $C '   b->mhz = mhz;
' ''
mut no_note $C '         leave_note(why, &r);
' ''
mut restarts_instead $C '{"shutdown", "-h", "now", NULL}' '{"shutdown", "-r", "now", NULL}'
mut later $C '{"shutdown", "-h", "now", NULL}' '{"shutdown", "-h", "+3", NULL}'
mut asks_once $C '      PHX_NAP(30000);
' '      for (;;) PHX_NAP(30000);
'
mut never_halts $C 'const int e = i < 4 ?' 'const int e = i < 4000 ?'
mut stop_wins $C '   signal(SIGTERM, SIG_IGN);
   for (int i = 0;; i++) {' '   signal(SIGTERM, SIG_DFL);
   for (int i = 0;; i++) {'
mut blind_guard $C 'if (open_kext() || read_temps(&r, 5)) {' 'if (open_kext()) {'
mut always_on $C 'return strncmp(text, "guard: on,", 10) ? 1 : 0;' 'return 0;'
mut two_guards $C '   if (guard_lock() < 0) {' '   if (0) {'
mut in_the_jobs_group $C '      setsid();
' ''
mut keeps_files $C 'for (int i = 3; i < 1024; i++)' 'for (int i = 3; i < 3; i++)'
mut any_limit $C 'if (!gpu_between(max, 50, 108)) {' 'if (0) {'
mut other_default $C '*arg ? atoi(arg) : GPU_MAX_C' '*arg ? atoi(arg) : 108'
mut stop_unheard $C '   signal(SIGTERM, on_term);
' '   signal(SIGTERM, SIG_IGN);
'
wait
ok unchanged_passes_too '[ "$(cat "$T/mut.nothing/rc")" = 0 ]'
for n in $NAMES; do [ $n != nothing ] || continue; case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in
  1) PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT$(sed 's/^/ by /' "$T/mut.$n/by" 2>/dev/null)";;
  0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n MISSED";;
  3) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (text not found exactly once)";;
  *) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (did not build)"; sed 's/^/        /' "$T/mut.$n/cc.log" 2>/dev/null | head -5;; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
