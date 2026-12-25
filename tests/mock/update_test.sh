#!/bin/bash
# SPDX-License-Identifier: MIT
# update_test.sh (2026-12): tools/phxctl/update.sh puts a new build in place of an old one, whole or not at all, and back.
# Runs in a fake root with a small fake checkout, no hardware; mutations of the script must be CAUGHT.
#   bash tests/mock/update_test.sh      (on Linux: SUITE=update_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$HERE/../..; UPD=$ROOT/tools/phxctl/update.sh
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/update.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0; QUIET=0; FAILED=
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); [ $QUIET = 1 ] || echo "PASS  $1"; else FAILN=$((FAILN + 1)); FAILED="$FAILED $1"; [ $QUIET = 1 ] || echo "FAIL  $1 ($2)"; fi; }

# ---- a checkout with a finished build, and the Mac it goes to
mkdir -p "$T/bin" "$T/co/tools/firmware" "$T/co/build/VermilionBoot.kext/Contents/MacOS" "$T/co/build/VermilionAccel.kext" "$T/fw"
cp -R "$ROOT/tools/phxctl" "$T/co/tools/phxctl"; rm -rf "$T/co/tools/phxctl/vcn"
printf '#!/bin/sh\n[ "${SIM_RUNNING:-0}" = 1 ]\n' >"$T/bin/pgrep"
printf '#!/bin/sh\n[ -z "${SIM_FREE:-}" ] || { echo "Filesystem 1024-blocks Used Available Capacity Mounted"; echo "efi 200000 1 $SIM_FREE 1%% /x"; exit 0; }\nexec /bin/df "$@"\n' >"$T/bin/df"
# SIM_MV=<n>: the n-th mv fails; SIM_CP=<text>: a cp whose arguments hold the text copies only a part and says it went well
printf '#!/bin/sh\nn=$(($(cat "$SIM_W/mv" 2>/dev/null || echo 0) + 1)); echo $n >"$SIM_W/mv"; [ "${SIM_MV:-0}" != $n ] || exit 1\nexec /bin/mv "$@"\n' >"$T/bin/mv"
printf '#!/bin/sh\n/bin/cp "$@" || exit 1\n[ -n "${SIM_CP:-}" ] || exit 0\nfor l; do :; done\ncase "$*" in *"$SIM_CP"*) if [ -d "$l" ]; then : >"$l/Contents/MacOS/VermilionBoot"; else : >"$l"; fi;; esac\nexit 0\n' >"$T/bin/cp"
command -v md5 >/dev/null 2>&1 || printf '#!/bin/sh\nmd5sum "$2" | cut -d" " -f1\n' >"$T/bin/md5"
chmod +x "$T/bin"/*; export PATH="$T/bin:$PATH"
for f in phxctl mesboot metaltest phxdisplay; do echo "new $f" >"$T/co/build/$f"; done
echo new >"$T/co/build/VermilionBoot.kext/Contents/MacOS/VermilionBoot"; echo new >"$T/co/build/VermilionBoot.kext/Contents/Info.plist"; echo new >"$T/co/build/VermilionAccel.kext/x"
for f in a.bin b.bin; do echo "firmware $f" >"$T/fw/$f"; echo "$f $(md5 -q "$T/fw/$f") 15"; done >"$T/co/tools/firmware/fw.lock"
(cd "$T/co" && git init -q . && git add tools && git -c user.name=t -c user.email=t@localhost commit -q -m x && git rev-parse HEAD >build/COMMIT) || { echo "git failed" >&2; exit 1; }

world() {   # an older installation: old files, a flag, saved state, an old kext on the EFI volume
  rm -rf "$W"; mkdir -p "$W/out" "$W/root/Library/Vermilion/phxctl" "$W/root/Library/Vermilion/sbin" "$W/efi/EFI/OC/Kexts/VermilionBoot.kext/Contents/MacOS" "$W/efi/EFI/OC/Kexts/Lilu.kext"
  V=$W/root/Library/Vermilion; K=$W/efi/EFI/OC/Kexts/VermilionBoot.kext; KP=$W/root/Library/VermilionBoot.kext.previous
  /bin/cp -R "$T/co/build/." "$W/out/"
  for f in phxboot-navi31.sh sbin/phxctl sbin/mesboot phxctl.bin phxctl/phxdisplay metaltest; do echo old >"$V/$f"; done; echo 456 >"$V/phxboot-uclk"; : >"$V/phxboot-displays"
  echo old >"$K/Contents/MacOS/VermilionBoot"; echo old >"$K/Contents/Info.plist"; echo '<string>VermilionBoot.kext</string>' >"$W/efi/EFI/OC/config.plist"
  SIM_RUNNING=0; SIM_MV=0; SIM_CP=; SIM_FREE=; }
up() { rm -f "$W/mv"; SIM_W=$W SIM_RUNNING=$SIM_RUNNING SIM_MV=$SIM_MV SIM_CP=$SIM_CP SIM_FREE=$SIM_FREE VERMILION_NOCHOWN=1 VERMILION_ROOT=$W/root VERMILION_OUT=$W/out PHX_FW=${FWD:-$T/fw} sh "$U" "$@" >"$W/log" 2>&1; RC=$?; }
is() { [ "$(cat "$V/sbin/phxctl" 2>/dev/null) / $(cat "$V/sbin/mesboot" 2>/dev/null)" = "$1" ]; }
OLDV='is "old / old" && [ "$(cat "$V/phxboot-navi31.sh")" = old ] && [ -e "$V/phxboot-displays" ]'
NEWV='is "new phxctl / new mesboot" && cmp -s "$V/phxboot-navi31.sh" "$T/co/tools/phxctl/phxboot-navi31.sh"'
kext() { [ "$(cat "$K/Contents/MacOS/VermilionBoot" 2>/dev/null) $(cat "$K/Contents/Info.plist" 2>/dev/null)" = "$1 $1" ]; }
clean() { [ "$(ls "$W/efi/EFI/OC/Kexts" | tr '\n' ' ')" = "Lilu.kext VermilionBoot.kext " ]; }
mode() { if [ "$(uname -s)" = Darwin ]; then stat -f %Lp "$1"; else stat -c %a "$1"; fi; }

cases() {
  world; chmod 777 "$V"; up tools
  ok tools_new '[ $RC = 0 ] && eval "$NEWV" && [ "$(cat "$V/phxctl/phxdisplay") / $(cat "$V/metaltest") / $(cat "$V/phxctl.bin")" = "new phxdisplay / new metaltest / new phxctl" ]'
  ok flags_stay '[ "$(cat "$V/phxboot-uclk")" = 456 ] && [ -e "$V/phxboot-displays" ]'
  ok whole_installation '[ -z "$(sed -n "/^sudo cp tools/s/^sudo cp \(.*\) [^ ]*$/\1/p" "$ROOT/docs/INSTALL.md" | tr " " "\n" | grep "^tools/phxctl" | while read -r f; do [ -n "$(find "$V" -name "${f##*/}")" ] || echo "$f"; done)" ]'
  ok firmware_there 'cmp -s "$T/fw/a.bin" "$V/fw/navi31/a.bin" && cmp -s "$T/fw/b.bin" "$V/fw/navi31/b.bin" && [ -s "$V/vcnup/vcn/vcn0_area.bin" ]'
  ok only_root_writes '[ "$(mode "$V") $(mode "$V/sbin/phxctl") $(mode "$V/vcnup/vcn_up.sh")" = "755 755 755" ]'
  ok checkout_untouched '[ ! -e "$T/co/tools/phxctl/vcn" ]'
  up tools; ok again_keeps_the_old_one '[ $RC = 0 ] && grep -q "already in" "$W/log" && [ "$(cat "$V.previous/sbin/phxctl")" = old ] && [ ! -e "$V.new" ]'
  up undo; ok undo_tools '[ $RC = 0 ] && eval "$OLDV"'
  up undo; ok undo_undo '[ $RC = 0 ] && eval "$NEWV"'
  world; rm "$W/out/phxdisplay"; up tools; ok no_old_program_next_to_new '[ $RC = 0 ] && [ ! -e "$V/phxctl/phxdisplay" ] && grep -q "not installed: phxdisplay" "$W/log"'
  world; rm -rf "$V"; up tools; ok first_time '[ $RC = 0 ] && eval "$NEWV"'
  world; SIM_RUNNING=1; up tools; ok not_while_it_runs '[ $RC = 1 ] && eval "$OLDV"'
  world; echo 0123 >"$W/out/COMMIT"; up tools; ok another_version '[ $RC = 1 ] && eval "$OLDV"'; up kext "$W/efi"; ok another_version_kext '[ $RC = 1 ] && kext old'
  world; rm "$W/out/COMMIT"; up tools; ok unfinished_build '[ $RC = 1 ] && eval "$OLDV"'
  world; rm "$W/out/mesboot"; up tools; ok missing_program '[ $RC = 1 ] && eval "$OLDV" && [ ! -e "$V.new" ] && grep -q "mesboot is missing" "$W/log"'
  world; /bin/cp -R "$T/fw" "$W/fw"; echo x >"$W/fw/b.bin"; FWD=$W/fw; up tools; ok wrong_firmware '[ $RC = 1 ] && eval "$OLDV" && grep -q "b\.bin" "$W/log"'
  rm "$W/fw/b.bin"; up tools; ok missing_firmware '[ $RC = 1 ] && eval "$OLDV"'; FWD=
  world; SIM_CP=sbin/mesboot; up tools; ok half_a_copy '[ $RC = 1 ] && eval "$OLDV"'
  world; SIM_MV=2; up tools; ok swap_fails '[ $RC = 1 ] && eval "$OLDV"'
  world; up undo; ok nothing_to_undo '[ $RC = 1 ] && eval "$OLDV"'

  world; up kext "$W/efi"; ok kext_new '[ $RC = 0 ] && kext new && clean && [ "$(cat "$KP/Contents/MacOS/VermilionBoot")" = old ]'
  up kext "$W/efi"; ok kext_again '[ $RC = 0 ] && [ "$(cat "$KP/Contents/MacOS/VermilionBoot")" = old ]'
  up undo "$W/efi"; ok kext_undo '[ $RC = 0 ] && kext old && clean && [ "$(cat "$KP/Contents/MacOS/VermilionBoot")" = new ]'
  world; : >"$K/Contents/._Info.plist"; up kext "$W/efi"; up undo "$W/efi"; ok undo_with_finder_files '[ $RC = 0 ] && kext old && clean'
  world; SIM_FREE=500; up kext "$W/efi"; ok efi_full '[ $RC = 1 ] && kext old && clean'
  world; SIM_CP=efi/EFI; up kext "$W/efi"; ok half_a_kext '[ $RC = 1 ] && kext old && clean'
  world; SIM_CP=kext.previous; up kext "$W/efi"; ok half_a_backup '[ $RC = 1 ] && kext old && clean && [ ! -e "$KP" ]'
  world; SIM_MV=2; up kext "$W/efi"; ok kext_swap_fails '[ $RC = 1 ] && kext old'
  world; rm "$W/efi/EFI/OC/config.plist"; up kext "$W/efi"; ok another_volume '[ $RC = 1 ] && kext old && clean'
  world; echo x >"$W/efi/EFI/OC/config.plist"; up kext "$W/efi"; ok not_in_the_config '[ $RC = 1 ] && kext old && clean'
  world; : >"$W/out/VermilionBoot.kext/Contents/MacOS/VermilionBoot"; up kext "$W/efi"; ok empty_kext '[ $RC = 1 ] && kext old && clean'
  world; mkdir -p "$W/root/Library/Extensions/VermilionAccel.kext"; up kext "$W/efi"; ok other_accelerator_named '[ $RC = 0 ] && grep -q "^NOTE: .*VermilionAccel" "$W/log"'
  world; up; ok no_word '[ $RC = 2 ] && eval "$OLDV" && [ "$(grep -c "^sudo sh" "$W/log")" = 4 ]'; }
