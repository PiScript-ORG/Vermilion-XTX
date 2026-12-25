#!/bin/sh
# SPDX-License-Identifier: MIT
# display.sh: phxdisplay, AMD's Display Core as a program that lights the monitors (src/display-core) -> $VERMILION_OUT/phxdisplay.
# Fetches the Linux sources it is made of to deps/ (LINUX_DIR overrides).
. "$(dirname "$0")/lib.sh"
LINUX_DIR=${LINUX_DIR:-$ROOT/deps/linux-6.8}
[ -d "$LINUX_DIR" ] || sh "$ROOT/src/display-core/fetch_linux.sh" "$(dirname "$LINUX_DIR")"
make -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)" -C "$ROOT/src/display-core" LINUX="$LINUX_DIR" OUT="$OUT/display" CC="clang -arch x86_64" EXTRA="$PFX" "$OUT/display/phxdisplay"
cp "$OUT/display/phxdisplay" "$OUT/phxdisplay"
homecheck "$OUT/phxdisplay"
sign "$OUT/phxdisplay"
echo "built $OUT/phxdisplay"
