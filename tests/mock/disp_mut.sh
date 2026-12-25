#!/bin/bash
# SPDX-License-Identifier: MIT
# disp_mut.sh: mutation check of the daemon's step for src/display-core (displays_light / displays_heads in phxboot-navi31.sh):
# each mutation breaks one property on a copy of the daemon; run.sh must then FAIL at least one of the named scenarios.
#   bash tests/mock/disp_mut.sh      (on Linux only through tools/dev/linux-check/mock.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${DAEMON:-$HERE/../../tools/phxctl/phxboot-navi31.sh}
TMP=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/disp-mut.XXXXXX") && [ -n "$TMP" ] && [ -d "$TMP" ] || { echo "mock: mktemp failed (TMP): refusing to run" >&2; exit 1; }
. "$HERE/mutlib.sh"
mut() {   # mut <name> <scenarios> <old> <new>
  local name=$1 scen=$2 f=$TMP/$1.sh
  mut_make "$SRC" "$f" "$3" "$4" || { mut_bg echo "BAD     $name: text not found exactly once"; return; }
  mut_bg mut_check "$name" "$scen" "$f"; }
mut_check() { local out
  out=$(SCR=$TMP/mock.$1 DAEMON=$3 PAR=1 nice -n 19 bash "$HERE/run.sh" $2 2>&1)
  if echo "$out" | grep -q '^FAIL'; then echo "CAUGHT  $1 ($(echo "$out" | grep '^FAIL' | awk '{print $2}' | tr '\n' ' '))"
  else echo "MISSED  $1 (all of: $2 passed)"; fi; }