W=$T/w; U=$T/co/tools/phxctl/update.sh; cases
[ "$(id -u)" = 0 ] || { world; VERMILION_ROOT=$W/root sh "$U" tools >"$W/log" 2>&1; RC=$?; ok needs_root '[ $RC = 1 ] && eval "$OLDV"'; }

# ---- mutations of the script: each must fail a check above
QUIET=1; P0=$PASSN; F0=$FAILN; NAMES=
mut() { # mut <name> <text found exactly once> <replacement>
  NAMES="$NAMES $1"; python3 -I - "$UPD" "$T/co/tools/phxctl/$1.sh" "$2" "$3" <<'PY' || { echo "BAD     $1: text not found exactly once" >"$T/$1.res"; return; }
import sys
s = open(sys.argv[1]).read()
if s.count(sys.argv[3]) != 1: sys.exit(1)
open(sys.argv[2], "w").write(s.replace(sys.argv[3], sys.argv[4]))
PY
  ( W=$T/w.$1; U=$T/co/tools/phxctl/$1.sh; FAILN=0; FAILED=; cases; if [ $FAILN -gt 0 ]; then echo "CAUGHT  $1 ($FAILED )"; else echo "MISSED  $1"; fi >"$T/$1.res"; rm -rf "$W" ) &
  while [ "$(jobs -rp | wc -l)" -ge "${PAR:-3}" ]; do /bin/sleep 0.05; done; }
