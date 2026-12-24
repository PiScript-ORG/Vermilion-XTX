#!/bin/bash
# SPDX-License-Identifier: MIT
# heads_test.sh: up to four heads from the table of the monitors src/display-core lit. NO hardware.
#   1. heads_test.cpp: phxheads.h (mode, timing, EDID, back buffer, publishing in order), phxhead.h's registers and AGDC list,
#      phxrotate.h on every head, phxsurfmap.h with the Metal plugin's nvmtl_headmap.h (which frames may reach HUBP0)
#   2. the glue: every older display engine asks before its first access (heads_engines.py), and source checks of PhxAccel
#   3. mutations of the headers, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/heads_test.sh      (on Linux: SUITE=heads_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); B=$REPO/src/vermilion-boot; A=$REPO/src/vermilion-accel/accel; P=$REPO/src/metal-plugin
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/heads.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
command -v timeout >/dev/null || timeout() { shift; "$@"; }
tree() { mkdir -p "$1/src/vermilion-accel/accel" "$1/src/vermilion-boot" "$1/src/metal-plugin"   # the headers where they include each other
  cp "$A"/phx*.h "$1/src/vermilion-accel/accel/"; cp "$B"/PhxDisplays.h "$B"/PhxEdid.h "$1/src/vermilion-boot/"; cp "$P/nvmtl_headmap.h" "$1/src/metal-plugin/"; }
unit() {   # unit <tree> <compiler flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local d=$1; shift
  xcrun clang++ -std=c++17 -O1 "$@" -I"$d/src/vermilion-accel/accel" -I"$d/src/metal-plugin" -o "$d/unit" "$HERE/heads_test.cpp" 2> "$d/cc.log" || return 2
  timeout 20 "$d/unit" > "$d/unit.out" 2>&1; [ $? = 0 ]; }
tree "$T/u"; unit "$T/u" -g -Wall -Wextra -Wno-unused-const-variable -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/unit.out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/u/unit.out"'

# ---- the boot kext: once Display Core has the outputs, no older engine touches them
python3 -I "$HERE/heads_engines.py" "$B" > "$T/eng"; rc=$?; sed 's/^/  /' "$T/eng"; ok engines_ask_first '[ $rc = 0 ]'
ok ask_means_display_core 'grep -q "^static bool p2Up() { return gPhx && !gPhx->displayCoreOwns() && " "$B/phx_pipe2.cpp"'
ok owns_session_and_after 'grep -q "bool displayCoreOwns() const { return displaysLit() || displaySession(); }" "$B/phx_classes.cpp"'
ok watch_fix_refused 'grep -q "if (v == 2 && gPhx->displayCoreOwns()) return EPERM;" "$B/phx_dpwatch.cpp"'
ok hotplug_refused 'grep -q "if (v == phxhpd::kLvlHead1 && gPhx->displayCoreOwns()) return EPERM;" "$B/phx_hpd.cpp"'
for f in phx_pipe2:p2Up phx_dpwatch:p2Up phx_classes:displayCoreOwns; do   # the checker sees a lost question
  d=$T/eng.${f%:*}; mkdir "$d"; cp "$B"/phx_*.cpp "$d/"; sed -i.bak "s/${f#*:}()/yes()/" "$d/${f%:*}.cpp"
  python3 -I "$HERE/heads_engines.py" "$d" >/dev/null; rc=$?; ok "mut_ask_${f%:*}" '[ $rc = 1 ]'; done

