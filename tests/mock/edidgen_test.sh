#!/bin/bash
# SPDX-License-Identifier: MIT
# edidgen_test.sh: the EDID made for a monitor that could not be read, and the refresh measurement it uses. NO hardware.
# edidgen_test.cpp runs the real PhxEdid.h, phxhead.h and phxrotate.h; then source checks of the glue in phxfb.cpp, and
# mutations, each must be CAUGHT. edid-decode checks the EDIDs too where it is installed. Exit 0 iff all pass.
#   bash tests/mock/edidgen_test.sh    (on Linux: SUITE=edidgen_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=${EDG_ROOT:-$HERE/../../src}; B=$ROOT/vermilion-boot; A=$ROOT/vermilion-accel/accel
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/edidgen.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
build() { xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-const-variable -fsanitize=address,undefined -I"$1" -o "$1/t" "$HERE/edidgen_test.cpp" 2>"$T/cc.log" || { cat "$T/cc.log"; return 1; }; }
mkdir "$T/a" "$T/dump" && cp "$B/PhxEdid.h" "$A"/phx*.h "$T/a/"
build "$T/a" && "$T/a/t" "$T/dump" >"$T/out" 2>&1; rc=$?; sed 's/^/  /' "$T/out"
ok unit_all_pass '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out"'
FB=$A/phxfb.cpp
ok only_when_not_read 'grep -q "const bool gen = why != phxedid::kLive && why != phxedid::kWhyDisabled && !second && !pipe0ModesArmed() && edidFromOtg();" "$FB"'
ok otg_read_only '! awk "/bool edidFromOtg\\(\\)/,/^    }/" "$FB" | grep -qE "r\\[[^]]*\\] *[|&]?= "'
ok one_measurement '[ "$(grep -c "phxhead::measureFrames(" "$FB")" = 1 ] && [ "$(grep -c "phxhead::refreshMilliHz(" "$FB")" = 1 ]'
if command -v edid-decode >/dev/null; then
  for f in "$T"/dump/*.edid; do ok "edid_decode_$(basename "$f" .edid)" 'edid-decode --check "$f" >"$T/ed" 2>&1; ! grep -qi "FAIL\|checksum.*invalid" "$T/ed" || { cat "$T/ed"; false; }'; done
fi
mut() { # mut <name> <header> <text found exactly once> <replacement>
  rm -rf "$T/m"; cp -r "$T/a" "$T/m"
  python3 - "$T/m/$2" "$3" "$4" <<'PY' || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
p, a, b = sys.argv[1:]; s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  build "$T/m" || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (did not build)"; return; }
  timeout 60 "$T/m/t" >/dev/null 2>&1; if [ $? = 1 ]; then PASSN=$((PASSN + 1)); echo "PASS  mut_$1 CAUGHT"; else FAILN=$((FAILN + 1)); echo "FAIL  mut_$1 MISSED"; fi; }
mut front_porch PhxEdid.h 'hfp = ht - hbs + hss' 'hfp = hbe - hse'
mut polarity PhxEdid.h '((t.hSyncCntl & 1) ? 0 : 2)' '((t.hSyncCntl & 1) ? 2 : 0)'
mut checksum PhxEdid.h 'static_cast<uint8_t>(-sum)' 'sum'
mut total_minus_one PhxEdid.h 'vt = (t.vTotal & 0x7fff) + 1' 'vt = (t.vTotal & 0x7fff)'
mut no_sync_check PhxEdid.h '|| hse <= hss || vse <= vss || hse > hbe || vse > vbe' ''
mut wide_snap phxhead.h 'mhz > k - k / 2000 && mhz < k + k / 2000' 'mhz > k * 49 / 50 && mhz < k * 51 / 50'
mut no_first_edge phxhead.h 'if (!step(&c0, &t0)) return false;' 'c0 = frame() & 0xffffff; t0 = now();'
echo "RESULT: $PASSN passed, $FAILN failed"; [ "$FAILN" = 0 ]
