#!/bin/bash
# SPDX-License-Identifier: MIT
# upfail_mut.sh (audit 2026-12): mutation check of what the daemon (tools/phxctl/phxboot-navi31.sh) does around the start-up.
# Its marker (BMARK): a failed or unfinished bring-up must not be retried at the next boot (bringup_navi31.sh leaves its
# `shutdown -h +3` armed on a failure: a retry every boot takes the box down every few minutes, forever). And the card's
# safety: refusals, power-off instead of a restart, safe mode, the temperature guard. Each mutation must be CAUGHT by the
# named scenarios of run.sh. Exit 0 iff all are caught.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${DAEMON:-$HERE/../../tools/phxctl/phxboot-navi31.sh}
TMP=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/upfail-mut.XXXXXX") && [ -n "$TMP" ] && [ -d "$TMP" ] || { echo "mock: mktemp failed (TMP): refusing to run" >&2; exit 1; }
. "$HERE/mutlib.sh"
mut() {
  local name=$1 scen=$2 f=$TMP/$1.sh
  mut_make "$SRC" "$f" "$3" "$4" || { mut_bg echo "BAD     $name: text not found exactly once"; return; }
  mut_bg mut_check "$name" "$scen" "$f"; }
mut_check() { local out
  out=$(SCR=$TMP/mock.$1 DAEMON=$3 PAR=1 nice -n 19 bash "$HERE/run.sh" $2 2>&1)
  if echo "$out" | grep -q '^FAIL'; then echo "CAUGHT  $1 ($(echo "$out" | grep '^FAIL' | awk '{print $2}' | tr '\n' ' '))"
  else echo "MISSED  $1 (all of: $2 passed)"; fi; }
mut no_failed_killswitch "audit_upfail_loop audit_upfail_squat" '  touch "$OFF"; rm -f "$BMARK"; sync
  echo "bring-up FAILED' '  rm -f "$BMARK"; sync
  echo "bring-up FAILED'
mut failed_goes_on       "audit_upfail_noclaim audit_upfail_desk" '  [ $DESK = 1 ] && m2_fail "bring-up failed"
  release; exit 0' '  :'
mut no_marker_check      "audit_upfail_hang"     'if [ -e "$BMARK" ]; then' 'if false; then'
mut marker_never_set     "audit_upfail_hang"     'touch "$BMARK"; sync
UPTRIED=1' 'UPTRIED=1'
mut marker_cleared_early "audit_uclk_hang"       '|| uclk_boot
# AOC at 144' '|| { rm -f "$BMARK"; uclk_boot; }
# AOC at 144'
mut term_clears_marker   "audit_upfail_term"     'touch "$BMARK"; sync
UPTRIED=1' 'touch "$BMARK"; sync; trap '"'"'rm -f "$BMARK"; exit 0'"'"' TERM
UPTRIED=1'
mut refusal_is_failure   "refused_warm refused_squat" 'if [ $UPRC = 3 ]; then' 'if false; then'
mut refusal_keeps_marker "refused_warm"          '  UPTRIED=0; rm -f "$BMARK"; nvram' '  UPTRIED=0; nvram'
mut refusal_powers_off   "refused_squat"         '  UPTRIED=0; rm -f "$BMARK"; nvram' '  rm -f "$BMARK"; nvram'
mut refusal_goes_on      "refused_warm"          '  release; exit 0
fi
if ! echo "$UPOUT"' '  release
fi
if [ $UPRC != 3 ] && ! echo "$UPOUT"'
mut refusal_dark         "refused_squat"         '{ echo "squat boot: rebooting onto IONDRV"; nvram -d phxfb-squat; godown; exit 0; }' ':'
mut rearm_every_refusal  "refused_desk"          '*"refused: warm card"*)' '*)'
mut rearm_after_failure  "refused_warm_failed"   'if [ -e "$AUTO" ] && [ ! -e "$FAILF" ]; then rearm "for the start after' 'if [ -e "$AUTO" ]; then rearm "for the start after'
mut safe_mode_starts     "safe_mode safe_mode_squat" 'if [ "$(sysctl -n kern.safeboot 2>/dev/null)" = 1 ]; then' 'if false; then'
mut started_restarts     "squat_crash metal_fail late_silent" 'if [ $UPTRIED = 1 ]; then why=' 'if false; then why='
mut never_restarts       "squat_killswitch refused_squat" 'else shutdown -r now; fi; }' 'else shutdown -h now; fi; }'
mut nvram_trusted        "nvram_stuck"           'elif nvram phxfb-squat >/dev/null 2>&1; then why=' 'elif false; then why='
mut accel_trusted        "accel_missing accel_missing_squat" 'if ! accel_loaded; then' 'if false; then'
mut guard_not_looked_at  "guard_gone"            '    guard_check
' ''
mut guard_not_back       "guard_m7 guard_m7_unlit" '  else guard_on; fi; return 0; }' '  fi; return 0; }'
mut guard_during_light   "guard_m7"              '  guard_off
' ''
mut guard_out_of_phase   "guard_m7_phase"        'guard_off(){ GUARD=0; ' 'guard_off(){ '
mut_end
echo "-----------------------------------------------------------"
echo "bring-up marker mutations: $CAUGHT caught, $MISSED missed, $BAD bad"
rm -rf "$TMP"
[ "$MISSED" = 0 ] && [ "$BAD" = 0 ]
