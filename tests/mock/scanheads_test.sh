#!/bin/bash
# SPDX-License-Identifier: MIT
# scanheads_test.sh: GPU present on up to four monitors. NO hardware.
#   1. scanheads_test.cpp: where the slots are and when they may be used (PhxScanMap.h), who may move a pipe's picture address
#      (PhxScanHead.h, on a model of the four pipes), what becomes of a frame the CPU did not copy (phxredo.h), whose frame it is
#      (nvmtl_headscan.h)
#   2. scanheads_run.cpp: the plugin's nvmtl_scanout_heads.c as it is, with four monitors, on a Vulkan that copies pixels: good, one
#      monitor, a new surface, another size, and one thing broken at a time. Needs vulkan/vulkan_core.h
#   3. source checks of the glue, and mutations of all of it, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/scanheads_test.sh      (on Linux: SUITE=scanheads_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); B=$REPO/src/vermilion-boot; A=$REPO/src/vermilion-accel/accel; P=$REPO/src/metal-plugin
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/scanheads.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
command -v timeout >/dev/null || timeout() { shift; "$@"; }
tree() { mkdir -p "$1/b" "$1/accel" "$1/vermilion-boot"
  cp "$B"/PhxScan*.h "$B"/PhxDisplays.h "$B"/PhxEdid.h "$B"/PhxRegGuard.h "$1/b/"; cp "$A"/phxhead.h "$A"/phxredo.h "$A"/phxsurfmap.h "$A"/phxrotate.h "$1/accel/"
  cp "$P"/nvmtl_headmap.h "$P"/nvmtl_headscan.h "$P"/nvmtl_scanout_heads.c "$P"/scan_head_spv.h "$1/b/"
  awk '/^struct nvmtl_scan_slot/ {print; next} /^struct nvmtl_scan_status/ {p = 1} p {print} p && /};$/ {exit}' "$P/nvmtl_scanout.c" > "$1/b/scanheads_status.inc"; }
unit() {   # unit <tree> <flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local d=$1; shift
  xcrun clang++ -std=c++17 -O1 "$@" -I"$HERE" -I"$d/b" -I"$d/accel" -o "$d/unit" "$HERE/scanheads_test.cpp" 2> "$d/cc.log" || return 2
  timeout 20 "$d/unit" > "$d/unit.out" 2>&1; [ $? = 0 ]; }
build() {   # build <tree> <flags...>
  local d=$1; shift
  xcrun clang -std=gnu11 -O1 -Wno-unused-function "$@" -I"$HERE" -I"$d/b" -c "$HERE/scanheads_plugin.c" -o "$d/plugin.o" 2> "$d/cc.log" &&
  xcrun clang++ -std=c++17 -O1 "$@" -I"$HERE" -I"$d/b" -I"$d/accel" "$HERE/scanheads_run.cpp" "$d/plugin.o" -lpthread -o "$d/run" 2>> "$d/cc.log"; }
tree "$T/u"; unit "$T/u" -g -Wall -Wextra -Wno-unused-const-variable -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/unit.out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ]'
RUNS="good one late size exports import hang refuse"; VK=0
if echo '#include <vulkan/vulkan_core.h>' | xcrun clang -E -x c - >/dev/null 2>&1; then VK=1; else echo "SKIP  the plugin's engines: no vulkan/vulkan_core.h"; fi
if [ $VK = 1 ]; then
  build "$T/u" -Wall -Wno-unused-const-variable; ok run_builds '[ $? = 0 ] && [ ! -s "$T/u/cc.log" ]'
  for w in $RUNS; do timeout 60 "$T/u/run" $w > "$T/u/$w.out" 2>&1; rc=$?; grep -v "^ws gpu" "$T/u/$w.out" | sed 's/^/  /'; ok "run_$w" '[ $rc = 0 ]'; done
  tree "$T/ts"; build "$T/ts" -g -fsanitize=thread && for w in one late; do timeout 100 "$T/ts/run" $w; done > "$T/ts/out" 2>&1
  ok no_data_race 'grep -q "RESULT: late" "$T/ts/out" && ! grep -E "^SUMMARY.*(nvmtl_scanout_heads|PhxScanHead)" "$T/ts/out"'
fi

