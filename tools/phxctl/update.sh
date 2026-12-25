#!/bin/sh
# SPDX-License-Identifier: MIT
# update.sh: put a finished build (scripts/build/all.sh) in place of an older one, all of it or nothing, with a way back.
# docs/INSTALL.md 3 and 6 describe the same steps by hand; the first installation of the boot kext (its entry in OpenCore's
# config.plist) stays manual. Test: tests/mock/update_test.sh.
#   sudo sh tools/phxctl/update.sh tools               the scripts, programs and firmware in /Library/Vermilion
#   sudo sh tools/phxctl/update.sh kext /Volumes/EFI   VermilionBoot.kext on the mounted EFI volume OpenCore starts from
#   sudo sh tools/phxctl/update.sh undo                back to the tools before the last update (again: forward)
#   sudo sh tools/phxctl/update.sh undo /Volumes/EFI   the same for the kext
# The kext and the tools belong together: update both, then switch the PC off (not: restart).
# Your flags in /Library/Vermilion stay as they are. It starts nothing, does not touch the card, and does not install the
# LaunchDaemon, VermilionAccel or the Metal plugin.
# Environment: VERMILION_OUT (default <checkout>/build), PHX_FW (default ~/gpu/fw/navi31), VERMILION_ROOT (tests).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
OUT=${VERMILION_OUT:-$ROOT/build}; R=${VERMILION_ROOT:-}
V=$R/Library/Vermilion; KP=$R/Library/VermilionBoot.kext.previous
die() { echo "update: $*" >&2; exit 1; }
usage() { sed -n '6,9s/^# *//p' "$HERE/update.sh" >&2; exit 2; }
own() { [ "${VERMILION_NOCHOWN:-0}" = 1 ] || chown -R 0:0 "$1"; chmod -R go-w "$1"; [ "$(uname -s)" != Darwin ] || chmod -R -N "$1"; }
same() { diff -r "$1" "$2" >/dev/null 2>&1; }

built() {   # the build is complete and made from the checkout as it is now
  [ -f "$OUT/COMMIT" ] || die "$OUT holds no complete build: run scripts/build/all.sh first"
  head=$(git -c safe.directory='*' -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)
  [ "$(cat "$OUT/COMMIT")" = "$head" ] || die "$OUT was built from another version of this checkout: run scripts/build/all.sh again"
}
idle() {    # a running driver would go on with half of the new scripts
  if pgrep -f "$V/" >/dev/null 2>&1; then die "the driver is running from $V: sudo touch $V/phxboot-off, switch the PC off and on, then again"; fi
}
swap() {    # $V.new becomes $V, $V becomes $V.previous
  if [ -d "$V" ]; then rm -rf "$V.previous"; mv "$V" "$V.previous"; fi
  mv "$V.new" "$V" || { [ ! -d "$V.previous" ] || mv "$V.previous" "$V"; die "could not put the new files in place: the old ones are back"; }
  sync
}

tools() {
  built; idle
  for f in phxctl mesboot; do [ -s "$OUT/$f" ] || die "$OUT/$f is missing"; done
  N=$V.new; rm -rf "$N"; mkdir -p "$N"
  if [ -d "$V" ]; then cp -Rp "$V/." "$N/"; fi             # flags and saved state
  mkdir -p "$N/phxctl" "$N/vcnup/vcn" "$N/sbin" "$N/fw/navi31"
  T=$HERE; LIST=
  put() { cp "$1" "$N/$2" || die "could not copy $1"; LIST="$LIST $2"; }
  for f in navi31_up.sh bringup_navi31.sh; do put "$T/$f" "phxctl/$f"; done
  for f in phxboot-navi31.sh gfx_cg.sh sdma_idle.sh uclk.sh smumetrics.py ptwalk.sh m7_boot.sh m7_phase.sh dispovr.sh \
           b15_boot.sh wm144.sh det.sh dalwm.sh dal.sh hubp_dlg.sh p0prefetch.sh; do put "$T/$f" "$f"; done
  put "$T/vcn_up.sh" vcnup/vcn_up.sh; put "$OUT/phxctl" phxctl.bin; put "$OUT/phxctl" sbin/phxctl; put "$OUT/mesboot" sbin/mesboot
  rm -f "$N/metaltest" "$N/phxctl/phxdisplay"              # an old one next to new scripts is worse than none
  for f in metaltest:metaltest phxdisplay:phxctl/phxdisplay; do
    if [ -s "$OUT/${f%%:*}" ]; then put "$OUT/${f%%:*}" "${f#*:}"; else echo "not built, so not installed: ${f%%:*}"; fi
  done
  # the video engine's data, made where it cannot leave root's files in the checkout
  G=$(mktemp -d) || die "no temporary directory"; cp "$T/vcn_m1_gen.py" "$G/"
  python3 -I "$G/vcn_m1_gen.py" >/dev/null || { rm -rf "$G"; die "vcn_m1_gen.py failed"; }
  for f in vcn0_area.bin vcn0_ram.bin vcn0_layout.sh; do cp "$G/vcn/$f" "$N/vcnup/vcn/$f"; done; rm -rf "$G"
  H=$HOME; [ -z "${SUDO_USER:-}" ] || H=$(eval echo "~$SUDO_USER")
  FW=${PHX_FW:-$H/gpu/fw/navi31}
  bad=$(grep -v '^#' "$ROOT/tools/firmware/fw.lock" | while read -r f sum size; do
    [ -n "$f" ] || continue
    if [ -f "$FW/$f" ]; then cp "$FW/$f" "$N/fw/navi31/$f"; fi
    [ -f "$N/fw/navi31/$f" ] && [ "$(md5 -q "$N/fw/navi31/$f")" = "$sum" ] || echo "$f"
  done)
  [ -z "$bad" ] || { rm -rf "$N"; die "firmware missing or not the tested revision:" $bad "(sh tools/firmware/fetch_firmware.sh)"; }
  own "$N"; chmod 755 "$N/vcnup/vcn_up.sh" "$N/phxboot-navi31.sh" "$N/sbin/phxctl" "$N/sbin/mesboot" "$N/phxctl.bin"
  for f in $LIST; do [ -s "$N/$f" ] || { rm -rf "$N"; die "$f did not arrive whole: is the disk full? Nothing was changed"; }; done
  if [ -d "$V" ] && same "$N" "$V"; then rm -rf "$N"; echo "tools: this build is already in $V"; return 0; fi
  swap; echo "tools: installed in $V; the ones before are in $V.previous (undo)"
}

