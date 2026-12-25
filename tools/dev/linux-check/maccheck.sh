#!/bin/bash
# SPDX-License-Identifier: MIT
# maccheck.sh [repo]: compiles and links the command line programs (phxctl, mesboot, vcn_write_test, submit_test, phxdisplay) for
# x86_64 macOS on Linux, with macOS' own C headers and its list of system functions, both of which the Zig compiler brings along:
# what builds with glibc need not build on a Mac. The frameworks are not in there: src/display-core/test/mac declares what the
# programs use of IOKit and CoreFoundation, and exactly those names may stay open in the link. Nothing made here is shipped or run.
#   ZIG=<zig>        default: zig in PATH, or `python3 -m ziglang` (pip install ziglang)
#   LINUX_DIR=<dir>  linux-6.8 for phxdisplay (default <repo>/deps/linux-6.8); without it that one is left out, and said so
set -u
HERE=$(cd "$(dirname "$0")" && pwd); R=$(cd "${1:-$HERE/../../..}" && pwd); LINUX_DIR=${LINUX_DIR:-$R/deps/linux-6.8}
if [ -z "${ZIG:-}" ]; then
  if command -v zig >/dev/null; then ZIG=zig; elif python3 -c 'import ziglang' 2>/dev/null; then ZIG="python3 -m ziglang"
  else echo "maccheck: no zig (pip install ziglang, or ZIG=...)" >&2; exit 2; fi
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/maccheck.XXXXXX") && [ -d "$T" ] || exit 2; trap 'rm -rf "$T"' EXIT
export ZIG_GLOBAL_CACHE_DIR=${ZIG_GLOBAL_CACHE_DIR:-$T/cache} ZIG_LOCAL_CACHE_DIR=${ZIG_LOCAL_CACHE_DIR:-$T/cache}
mkdir -p "$T/bin"
cat >"$T/cc" <<EOF
#!/bin/bash
a=(); while [ \$# -gt 0 ]; do case "\$1" in -framework) shift;; *) a+=("\$1");; esac; shift; done
exec $ZIG cc -target x86_64-macos.13.0 -idirafter "$R/src/display-core/test/mac" "\${a[@]}"
EOF
printf '#!/bin/sh\nshift\nexec %s ar --format=darwin rcs "$@"\n' "$ZIG" >"$T/bin/ar"; chmod +x "$T/cc" "$T/bin/ar"
rc=0
# IOKit and CoreFoundation, and nothing else, may be missing
judge() {   # judge <name> <log>
  local bad; bad=$(grep -E "error|undefined symbol" "$2" | grep -vE "undefined symbol: _(IO[A-Z][A-Za-z0-9]*|CF[A-Z][A-Za-z]*|kCF[A-Za-z]*|kIO[A-Za-z]*|sim_vfct)$" | head -8 | cut -c1-200)
  if [ -n "$bad" ] || ! [ -s "$2" ]; then echo "FAIL  $1"; echo "$bad" | sed 's/^/      /'; rc=1; else echo "PASS  $1"; fi; }
for t in phxctl mesboot vcn_write_test submit_test; do
  "$T/cc" -O2 -Wall -o "$T/$t" "$R/tools/phxctl/$t.c" >"$T/$t.log" 2>&1; judge "$t" "$T/$t.log"
done
if [ -d "$LINUX_DIR/drivers/gpu/drm/amd/display/dc/dcn32" ]; then
  PATH=$T/bin:$PATH make -k -j"${PAR:-4}" -C "$R/src/display-core" CC="$T/cc" LINUX="$(cd "$LINUX_DIR" && pwd)" OUT="$T/display" "$T/display/phxdisplay" >"$T/display.log" 2>&1
  judge phxdisplay "$T/display.log"
else echo "SKIP  phxdisplay: no Linux sources at $LINUX_DIR (src/display-core/fetch_linux.sh)"; fi
echo "maccheck: rc=$rc"; exit $rc
