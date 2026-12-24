#!/bin/bash
# SPDX-License-Identifier: MIT
# edidsrc_test.sh (audit K-18): the EDID source of the connector lit on pipe 0 comes from the board's connector table,
# not from the reference board's wiring; the VBIOS connector parser that is to fill that table is bounds-safe.
# NO hardware, NO VBIOS dump: PhxDdc.h and PhxVbios.h are copied from src/vermilion-boot (not edited) and built by
# edidsrc_test.cpp twice: as they are (the reference board: same answers as the old rule, exhaustively), and with the
# board table swapped for another wiring (the answers follow the table). Then mutations, each must be CAUGHT.
#   bash tests/mock/edidsrc_test.sh      (on Linux: SUITE=edidsrc_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${EDS_SRC:-$HERE/../../src/vermilion-boot}
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/edidsrc.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
REF='{0, kConnDp, 3, 3}, {1, kConnDp, 4, 4}, {2, kConnDp, 2, 2}, {3, kConnHdmi, 0, 0},'
# another board: DP on HPD1 via AUX3, DP on HPD4 via AUX0, HDMI on HPD2 via DDC2, HDMI on HPD0 via DDC3
ALT='{0, kConnDp, 1, 3}, {1, kConnDp, 4, 0}, {2, kConnHdmi, 2, 1}, {3, kConnHdmi, 0, 2},'
build() { # build <dir with the headers> <out> [-DALT_BOARD]
  cp "$HERE/edidsrc_test.cpp" "$1/" && xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$1" ${3:-} -o "$2" "$1/edidsrc_test.cpp" 2>"$T/cc.log" || { cat "$T/cc.log"; return 2; }; }
swap() { python3 - "$1" "$REF" "$ALT" <<'PY'
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
}
mkdir -p "$T/ref" "$T/alt" && cp "$SRC/PhxDdc.h" "$SRC/PhxVbios.h" "$T/ref/" && cp "$SRC/PhxDdc.h" "$SRC/PhxVbios.h" "$T/alt/"
ok ref_table_found 'grep -qF "$REF" "$T/ref/PhxDdc.h"'
swap "$T/alt/PhxDdc.h"; ok alt_table_swapped 'grep -qF "$ALT" "$T/alt/PhxDdc.h"'
# 1. the reference board, and the vbios parser
build "$T/ref" "$T/r"; "$T/r" >"$T/out.r" 2>&1; rc=$?; sed 's/^/  /' "$T/out.r"
ok reference_board '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out.r"'
# 2. another board's table
build "$T/alt" "$T/a" -DALT_BOARD; "$T/a" >"$T/out.a" 2>&1; rc=$?; sed 's/^/  /' "$T/out.a"
ok other_board_follows_table '[ $rc = 0 ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/out.a"'
# 3. source checks: one table, scanoutSource reads it; the parser stays kernel-free and bounds-checked
ok scanout_reads_table 'awk "/^inline int scanoutSource/,/^}/" "$SRC/PhxDdc.h" | grep -q "boardConnectors(&nt)"'
ok vbios_kernel_free '! grep -q "#include <IOKit\|#include <libkern\|#include <mach" "$SRC/PhxVbios.h"'
# 4. mutations of PhxDdc.h: the named build must fail each
mut() { # mut <name> <ref|alt> <text found exactly once> <replacement>
  local f=""; [ "$2" = alt ] && f=-DALT_BOARD
  rm -rf "$T/mut"; mkdir -p "$T/mut" && cp "$T/$2/PhxDdc.h" "$T/$2/PhxVbios.h" "$T/mut/"
  python3 - "$T/mut/PhxDdc.h" "$3" "$4" <<'PY' || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (text not found exactly once)"; return; }
import sys
p, a, b = sys.argv[1:]; s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  build "$T/mut" "$T/m" $f || { FAILN=$((FAILN + 1)); echo "BAD   mut_$1 (did not build)"; return; }
  "$T/m" >/dev/null 2>&1; case $? in 1) PASSN=$((PASSN + 1)); echo "PASS  mut_$1 CAUGHT";; *) FAILN=$((FAILN + 1)); echo "FAIL  mut_$1 MISSED";; esac; }
mut fixed_rule alt 'if (t[i].hpd != hpd) continue;' 'if (t || t[i].hpd != hpd) continue;'
mut adapter_reads_aux ref 'if (mode != 0) return static_cast<int>(0x10u + t[i].line);' 'if (mode != 0) return static_cast<int>(connSource(t[i]));'
mut dvi_ignored ref 'if (mode != 0 && mode != 2 && mode != 3) continue;' 'if (mode != 0 && mode != 3) continue;'
mut adapter_no_connector ref 'if (t[i].type == kConnDp && 0x10u + t[i].line == src) return &t[i];' '(void)src;'
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
