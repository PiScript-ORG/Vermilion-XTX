#!/bin/bash
# SPDX-License-Identifier: MIT
# monitor_test.sh: src/display-core/monitor.h, what a monitor says about itself and the timing that is chosen. NO hardware.
#   1. monitor_test.c: monitors put together byte by byte, damaged ones, 300,000 of noise under the address sanitizer
#   2. mutations of the header, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/monitor_test.sh      (on Linux: SUITE=monitor_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); SRC=$REPO/src/display-core
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/monitor.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
unit() {   # unit <directory of monitor.h> <work dir> <compiler flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local src=$1 d=$2; shift 2; mkdir -p "$d"
  xcrun clang -O1 "$@" -I"$src" -o "$d/unit" "$HERE/monitor_test.c" 2> "$d/cc.log" || return 2
  "$d/unit" ${NOISE:-} > "$d/unit.out" 2>&1; }
unit "$SRC" "$T/u" -g -Wall -Wextra -Wconversion -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/unit.out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/u/unit.out"'
xcrun clang++ -std=c++17 -Wall -Wextra -fsyntax-only -x c++ -include "$SRC/monitor.h" /dev/null 2> "$T/cxx.log"; ok also_cxx '[ $? = 0 ] && [ ! -s "$T/cxx.log" ]'

NAMES=; NOISE=20000
mut() {   # mut <name> <text found exactly once> <replacement>
  local d=$T/mut.$1; mkdir -p "$d"; NAMES="$NAMES $1"
  python3 -I - "$SRC/monitor.h" "$d/monitor.h" "$2" "$3" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, q, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(q, 'w').write(s.replace(a, b))
PY
  ( unit "$d" "$d" -w -fsanitize=address,undefined; echo $? > "$d/rc" ) &
  while [ "$(jobs -rp | wc -l)" -ge 5 ]; do /bin/sleep 0.05; done; }
mut checksum 'return sum == 0;' 'return true;'
mut header 'memcmp(e, head, 8) || ' ''
mut analogue ' || !(e[20] & 0x80))' ')'
mut interlaced 'd[17] & 0xE0)' 'd[17] & 0x60)'
mut stereo 'd[17] & 0xE0)' 'd[17] & 0x80)'
mut polarity 't->vpos = d[17] & 4, t->hpos = d[17] & 2;' 't->vpos = d[17] & 2, t->hpos = d[17] & 4;'
mut composite 'if ((d[17] & 0x18) == 0x18) ' 'if (1) '
mut front_porch '(d[11] >> 6 & 3) << 8' '(d[11] >> 4 & 3) << 8'
mut native_flag 'd[i] >= 129 && d[i] <= 192 ? d[i] & 127 : d[i]' 'd[i]'
mut hdmi_oui 'd[0] == 0x03 && d[1] == 0x0C' 'd[0] == 0x0C && d[1] == 0x03'
mut tmds 'm->max_tmds_khz = d[6] * 5000u;' 'm->max_tmds_khz = d[5] * 5000u;'
mut forum_tmds 'm->max_tmds_khz = d[4] * 5000u;' ';'
mut scdc 'm->scdc = d[5] & 0x80;' 'm->scdc = true;'
mut scramble 'm->lte340_scramble = m->scdc && d[5] & 0x08;' 'm->lte340_scramble = d[5] & 0x08;'
mut block_overrun '         if (p + 1 + len > end)
            break;
' ''
mut dtd_overrun 'p >= 4 && p + 18 <= 127' 'p >= 4 && p + 18 <= 140'
mut displayid_overrun '   if (end > 127)
      return;
' ''
mut displayid_block_overrun 'if (p + 3 + len > end || (!tag && !len))' 'if (!tag && !len)'
mut displayid_clock 'tag == 0x22 ? clk : clk * 10' 'clk * 10'
mut displayid_plus_one '(uint32_t)d[2] << 16) + 1;' '(uint32_t)d[2] << 16);'
mut displayid_interlaced 'if (d[3] & 0x10 || clk' 'if (clk'
mut displayid_preferred 'if (i >= 0 && d[3] & 0x80 &&' 'if (0 && d[3] & 0x80 &&'
mut displayid_smaller '(uint32_t)t.hact * t.vact > (uint32_t)m->t' '1 || (uint32_t)t.hact * t.vact > (uint32_t)m->t'
mut length '(b + 1) * MON_BLOCK <= len; b++' '1; b++'
mut no_fallback 'if (!m->n && mon_vic(1, &t))' 'if (0 && mon_vic(1, &t))'
mut code_lost '            m->t[i].vic = t->vic;' '            ;'
mut twice 'if (mon_same(&m->t[i], t)) {' 'if (0) {'
mut impossible 't->hact + t->hfp + t->hsync > t->htotal || ' ''
mut cable '(!l->max_khz || t->khz <= l->max_khz) &&' ''
mut input '(!m->max_tmds_khz || t->khz <= m->max_tmds_khz) &&' ''
mut other_size '(!pass && (t->hact != pref->hact || t->vact != pref->vact))' '0'
mut faster_of_two 't->khz < m->t[best].khz' 't->khz > m->t[best].khz'
mut rate 'd + 50 < bd' 'd > bd + 50'
wait
for n in $NAMES; do case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in
  1) PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT";;
  0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n MISSED";;
  3) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (text not found exactly once)";;
  *) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (did not build)"; head -3 "$T/mut.$n/cc.log" 2>/dev/null;; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