mut any_build '[ "$(cat "$OUT/COMMIT")" = "$head" ] ||' 'true ||'
mut unfinished_ok '[ -f "$OUT/COMMIT" ] || die' '[ -f "$OUT/COMMIT" ] || return 0; true || die'
mut while_running 'if pgrep -f "$V/" >/dev/null 2>&1; then' 'if false; then'
mut flags_lost 'if [ -d "$V" ]; then cp -Rp "$V/." "$N/"; fi' ':'
mut old_program_stays 'rm -f "$N/metaltest" "$N/phxctl/phxdisplay"' ':'
mut firmware_unchecked '&& [ "$(md5 -q "$N/fw/navi31/$f")" = "$sum" ] ||' '||'
mut firmware_from_before '    if [ -f "$FW/$f" ]; then cp "$FW/$f" "$N/fw/navi31/$f"; fi
' ''
mut programs_unchecked 'for f in phxctl mesboot; do [ -s "$OUT/$f" ]' 'for f in phxctl; do [ -s "$OUT/$f" ]'
mut whole_unchecked 'for f in $LIST; do [ -s "$N/$f" ]' 'for f in $LIST; do true'
mut writable 'chmod -R go-w "$1"' ':'
mut same_again 'if [ -d "$V" ] && same "$N" "$V"; then' 'if false; then'
mut swap_no_way_back '[ ! -d "$V.previous" ] || mv "$V.previous" "$V"; die' 'die'
mut data_in_checkout 'python3 -I "$G/vcn_m1_gen.py" >/dev/null' 'python3 -I "$T/vcn_m1_gen.py" >/dev/null; cp -R "$T/vcn" "$G/"'
mut any_volume '[ -f "$E/config.plist" ] && [ -d "$E/Kexts" ] ||' 'true ||'
mut any_config " && grep -q 'VermilionBoot\\.kext' \"\$E/config.plist\"" ''
mut empty_kext_ok '[ -s "$1/Contents/MacOS/VermilionBoot" ] && ' ''
mut kext_same_again 'if same "$1" "$K"; then' 'if false; then'
mut room_unchecked '[ "$free" -ge "$need" ] ||' 'true ||'
mut kext_unchecked 'same "$1" "$K.new" ||' 'true ||'
mut backup_unchecked ' && same "$K" "$KP.new" ||' ' ||'
mut finder_files "find \"\$KP.new\" -name '._*' -exec rm -f {} +; " ''
mut kext_no_way_back '{ mv "$K.old" "$K"; die "could not put the new kext' '{ die "could not put the new kext'
mut kext_leftover 'rm -rf "$K.old"; sync' 'sync'
mut accelerator_unnamed 'if [ -d "$A" ] && ! same' 'if false && ! same'
wait; for n in $NAMES; do cat "$T/$n.res"; done; C=$(cat "$T"/*.res | grep -c '^CAUGHT'); N=$(echo $NAMES | wc -w)
PASSN=$((P0 + C)); FAILN=$((F0 + N - C))
echo "RESULT: $PASSN passed, $FAILN failed ($((C)) of $((N)) mutations caught)"
[ $FAILN = 0 ]
