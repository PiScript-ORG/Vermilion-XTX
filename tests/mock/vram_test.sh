#!/bin/bash
# SPDX-License-Identifier: MIT
# vram_test.sh: buffers of apps in the card's own memory (kext b137): the pool and the packets (vram_pool_test.cpp, by ownback), the
# rules (vram_test.cpp), the places in the kext that keep them safe, and mutations of all of it. On Linux through
# tools/dev/linux-check/hostsuite.sh.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); R=$HERE/../..; B=$R/src/vermilion-boot; CXX=${CXX:-c++}
T=$(mktemp -d "${PHX_MOCK_TMP:-${TMPDIR:-/tmp}}/vram.XXXXXX") && [ -d "$T" ] || exit 1; trap 'rm -rf "$T"' EXIT
PASSN=0; FAILN=0
ok() { local n=$1; shift; if eval "$*"; then PASSN=$((PASSN+1)); echo "PASS  $n"; else FAILN=$((FAILN+1)); echo "FAIL  $n ($*)"; fi; }
unit() {   # unit <include dir> <work dir> [flags]; ONLY=1: without the pool's own test. A mutation may never end: 15 s
  local i=$1 d=$2; shift 2; mkdir -p "$d"
  $CXX -std=c++20 -O1 "$@" -I"$i" "$HERE/vram_test.cpp" -o "$d/a" 2>"$d/cc.log" || return 2
  timeout 15 "$d/a" >"$d/a.out" 2>&1 || return 1
  [ "${ONLY:-0}" = 1 ] && return 0
  $CXX -std=c++20 -O1 "$@" -I"$i" "$HERE/vram_pool_test.cpp" -o "$d/b" 2>>"$d/cc.log" || return 2
  timeout 15 "$d/b" >"$d/b.out" 2>&1 || return 1; }
