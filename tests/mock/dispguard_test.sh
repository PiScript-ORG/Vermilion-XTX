#!/bin/bash
# SPDX-License-Identifier: MIT
# dispguard_test.sh: what the boot kext lets the program that lights the monitors do to the card (kext b133,
# PhxDisplaySession.h and PhxDisplayGuard.h). NO hardware.
#   1. dispguard_test.cpp: the kext's own code on a simulated register file
#   2. how the kext is wired to it   3. mutations, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/dispguard_test.sh      (on Linux: SUITE=dispguard_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); SRC=$REPO/src/vermilion-boot
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/dispguard.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
command -v timeout >/dev/null || timeout() { shift; "$@"; }
unit() {   # unit <directory with the headers> <work dir> <compiler flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local src=$1 d=$2; shift 2; mkdir -p "$d"
  xcrun clang++ -std=c++20 "$@" -I"$src" -o "$d/unit" "$HERE/dispguard_test.cpp" 2> "$d/cc.log" || return 2
  timeout 30 "$d/unit" > "$d/unit.out" 2>&1; [ $? = 0 ]; }
unit "$SRC" "$T/u" -O1 -g -Wall -Wextra -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/unit.out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/u/unit.out"'

fn() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$SRC/$2"; }   # <first words> <file>: one function
ok root_and_debug 'fn "IOReturn IOAccelPhxNativeClient::doDisplay(" phx_display.cpp | sed -n 2,5p | tr -d " \n" | grep -q "if(!owner->debugEnabled())returnkIOReturnUnsupported;if(!privileged)returnkIOReturnNotPrivileged;"'
ok only_door '[ "$(cat "$SRC"/*.cpp | grep -c "gDisp\.run(")" = 1 ]'
ok leaves_when_closed 'fn "IOReturn IOAccelPhxNativeClient::clientClose()" phx_client.cpp | grep -q "owner->displayLeave(this)"'
ok firmware_only_then 'grep -A2 "if (fwType == kFwDmcub)" "$SRC/PhxRegGuard.h" | grep -q "return display ? kOk : kFirmware;" && grep -q "gSmuFw.load(fwType, displaySession())" "$SRC/phx_psp_smu.cpp"'
ok dal_0x14 'grep -A3 "case 0x14:" "$SRC/phx_debug.cpp" | grep -q "!owner->displayProcessor() || a->scalarInput\[1\] > 1"'
ok tmr_where_linux_has_it 'grep -q "ringMc && tmrSetUp && tmrOff != PHX_VRAM_TMR_LOW" "$SRC/phx_display.cpp"'

NAMES=
mut() {   # mut <name> <file> <text found exactly once> <replacement>
  local d=$T/mut.$1; mkdir -p "$d"; NAMES="$NAMES $1"; cp "$SRC/PhxDisplaySession.h" "$SRC/PhxDisplayGuard.h" "$SRC/PhxDisplays.h" "$d/"
  python3 -I - "$d/$2" "$3" "$4" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( unit "$d" "$d" -O0 -w; echo $? > "$d/rc" ) &
  while [ "$(jobs -rp | wc -l)" -ge 6 ]; do /bin/sleep 0.05; done; }
G=PhxDisplayGuard.h; D=PhxDisplaySession.h
mut any_register $G 'return listed(reg) || (!v && zeroOnly(reg)) ? kOk : kRegister;' 'return kOk;'
mut moved_window $G 'if (top[n] >> 31 && !window(n, top[n]))' 'if (false)'
mut moved_trace $G 'return !(top5 >> 31) || window5(top5);' 'return true;'
mut closed_counts $G '            p.top[n] = v;
            return kOk;' '            return kOk;'