# ---- PhxAccel
F=$A/phxfb.cpp; N=$A/nvrm-accel.cpp
fn() { awk -v f="$1" '!p && index($0, f) && !/;$/ {p = 1; match($0, /^ */); e = substr($0, 1, RLENGTH) "}"} p {print} p && $0 == e {exit}' "$2"; }   # one function
ok no_head1_globals '! grep -qE "gHead1(State|Online|VramOff|Scan|PipeRefresh|Locked|EdidSrc|EdidWhy)|gHead0Online" "$F" "$A"/phxhotplug*.cpp'
ok registers_by_pipe '! grep -qE "(pipeRegs|flipRegs|otgRegs)\(fHead\)" "$F" && [ "$(grep -c "0x5100u" "$F")" = 0 ] && [ "$(grep -c "phxhead::kMinRegs \* 4" "$F")" = 4 ]'
ok table_before_edid '[ "$(grep -n "takeTable(fBase" "$F" | cut -d: -f1)" -lt "$(grep -n "^    loadEdid();   // before IOFramebuffer::start" "$F" | cut -d: -f1)" ]'
ok table_checked 'fn "void PhxAMDFB::takeTable" "$F" | tr -d "\n" | grep -q "phxheads::unusable(.*return;.*__atomic_store_n(&gTable,"'
ok one_mode_no_switch 'fn "bool PhxAMDFB::startHead" "$F" | grep -q "if (gHead1Modes && !fEntry)" && grep -q "fEntry ? nullptr : copyBringup(\"phx-pipe0-mode-fn\")" "$F"'
ok next_needs_the_one_before 'fn "bool PhxAMDFB::startHead" "$F" | grep -q "hole = !gHeads\[head - 1\]" && fn "bool PhxAMDFB::startHead" "$F" | grep -q "taken || hole) { state = -2;"'
ok up_is_last 'fn "bool PhxAMDFB::startHead" "$F" | grep -A9 "headsSet(head, this);" | grep -q "^    state = 1;"'
ok no_offline_with_table 'fn "int phxFbSetHeadOnline" "$F" | grep -q "if (gTable) return EPERM;" && [ "$(grep -c "|| gTable) return EPERM;" "$A/phxhotplug0.cpp")" = 2 ]'
ok head2_refused_with_table 'fn "static int phxhead2_sysctl" "$N" | grep -q "if (phxFbTableHeads()) return EPERM;"'
ok nubs_have_a_place 'fn "bool makeNub" "$N" | tr -d "\n" | grep -q "setLocation(loc);.*phxFbHeadState(i, true);.*attach(fPCI).*registerService();"'
ok root_only 'fn "static int phxheads_sysctl" "$N" | grep -q "proc_suser" && fn "static int phxheadsFlipSysctl" "$F" | grep -q "proc_suser"'
G=$P/nvmtl_headmap_gate.c
ok gate_reads_the_heads 'grep -q "sysctlbyname(\"debug.phxheads\"" "$G" && grep -q "sysctlbyname(\"debug.nvaccel_heads_published\"" "$G" && grep -q "nvmtl_hm_decide(s, mode, v, atomic_load(&nvmtl_hm_heads_v))" "$G" && grep -q "nvmtl_hm_effective(nvmtl_hm_mode_parse(exists, buf), (unsigned)tab)" "$G"'

NAMES=
mut() {   # mut <name> <header> <text found exactly once> <replacement>
  local d=$T/mut.$1 f; NAMES="$NAMES $1"; tree "$d"; f=$(find "$d/src" -name "$2")
  python3 -I - "$f" "$3" "$4" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( unit "$d" -w; echo $? > "$d/rc" ) &
  while [ "$(jobs -rp | wc -l)" -ge "${PAR:-3}" ]; do /bin/sleep 0.05; done; }