putkext() { # putkext <new kext> <EFI volume>
  E=$2/EFI/OC; K=$E/Kexts/VermilionBoot.kext
  [ -f "$E/config.plist" ] && [ -d "$E/Kexts" ] || die "$2 is not the EFI volume OpenCore starts from (no EFI/OC/config.plist)"
  [ -f "$K/Contents/Info.plist" ] && grep -q 'VermilionBoot\.kext' "$E/config.plist" || die "no VermilionBoot.kext on $2 yet: the first time by hand, docs/INSTALL.md 3"
  [ -s "$1/Contents/MacOS/VermilionBoot" ] && [ -s "$1/Contents/Info.plist" ] || die "$1 is not a complete kext"
  if same "$1" "$K"; then echo "kext: this build is already on $2"; return 0; fi
  need=$(($(du -sk "$1" | cut -f1) + 1024)); free=$(df -Pk "$2" | awk 'NR == 2 {print $4}')
  [ "$free" -ge "$need" ] || die "only $free KB free on $2, $need needed"
  rm -rf "$K.new"; cp -R "$1" "$K.new" || { rm -rf "$K.new"; die "could not copy to $2: nothing was changed"; }
  find "$K.new" -name '._*' -exec rm -f {} +               # what macOS adds on FAT
  same "$1" "$K.new" || { rm -rf "$K.new"; die "the copy on $2 differs from the build: nothing was changed"; }
  rm -rf "$KP.new"; cp -R "$K" "$KP.new" && same "$K" "$KP.new" || { rm -rf "$K.new" "$KP.new"; die "could not keep a copy of the old kext: nothing was changed"; }
  find "$KP.new" -name '._*' -exec rm -f {} +; own "$KP.new"; sync
  rm -rf "$K.old"; mv "$K" "$K.old"
  mv "$K.new" "$K" || { mv "$K.old" "$K"; die "could not put the new kext in place: the old one is back"; }
  rm -rf "$KP"; mv "$KP.new" "$KP"; rm -rf "$K.old"; sync
  echo "kext: installed on $2; the one before is $KP (undo)"
}

[ "${VERMILION_NOCHOWN:-0}" = 1 ] || [ "$(id -u)" = 0 ] || die "needs sudo"
case "${1:-}:$#" in
  tools:1) tools;;
  kext:2) built; putkext "$OUT/VermilionBoot.kext" "$2"
    A=$R/Library/Extensions/VermilionAccel.kext
    if [ -d "$A" ] && ! same "$A" "$OUT/VermilionAccel.kext"; then echo "NOTE: $A is from another build: docs/INSTALL.md 4 and 5, before the next desktop attempt"; fi;;
  undo:1) idle; [ -d "$V.previous" ] || die "there is no earlier version of the tools"
    rm -rf "$V.new"; mv "$V.previous" "$V.new"; swap; echo "tools: the earlier version is back in $V";;
  undo:2) [ -d "$KP" ] || die "there is no earlier kext"; putkext "$KP" "$2";;
  *) usage;;
esac
echo "Once the kext and the tools are both of the same version, switch the PC off (not: restart)."
if [ -e "$V/phxboot-off" ]; then echo "The kill switch is on ($V/phxboot-off): nothing starts by itself until you remove it."; fi
