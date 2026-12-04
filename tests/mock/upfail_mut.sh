#!/bin/bash
# SPDX-License-Identifier: MIT
# upfail_mut.sh (audit 2026-12): mutation check of the daemon's bring-up marker (BMARK in tools/phxctl/phxboot-navi31.sh):
# a failed or unfinished bring-up must not be retried at the next boot (bringup_navi31.sh leaves its `shutdown -r +3`
# armed on a failure: a retry every boot is a reboot loop). Each mutation must be CAUGHT by the named audit_upfail_*
# scenarios of run.sh. Exit 0 iff all are caught.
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
UPOUT=' 'UPOUT='
mut marker_cleared_early "audit_cg_hang"         '# Idle power: clock gating' 'rm -f "$BMARK"
# Idle power: clock gating'
mut term_clears_marker   "audit_upfail_term"     'touch "$BMARK"; sync
UPOUT=' 'touch "$BMARK"; sync; trap '"'"'rm -f "$BMARK"; exit 0'"'"' TERM
UPOUT='
mut_end
echo "-----------------------------------------------------------"
echo "bring-up marker mutations: $CAUGHT caught, $MISSED missed, $BAD bad"
rm -rf "$TMP"
[ "$MISSED" = 0 ] && [ "$BAD" = 0 ]