mut without_flag      "disp_off"             '[ -e "$DISPF" ] || return 0' ':'
mut any_boot          "disp_nodesk"          '[ $DESK = 1 ] || { echo "displays: ' '[ $DESK != 9 ] || { echo "displays: '
mut no_program_check  "disp_missing"         '[ -x "$bin" ] ||' '[ 1 = 1 ] ||'
mut no_firmware_check "disp_no_fw"           '[ -s "$fw" ] ||' '[ 1 = 1 ] ||'
mut boot_only_ignored "disp_only_boot"       'only=--only-boot-monitor' 'only='
mut flag_stays        "disp_fail disp_crash" 'mv -f "$DISPF" "$DISPF.failed" ||' 'cp "$DISPF" "$DISPF.failed" ||'
mut no_time_limit     "disp_hang"            '[ $i -lt "$DISPWAIT" ]' '[ 1 = 1 ]'
mut end_is_success    "disp_nothing"         '[ $r != 0 ] || r="it ended without lighting anything"' ':'
mut does_not_stay     "disp_stays"           '$only --stay >' '$only >'
mut end_not_said      "disp_ends"            '    displays_check
' ''
mut end_said_again    "disp_ends"            'until the next boot"; DISPPID=""; }' 'until the next boot"; }'
mut end_said_early    "disp_stays"           '  kill -0 $DISPPID 2>/dev/null && return 0
' ''
mut goes_on_dark      "disp_fail"            '       m2_fail "the monitors are not as they should be" ;;' '       ;;'
mut fail_is_refusal   "disp_fail"            '    2|3) mv -f' '    1|2|3) mv -f'
mut crash_is_refusal  "disp_crash"           '    2|3) mv -f' '    2|3|139) mv -f'
mut mark_stays        "disp_fail"            '       rm -f "$BMARK"   # the bring-up itself did finish
' ''
mut refusal_is_fatal  "disp_refused"         '    2|3) mv -f' '    2) mv -f'
mut flag_lost         "disp_on"              '    0) DISP=1; mv -f "$DISPF.failed" "$DISPF"; sync;' '    0) DISP=1;'
mut lit_not_noted     "disp_on disp_no_old"  '    0) DISP=1; mv' '    0) mv'
mut after_claim       "disp_on"              '
displays_light
' '
trap displays_light EXIT
'
mut no_heads          "disp_on"              'out=$(sysctl -w debug.phxheads=1 2>&1); rc=$?' 'out=""; rc=0'
mut heads_fatal       "disp_one_head disp_old_accel" 'HEADS=$(sysctl -n debug.phxheads 2>/dev/null);' '[ $rc = 0 ] || m2_fail heads; HEADS=$(sysctl -n debug.phxheads 2>/dev/null);'
mut keeps_m7_light    "disp_no_old"          '! old_displays || m7_light' 'm7_light'
mut keeps_aoc_modes   "disp_no_old"          '! old_displays || aoc_modes' 'aoc_modes'
mut keeps_aoc_rate    "disp_no_old"          '! old_displays || aoc_boot' 'aoc_boot'
mut keeps_uclk_early  "disp_no_old"          '! old_displays || uclk_boot
# AOC' 'uclk_boot
# AOC'
mut keeps_uclk_late   "disp_no_old"          '! old_displays || uclk_boot
# 11-01' 'uclk_boot
# 11-01'
mut keeps_hotplug     "disp_no_old"          'if old_displays; then
hotplug_boot' 'if true; then
hotplug_boot'
mut keeps_b15         "disp_no_old"          '! old_displays || b15_boot' 'b15_boot'
mut gpu_present_shut  "disp_gpu_present disp_gpu_present_one" '[ -e "$GPUPRESENT" ] && { sysctl -w debug.phxscan=1' 'old_displays && [ -e "$GPUPRESENT" ] && { sysctl -w debug.phxscan=1'
mut gpu_present_open  "disp_gpu_present_off" '[ -e "$GPUPRESENT" ] && { sysctl -w debug.phxscan=1' '{ sysctl -w debug.phxscan=1'
mut no_cpu_flip       "disp_gpu_present"     'if old_displays && [ -e "$GPUPRESENT" ]; then echo "phxfb flip left off' 'if [ -e "$GPUPRESENT" ]; then echo "phxfb flip left off'
mut two_flips_old     "gpu_present_old"      'if old_displays && [ -e "$GPUPRESENT" ]; then echo "phxfb flip left off' 'if false; then echo "phxfb flip left off'
mut vram_flag_stays   "vram_trying vram_crash" 'mv -f "$G/phxboot-vram" "$G/phxboot-vram.failed" ||' 'cp "$G/phxboot-vram" "$G/phxboot-vram.failed" ||'
mut vram_never_back   "vram_kept"            '    [ $it -lt "$VRAMKEEP" ] || vram_keep
' ''
mut vram_back_early   "vram_trying"          '[ $it -lt "$VRAMKEEP" ] || vram_keep' 'vram_keep'
mut vram_lost_at_off  "vram_shutdown"        '"shutdown (TERM)"; vram_keep; trap' '"shutdown (TERM)"; trap'
mut vram_lost_on_no   "vram_fails"           'debug.phxbo_vram_stat 2>/dev/null; vram_keep;' 'debug.phxbo_vram_stat 2>/dev/null;'
mut vram_untested     "vram_fails"           '[ "$r" = 1 ] || { echo "vram: the test' '[ 1 = 1 ] || { echo "vram: the test'
mut library_check     "lib_on lib_on_squat"  'if [ $DESK = 1 ] && libs_refused; then' 'if false; then'
mut library_any_boot  "lib_apps_only"        'if [ $DESK = 1 ] && libs_refused; then' 'if libs_refused; then'
mut library_any_bits  "lib_other_bits"       '& 0x80 )) != 0 ]' '& 0xff )) != 0 ]'
mut library_exception "lib_exception_off"    'in state=installed*) return 1' 'in state=*) return 1'
mut_end; rm -rf "$TMP"
echo "RESULT: $CAUGHT caught, $MISSED missed, $BAD bad"
[ $((MISSED + BAD)) = 0 ]
