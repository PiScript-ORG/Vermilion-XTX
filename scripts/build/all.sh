#!/bin/sh
# SPDX-License-Identifier: MIT
# all.sh (XTX fork): build every piece of the stack in order, on the Mac that will run it (the hackintosh itself works,
# booted on the firmware framebuffer). Outputs land in build/ ($VERMILION_OUT), as with the single scripts.
#   scripts/build/all.sh           check the prerequisites, fetch what is missing, build
#   scripts/build/all.sh --check   only check the prerequisites (changes nothing)
# Needs (checked first, all missing ones listed at once): the Command Line Tools (xcrun clang, codesign,
# install_name_tool), git, python3, Rust (cargo) for x86_64-apple-darwin, meson, ninja, glslangValidator, and for Mesa a
# Python 3.10 or newer with mako, pyyaml, markupsafe and packaging (Apple's python3 is 3.9). docs/BUILD.md,
# Prerequisites, has the commands (Homebrew no longer installs on Intel Macs).
# Dependencies it fetches when the variable is unset and the default directory is missing:
#   MKSDK           deps/MacKernelSDK   (git clone https://github.com/acidanthera/MacKernelSDK)
#   MESA_DIR        deps/mesa           (Mesa at f5cb8ee0 from gitlab.freedesktop.org, then patches/mesa 0001-0018)
#   VULKAN_HEADERS  deps/Vulkan-Headers/include if present, else Mesa's own include/ (the headers RADV is built with)
#   PHX_FW          ~/gpu/fw/navi31     (tools/firmware/fetch_firmware.sh; every file checked against fw.lock)
# Not built here: the optional video decoder (phxdec.sh, needs an FFmpeg build; docs/BUILD.md).
. "$(dirname "$0")/lib.sh"
B="$ROOT/scripts/build"
MESA_REV=f5cb8ee032adabef599ae892ec4e42d796b84da9
MESA_PATCHED_TREE=${MESA_PATCHED_TREE:-6035dabf309d5a3e77a738af2ee635e94936808e}   # git rev-parse HEAD^{tree} after patches/mesa; new with every change there
CHECK=0; [ "${1:-}" = --check ] && CHECK=1

say() { printf '\n== %s\n' "$*"; }
die() { printf 'all.sh: %s\n' "$*" >&2; exit 1; }

