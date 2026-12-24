#!/bin/bash
# alltest.sh [repo]: scenario tests of scripts/build/all.sh with stub tools and stub component scripts.
set -u
R=$(cd "${1:-$(dirname "$0")/../../..}" && pwd)
pass=0; fail=0
commit() { git -C "$W/repo/deps/$1" add -A && git -C "$W/repo/deps/$1" -c user.name=t -c user.email=t@t commit -q --allow-empty -m x; }
mkworld() {   # a copy of the build scripts with every component script replaced by a recorder
  W=$(mktemp -d /tmp/alltest.XXXXXX) && [ -d "$W" ] || exit 1
  mkdir -p "$W/repo/scripts/build" "$W/repo/tools/firmware" "$W/bin" "$W/home"
  cp "$R/scripts/build/all.sh" "$R/scripts/build/lib.sh" "$W/repo/scripts/build/"
  for s in kext accel tools metaltest translator radv plugin display; do
    printf '#!/bin/sh\necho "STEP %s $*" >> "%s/calls"\n[ "${FAIL_STEP:-}" = %s ] && exit 3\nexit 0\n' "$s" "$W" "$s" > "$W/repo/scripts/build/$s.sh"
  done
  printf '#!/bin/sh\necho "FETCHFW $*" >> "%s/calls"\nmkdir -p "$1"; : > "$1/dcn_3_2_0_dmcub.bin"; : > "$1/psp_13_0_0_sos.bin"\n' "$W" > "$W/repo/tools/firmware/fetch_firmware.sh"
  for t in xcrun codesign install_name_tool cargo meson ninja glslangValidator; do printf '#!/bin/sh\nexit 0\n' > "$W/bin/$t"; done
  printf '#!/bin/sh\n[ "$1" = target ] && echo x86_64-apple-darwin\nexit 0\n' > "$W/bin/rustup"
  printf '#!/bin/sh\necho Darwin\n' > "$W/bin/uname"
  printf '#!/bin/sh\nexit 0\n' > "$W/bin/python3"
  chmod +x "$W"/bin/* "$W"/repo/scripts/build/*.sh "$W"/repo/tools/firmware/*.sh
  # deps present by default: MacKernelSDK, a patched Mesa (git repo), firmware
  mkdir -p "$W/repo/deps/MacKernelSDK/Headers" "$W/repo/deps/mesa/src/amd/common/darwin" "$W/repo/deps/mesa/include/vulkan"
  git -C "$W/repo/deps/mesa" init -q
  echo "int acd_iokit_pci_revision(void);" > "$W/repo/deps/mesa/src/amd/common/darwin/ac_darwin_iokit.c"
  : > "$W/repo/deps/mesa/include/vulkan/vulkan.h"
  commit mesa; TREE=$(git -C "$W/repo/deps/mesa" rev-parse 'HEAD^{tree}')
  mkdir -p "$W/home/gpu/fw/navi31"; : > "$W/home/gpu/fw/navi31/dcn_3_2_0_dmcub.bin"; : > "$W/home/gpu/fw/navi31/psp_13_0_0_sos.bin"
}
run() { (cd "$W/repo" && env -u MKSDK -u MESA_DIR -u VULKAN_HEADERS -u PHX_FW HOME="$W/home" MESA_PATCHED_TREE=$TREE PATH="$W/bin:${SYS:-/usr/bin:/bin}" sh scripts/build/all.sh ${ARG:-} > "$W/out" 2>&1); echo $? > "$W/rc"; }
check() {   # check <name> <cond...>
  local n=$1; shift
  if eval "$*"; then pass=$((pass+1)); echo "PASS $n"; else fail=$((fail+1)); echo "FAIL $n: $*"; sed 's/^/    /' "$W/out" | tail -8; fi
  rm -rf "$W"; }

mkworld; ARG=--check run; check check_ok '[ "$(cat $W/rc)" = 0 ] && grep -q "prerequisites: ok" $W/out && [ ! -e $W/calls ]'
# the machine this runs on may have them itself: a copy of its tools without the two
mkworld; rm "$W/bin/meson" "$W/bin/glslangValidator"; mkdir "$W/sys"; ln -s /usr/bin/* /bin/* "$W/sys/" 2>/dev/null; rm -f "$W/sys/meson" "$W/sys/glslangValidator"
SYS=$W/sys ARG=--check run; check check_missing '[ "$(cat $W/rc)" = 1 ] && grep -q "meson: python3 -m pip install --user meson" $W/out && grep -q "glslangValidator: build glslang" $W/out'
# Apple's python3 is 3.9, Mesa needs 3.10: the check must say so, and must accept a newer one next to it
oldpy() { for p in python3.16 python3.15 python3.14 python3.13 python3.12 python3.11 python3.10 python; do printf '#!/bin/sh\nexit 1\n' > "$W/bin/$p"; done
  printf '#!/bin/sh\ncase "$*" in *version_info*) exit 1;; esac\nexit 0\n' > "$W/bin/python3"; chmod +x "$W"/bin/*; }
mkworld; oldpy; ARG=--check run; check check_old_python '[ "$(cat $W/rc)" = 1 ] && grep -q "Python 3.10 or newer with mako" $W/out'
mkworld; oldpy; printf '#!/bin/sh\nexit 0\n' > "$W/bin/python3.13"; ARG=--check run; check check_newer_python '[ "$(cat $W/rc)" = 0 ] && grep -q "prerequisites: ok" $W/out'
mkworld; oldpy; printf '#!/bin/sh\ncase "$*" in *mako*) exit 1;; esac\nexit 0\n' > "$W/bin/python3.13"; ARG=--check run; check check_no_mako '[ "$(cat $W/rc)" = 1 ] && grep -q "Python 3.10 or newer with mako" $W/out'
mkworld; printf '#!/bin/sh\necho Linux\n' > "$W/bin/uname"; ARG=--check run; check check_not_mac '[ "$(cat $W/rc)" = 1 ] && grep -q "macOS:" $W/out'
mkworld; run; check full_order '[ "$(cat $W/rc)" = 0 ] && [ "$(grep -c ^STEP $W/calls)" = 8 ] && [ "$(awk "{print \$2}" $W/calls | tr "\n" " ")" = "kext accel tools metaltest translator radv plugin display " ] && grep -q "already applied" $W/out'
mkworld; FAIL_STEP=translator run; check step_fails '[ "$(cat $W/rc)" = 1 ] && grep -q "translator.sh failed" $W/out && ! grep -q "STEP radv" $W/calls && ! grep -q "STEP plugin" $W/calls'
mkworld; mkdir -p "$W/repo/build"; : > "$W/repo/build/phxdisplay"; FAIL_STEP=display run; check display_fails '[ "$(cat $W/rc)" = 0 ] && grep -q "NOT built: phxdisplay" $W/out && [ ! -e $W/repo/build/phxdisplay ] && grep -q "Next: docs/INSTALL" $W/out'
mkworld; rm "$W/home/gpu/fw/navi31/psp_13_0_0_sos.bin"; run; check fetch_fw '[ "$(cat $W/rc)" = 0 ] && grep -q "^FETCHFW $W/home/gpu/fw/navi31" $W/calls'
mkworld; : > "$W/repo/deps/mesa/src/amd/common/darwin/ac_darwin_drm.c"; commit mesa; run; check old_series '[ "$(cat $W/rc)" = 1 ] && grep -q "another patch series" $W/out && [ ! -e $W/calls ]'
mkworld; echo "mine" >> "$W/repo/deps/mesa/src/amd/common/darwin/ac_darwin_iokit.c"; run; check local_change '[ "$(cat $W/rc)" = 1 ] && grep -q "has local changes" $W/out && [ ! -e $W/calls ]'
mkworld; rm -rf "$W/repo/deps/mesa"; git init -q "$W/repo/deps/mesa"; run; check incomplete_mesa '[ "$(cat $W/rc)" = 1 ] && grep -q "incomplete checkout" $W/out'
mkworld; rm -rf "$W/repo/deps/mesa/src"; commit mesa; run; check wrong_rev '[ "$(cat $W/rc)" = 1 ] && grep -q "not f5cb8ee0" $W/out'
mkworld; rm -rf "$W/repo/deps/mesa/include"; commit mesa; TREE=$(git -C "$W/repo/deps/mesa" rev-parse 'HEAD^{tree}'); run; check no_vk_headers '[ "$(cat $W/rc)" = 1 ] && grep -q "has no vulkan/vulkan.h" $W/out'
mkworld; mkdir -p "$W/repo/deps/Vulkan-Headers/include/vulkan"; : > "$W/repo/deps/Vulkan-Headers/include/vulkan/vulkan.h"; printf '#!/bin/sh\necho "VKH=$VULKAN_HEADERS MKSDK=$MKSDK FW=$PHX_FW" >> "%s/calls"\nexit 0\n' "$W" > "$W/repo/scripts/build/plugin.sh"; run; check env_passed '[ "$(cat $W/rc)" = 0 ] && grep -q "VKH=$W/repo/deps/Vulkan-Headers/include MKSDK=$W/repo/deps/MacKernelSDK FW=$W/home/gpu/fw/navi31" $W/calls'
echo "alltest: $pass passed, $fail failed"
[ $fail = 0 ]
