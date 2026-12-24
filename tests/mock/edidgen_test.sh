#!/bin/bash
# SPDX-License-Identifier: MIT
# edidgen_test.sh: the EDID made for a monitor that could not be read, and the refresh measurement it uses. NO hardware.
# edidgen_test.cpp runs the real PhxEdid.h, phxhead.h and phxrotate.h, and measureRefresh, head0SingleRate and edidFromOtg
# extracted from phxfb.cpp (not copied) on simulated registers; then source checks, and mutations, each must be CAUGHT. edid-decode checks the EDIDs too where it is installed. Exit 0 iff all pass.
#   bash tests/mock/edidgen_test.sh    (on Linux: SUITE=edidgen_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=${EDG_ROOT:-$HERE/../../src}; B=$ROOT/vermilion-boot; A=$ROOT/vermilion-accel/accel
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/edidgen.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
body() { awk -v f="    $1" 'index($0, f) == 1 {p = 1} p {print} p && /^    }/ {exit}' "$2"; }
fns() { { body "void measureRefresh()" "$1"; body "void head0SingleRate()" "$1"; body "bool edidFromOtg()" "$1"; } >"$2/edidgen_fn.inc"; [ "$(grep -c '^    [a-z]* [A-Za-z0-9]*() {' "$2/edidgen_fn.inc")" = 3 ]; }
build() { xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-const-variable -fsanitize=address,undefined -I"$1" -o "$1/t" "$HERE/edidgen_test.cpp" 2>"$1/cc.log" || { cat "$1/cc.log"; return 1; }; }
FB=$A/phxfb.cpp
mkdir "$T/a" "$T/dump" && cp "$B/PhxEdid.h" "$A"/phx*.h "$FB" "$T/a/" && fns "$FB" "$T/a" &&
  awk '/^struct PipeRegs \{/ {p = 1} p {print} p && /^}$/ {exit}' "$B/PhxDpStream.h" >"$T/a/edidgen_regs.inc" && grep -q "^constexpr PipeRegs pipeRegs" "$T/a/edidgen_regs.inc" || { echo "FAIL  the functions are not in phxfb.cpp as expected"; exit 1; }
build "$T/a" && "$T/a/t" "$T/dump" >"$T/out" 2>&1; rc=$?; sed 's/^/  /' "$T/out"
ok unit_all_pass '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out"'
ok only_when_not_read 'grep -q "const bool gen = why != phxedid::kLive && why != phxedid::kWhyDisabled && !second && !pipe0ModesArmed() && edidFromOtg();" "$FB"'
ok single_rate_used 'grep -A1 "fSingleOk = phxrot::singleMode(" "$FB" | grep -A1 "fSingleT);" | grep -q "^    if (!fEntry) head0SingleRate();"'
ok one_measurement '[ "$(grep -c "phxhead::measureFrames(" "$FB")" = 1 ] && [ "$(grep -c "phxhead::refreshMilliHz(" "$FB")" = 1 ]'
if command -v edid-decode >/dev/null; then
  for f in "$T"/dump/*.edid; do ok "edid_decode_$(basename "$f" .edid)" 'edid-decode --check "$f" >"$T/ed" 2>&1; ! grep -qi "FAIL\|checksum.*invalid" "$T/ed" || { cat "$T/ed"; false; }'; done
fi
mut1() { # one mutation in its own directory; prints its result line
  local d="$T/m.$1"; cp -r "$T/a" "$d"
  python3 - "$d/$2" "$3" "$4" <<'PY' || { echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
p, a, b = sys.argv[1:]; s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  fns "$d/phxfb.cpp" "$d"; build "$d" || { echo "BAD   mut_$1 (did not build)"; return; }
  timeout 60 "$d/t" >/dev/null 2>&1; if [ $? = 1 ]; then echo "PASS  mut_$1 CAUGHT"; else echo "FAIL  mut_$1 MISSED"; fi; }
NM=0
mut() { # mut <name> <file> <text found exactly once> <replacement>; four at a time
  NM=$((NM + 1)); mut1 "$@" >"$T/mr.$(printf %02d $NM)" 2>&1 &
  [ $((NM % 4)) != 0 ] || wait; }
mut front_porch PhxEdid.h 'hfp = ht - hbs + hss' 'hfp = hbe - hse'
mut polarity PhxEdid.h '((t.hSyncCntl & 1) ? 0 : 2)' '((t.hSyncCntl & 1) ? 2 : 0)'
mut checksum PhxEdid.h 'static_cast<uint8_t>(-sum)' 'sum'
mut total_minus_one PhxEdid.h 'vt = (t.vTotal & 0x7fff) + 1' 'vt = (t.vTotal & 0x7fff)'
mut no_sync_check PhxEdid.h '|| hse <= hss || vse <= vss || hse > hbe || vse > vbe' ''
mut no_clock_grid phxhead.h 'if (near(whole)) return' 'if (false) return'
mut no_fraction phxhead.h 'if (near(frac)) return' 'if (false) return'
mut no_first_edge phxhead.h 'if (!step(&c0, &t0)) return false;' 'c0 = frame() & 0xffffff; t0 = now();'
mut late_edge_taken phxhead.h '|| late++ == 3) return true;' '|| late++ == 0) return true;'
mut otg_swapped phxhead.h '0x4feb + 0x80 * n, 0x4fec + 0x80 * n' '0x4fec + 0x80 * n, 0x4feb + 0x80 * n'
mut otg_vsync phxhead.h '0x4ff7 + 0x80 * n, 0x4ff8' '0x4ff9 + 0x80 * n, 0x4ff8'
mut glue_swapped phxfb.cpp 'r[R.r[0]], r[R.r[1]], r[R.r[2]]' 'r[R.r[0]], r[R.r[2]], r[R.r[1]]'
mut glue_length phxfb.cpp '        fEdidLen = phxedid::kGenLen;' ''
mut glue_no_measure phxfb.cpp '        measureRefresh();      // ~200 ms' '        // ~200 ms'
mut glue_guess phxfb.cpp '        if (!fHTotal) return false;' ''
mut glue_no_sleep phxfb.cpp '[](unsigned ms) { IOSleep(ms); }' '[](unsigned) {}'
mut glue_write phxfb.cpp '        const phxhead::OtgRegs R = phxhead::otgRegs(0);' '        const phxhead::OtgRegs R = phxhead::otgRegs(0); r[R.r[0]] = 0;'
mut glue_leak phxfb.cpp '        mm->release();
        measureRefresh();' '        measureRefresh();'
mut rate_any phxfb.cpp '        if (d > fSingle.milliHz / 200) return;' ''
wait; cat "$T"/mr.*
PASSN=$((PASSN + $(cat "$T"/mr.* | grep -c "^PASS"))); FAILN=$((FAILN + NM - $(cat "$T"/mr.* | grep -c "^PASS")))
echo "RESULT: $PASSN passed, $FAILN failed"; [ "$FAILN" = 0 ]
