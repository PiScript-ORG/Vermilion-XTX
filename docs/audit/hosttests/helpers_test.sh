#!/bin/bash
# host test of uclk.sh pin (argument check) and gfx_cg.sh (RLC safe mode left on every exit), with a stub phxctl and sudo
set -u
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir -p "$T/bin"
cat >"$T/bin/sudo" <<'S'
#!/bin/sh
[ "$1" = -n ] && shift; [ "$1" = -E ] && shift; exec "$@"
S
cat >"$T/phxctl" <<'S'
#!/bin/sh
# stub: logs every call; regs answers 0x0; STUB_FAIL_RD=<reg>: that read fails as phxctl does without the kext (stderr, exit 1)
echo "$*" >>"$STUB_LOG"
case "$1" in
  regs) for r in "$@"; do [ "$r" = regs ] && continue
          if [ "$r" = "${STUB_FAIL_RD:-}" ]; then echo "PhxBringup service not found" >&2; exit 1; else echo "$r: 0x00000000"; fi; done ;;
  wreg) echo "wreg $2 = $3 -> kr 0x00000000  readback 0x0" ;;
  smu) echo "smu msg $2 arg $3 -> resp 0x01 (OK)" ;;
esac
S
chmod +x "$T/bin/sudo" "$T/phxctl"; export PATH="$T/bin:$PATH" PHXCTL="$T/phxctl" STUB_LOG="$T/log"
pass=0; fail=0; chk(){ if [ "$2" = "$3" ]; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL $1: got '$2' want '$3'"; fi; }
R=$(cd "$(dirname "$0")/../../.." && pwd); U=${U:-$R/tools/phxctl/uclk.sh}; C=${C:-$R/tools/phxctl/gfx_cg.sh}
pinarg(){ : >"$STUB_LOG"; sh "$U" pin "$1" >/dev/null 2>&1; echo "$?:$(grep '^smu' "$STUB_LOG" | awk '{print $3}')"; }
chk pin_456   "$(pinarg 456)"   "0:$(( (2 << 16) | 456 ))"
chk pin_99999 "$(pinarg 99999)" "2:"          # would be (3 << 16) | 34463: an FCLK hard min
chk pin_0456  "$(pinarg 0456)"  "2:"          # octal 302
chk pin_word  "$(pinarg '456 MHz')" "2:"
chk pin_65535 "$(pinarg 65535)" "0:$(( (2 << 16) | 65535 ))"
# gfx_cg.sh on with a failing read of CP_INT_CNTL (0x3049) under set -e: the last write to RLC_SAFE_MODE must be 1 (exit)
: >"$STUB_LOG"; STUB_FAIL_RD=0x3049 sh "$C" on >/dev/null 2>&1; rc=$?
chk cg_fail_rc "$([ $rc != 0 ] && echo nonzero)" nonzero
chk cg_fail_safe_exit "$(grep '^wreg 0xa980' "$STUB_LOG" | tail -1)" "wreg 0xa980 1"
: >"$STUB_LOG"; sh "$C" on >/dev/null 2>&1; rc=$?
chk cg_ok_rc $rc 0; chk cg_ok_safe_exit "$(grep '^wreg 0xa980' "$STUB_LOG" | tail -1)" "wreg 0xa980 1"
# the kext refuses a read: phxctl prints "(error)" and 0 (the RMW then cleared every other bit of the register)
sed -i 's|then echo "PhxBringup service not found" >\&2; exit 1; else|then if [ -n "${STUB_ERRTXT:-}" ]; then echo "$r: (error) 0x00000000"; else echo "PhxBringup service not found" >\&2; exit 1; fi; else|' "$T/phxctl"
: >"$STUB_LOG"; STUB_ERRTXT=1 STUB_FAIL_RD=0x3049 sh "$C" on >/dev/null 2>&1
chk cg_errtxt_no_clobber "$(grep -c '^wreg 0x3049' "$STUB_LOG")" 0
chk cg_errtxt_safe_exit "$(grep '^wreg 0xa980' "$STUB_LOG" | tail -1)" "wreg 0xa980 1"
echo "helpers_test: $pass passed, $fail failed"; [ $fail = 0 ]
