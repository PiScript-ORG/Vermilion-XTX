#!/bin/bash
# SPDX-License-Identifier: MIT
# regguard_test.sh (kext b128, the card guard): no tool, script or typo can write a register that no tool needs, among them
# everything that leads to the card's BIOS chip, voltages, power limits, thermal limits and fan. NO hardware.
#   1. regguard_test.cpp: the kext's own writeReg, pspRaw, loadIpFw and doDbgSmu, cut out of the source (not copied), on
#      the simulated card of fakecard/; the registers the tools write are read out of the tools (regguard_regs.py)
#   2. the real scripts and tools, start to end, on that card: the guard must not get in their way
#   3. source checks: there is no way around the guarded functions
#   4. mutations, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/regguard_test.sh      (on Linux: SUITE=regguard_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); SRC=$REPO/src/vermilion-boot
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/regguard.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
. "$HERE/fakecard/fakecard.sh"
FILES="PhxRegGuard.h PhxNativeABI.h phx_core.cpp phx_psp_smu.cpp phx_debug.cpp phx_globals.cpp phx_client.cpp"

# --- 1. the functions themselves
unit() {   # unit <kext source> <work dir> <compiler flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local src=$1 d=$2; shift 2; mkdir -p "$d/card" && fc_extract "$src" "$d" > "$d/cc.log" 2>&1 || return 2
  xcrun clang++ $FC_ARCH -std=c++17 -O1 "$@" -I"$d" -I"$HERE" -I"$FC_DIR" -I"$src" -o "$d/t" "$HERE/regguard_test.cpp" 2> "$d/cc.log" || return 2
  FAKE=$d/card "$d/t" "$T/regs.txt" > "$d/out" 2>&1; }
python3 "$HERE/regguard_regs.py" "$REPO" > "$T/regs.txt"; rc=$?
ok registers_read '[ $rc = 0 ] && [ "$(wc -l < "$T/regs.txt")" -gt 300 ]'
unit "$SRC" "$T/u" -g -Wall -Wextra -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/u/out"'

# --- 2. the real start-up and power-saving scripts, then the real mesboot, on a cold card
fc_build "$T"; ok fakecard_builds '[ $? = 0 ]'
none_refused() { ! grep -q "refused" "$FAKE/log"; }
fc_world; fc navi31_up.sh; fc_end   # the temperature guard it leaves behind would go on writing to the log
ok startup_runs '[ $RC = 0 ] && echo "$OUT" | grep -q "navi31 up: compute + gfx queues ready"'
ok startup_not_refused 'none_refused && [ "$(grep -c "^wreg" "$FAKE/log")" -ge 60 ] && [ "$(grep -c "^smn 0x507a4" "$FAKE/log")" = 6 ] && [ "$(grep -c "^loadfw" "$FAKE/log")" = 27 ]'
for s in "sdma_idle.sh" "gfx_cg.sh on" "gfx_cg.sh off" "uclk.sh levels" "uclk.sh pin 456" "uclk.sh unpin"; do fc $s; ok "script_$(echo "$s" | tr ' .' '__')" '[ $RC = 0 ] && none_refused'; done
fc uclk.sh pin 1301; ok uclk_ceiling '[ $RC = 2 ] && ! grep -q "smu 0x1b 0x20515" "$FAKE/log"'
for s in "gart mc" mes "kiqres mc" "schedkiq mc" "cs mc ADOPT" "gfxq mc" dcnflip "dcnpaint secs=0"; do
  "$T/mesboot.real" $s > "$T/m.out" 2>&1; rc=$?; ok "mesboot_$(echo "$s" | tr ' =' '__')" '[ $rc = 0 ] && none_refused'; done

