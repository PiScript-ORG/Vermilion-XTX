#!/bin/bash
# host test of bringup_navi31.sh's psp_ok / psp_die / L (extracted; nothing else of the script runs: no shutdown, no phxctl)
set -u
S=${S:-$(cd "$(dirname "$0")/../../.." && pwd)/tools/phxctl/bringup_navi31.sh}
eval "$(sed -n '/^psp_ok(){/p; /^psp_die(){/p; /^L(){/,/psp_die "LOAD_IP_FW/p' "$S")"
PHX_ROOT=$(mktemp -d); pass=0; fail=0
chk(){ if [ "$2" = "$3" ]; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL $1: got $2 want $3"; fi; }
psp_ok "raw cmd 0x20 -> kr 0x00000000  status 0x00000000  1200 us  resp 0x00000000 0x00000000"; chk ok0 $? 0
psp_ok "raw cmd 0x5 -> kr 0x00000000  status 0x0000000a  900 us  resp 0x0 0x0"; chk nonzero_status_logged_only $? 0
psp_ok "raw cmd 0x5 -> kr 0x00000000  status 0xffffffff  5000000 us  resp 0x0 0x0"; chk fence_timeout $? 1
psp_ok "loadfw x -> kr 0xe00002d8  status 0x00000000  0 us"; chk iokit_refused $? 1
psp_ok "psp create -> kr 0x00000000  C2PMSG_64 0x80000000  ring MC 0x8003000000  region-zero 1  wptr 0x0"; chk ring_ok $? 0
psp_ok "psp create -> kr 0xe00002d6  C2PMSG_64 0x00000000  ring MC 0x0  region-zero 1  wptr 0x0"; chk ring_timeout $? 1
psp_ok ""; chk no_output $? 1
P(){ echo "loadfw $2[0x100:+17408] fwtype $5 @fwbuf+0x40000 -> kr 0x00000000  status ${STATUS}  1 us  fw_addr 0x0000000000000000"; }
STATUS=0x00000000; ( L f 256 17408 71 0x040000 >/dev/null ); chk L_ok $? 0
STATUS=0xffffffff; out=$( L f 256 17408 71 0x040000 ); chk L_timeout_exits $? 1
case "$out" in *"PSP LOAD_IP_FW (fw type 71) failed or timed out"*) pass=$((pass+1));; *) fail=$((fail+1)); echo "FAIL message: $out";; esac
grep -c loadfw "$PHX_ROOT/fwaddr.log" | { read n; chk fwaddr_log_kept "$n" 2; }
rm -rf "$PHX_ROOT"; echo "psp_ok_test: $pass passed, $fail failed"; [ $fail = 0 ]
