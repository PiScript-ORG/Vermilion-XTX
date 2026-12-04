#!/bin/bash
# SPDX-License-Identifier: MIT
# tmr_test.sh (HANDOFF 13.4): host test of bringup_navi31.sh's toc_tmr (extracted with its constants; nothing else of the
# script runs: no shutdown, no phxctl). P is a stub that answers `phxctl vram <off> 1` in phxctl.c's exact format
# ("\nvram+0x%08x:" then " %08x" per dword) with the dword $VAL, or $VRAMOUT verbatim; it records the offset asked for.
set -u
S=${S:-$(cd "$(dirname "$0")/../../.." && pwd)/tools/phxctl/bringup_navi31.sh}
eval "$(sed -n '/^RING_OFF=/p; /^TMR_SIZE=/p; /^TMR_CAP=/p' "$S")"
eval "$(sed -n '/^tmr_log(){/p; /^toc_tmr(){/,/^  fi; }$/p' "$S")"
type toc_tmr >/dev/null 2>&1 || { echo "tmr_test: no toc_tmr in $S" >&2; exit 2; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export PHX_ROOT=$T
P(){ echo "$*" >>"$T/calls"; if [ -n "${VRAMOUT:-}" ]; then echo "$VRAMOUT"; else printf '\nvram+0x%08x: %s\n' "$(( $2 ))" "$VAL"; fi; }
pass=0; fail=0
chk(){ if [ "$2" = "$3" ]; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL $1: got '$2' want '$3'"; fi; }
# case <name> <dword or ""> <VRAMOUT or ""> <want rc> <want TMR_SIZE after> <want message ERE>
run(){ local out rc; TMR_SIZE=0x1300000; VAL=$2; VRAMOUT=$3; : >"$T/calls"
  out=$(toc_tmr; echo "rc=$? size=$TMR_SIZE"); rc=$(echo "$out" | sed -n 's/^rc=\([0-9]*\) .*/\1/p')
  chk "$1 rc" "$rc" "$4"; chk "$1 size" "$(echo "$out" | sed -n 's/.* size=//p')" "$5"
  echo "$out" | grep -Eq -- "$6" && pass=$((pass+1)) || { fail=$((fail+1)); echo "FAIL $1 message: $out"; }
  chk "$1 asks resp.tmr_size" "$(cat "$T/calls")" "vram 0x3004370 1"
  chk "$1 fwaddr.log" "$(tail -1 "$T/fwaddr.log" 2>/dev/null)" "$(echo "$out" | grep '^TMR: ')"; }
run same        01300000 "" 0 0x1300000 'asks for 0x1300000 bytes .*as on the reference XT$'
run page_up     012ff001 "" 0 0x1300000 'as on the reference XT$'
run smaller     01200000 "" 0 0x1200000 'asks for 0x1200000 bytes .*not the reference XT.s 0x1300000: using the PSP.s size'
run at_cap      01400000 "" 0 0x1400000 'asks for 0x1400000 bytes .*using the PSP.s size'
run over_cap    01400001 "" 1 0x1300000 'asks for 0x1401000 bytes .*more than the 0x1400000 .*stopping'
run huge        ffffffff "" 1 0x1300000 'asks for 0x100000000 bytes .*stopping'
run zero        00000000 "" 0 0x1300000 'no size in the LOAD_TOC response .*keeping 0x1300000'
run read_error  ""       "vram read error 0xe00002c2" 0 0x1300000 'no size .*vram read error 0xe00002c2.*keeping 0x1300000'
run garbage     ""       "vram+0x03004370: 0130000" 0 0x1300000 'no size in the LOAD_TOC response'
run no_output   ""       " " 0 0x1300000 'no size in the LOAD_TOC response'
# the stop takes the bring-up down: the call site is `toc_tmr || exit 1`, right after LOAD_TOC passed psp_ok
grep -q '^  toc_tmr || exit 1$' "$S" && grep -B1 '^  toc_tmr || exit 1$' "$S" | grep -q 'psp_die LOAD_TOC' && pass=$((pass+1)) || { fail=$((fail+1)); echo "FAIL call site"; }
# and SETUP_TMR uses the size it leaves (the first SETUP_TMR after it)
sed -n '/^  toc_tmr || exit 1$/,$p' "$S" | grep -m1 'P raw 0x5 ' | grep -q '\$TMR_SIZE' && pass=$((pass+1)) || { fail=$((fail+1)); echo "FAIL SETUP_TMR does not use TMR_SIZE"; }
echo "tmr_test: $pass passed, $fail failed"; [ $fail = 0 ]
