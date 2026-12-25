#!/bin/bash
# SPDX-License-Identifier: MIT
# displays_test.sh: src/vermilion-boot/PhxDisplays.h, the table of lit monitors that the display program, the boot kext and
# the accelerator kext share. NO hardware.
#   1. displays_test.c: places for the pictures, tables that cannot be true, a card that does something else
#   2. mutations of the header, each must be CAUGHT. Exit 0 iff all pass.
#   bash tests/mock/displays_test.sh      (on Linux: SUITE=displays_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); SRC=$REPO/src/vermilion-boot
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/displays.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); echo "PASS  $1"; else FAILN=$((FAILN + 1)); echo "FAIL  $1 ($2)"; fi; }
unit() {   # unit <directory of PhxDisplays.h> <work dir> <compiler flags...>: 0 all passed, 1 a check failed, 2 it did not build
  local src=$1 d=$2; shift 2; mkdir -p "$d"
  xcrun clang -O1 "$@" -I"$src" -o "$d/unit" "$HERE/displays_test.c" 2> "$d/cc.log" || return 2
  timeout 20 "$d/unit" > "$d/unit.out" 2>&1; [ $? = 0 ]; }
command -v timeout >/dev/null || timeout() { shift; "$@"; }
unit "$SRC" "$T/u" -g -Wall -Wextra -fsanitize=address,undefined; rc=$?; sed 's/^/  /' "$T/u/cc.log" "$T/u/unit.out"
ok unit_all_pass '[ $rc = 0 ] && [ ! -s "$T/u/cc.log" ] && grep -q "RESULT: [0-9]* passed, 0 failed" "$T/u/unit.out"'
xcrun clang++ -std=c++17 -Wall -Wextra -fsyntax-only -x c++ -include "$SRC/PhxDisplays.h" /dev/null 2> "$T/cxx.log"; ok also_cxx '[ $? = 0 ] && [ ! -s "$T/cxx.log" ]'
# the room for pictures and the map of video memory in PhxNativeABI.h do not contradict each other
abi() { sed -nE "s/^#define $1 +(0x[0-9A-Fa-f]+)ull.*/\\1/p" "$SRC/PhxNativeABI.h"; }
clear_of() { local a=$(($1)) b=$(($1 + $2)) lo hi; while read -r lo hi; do [ $b -le $((lo << 20)) ] || [ $a -ge $((hi << 20)) ] || return 1; done <<< "$ROOM"; }
ROOM=$(sed -nE 's/^ *\{([0-9]+) \* PHX_DISPLAY_MIB, ([0-9]+) \* PHX_DISPLAY_MIB\},.*/\1 \2/p' "$SRC/PhxDisplays.h")
ok room_found '[ "$(wc -l <<< "$ROOM")" = 3 ]'
for r in "RING_MIN 0x100000" "DISP_OFF $(abi PHX_VRAM_DISP_SIZE)" "FWBUF_OFF $(abi PHX_VRAM_FWBUF_SIZE)" "SMU_OFF $(abi PHX_VRAM_SMU_SIZE)" "PT_OFF $(abi PHX_VRAM_PT_SIZE)"; do
  at=$(abi PHX_VRAM_${r% *}); size=${r#* }; ok "clear_of_${r% *}" '[ -n "$at" ] && [ -n "$size" ] && clear_of "$at" "$size"'; done
ok clear_of_mesboot 'clear_of 0xA000000 0x400000'

NAMES=
mut() {   # mut <name> <text found exactly once> <replacement>
  local d=$T/mut.$1; mkdir -p "$d"; NAMES="$NAMES $1"
  python3 -I - "$SRC/PhxDisplays.h" "$d/PhxDisplays.h" "$2" "$3" <<'PY' || { echo 3 > "$d/rc"; return; }
import sys
p, q, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(q, 'w').write(s.replace(a, b))
PY
  ( unit "$d" "$d" -w; echo $? > "$d/rc" ) &
  while [ "$(jobs -rp | wc -l)" -ge 6 ]; do /bin/sleep 0.05; done; }
mut fronts_after_backs '   for (unsigned i = 1; i < t->n; i++)
      t->d[i].b = phx_display_find' '   for (unsigned i = t->n - 1; i > 0; i--)
      t->d[i].b = phx_display_find'
mut front_does_not_fit '         return false;
   for (unsigned i = 1; i < t->n; i++)
      t->d[i].b' '         ;
   for (unsigned i = 1; i < t->n; i++)
      t->d[i].b'
mut find_ignores_fronts 'if (d->a && phx_display_overlap' 'if (0 && phx_display_overlap'
mut find_ignores_backs 'else if (d->b && phx_display_overlap' 'else if (0 && phx_display_overlap'
mut find_ignores_window ' && at + size <= window;' ';'
mut version 't->version != PHX_DISPLAYS_VERSION || ' ''
mut count ' || t->n > PHX_DISPLAYS_MAX)' ')'
mut empty 't->n < 1 || ' ''
mut pipe_range 'd->pipe >= 4 || ' ''
mut pipe_twice ' || pipes >> d->pipe & 1)' ')'
mut narrow 'd->width < 640 || ' ''
mut wide 'd->width > 8192 || ' ''
mut low 'd->height < 400 || ' ''
mut high ' || d->height > 8192)' ')'
mut pitch_short 'd->pitch < d->width * 4 || ' ''
mut pitch_odd 'd->pitch % 256 || ' ''
mut pitch_long ' || d->pitch > 4 * 16384u)' ')'
mut clock 'd->khz < 20000 || ' ''
mut hsync '!d->hsync || ' ''
mut vsync '!d->vsync || ' ''
mut counters 'd->htotal > 0x8000 || ' ''
mut line_room '(uint64_t)d->width + d->hfp + d->hsync > d->htotal || ' ''
mut frame_room ' || (uint64_t)d->height + d->vfp + d->vsync > d->vtotal)' ')'
mut slow 'phx_display_mhz(d) < 20000 || ' ''
mut fast ' || phx_display_mhz(d) > 500000)' ')'
mut edid_long 'd->edid_len > PHX_DISPLAY_EDID_MAX || ' ''
mut edid_half ' || d->edid_len % 128)' ')'
mut console_pipe 'if (d->pipe || d->a ||' 'if (d->a ||'
mut console_place 'if (d->pipe || d->a ||' 'if (d->pipe ||'
mut console_window ' || size > window || size' ' || size'
mut console_back 'if (d->b)
            return "the boot' 'if (0)
            return "the boot'
mut room_start 'room |= at >= phx_display_room[r].lo && ' 'room |= '
mut room_end ' && at < phx_display_room[r].hi && size <= phx_display_room[r].hi - at;   // at + size could wrap
         if (!room' ';
         if (!room'
mut alignment 'at % PHX_DISPLAY_ALIGN || ' ''
mut window '!room || at % PHX_DISPLAY_ALIGN || at + size > window' '!room || at % PHX_DISPLAY_ALIGN'
mut other_front '(j < i && phx_display_overlap(at, size, o->a, phx_display_bytes(o))) || ' ''
mut other_back '(j < i && o->b && phx_display_overlap(at, size, o->b, phx_display_bytes(o))) ||' ''
mut own_front ' ||
                (j == i && k && phx_display_overlap(at, size, d->a, size)))' ')'
mut off '& 0x10001u) != 0x10001u)' '& 0x10000u) != 0x10000u)'
mut not_running '& 0x10001u) != 0x10001u)' '& 1u) != 1u)'
mut line_length '(rd(ctx, 0x4FEA + o) & 0x7FFFu) + 1 != d->htotal || ' ''
mut frame_length ' || (rd(ctx, 0x4FEF + o) & 0x7FFFu) + 1 != d->vtotal)' ')'
mut blanked 'if (rd(ctx, 0x3AB3 + h) & 1u)' 'if (0)'
mut viewport_start '(rd(ctx, 0x3AA9 + h) & 0x3FFF3FFFu) != 0 ||' ''
mut viewport_size '(rd(ctx, 0x3AAA + h) & 0x3FFF3FFFu) != (d->height << 16 | d->width)' '0'
mut fetch_pitch 'if ((rd(ctx, 0x3AC7 + h) & 0x3FFFu) + 1 != d->pitch / 4)' 'if (0)'
mut address 'if (i >= drawn && ((uint64_t)(rd(ctx, 0x3ACB + h) & 0xFFFFu) << 32 | rd(ctx, 0x3ACA + h)) != fb + d->a)' 'if (i >= drawn && rd(ctx, 0x3ACA + h) != (uint32_t)(fb + d->a))'
mut wrong_pipe 'o = 0x80u * d->pipe, h = 0xDCu * d->pipe;' 'o = 0x80u * i, h = 0xDCu * i;'
wait
for n in $NAMES; do case "$(cat "$T/mut.$n/rc" 2>/dev/null)" in
  1) PASSN=$((PASSN + 1)); echo "PASS  mut_$n CAUGHT";;
  0) FAILN=$((FAILN + 1)); echo "FAIL  mut_$n MISSED";;
  3) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (text not found exactly once)";;
  *) FAILN=$((FAILN + 1)); echo "BAD   mut_$n (did not build)"; head -3 "$T/mut.$n/cc.log" 2>/dev/null;; esac; done
echo "RESULT: $PASSN passed, $FAILN failed"; [ $FAILN = 0 ]