# ---- the glue
fn() { awk -v f="$1" '!p && index($0, f) && !/;$/ {p = 1; match($0, /^ */); e = substr($0, 1, RLENGTH) "}"} p {print} p && $0 == e {exit}' "$2"; }   # one function
S=$B/phx_scan_heads.cpp; F=$A/phxfb.cpp; N=$A/nvrm-accel.cpp; W=$P/NVMTLWSPresent.m
ok old_selectors_without_a_table 'fn "IOReturn PhxBringup::scanAcquire" "$B/phx_scan.cpp" | grep -q "!gScanOn || displaysLit())"'
ok maps_one_slot 'fn "IOReturn PhxBringup::vmMapVram" "$B/phx_scan.cpp" | grep -q "if (!vramInPool(vramOff, size) \&\& (!displaysLit() || !phxscan::inOneSlot(vramOff, size)))"'
ok slots_checked_every_time 'fn "IOReturn PhxBringup::headAcquire" "$S" | grep -q "const bool free = slotsFree();" && fn "bool PhxBringup::slotsFree" "$S" | tr -d "\n" | grep -q "rreg(kDcnVmFbLocationBase), rreg(kDcnVmFbLocationTop), fbMcBase.*tmrSetUp ? tmrOff : 0, biosClaims()"'
ok only_windowserver 'fn "IOReturn IOAccelPhxNativeClient::doScanHead" "$S" | sed -n 2p | grep -q "if (!scanAllowed()) return kIOReturnNotPrivileged;"'
ok bo_no_larger_than_a_slot 'fn "IOReturn IOAccelPhxNativeClient::doScanHead" "$S" | grep -q "b->host || b->vram || b->scanSlot || b->size > phxscan::kSlotBytes"'
ok close_releases_all 'fn "IOReturn IOAccelPhxNativeClient::clientClose" "$B/phx_client.cpp" | grep -q "h < phxscan::kHeads; h++) owner->headRelease(this, h);"'
ok freed_slot_releases 'fn "IOReturn IOAccelPhxNativeClient::doBoFree" "$B/phx_client.cpp" | tr -d "\n" | grep -q "if (b->scanHead) {.*headRelease(this, head);.*headUnbind(head);"'
ok stop_puts_pictures_back 'grep -q "^    headsStop();" "$B/phx_core.cpp" && fn "void PhxBringup::headsStop" "$S" | grep -q "x.s.home(headIo(), true)"'
ok one_writer 'fn "    bool flipWrite(uint64_t mc, bool immediate)" "$F" | tr -d "\n" | grep -q "^    bool flipWrite(uint64_t mc, bool immediate) {        if (fEntry) {.*(fPlaneSays = phxFbPlane(\&c)) != kIOReturnSuccess) return false;.*return true;        }"'
ok no_other_write '[ "$(grep -cE "R\(fFR\.(addrLo|addrHi|flipCtl)\) = " "$F")" = 3 ]'
ok skipped_by_owner 'fn "IOReturn NVDisplayPipe::performTransaction" "$N" | tr -d "\n" | grep -q "phxFbPlane(&c) == kIOReturnSuccess && c.gpu) {            x->left++;            hfLater(\*x);"'
ok older_frame_not_over_newer 'fn "static void hfFire" "$N" | tr -d "\n" | grep -q "IOLockLock(x.copy);    IOLockLock(x.lock);    const bool newest = x.seq == seq;.*!newest ? kIOReturnSuccess"'
ok away_is_a 'fn "    IOReturn flipCommit()" "$F" | tr -d "\n" | grep -q "if (fAway) fFrontB = true;"'
ok unknown_place_ends_flips 'fn "    IOReturn flipCommit()" "$F" | grep -q "fPlaneSays == kIOReturnBadArgument && gFlipOn"'
ok copy_gives_way 'fn "IOReturn NVDisplayPipe::copyFrame" "$N" | grep -q "else if (ret == kIOReturnBusy) return kIOReturnSuccess;"'
ok gate_is_the_table 'grep -q "if (nvmtl_ws_heads_on()) nvmtl_ws_note_heads(self, nvmtl_probe_waitcommit);" "$P/NVMTLEventSync.m" && grep -q "if (nvmtl_ws_heads_on()) return nvmtl_vk_heads_all_on();" "$W"'
ok shader_is_the_source '! command -v glslangValidator >/dev/null || { glslangValidator -V --vn scan_head_spv "$P/scan_head.comp" -o "$T/spv.h" >/dev/null && [ "$(grep 0x "$T/spv.h" | grep -v "^ *//" | sed 1,1d)" = "$(grep 0x "$P/scan_head_spv.h" | sed 1,1d)" ]; }'