mut flips_back $D 'if (macosPicture(reg)) ' 'if (false) '
mut flips_back_high $D 'reg == at || reg == at + 1' 'reg == at'
mut never_flips $D 'for (unsigned i = 0; taken && i < lit.n; i++) {
            const uint32_t at' 'for (unsigned i = 0; i < 4; i++) {
            const uint32_t at'
mut list_too_long $G 'reg >= kRegs[lo].first;' 'true;'
mut mailbox_open $G 'if (reg == 0x16273 || reg == 0x16274 || reg == 0x1628A)' 'if (false)'
mut window_anywhere $G ' && inRoom(high[n], low[n], last - first + 1ull);' ';'
mut window_unknown_address $G 'last > first && base[n] && ' 'last > first && '
mut window_one_too_long $G 'last - first + 1ull' 'last - first'
mut window_wraps $G 'mc - roomMc < roomSize && size <= roomSize - (mc - roomMc)' 'mc + size <= roomMc + roomSize'
mut window_base $G 'if (v != 0x63000000u + (n << 24))' 'if (false)'
mut trace_window $G 'if (v >> 31 && !p.window5(v))' 'if (false)'
mut start_without_queue $G 'if (!(v & 1u) && !p.queueMc)' 'if (false)'
mut never_running $G 'p.running = !(v & 1u);' ''
mut change_while_running $G '    if (p.running)
        return kState;' ''
mut queue_pointer $G 'return v ? kQueue : kOk;' 'return kOk;'
mut queue_base $G 'v == kQueueBase ? kOk : kQueue' 'true ? kOk : kQueue'
mut queue_size $G 'v == kQueueBytes ? kOk : kQueue' 'true ? kOk : kQueue'
mut queue_too_small $G 'if (end - begin < 2 * kQueueBytes)' 'if (false)'
mut queue_forgotten $G '            p.queueMc = 0;' '            ;'
mut any_interrupt $G '(v >> 28 == 1 && (cmd == 1 || cmd == 2 || cmd == 8))' 'true'
mut any_command $G '    default:
        return kCommand;
    }
    switch (sub) {' '    default:
        return kOk;
    }
    switch (sub) {'
mut any_vbios $G '        return bytes == 4 ? kOk : kCommand;
    default:
        return kCommand;' '        return bytes == 4 ? kOk : kCommand;
    default:
        return kOk;'
mut any_output $G 'if (bytes != 60 || b(0) > 4 || ' 'if (bytes != 60 || '
mut any_action $G '(b(1) != 0 && b(1) != 1 && b(1) != 7 && b(1) != 11) || ' ''
mut any_symbol_clock $G 'w[2] <= kMaxSymbol10kHz ? kOk' 'true ? kOk'
mut any_pixel_clock $G 'w[1] <= kMaxPixel100Hz ? kOk' 'true ? kOk'
mut any_stream_clock $G 'w[2] <= kMaxPixel100Hz / 100 ? kOk' 'true ? kOk'
mut chained $G 'w[0] & 0xC0FE0000u || ' ''
mut answered $G ' || (w[0] & 0x10000u && type != 6)' ''
mut backlight $G 'sub == 5 && bytes == 8 && w[1] < 4 ? kOk' 'true ? kOk'
mut two_programs $D 'if (owner && owner != who)' 'if (false)'
mut too_early $D 'if (!pl.ready || !pl.mcBase)' 'if (false)'
mut not_opened $D 'if (owner != who || !who)' 'if (false)'
mut never_leaves $D 'if (owner == who) owner = nullptr;' ''
mut refused_but_written $D '                return refuse(w, reg, v);' '                refuse(w, reg, v);'
mut command_unchecked $D 'if (const uint32_t y = command(w))' 'if (const uint32_t y = 0)'
mut command_before_start $D 'if (!cpu.running || !cpu.queueMc)' 'if (false)'
mut queue_overrun $D 'if (next == io.rd(io.ctx, kInbox1Rptr))' 'if (false)'
mut dead_card $D 'if (at >= kQueueBytes || at % kCommandBytes)' 'if (false)'
mut memory_beyond $D ' || len > pl.roomSize - a)' ')'
mut memory_while_running $D 'if (cpu.running)                      // from then on' 'if (false) //'
mut dark_anywhere $D 'if (!room || !b || ' 'if (!b || '
mut dark_while_drawn $D 'phx_display_overlap(a, b, d.a, phx_display_bytes(&d)) || ' ''
mut dark_back_buffer $D ' || (d.b && phx_display_overlap(a, b, d.b, phx_display_bytes(&d))))' ')'
mut other_pipe $D ' || x.pipe != y.pipe)' ')'
mut fewer $D 't.n < lit.n || ' ''
mut new_unchecked $D 'phx_displays_not_lit(t, taken ? lit.n : 0,' 'phx_displays_not_lit(t, 4,'
mut flipped_refused $D 'phx_displays_not_lit(t, taken ? lit.n : 0,' 'phx_displays_not_lit(t, 0,'
mut metadata_any $G '(!v && zeroOnly(reg))' 'zeroOnly(reg)'
mut metadata_none $G ' || (!v && zeroOnly(reg))' ''
mut metadata_hdmi_dp $G ' && dig != 3 && dig != 4;' ' && dig != 3;'
mut watermark_room $D ' || len > pl.watermarkSize)' ')'
mut table_unchecked $D ' || (notLit = phx_displays_not_lit(t, taken ? lit.n : 0, io.rd, io.ctx))' ''
mut table_moves $D 'if (taken && (notLit = moved(*t)))' 'if (false)'
mut table_size $D 'len != sizeof(struct phx_displays)' 'false'
wait; caught=0; total=0
for n in $NAMES; do total=$((total + 1)); r=$(cat "$T/mut.$n/rc" 2>/dev/null)
  case "$r" in 1) caught=$((caught + 1)); echo "CAUGHT  $n";; 2) echo "BAD     $n: does not compile ($(grep -m1 error "$T/mut.$n/cc.log"))";; 3) echo "BAD     $n: text not found exactly once";; *) echo "MISSED  $n";; esac; done
ok mutations "[ $caught = $total ]"
echo "RESULT: $PASSN passed, $FAILN failed ($caught of $total mutations caught)"; [ $FAILN = 0 ]
