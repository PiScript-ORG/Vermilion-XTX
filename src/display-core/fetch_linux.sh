#!/bin/sh
# SPDX-License-Identifier: MIT
# fetch_linux.sh <directory>: AMD's display code as it is in Linux 6.8, from kernel.org, checked against the sum below and
# unpacked there: only the directories the Makefile needs (MIT licensed; nothing of it is in this repository). About 140 MB to load.
set -eu
[ $# = 1 ] || { sed -n 3,5p "$0"; exit 2; }
SUM=c969dea4e8bb6be991bbf7c010ba0e0a5643a3a8d8fb0a2aaa053406f1e965f3
D=$1; T=$D/linux-6.8.tar.xz
[ -d "$D/linux-6.8/drivers/gpu/drm/amd/display/dc/dcn32" ] && { echo "there already: $D/linux-6.8"; exit 0; }
mkdir -p "$D"
sum() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
[ -f "$T" ] && [ "$(sum "$T")" = $SUM ] || curl -fL --retry 3 -o "$T" https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.8.tar.xz
[ "$(sum "$T")" = $SUM ] || { echo "$T is not the file it should be (sha256)" >&2; exit 1; }
tar -C "$D" -xJf "$T" linux-6.8/drivers/gpu/drm/amd/display linux-6.8/drivers/gpu/drm/amd/include linux-6.8/drivers/gpu/drm/amd/amdgpu \
  linux-6.8/drivers/gpu/drm/amd/pm/swsmu/inc linux-6.8/drivers/gpu/drm/display linux-6.8/include/drm linux-6.8/include/linux/hdmi.h
rm -f "$T"; echo "ready: $D/linux-6.8"