NAMES=
mut() {   # mut <name> <header> <text found exactly once> <replacement> [run...]: without runs the unit test has to catch it
  local d=$T/mut.$1 f a=$3 r=$4 n=$1; NAMES="$NAMES $1"; tree "$d"; f=$(find "$d/b" "$d/accel" -name "$2"); shift 4
  python3 -I - "$f" "$a" "$r" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( if [ $# = 0 ]; then unit "$d" -w; echo $? > "$d/rc"
    elif ! build "$d" -w; then echo 2 > "$d/rc"
    else r=0; for w in "$@"; do timeout 30 "$d/run" $w > "$d/$w.out" 2>&1 || r=1; done; echo $r > "$d/rc"; fi ) &
  while [ "$(jobs -rp | wc -l)" -ge "${PAR:-3}" ]; do /bin/sleep 0.05; done; }
H=PhxScanMap.h
mut slot_wider $H 'in % kSlotBytes + size <= kSlotBytes' 'true'
mut slot_fourth $H 'in / kSlotBytes < kSlots && ' ''
mut slot_below $H 'off < kSlotsLo || ' ''
mut slot_above $H ' || off >= kSlotsEnd' ''
mut window_base $H 'if (!f.vramMc || lo != f.vramMc)' 'if (!f.vramMc)'
mut window_top $H 'if (hi < f.vramMc + kSlotsEnd)' 'if (0)'
mut window_top_unit $H '(f.fbTop & 0xFFFFFFu) + 1)' '(f.fbTop & 0xFFFFFFu) + 2)'
mut tmr_near $H 'f.tmrPlace < kSlotsEnd + kTmrDistance || ' ''
mut tmr_low $H 'f.tmrNow < kSlotsEnd + kTmrDistance)' '0)'
mut tmr_unset $H '!f.tmrNow || ' 'f.tmrNow && '
mut memory_size $H '!f.tmrPlace || f.vramBytes < f.tmrPlace' '0'
mut bios_unknown $H 'if (!f.bios.known)' 'if (0)'
mut bios_ranges $H 'if (r.lo < r.hi && r.lo < kSlotsEnd && r.hi > kSlotsLo)' 'if (0)'
mut bios_end $H 'if (f.bios.atEnd > f.vramBytes || f.vramBytes - f.bios.atEnd < kSlotsEnd)' 'if (0)'
mut bios_flags $H 'a0 &= 0x3FFFFFFFu; a1 &= 0x3FFFFFFFu;' ''
mut bios_driver $H 'a1 = a0 >= s1 ? a0 - s1 : 0;' 'a1 = 0;'
mut bios_no_ranges $H '    if (!usage) { c.known = true; return c; }' ''
mut bios_no_info $H '&usage) || !info) return c;' '&usage)) return c;'
mut bios_revision $H ' || (b[info + 3] != 4 && b[info + 3] != 5)' ''
H=PhxScanHead.h
mut hubp_step $H '0xDCu * pipe' '0xD0u * pipe'
mut pipe_is_head $H 'head = h; pic = p; fb = vramMc;' 'head = h; pic = p; pic.pipe = h; fb = vramMc;'
mut two_owners $H 'if (own == kGpu) return kBusy;
        if (!free)' 'if (!free)'
mut no_memory_check $H 'if (!free) return no(kRefused, "no memory for slots");' ''
mut any_size $H 'if (static_cast<uint64_t>(p.pitch) * p.height > kSlotBytes) return' 'if (0) return'
mut dark_pipe $H '(io.rd(io.ctx, r.otg) & 0x10001u) != 0x10001u || ' ''
mut blanked_pipe $H ' || (io.rd(io.ctx, r.cntl) & 1u)' ''
mut any_format $H '(io.rd(io.ctx, r.config) & 0x7F) != kFormatArgb8888 || ' ''
mut other_head_slot $H 'tag >> 4 != head || ' ''
mut unregistered_slot $H ' || !used[k]) return no(kBad, "not a slot' ') return no(kBad, "not a slot'
mut any_client $H 'bool holds(const void *w) const { return own == kGpu && who == w; }' 'bool holds(const void *w) const { return own == kGpu && w; }'
mut being_set_up $H 'if (!mine) return no(kNotReady' 'if (0) return no(kNotReady'
mut cpu_flips_too $H 'if (own == kGpu) return kBusy;
        if (!cpuPicture(mc))' 'if (!cpuPicture(mc))'
mut cpu_flips_anywhere $H 'if (!cpuPicture(mc)) return' 'if (0) return'
mut no_back_is_0 $H '(back && mc == fb + back)' '(mc == fb + back)'
mut back_for_all $H 'head ? pic.b : phx_display_console_back(' 'pic.b ? pic.b : phx_display_console_back('
mut back_at_16 $H 'phx_display_console_back(static_cast<uint64_t>(pic.pitch) * pic.height)' 'PHX_DISPLAY_CONSOLE_BACK'
mut tears $H 'flip(io, slotMc(k), false);' 'flip(io, slotMc(k), true);'
mut replaced_is_free $H ' && k != ghost' ''
mut front_is_free $H 'k != pending && k != front && k != ghost && inuse(io) != slotMc(k) && plane(io) != slotMc(k)' 'k != pending && k != ghost'
mut pending_is_free $H 'k != pending && k != front && k != ghost && inuse(io) != slotMc(k) && plane(io) != slotMc(k)' 'k != front && k != ghost && inuse(io) != slotMc(k)'
mut latched_early $H ' || inuse(io) != slotMc(pending)' ''
mut latched_unreported $H '(io.rd(io.ctx, regs(pic.pipe).flip) & kPending) || inuse(io)' 'inuse(io)'
mut release_blanks $H 'own = kBack; who = nullptr;' 'flip(io, fb + pic.a, true); own = kBack; who = nullptr;'
mut never_back $H 'else if (now - backAt > kBackNs) home(io, false);' ''
mut no_idle_watch $H 'now - lastCall > kIdleNs' '0'
mut watch_off_switch $H 'if (!allowed)' 'if (0)'
mut foreign_kept $H 'letGo(io, "the pipe pointed elsewhere");
                home(io, false);' ''
mut writes_in_setup $H 'own = kCpu; who = nullptr; front = pending = ghost = kNone; shown = 0;
                for' 'home(io, false);
                for'
mut home_not_checked $H 'return inuse(io) == a;' 'return true;'
mut order $H 'io.wr(io.ctx, r.addrHi, static_cast<uint32_t>(mc >> 32) & 0xFFFF);' ''
H=phxredo.h
mut redo_never $H '!gpu ? kCopy' '!gpu ? kDrop'
mut redo_still $H 'surface == frame || sinceNs < kLateNs ? kWait' 'sinceNs < kLateNs ? kWait'
mut redo_no_limit $H 'surface == frame || sinceNs < kLateNs ? kWait : kTake' 'kWait'
mut redo_moving $H ' || moved' ''
H=nvmtl_headscan.h
mut route_ambiguous $H 'm->e[i].flags & NVMTL_HM_AMBIG || ' ''
mut route_guess $H 'return -1 - NVMTL_HM_UNKNOWN;' 'return 0;'
mut fits_any $H 'w == g->w && h == g->h && ' ''
mut slot_busy $H ' && !busy[k]' ''
if [ $VK = 1 ]; then H=nvmtl_scanout_heads.c
mut eng_no_seq $H 'if (f->seq < e->lastSeq) return -1;' 'if (e->lastSeq) return -1;' good
mut eng_drop_last $H 'nvmtl_hs_submit_locked(e, f) == 0) {' 'nvmtl_hs_submit_locked(e, f) == 0 && 0) {' good
mut eng_no_hold $H 'int hold = head == -1 - NVMTL_HM_UNKNOWN;' 'int hold = 0;' late
mut eng_wrong_head $H 'nvmtl_hs_present(&g_hs[head], &f);' 'nvmtl_hs_present(&g_hs[0], &f);' good
mut eng_line_length $H 'f->pitch / 4, e->geo.pitch / 4,' 'f->pitch / 4, f->pitch / 4,' good
mut eng_all_stop $H '    e->state = tryAgain ? 0 : -1;' '    for (int i = 0; i < 4; i++) g_hs[i].state = -1;' refuse
mut eng_no_release $H '(void)nvmtl_hs_ask(HS_RELEASE, e->head, 0, 0, 1, NULL, 0);' '' refuse good
mut eng_no_keepalive $H 'if (nvmtl_hs_now() - seen >= 1000000000ull) {' 'if (0) {' good
mut eng_size_ignored $H 'if (!nvmtl_hs_fits(&e->geo, f->w, f->h, f->pitch)) {' 'if (0) {' size
mut eng_no_restart $H 'e->state = tryAgain ? 0 : -1;' 'e->state = -1;' good
mut eng_wait_forever $H 'if (r != VK_SUCCESS) { nvmtl_hs_stop_locked(e, "the copy did not complete", 0); continue; }' 'if (r != VK_SUCCESS) continue;' hang
mut eng_early_flip $H 'const VkResult r = pvkWaitForFences(g_dev, 1, &fence, VK_TRUE, 1000000000ull);' 'const VkResult r = VK_SUCCESS;' good hang
mut eng_leak_held $H 'nvmtl_hs_frame_free(&f);
            pthread_mutex_lock(&g_hsr.lock);' 'pthread_mutex_lock(&g_hsr.lock);' good
mut eng_half_picture $H '(f->h + 7) / 8' 'f->h / 8 - 1' good
fi
wait
for n in $NAMES; do case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in
  1) PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT";;
  0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n MISSED";;
  3) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (text not found exactly once)";;
  *) if grep -q "static assertion failed" "$T/mut.$n/cc.log"; then PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT (does not compile: a static_assert)"
     else FAILN=$((FAILN + 1)); echo "BAD   mut_$n (did not build)"; head -3 "$T/mut.$n/cc.log" 2>/dev/null; fi;; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
