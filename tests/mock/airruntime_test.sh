#!/bin/bash
# SPDX-License-Identifier: MIT
# airruntime_test.sh (2026-12): the shader reader. scripts/build/llvm.sh must check for every LLVM function the Metal plugin
# looks up (src/metal-plugin/NVMTLLibraryLoad.m), and tools/phxctl/air_runtime_install.sh must put both libraries in place
# or change nothing. Runs in a fake root, no LLVM build, no hardware; mutations of the installer must be CAUGHT.
#   bash tests/mock/airruntime_test.sh      (on Linux: SUITE=airruntime_test.sh bash tools/dev/linux-check/hostsuite.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$HERE/../..
INST=${AIR_INST:-$ROOT/tools/phxctl/air_runtime_install.sh}; PLUGIN=$ROOT/src/metal-plugin/NVMTLLibraryLoad.m; BUILD=$ROOT/scripts/build/llvm.sh
T=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/airruntime.XXXXXX") && [ -n "$T" ] && [ -d "$T" ] || { echo "mock: mktemp failed (T): refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT; PASSN=0; FAILN=0; QUIET=0
ok() { if eval "$2"; then PASSN=$((PASSN + 1)); [ $QUIET = 1 ] || echo "PASS  $1"; else FAILN=$((FAILN + 1)); FAILED="${FAILED:-} $1"; [ $QUIET = 1 ] || echo "FAIL  $1 ($2)"; fi; }

# 1. the functions the plugin looks up, and the ones llvm.sh checks its library for
wanted() { grep -o 'NV_LLVM_LOAD(LLVM[A-Za-z0-9]*)\|"LLVM[A-Za-z0-9]*"' "$PLUGIN" | grep -o 'LLVM[A-Z][A-Za-z0-9]*' | sort -u; }
checked() { sed -n '/^for s in LLVM/,/; do$/p' "$BUILD" | grep -o 'LLVM[A-Za-z0-9]*' | sort -u; }
wanted >"$T/wanted"; checked >"$T/checked"
ok symbols_found '[ "$(wc -l <"$T/wanted")" -ge 30 ]'
ok symbols_all_checked 'cmp -s "$T/wanted" "$T/checked"'

# 2. the installer, in a fake root
world() { rm -rf "$T/w"; W=$T/w; B=$W/root/Library/GPUBundles/NVMTLDriver.bundle/Contents; A=$B/MacOS/air-runtime
  mkdir -p "$B/MacOS" "$W/src/LICENSES" "$W/out"; echo llvm-new >"$W/src/libLLVM.dylib"; echo zstd-new >"$W/src/libzstd.1.dylib"
  echo notice >"$W/src/LICENSES/LLVM-LICENSE.txt"; sums; }
sums() { (cd "$W/src" && shasum -a 256 libLLVM.dylib libzstd.1.dylib >SHA256SUMS); }
old() { mkdir -p "$A"; echo llvm-old >"$A/libLLVM.dylib"; echo zstd-old >"$A/libzstd.1.dylib"; }
inst() { VERMILION_NOCHOWN=1 VERMILION_OUT=$W/out sh "$INST" "$@" >"$W/log" 2>&1; RC=$?; }
is() { [ "$(cat "$A/libLLVM.dylib" 2>/dev/null) $(cat "$A/libzstd.1.dylib" 2>/dev/null)" = "$1" ]; }
mode() { if [ "$(uname -s)" = Darwin ]; then stat -f %Lp "$1"; else stat -c %a "$1"; fi; }
installer() {
  world; old; inst "$W/src" "$W/root"
  ok replaces_both '[ $RC = 0 ] && is "llvm-new zstd-new"'
  world; umask 077; inst "$W/src" "$W/root"; umask 022
  ok readable_by_all '[ "$(mode "$A/libLLVM.dylib") $(mode "$A/libzstd.1.dylib") $(mode "$A") $(mode "$B/Resources/air-runtime/LLVM-LICENSE.txt")" = "755 755 755 644" ]'
  ok nothing_left_over '[ "$(ls -A "$A" | tr "\n" " ")" = "libLLVM.dylib libzstd.1.dylib " ]'
  world; old; echo tampered >"$W/src/libzstd.1.dylib"; inst "$W/src" "$W/root"
  ok bad_sum_changes_nothing '[ $RC != 0 ] && is "llvm-old zstd-old"'
  world; old; rm "$W/src/libzstd.1.dylib" "$W/src/SHA256SUMS"; inst "$W/src" "$W/root"
  ok half_a_reader_refused '[ $RC != 0 ] && is "llvm-old zstd-old"'
  world; rm -rf "$W/root/Library"; inst "$W/src" "$W/root"
  ok no_plugin_refused '[ $RC != 0 ] && [ ! -e "$W/root/Library" ]'
  world; rm "$W/src/SHA256SUMS"; inst "$W/src" "$W/root"
  ok without_sums '[ $RC = 0 ] && is "llvm-new zstd-new"'
  world; mv "$W/src" "$W/out/air-runtime"; inst "" "$W/root"
  ok own_build_by_default '[ $RC = 0 ] && is "llvm-new zstd-new"'
  world; old; inst "" "$W/root"
  ok keeps_the_bundles_copy '[ $RC = 0 ] && is "llvm-old zstd-old" && grep -q "keeping the copy" "$W/log"'
  world; inst "" "$W/root"
  ok nothing_to_install '[ $RC != 0 ] && [ ! -e "$A" ]'
}
installer

# 3. mutations of the installer: each must fail a check above
ORIG=$INST; QUIET=1; P0=$PASSN; F0=$FAILN; CAUGHT=0; MISSED=0
mut() { # mut <name> <text found exactly once> <replacement>
  INST=$T/$1.sh; python3 -I - "$ORIG" "$INST" "$2" "$3" <<'PY' || { echo "BAD     $1: text not found exactly once"; MISSED=$((MISSED + 1)); return; }
import sys
s = open(sys.argv[1]).read()
if s.count(sys.argv[3]) != 1: sys.exit(1)
open(sys.argv[2], "w").write(s.replace(sys.argv[3], sys.argv[4]))
PY
  FAILN=0; FAILED=""; installer
  if [ $FAILN -gt 0 ]; then CAUGHT=$((CAUGHT + 1)); echo "CAUGHT  $1 ($FAILED )"; else MISSED=$((MISSED + 1)); echo "MISSED  $1"; fi; }
mut sums_not_checked '[ "$(sha256of "$S/$f")" = "$sum" ]' 'true'
mut one_file_is_enough '[ -f "$S/libLLVM.dylib" ] && [ -f "$S/libzstd.1.dylib" ] || { echo "air-runtime: $S lacks' '[ -f "$S/libLLVM.dylib" ] || { echo "air-runtime: $S lacks'
mut plugin_not_needed '[ -d "$B/MacOS" ] ||' 'true ||'
mut private_files 'chmod 755 "$B/MacOS/air-runtime/.$f.new"' 'true'
mut private_folder 'chmod 755 "$B/MacOS/air-runtime" "$B/Resources/air-runtime"' 'true'
mut own_build_ignored 'if [ ! -f "$S/libLLVM.dylib" ]; then' 'if true; then'
mut silent_without_anything 'pass a directory with libLLVM.dylib and libzstd.1.dylib"; exit 1' 'pass a directory with libLLVM.dylib and libzstd.1.dylib"; exit 0'
PASSN=$((P0 + CAUGHT)); FAILN=$((F0 + MISSED))
echo "RESULT: $PASSN passed, $FAILN failed"
[ $FAILN = 0 ]