H=phxheads.h
mut grow_unchecked $H 'now.n <= t.n || phx_displays_wrong(&now, barLen)' 'now.n <= t.n'
mut grow_pipe $H 'if (x.pipe != y.pipe || ' 'if ('
mut grow_moves $H ' || x.a != y.a || x.b != y.b) return false;' ') return false;'
mut grow_size $H 'x.width != y.width || ' ''
mut grow_entries $H 'for (uint32_t i = t.n; i < now.n; i++) t.d[i] = now.d[i];' ''
mut table_unchecked $H 'if (const char *why = phx_displays_wrong(&t, barLen)) return why;' ''
mut console_elsewhere $H 'if (off) return' 'if (0) return'
mut console_width $H 'd.width != w || ' ''
mut console_height $H 'd.height != h || ' ''
mut console_pitch $H ' || d.pitch != pitch)' ')'
mut clock_unit $H 'static_cast<uint64_t>(d.khz) * 1000u, d.width' 'static_cast<uint64_t>(d.khz) * 100u, d.width'
mut front_porch $H 'd.htotal - d.width, d.hfp, d.hsync, d.height' 'd.htotal - d.width, d.hsync, d.hfp, d.height'
mut polarity $H '(d.flags & PHX_DISPLAY_HPOS) != 0, (d.flags & PHX_DISPLAY_VPOS) != 0}' '(d.flags & PHX_DISPLAY_VPOS) != 0, (d.flags & PHX_DISPLAY_HPOS) != 0}'
mut frame_time $H 'd.vtotal * 1000000u' 'd.height * 1000000u'
mut no_clock $H ': 16666667ull;' ': 0ull;'
mut edid_header $H ' && phxedid::headerOk(d.edid);' ';'
mut edid_blocks $H 'ok && b < d.edid_len; b += 128' 'ok && b < 128; b += 128'
mut edid_length $H ' && d.edid_len <= PHX_DISPLAY_EDID_MAX' ''
mut edid_half $H ' && d.edid_len % 128 == 0' ''
mut edid_claim $H '        *own = true;' ''
mut made_front $H 'hbs = d.htotal - d.hfp' 'hbs = d.htotal'
mut made_polarity $H '(d.flags & PHX_DISPLAY_HPOS) ? 0u : 1u' '(d.flags & PHX_DISPLAY_HPOS) ? 1u : 0u'
mut back_of_table $H 'if (t && head) {' 'if (0) {'
mut back_head0 $H 'if (t && head) {' 'if (t) {'
mut back_past_table $H 'head < t->n ? t->d[head].b : 0' 't->d[head].b'
mut back_window $H 'return b + size > w.hi ? Back{0, 0}' 'return false ? Back{0, 0}'
mut no_head0 $H " || o.state(0) != kUp) return kNoHead0;" ") return kNoHead0;"
mut go_past_refused $H 'if (s == kFailed) { o.drop(i); return kRefused; }' 'if (s == kFailed) { o.drop(i); continue; }'
mut keep_refused $H 'o.drop(i); return kRefused;' 'return kRefused;'
mut do_not_wait $H 'if (s != kUp) return kLate;' ''
mut wait_forever $H 't < kWaitMs; t += kPollMs' 't < 50 * kWaitMs; t += kPollMs'
mut second_nub $H 'if (s == kAbsent) {' 'if (s != kUp) {'
mut announced_is_up $H 'published && (start == 1 || start == 2) ? kUp' 'published ? kUp'
mut refused_unseen $H 'return start < 0 ? kFailed : ' 'return '
mut five_heads $H 'n > phxhead::kMaxHeads || ' ''
mut agdc_two phxhead.h 'if (n > kMaxHeads) n = kMaxHeads;' 'if (n > 2) n = 2;'
mut hubp_step phxhead.h '0x3adb + 0xdc * n' '0x3adb + 0xd0 * n'
mut old_bound phxhead.h 'kMinRegs = 0x5200;' 'kMinRegs = 0x5100;'
mut rotate_two phxrotate.h 'kGateAllowed = (1u << phxhead::kMaxHeads) - 1;' 'kGateAllowed = 3;'
mut map_two_heads phxsurfmap.h 'constexpr unsigned kHeads = 4;' 'constexpr unsigned kHeads = 2;'
mut map_small phxsurfmap.h 'constexpr unsigned kMax = 32;' 'constexpr unsigned kMax = 16;'
mut ambiguous_0_1 phxsurfmap.h 'for (unsigned b = a + 1; b < kHeads; b++)' 'for (unsigned b = a + 1; b < 2; b++)'
V=nvmtl_headmap.h
mut plugin_two_heads $V '#define NVMTL_HM_HEADS   4u' '#define NVMTL_HM_HEADS   2u'
mut nomap_presents $V '(verdict == NVMTL_HM_NOMAP && heads <= 1)' 'verdict == NVMTL_HM_NOMAP'
mut nomap_never $V '(verdict == NVMTL_HM_NOMAP && heads <= 1)' '0'
mut unreadable_is_one $V 'if (!readable) return NVMTL_HM_HEADS;' 'if (!readable) return 1;'
mut table_not_enforced $V 'return tableHeads > 1 ? 2 : mode;' 'return mode;'
mut always_enforced $V 'return tableHeads > 1 ? 2 : mode;' 'return 2;'
mut other_stalls $V '    if (verdict == NVMTL_HM_OTHER) return 0;' ''
mut never_stalls $V '    if (verdict == NVMTL_HM_OTHER) return 0;' '    return 0;'
mut other_resets $V 'if (verdict == NVMTL_HM_OTHER) return 0;' 'if (verdict == NVMTL_HM_OTHER) { st->in_a_row = 0; return 0; }'
wait
for n in $NAMES; do case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in
  1) PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT";;
  0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n MISSED";;
  3) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (text not found exactly once)";;
  *) if grep -q "static assertion failed" "$T/mut.$n/cc.log"; then PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT (does not compile: a static_assert)"
     else FAILN=$((FAILN + 1)); echo "BAD   mut_$n (did not build)"; head -3 "$T/mut.$n/cc.log" 2>/dev/null; fi;; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