# ---- prerequisites: every missing one at once -------------------------------------------------------------------
miss=""
need() { command -v "$1" >/dev/null 2>&1 || miss="$miss
  $1: $2"; }
need xcrun "Command Line Tools (xcode-select --install)"
need codesign "Command Line Tools (xcode-select --install)"
need install_name_tool "Command Line Tools (xcode-select --install)"
need git "Command Line Tools (xcode-select --install)"
need python3 "Command Line Tools (xcode-select --install)"
need cargo "Rust: https://rustup.rs (then: rustup target add x86_64-apple-darwin)"
need meson "python3 -m pip install --user meson (docs/BUILD.md, Prerequisites)"
need ninja "python3 -m pip install --user ninja (docs/BUILD.md, Prerequisites)"
need glslangValidator "build glslang (docs/BUILD.md, Prerequisites)"
# Mesa's meson.build takes the first of these that is 3.10 or newer and has the modules
mesa_py=""
for p in python3.16 python3.15 python3.14 python3.13 python3.12 python3.11 python3.10 python3 python; do
  command -v "$p" >/dev/null 2>&1 || continue
  "$p" -c 'import sys; sys.exit(sys.version_info < (3, 10))' >/dev/null 2>&1 || continue
  "$p" -c 'import mako, yaml, markupsafe, packaging' >/dev/null 2>&1 || continue
  mesa_py=$p; break
done
[ -n "$mesa_py" ] || miss="$miss
  Python 3.10 or newer with mako, pyyaml, markupsafe and packaging, for Mesa: docs/BUILD.md, Prerequisites"
if command -v rustup >/dev/null 2>&1 && ! rustup target list --installed 2>/dev/null | grep -qx x86_64-apple-darwin; then
  miss="$miss
  Rust target x86_64-apple-darwin: rustup target add x86_64-apple-darwin"
fi
[ "$(uname -s)" = Darwin ] || miss="$miss
  macOS: the kexts, the plugin and RADV link against macOS; build on a Mac (the hackintosh itself works)"
if [ -n "$miss" ]; then
  printf 'all.sh: missing:%s\n' "$miss" >&2
  exit 1
fi
echo "prerequisites: ok"
[ $CHECK = 1 ] && exit 0

# ---- dependencies ------------------------------------------------------------------------------------------------
mkdir -p "$ROOT/deps"
if [ -z "${MKSDK:-}" ]; then
  MKSDK="$ROOT/deps/MacKernelSDK"
  if [ ! -d "$MKSDK/Headers" ]; then
    say "MacKernelSDK -> $MKSDK"
    git clone --depth 1 https://github.com/acidanthera/MacKernelSDK "$MKSDK" || die "could not clone MacKernelSDK"
  fi
fi
[ -d "$MKSDK/Headers" ] || die "MKSDK=$MKSDK has no Headers/ (a MacKernelSDK checkout)"
export MKSDK

if [ -z "${MESA_DIR:-}" ]; then
  MESA_DIR="$ROOT/deps/mesa"
  if [ ! -d "$MESA_DIR/.git" ]; then
    say "Mesa $MESA_REV -> $MESA_DIR"
    git init -q "$MESA_DIR"
    git -C "$MESA_DIR" remote add origin https://gitlab.freedesktop.org/mesa/mesa.git
    # one commit when the server allows it, else the full history (large)
    git -C "$MESA_DIR" fetch --depth 1 origin "$MESA_REV" || git -C "$MESA_DIR" fetch origin || die "could not fetch Mesa"
    git -C "$MESA_DIR" checkout -q "$MESA_REV" || die "Mesa: commit $MESA_REV not found"
  fi
fi
[ -d "$MESA_DIR/.git" ] || die "MESA_DIR=$MESA_DIR is not a git checkout"
export MESA_DIR
# patches/mesa: applied once (git am needs a committer identity: a local one when the checkout has none). What gets built is
# exactly Mesa at $MESA_REV plus those patches: the tree id names the content, whoever applied them and whenever.
mesa_tree() { git -C "$MESA_DIR" rev-parse -q --verify 'HEAD^{tree}' 2>/dev/null || true; }
if [ "$(mesa_tree)" = "$MESA_PATCHED_TREE" ]; then
  echo "Mesa: patches/mesa already applied"
elif [ -e "$MESA_DIR/src/amd/common/darwin/ac_darwin_drm.c" ]; then
  die "Mesa at $MESA_DIR has another patch series than patches/mesa: remove that directory and run again (git -C $MESA_DIR status shows whether something of yours is in it)"
else
  cur=$(git -C "$MESA_DIR" rev-parse -q --verify HEAD 2>/dev/null || true)
  [ -n "$cur" ] || die "Mesa at $MESA_DIR is an incomplete checkout (an interrupted fetch?): remove that directory and run again"
  [ "$cur" = "$MESA_REV" ] || die "Mesa at $MESA_DIR is at $cur, not $MESA_REV"
  git -C "$MESA_DIR" config user.name >/dev/null 2>&1 || git -C "$MESA_DIR" config user.name "Vermilion build"
  git -C "$MESA_DIR" config user.email >/dev/null 2>&1 || git -C "$MESA_DIR" config user.email "vermilion-build@localhost"
  say "Mesa: applying patches/mesa"
  sh "$B/radv.sh" apply || die "git am failed: see the message above (git -C $MESA_DIR am --abort to start over)"
  [ "$(mesa_tree)" = "$MESA_PATCHED_TREE" ] || die "Mesa at $MESA_DIR is not what patches/mesa should make of it ($(mesa_tree))"
fi
git -C "$MESA_DIR" diff --quiet HEAD -- || die "Mesa at $MESA_DIR has local changes: git -C $MESA_DIR status"

if [ -z "${VULKAN_HEADERS:-}" ]; then
  if [ -f "$ROOT/deps/Vulkan-Headers/include/vulkan/vulkan.h" ]; then VULKAN_HEADERS="$ROOT/deps/Vulkan-Headers/include"
  else VULKAN_HEADERS="$MESA_DIR/include"; fi
fi
[ -f "$VULKAN_HEADERS/vulkan/vulkan.h" ] || die "VULKAN_HEADERS=$VULKAN_HEADERS has no vulkan/vulkan.h"
export VULKAN_HEADERS

PHX_FW=${PHX_FW:-$HOME/gpu/fw/navi31}
export PHX_FW
if [ ! -f "$PHX_FW/dcn_3_2_0_dmcub.bin" ] || [ ! -f "$PHX_FW/psp_13_0_0_sos.bin" ]; then
  say "AMD firmware -> $PHX_FW"
  sh "$ROOT/tools/firmware/fetch_firmware.sh" "$PHX_FW" || die "firmware fetch failed"
fi

rm -f "$OUT/COMMIT"   # tools/phxctl/update.sh: which version a complete build is from
# ---- the build ---------------------------------------------------------------------------------------------------
for s in kext accel tools metaltest translator radv plugin; do
  say "$s"
  sh "$B/$s.sh" || die "$s.sh failed: fix the error above, then run all.sh again"
done
# nothing else needs this one: without it the monitors stay as the PC's firmware lights them
say "display (AMD's display code from Linux, about 140 MB to load the first time)"
DISPLAY_OK=1; sh "$B/display.sh" || DISPLAY_OK=0

git -C "$ROOT" rev-parse HEAD >"$OUT/COMMIT" 2>/dev/null || echo unknown >"$OUT/COMMIT"
say "done: $OUT"
for f in "$OUT"/*.kext "$OUT"/NVMTLDriver "$OUT"/*.dylib "$OUT"/phxctl "$OUT"/mesboot "$OUT"/metaltest "$OUT"/phxdisplay; do
  if [ -e "$f" ]; then echo "  ${f##*/}"; fi
done
[ $DISPLAY_OK = 1 ] || { rm -f "$OUT/phxdisplay"; echo "NOT built: phxdisplay (more monitors, src/display-core): see the error above. Everything else is complete."; }
echo "Next: docs/INSTALL.md sections 3-7 (and docs/XTX.md for the RX 7900 XTX)."
[ -f "$OUT/air-runtime/libLLVM.dylib" ] || echo "Not built here, but the accelerated desktop needs it: the shader reader, sh scripts/build/llvm.sh (about 12 GB, 30 to 90 minutes; docs/INSTALL.md 5.2)."
