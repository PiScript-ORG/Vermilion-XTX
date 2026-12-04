#!/bin/bash
# SPDX-License-Identifier: MIT
# kcheck.sh [repo]: compile (no link) both kexts for x86_64-apple-macos11 against MacKernelSDK headers, on Linux or
# macOS, with the flags of src/vermilion-boot/build.sh and src/vermilion-accel/build.sh. A check that the C++ is valid
# for the kext target: nothing is linked (ld64 only exists on macOS) and nothing here is shipped.
#   MKSDK=<MacKernelSDK checkout>   default <repo>/deps/MacKernelSDK (git clone https://github.com/acidanthera/MacKernelSDK)
#   EXTRA="-D... -W..."             extra flags for every translation unit (e.g. EXTRA=-DPHX_VKBD)
#   KEEP=1                          keep the temporary copy and the objects
# The generated firmware header src/vermilion-boot/phx_c3_image.inc is replaced by a zero-filled stand-in in the
# temporary copy (the real one needs AMD's dcn_3_2_0_dmcub.bin); never ship anything built this way.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
R=$(cd "${1:-$HERE/../../..}" && pwd)
MKSDK=${MKSDK:-$R/deps/MacKernelSDK}
[ -d "$MKSDK/Headers" ] || { echo "kcheck: no MacKernelSDK at $MKSDK (set MKSDK)" >&2; exit 2; }
command -v clang++ >/dev/null || { echo "kcheck: clang++ not found" >&2; exit 2; }
TMP=$(mktemp -d "${TMPDIR:-/tmp}/kcheck.XXXXXX") && [ -d "$TMP" ] || { echo "kcheck: mktemp failed" >&2; exit 2; }
cp -R "$R/src" "$TMP/src"
python3 - "$TMP/src/vermilion-boot/phx_c3_image.inc" <<'PY'
import sys
n = 20480
with open(sys.argv[1], 'w') as f:
    f.write('static constexpr unsigned kPhxC3ImageWords = %du;\n' % n)
    f.write('static constexpr uint32_t kPhxC3ImageCrc32 = 0x00000000u;\n')
    f.write('static const uint16_t kPhxC3Image[%d] = {0};\n' % n)
PY
T="-target x86_64-apple-macosx11.0"
BASE="$T -fapple-kext -mkernel -nostdinc -I$MKSDK/Headers -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT -std=c++17 -fno-rtti -fno-exceptions -fno-builtin -fno-common -Wall ${EXTRA:-}"
rc=0
run() {   # run <name> <log> clang args...
  local name=$1 log=$2; shift 2
  if "$@" 2>"$log"; then st=ok; else st=FAIL; rc=1; fi
  printf '%-28s %-4s warnings=%s\n' "$name" "$st" "$(grep -c 'warning:' "$log")"
  grep -E 'error:' "$log" | head -15
}
B="$TMP/src/vermilion-boot"
run VermilionBoot "$TMP/boot.log" clang++ $BASE -Os -c "$B/PhxBringup.cpp" -o "$TMP/boot.o"
clang $T -mkernel -fno-builtin -fno-common -nostdinc -I"$MKSDK/Headers" -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT \
  -x c -c "$B/kmod_info.c" -o "$TMP/kmod.o" 2>"$TMP/kmod.log" || { echo "kmod_info FAIL"; rc=1; }
A="$TMP/src/vermilion-accel"
W="-Wno-unused-parameter -Wno-inconsistent-missing-override"
run accel/nvrm-accel.cpp "$TMP/a1.log" clang++ $BASE -O2 -I"$A" -I"$A/accel" -I"$A/accel/iofam" -I"$A/accel/re" \
  -DNMX_ACCEL -DNM_TAHOE -DPHX_FB $W -Wno-unused-function -Wno-unused-variable -c "$A/accel/nvrm-accel.cpp" -o "$TMP/a1.o"
for f in phxfb phxagdc phxsurfmap_k phxrotate_k; do
  run "accel/$f.cpp" "$TMP/$f.log" clang++ $BASE -O2 -I"$A" $W -c "$A/accel/$f.cpp" -o "$TMP/$f.o"
done
echo "rc=$rc"
if [ "${KEEP:-0}" = 1 ]; then echo "kept $TMP"; else rm -rf "$TMP"; fi
exit $rc