unit "$B" "$T/u" -g -Wall -Wextra -Werror -fsanitize=address,undefined; rc=$?; cat "$T/u/cc.log" "$T"/u/*.out 2>/dev/null | tail -20 | sed 's/^/  /'
ok unit '[ $rc = 0 ]'

fn() { awk -v f="$1" '!p && index($0, f) && !/;$/ {p = 1} p {print} p && /^}/ {exit}' "$2" | tr -d '\n' | tr -s ' '; }
glue() {   # glue <kext directory>: every place that has to know such a buffer
  local c=$1/phx_client.cpp v=$1/phx_vram.cpp bad=""
  has() { printf '%s' "$2" | grep -qF -- "$3" || bad="$bad $1"; }
  has cpu_view     "$(fn 'IOAccelPhxNativeClient::clientMemoryForType' "$c")" 'if (b->vram) { // b137: the CPU cannot reach it, and the app promised not to try IOLockUnlock(lock); return kIOReturnUnsupported; }'
  has map          "$(fn 'IOAccelPhxNativeClient::doGemVa' "$c")" ': b->vram ? owner->vmMapVram(vmid, va, b->vram + v->offset_in_bo, v->map_size)'
  has only_gpu     "$(fn 'IOAccelPhxNativeClient::doBoCreate' "$c")" '(f & PHX_AMDGPU_GEM_CREATE_NO_CPU_ACCESS) && !(f & PHX_AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED) && size <= vramCap - vramUsed)'
  has release      "$(fn 'void IOAccelPhxNativeClient::boRelease' "$c")" 'if (b.vram && owner) owner->vramFree(b.vram, b.size);'
  has accounting   "$(fn 'void IOAccelPhxNativeClient::releasePages' "$c")" 'if (b->vram) { vramUsed -= b->size; boRelease(*b); return; }'
  has close        "$(fn 'void IOAccelPhxNativeClient::freeAll' "$c")" 'if (b.vram) { boRelease(bos[h]); continue; }'
  has scan_old     "$(cat "$1/phx_scan_client.cpp")" 'b->host || b->vram || b->scanSlot'
  has scan_heads   "$(cat "$1/phx_scan_heads.cpp")" 'b->host || b->vram || b->scanSlot'
  has map_checked  "$(fn 'IOReturn PhxBringup::vmMapVram' "$1/phx_scan.cpp")" 'if (!vramInPool(vramOff, size) && (!displaysLit() || !phxscan::inOneSlot(vramOff, size)))'
  has cleared      "$(fn 'uint64_t PhxBringup::vramBuffer' "$v")" 'vramFill(off, size, 0); if (r != phxvram::kFilled) {'
  has stuck_kept   "$(fn 'uint64_t PhxBringup::vramBuffer' "$v")" 'if (r == phxvram::kFillStuck) OSIncrementAtomic64(&gVramLeaked); else vramFree(off, bytes);'
  has stuck_off    "$(fn 'phxvram::Fill PhxBringup::vramFill' "$v")" 'if (r == phxvram::kFillStuck) { gVramStuck = true;'
  has test_first   "$(fn 'static int phxBoVramSysctl' "$v")" 'if (v == 1 && (gBoVramSelftest != 1 || gVramStuck)) return EPERM;'
  has root         "$(fn 'static int phxBoVramSysctl' "$v")" 'if (proc_suser(req->p)) return EPERM;'
  has only_idle    "$(fn 'IOReturn PhxBringup::gpuSubmitKernelIb' "$v")" 'if (q.head != q.tail) { IOLockUnlock(gpuLock); return kIOReturnBusy; }'
  has no_app_vmid  "$(fn 'IOReturn PhxBringup::gpuSubmitKernelIb' "$v")" 'q.fvmid[q.tail & 63] = 0;'
  has no_registers "$(grep -c 'wreg(' "$v")" 0
  echo "$bad"; [ -z "$bad" ]; }
ok glue 'glue "$B" >"$T/glue"'; cat "$T/glue"

NAMES=
mut() {   # mut <name> <file> <text found exactly once> <replacement>
  local d=$T/mut.$1; NAMES="$NAMES $1"; mkdir -p "$d/k"; cp "$B"/*.h "$B"/phx_{client,vram,scan,scan_client,scan_heads}.cpp "$d/k/"
  python3 -I - "$d/k/$2" "$3" "$4" <<'PY' || { echo 3 >"$d/rc"; return; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(p, 'w').write(s.replace(a, b))
PY
  ( if [ "${2##*.}" = cpp ]; then glue "$d/k" >/dev/null; echo $? >"$d/rc"; else case "$2" in PhxVramPool.h|PhxCpDma.h) ;; *) ONLY=1;; esac; unit "$d/k" "$d" -w; echo $? >"$d/rc"; fi ) &
  while [ "$(jobs -rp | wc -l)" -ge "${PAR:-4}" ]; do /bin/sleep 0.05; done; }
H=PhxVramFill.h
mut slots $H 'const uint64_t base = phxscan::kPoolMayStart;' 'const uint64_t base = 512ull << 20;'
mut top $H 'uint64_t end = l.vramBytes - kTopReserve;' 'uint64_t end = l.vramBytes;'
mut window_end $H 'if (apEnd - l.vramMc < end) end = apEnd - l.vramMc;' ''
mut window_start $H 'apLo > l.vramMc || ' ''
mut window_elsewhere $H ' || apEnd <= l.vramMc)' ')'
mut gone_low $H 'l.apertureLow == 0xFFFFFFFFu || ' ''
mut gone_high $H ' || l.apertureHigh == 0xFFFFFFFFu)' ')'
mut size_place $H '!l.tmrPlace || ' ''
mut size_real $H ' || l.vramBytes < l.tmrPlace)' ')'
mut tmr_unset $H 'if (!l.tmrNow)' 'if (false)'
mut tmr_linux $H 'if (l.tmrPlace < end) end = l.tmrPlace;' ''
mut tmr_real $H 'if (l.tmrNow >= base && l.tmrNow < end) end = l.tmrNow;' ''
mut tmr_low $H 'l.tmrNow >= base && ' ''
mut bios_unknown $H 'if (!l.bios.known)' 'if (false)'
mut bios_end $H 'if (biosFree < end) end = biosFree;' ''
mut bios_all $H 'l.bios.atEnd <= l.vramBytes ? l.vramBytes - l.bios.atEnd : 0' 'l.vramBytes - l.bios.atEnd'
mut bios_piece $H 'r.hi > base && r.lo < end) end = r.lo;' 'false) end = r.lo;'
mut bios_empty $H 'if (r.lo < r.hi && ' 'if ('
mut bios_below $H 'r.hi > base && ' ''
mut too_little $H 'if (end < base + kMinPool)' 'if (end < base)'
mut fill_beyond $H ' || bytes > vramBytes - off' ''
mut fill_start $H 'off > vramBytes || ' ''
mut one_buffer $H '*turn % kIbs' '*turn % 1'
mut same_turn $H '        ++*turn;
' ''
mut waits_behind $H 'if ((q = e.idle()) != kNoQueue) {' 'if ((q = e.idle()) != kNoQueue || (q = 0, true)) {'
mut never_waits $H 'if (t > moment) return kFillBusy;' 'return kFillBusy;'
mut always_waits $H 'if (t > moment) return kFillBusy;' ''
mut wrong_sync $H 'value, e.gfx(q));' 'value, false);'
mut no_wait $H '!e.passed(q, seq);' 'false;'
mut no_patience $H 'if (t > kPatienceNs) return kFillStuck;' 'if (t > kPatienceNs) return kFilled;'
mut same_place $H '        off += n;
' ''
mut windowserver $H 'return all && strcmp(me, "WindowServer") != 0;' 'return all;'
mut prefix $H 'static_cast<size_t>(e - p) == n && !memcmp' '!memcmp'
mut nobody $H 'if (!n) return false;' ''
mut ib_place PhxNativeABI.h '0x9400000ull' '0x9300000ull'
mut test_place PhxNativeABI.h '0x9500000ull' '0x9600000ull'
mut pictures PhxDisplays.h '{150 * PHX_DISPLAY_MIB' '{148 * PHX_DISPLAY_MIB'
mut packet_size PhxCpDma.h '32767u & ~31u' '65535u & ~31u'
mut packet_sync PhxCpDma.h '(gfx && !bytes)' '(gfx)'
mut pool_align PhxVramPool.h 'return size >= kFragment ? kFragment : kGranule;' 'return kGranule;'
mut pool_twice PhxVramPool.h 'if ((i > 0 && p.ext[i - 1].end > off) || (i < p.n && p.ext[i].off < end))' 'if (false)'
mut g_cpu_view phx_client.cpp '        return kIOReturnUnsupported;
    }
    b->md->retain();' '    }
    b->md->retain();'
mut g_map phx_client.cpp ': b->vram ? owner->vmMapVram(vmid, va, b->vram + v->offset_in_bo, v->map_size)' ''
mut g_release phx_client.cpp '        owner->vramFree(b.vram, b.size);' '        ;'
mut g_close phx_client.cpp 'if (b.vram) { boRelease(bos[h]); continue; }' ''
mut g_uncleared phx_vram.cpp 'const phxvram::Fill r = vramFill(off, size, 0);' 'const phxvram::Fill r = phxvram::kFilled;'
mut g_stuck_reused phx_vram.cpp 'if (r == phxvram::kFillStuck) OSIncrementAtomic64(&gVramLeaked);
        else vramFree(off, bytes);' 'vramFree(off, bytes);'
mut g_untested phx_vram.cpp 'if (v == 1 && (gBoVramSelftest != 1 || gVramStuck)) return EPERM;' ''
mut g_behind_apps phx_vram.cpp '    if (q.head != q.tail) { IOLockUnlock(gpuLock); return kIOReturnBusy; }
' ''
mut g_any_vram phx_scan.cpp '!vramInPool(vramOff, size) && (!displaysLit()' '(!displaysLit()'
mut g_scan phx_scan_heads.cpp 'b->host || b->vram || b->scanSlot' 'b->host || b->scanSlot'
wait; caught=0; total=0
for n in $NAMES; do total=$((total+1)); case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in 1) caught=$((caught+1));; 2) echo "BAD     $n: does not compile ($(grep -m1 error "$T/mut.$n/cc.log"))";; 3) echo "BAD     $n: text not found exactly once";; *) echo "MISSED  $n";; esac; done
ok mutations "[ $caught = $total ]"
echo "RESULT: $PASSN passed, $FAILN failed ($caught of $total mutations caught)"; [ $FAILN = 0 ]