# what a person at the prompt gets for a refused write: exit 1, the reason, and nothing on the card (loadfw had copied its
# piece into the card's staging memory by then: "stage", which starts nothing)
: > "$FAKE/log"
bad() { fc_ctl "$@"; ok "refused_$(echo "${*#"$T/"}" | tr ' .' '__')" '[ $RC = 1 ] && echo "$OUT" | grep -q "refused by the kext" && ! grep -Ev "^(kext: PhxBringup: refused|stage )" "$FAKE/log"'; }
bad wreg 0x160b3 3; bad wreg 0x168ea 0x9f; bad wreg 0x1668b 0; bad wreg 0xbaed 0; bad wreg 0xe 0x59a08; bad wreg 0x16063 0x04800000
bad raw 0x22 1 0 0 0 0 0; bad raw 0xb 0x16601 0; bad loadfw "$T/fw.bin" 0 4096 73 0; bad loadfw "$T/fw.bin" 0 4096 18 0; bad smu 0x1b 0x20bb8; bad smu 0x10009 0x2ffff; bad smu 0x32 500; bad smu 0x13 9
fc_ctl smu 0x2 0; ok smu_exit_0 '[ $RC = 0 ]'
SIM_FAIL="smu 0x2" fc_ctl smu 0x2 0; ok smu_no_answer_exit_1 '[ $RC = 1 ]'
SIM_READ_ERROR=1 fc_ctl regs 0x16091; ok unreadable_exit_1 '[ $RC = 1 ] && echo "$OUT" | grep -q "(error)"'
: > "$FAKE/log"; fc_ctl loadfw "$T/fw.bin" 699000 4096 8 0; ok short_file_not_sent '[ $RC = 1 ] && ! grep -q "^loadfw" "$FAKE/log" && echo "$OUT" | grep -q "nothing was sent"'

# --- 3. no way around it (comments left out)
code() { sed -E 's://.*$::' "$@"; }
ok write_only_guarded '[ "$(code "$SRC"/*.cpp | grep -c "writeReg(")" = 3 ] && fc_body "IOReturn IOAccelPhxNativeClient::doDbgWriteReg(" "$SRC/phx_debug.cpp" | grep -q "owner->writeReg("'   # declared, defined, one caller
ok psp_commands_known '[ "$(code "$SRC"/*.cpp | grep -c "pspRunCmd(")" = 7 ]'   # declared, defined; pspSubmit, loadIpFw, two in pspCtl, pspRaw
ok smu_senders_known '[ "$(code "$SRC/phx_debug.cpp" | grep -c "owner->smuMessage(")" = 1 ] && [ "$(code "$SRC/phx_debug.cpp" | grep -c "owner->dalMessage(")" = 1 ]'
ok no_switch '! grep -iE "sysctl|boot-arg|PE_parse|debugEnabled" "$SRC/PhxRegGuard.h" | grep -qv "^//" && grep -A2 "phxregguard, CTLTYPE_STRING" "$SRC/phx_sysctl.cpp" | grep -q "CTLFLAG_RD |"'
ok sysctl_registered 'grep -q "sysctl_register_oid(&sysctl__debug_phxregguard)" "$SRC/phx_client.cpp" && grep -q "sysctl_unregister_oid(&sysctl__debug_phxregguard)" "$SRC/phx_core.cpp"'
ok mesboot_stops 'grep -A3 "kr == kIOReturnNotPermitted" "$REPO/tools/phxctl/mesboot.c" | grep -q "exit(4);"'
# the guard asks for no clock that the kext refuses, and the other way round nothing is open that it does not use
c_enum() { sed -nE "s/^ *$1 = ([0-9xF]+),.*/\1/p" "$REPO/tools/phxctl/gputemp.h"; }
ok brake_clocks_agree 'grep -q "kSetSoftMax = 0x1A, kGfxMinMHz = $(c_enum GPU_CLOCK_MIN), kGfxTopMHz = $(c_enum GPU_CLOCK_TOP), kNoLimit = $(c_enum GPU_CLOCK_FREE);" "$SRC/PhxRegGuard.h"'
ok console_first 'fc_body "IOReturn PhxBringup::fwStage(" "$SRC/phx_psp_smu.cpp" | grep -n "consoleFits()\|volatile uint8_t \*dst" | head -1 | grep -q consoleFits'
ok tmr_placed 'grep -A3 "tmrOff = phxguard::tmrOffset(rreg(PHX_NBIO_CONFIG_MEMSIZE));" "$SRC/phx_psp_smu.cpp" | grep -q "tmrOff = PHX_VRAM_TMR_LOW;"'
ok build_129 '[ "$(sed -n "s/^#define PHX_KEXT_BUILD \([0-9]*\)u.*/\1/p" "$SRC/PhxBringup.cpp")" -ge 129 ]'

# --- 4. mutations: up to four at a time, each in its own copy
NAMES=
mut() {   # mut <name> <file> <text found exactly once> <replacement>
  local d=$T/mut.$1 f; mkdir -p "$d/src"; NAMES="$NAMES $1"
  for f in $FILES; do cp "$SRC/$f" "$d/src/"; done
  python3 - "$d/src/$2" "$3" "$4" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( unit "$d/src" "$d" -w; echo $? > "$d/rc"; rm -rf "$d/card" "$d/t" "$d/src" ) &
  room 5; }
G=PhxRegGuard.h
mut open_mp0_thm_smuio $G '{0x1A8EE, 0x1A8F0},' '{0x16000, 0x1A8F0},'
mut open_clk $G '{0x1A8EE, 0x1A8F0},' '{0x1A8EE, 0x1BFFF},'
mut open_imu_rlc $G '{0x0EC48, 0x0EC49},' '{0x0E000, 0x0EFFF},'
mut open_rlc_smu $G '{0x0EC48, 0x0EC49},' '{0x0EC48, 0x0EE0F},'
mut open_i2c $G '{0x04FEA, 0x051E1},' '{0x04FEA, 0x05377},'
mut open_nbio $G '{0x00DE0, 0x00DE0},' '{0x00D20, 0x00F1F},'
mut open_one_more $G '{0x0F8BA, 0x0F8BA},' '{0x0F8BA, 0x0F8BB},'
mut no_sdma1 $G '    {0x0F8BA, 0x0F8BA},   // SDMA1_F32_CNTL
' ''
mut no_didt $G '    {0x0B900, 0x0B90D},' '    {0x0B90E, 0x0B90E},'
mut no_edc $G '    {0x0BAC0, 0x0BBCF},' '    {0x0BBCF, 0x0BBCF},'
mut limiters_ignored $G 'return inAny(kLimiters, reg) ? kLimiter : kOk;' 'return kOk;'
mut range_end_open $G 'reg <= r[i].last' 'reg <= r[i].last + 1'
mut boot_running $G 's.sosAlive != 0 || ' ''
mut boot_busy $G ' || s.bootMailbox != kBlReady' ''
mut boot_error_bit $G 's.bootMailbox != kBlReady' '!(s.bootMailbox & kBlReady)'
mut boot_any_command $G 'return value == kBlLoadKdb ||' 'return value != 1 ||'
mut boot_any_buffer $G 's.stageBuf1M && value == s.stageBuf1M' 'true'
mut boot_no_buffer $G 's.stageBuf1M && value == s.stageBuf1M' 'value == s.stageBuf1M'
mut smn_any_index $G 'return isDoorbellEntry(value) ? kOk : kSmnTarget;' 'return kOk;'
mut smn_any_data $G 'return isDoorbellEntry(s.smnIndex) ? kOk : kSmnTarget;' 'return kOk;'
mut smn_seven $G 'kDoorbellEntries = 6;' 'kDoorbellEntries = 7;'
mut smn_unaligned $G '!(smnBytes & 3u) && ' ''
mut smn_not_rewritten phx_core.cpp 'if (reg == phxguard::kSmnDataReg)' 'if (false)'
mut smn_old_index_kept phx_core.cpp 'gSmnIndex = why == phxguard::kOk ? value : 0;' 'if (why == phxguard::kOk) gSmnIndex = value;'
mut hdp_any_value $G 's.hdpRemap == reg * 4 && value == 0' 's.hdpRemap == reg * 4'
mut hdp_anywhere $G 'mayBeHdpFlush(reg) && s.hdpRemap == reg * 4 && value == 0' 'mayBeHdpFlush(reg) && value == 0'
mut hdp_room_ignored $G 'constexpr bool mayBeHdpFlush(uint32_t reg) { return inAny(kHdpFlushRoom, reg); }' 'constexpr bool mayBeHdpFlush(uint32_t) { return true; }'
mut refused_still_written phx_core.cpp 'if (why == phxguard::kOk) {' 'if (true) {'
mut write_not_checked phx_core.cpp 'const uint32_t why = phxguard::regWrite(reg, value, g);' 'const uint32_t why = phxguard::kOk;'
mut raw_any_command $G '    return kPspCommand;
}' '    return kOk;
}'
mut raw_not_checked phx_psp_smu.cpp 'r = why == phxguard::kOk ? pspRunCmd(cmdId, words, 6, out)' 'r = true ? pspRunCmd(cmdId, words, 6, out)'
mut tmr_cap phx_psp_smu.cpp ' || size > PHX_VRAM_TMR_CAP' ''
mut tmr_pages phx_psp_smu.cpp ' || (size & 0xFFFu)' ''
mut tmr_low $G '(memMiB / 32 - 1) << 25' '(memMiB / 32 - 2) << 25'
mut tmr_too_high $G '(memMiB / 32 - 1) << 25' '(memMiB / 32) << 25'
mut tmr_any_size $G 'memMiB <= 24576 && ' '' 
mut toc_size $G ' && w[2] <= l.stageSize - (mc - l.stageMc)' ''
mut toc_place $G 'mc >= l.stageMc && mc - l.stageMc < l.stageSize && ' ''
mut fw_power_table $G '{71, 72},' '{71, 73},'
mut soc_clock_set $G 'return id == 0x0B || id == 0x0C ? kOk : kSmuMessage;' 'return kOk;'
mut display_fw_always $G 'return display ? kOk : kFirmware;' 'return kOk;'
mut display_message_always phx_debug.cpp '!owner->displayProcessor() || ' ''
mut fw_any $G 'if (!inAny(kFwTypes, fwType))' 'if (false)'
mut fw_not_checked phx_psp_smu.cpp '} else if (why != phxguard::kOk) {' '} else if (false) {'
mut smu_fw_twice $G 'if (fwType == kFwSmu) allowed = false;' '(void)fwType;'
mut smu_fw_any_card $G 'return fwType != kFwSmu || allowed ?' 'return true ?'
mut smu_fw_any_command $G 'reg == kC2pmsg35 && value == kBlLoadSos' 'reg == kC2pmsg36'
mut smu_table_9 $G 'table >= 9 ?' 'table >= 10 ?'
mut smu_table_unchecked phx_debug.cpp 'if (const uint32_t why = gSmuTables.ask(a->scalarInput[1]))' 'if (const uint32_t why = 0)'
mut smu_table_early $G 'high && low ? kOk' 'true ? kOk'
mut smu_table_half $G 'high && low ? kOk' 'high || low ? kOk'
mut smu_table_other_address $G 'kSmuAddrLow = 0x0F;' 'kSmuAddrLow = 0x11;'
mut smu_table_no_answer phx_debug.cpp 'if (r == kIOReturnSuccess && resp == 1)' 'if (true)'
mut smu_table_failed phx_debug.cpp 'if (r == kIOReturnSuccess && resp == 1)' 'if (r == kIOReturnSuccess)'
mut smu_refusal_silent phx_debug.cpp 'const auto refuse = [a](uint32_t why = phxguard::kSmuMessage) {' 'const auto refuse = [a](uint32_t why = phxguard::kSmuMessage) { if (why) return kIOReturnNotPermitted;'
mut uclk_ceiling $G 'clk == kClkUclk && mhz <= kUclkMaxMHz ? kOk' 'clk == kClkUclk ? kOk'
mut uclk_max $G 'kUclkMaxMHz = 1300;' 'kUclkMaxMHz = 1301;'
mut console_any_size $G 'rows <= ringOff / rowBytes' 'true'
mut console_rounded $G 'rows <= ringOff / rowBytes' 'rows <= ringOff / rowBytes + 1'
mut brake_too_low $G 'kGfxMinMHz = 500,' 'kGfxMinMHz = 0,'
mut brake_too_high $G 'kGfxTopMHz = 3300,' 'kGfxTopMHz = 3301,'
mut brake_any $G 'mhz <= kGfxTopMHz) ||' 'mhz <= 0xFFFFu) ||'
mut brake_not_off $G ' || mhz == kNoLimit) ? kOk' ') ? kOk'
mut brake_minimum $G 'return msg == kSetSoftMax && ' 'return '
mut brake_other_clock $G 'if (clk == kClkGfx)' 'if (clk <= 1)'
mut clock_any $G 'msg <= 0x1C && clk == kClkUclk && ' 'msg <= 0x1C && '
mut clock_unchecked phx_debug.cpp 'if (phxguard::smuClock(a->scalarInput[0], a->scalarInput[1]) != phxguard::kOk)' 'if (false)'
mut dal_ceiling $G '(arg & 0xFFFFu) <= c.mhz' 'true'
mut dispclk_ceiling $G '{8 /* DISPCLK */, 1950}' '{8 /* DISPCLK */, 2200}'
mut dal_unchecked phx_debug.cpp 'if (phxguard::dalClock(id, a->scalarInput[1]) != phxguard::kOk)' 'if (false)'
mut dal_power_table phx_debug.cpp 'if (a->scalarInput[1] != 2)' 'if (a->scalarInput[1] > 2)'
mut smu_power_limit phx_debug.cpp '    case PHX_PPSMC_RunDcBtc:
' '    case PHX_PPSMC_RunDcBtc: case 0x32u:
'
wait
for n in $NAMES; do case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in
  1) PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT";;
  0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n MISSED";;
  3) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (text not found exactly once)";;
  *) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (did not build)"; sed 's/^/        /' "$T/mut.$n/cc.log" 2>/dev/null | head -5;; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
