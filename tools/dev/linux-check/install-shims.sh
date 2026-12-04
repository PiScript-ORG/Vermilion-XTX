#!/bin/sh
# SPDX-License-Identifier: MIT
# install-shims.sh (Linux only, as root): put the macOS-tool stand-ins where the mock harness and the boot daemon call
# them by absolute path or on a fixed PATH: /usr/libexec/PlistBuddy, /usr/bin/plutil, /usr/bin/md5. It never replaces
# an existing file (a real tool of the same name, or an earlier install: remove it by hand to reinstall).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
[ "$(uname -s)" = Linux ] || { echo "install-shims: Linux only (macOS has the real tools)" >&2; exit 1; }
[ "$(id -u)" = 0 ] || { echo "install-shims: run as root" >&2; exit 1; }
put() {   # put <shim> <destination>
  if [ -e "$2" ]; then echo "install-shims: $2 exists: left alone"; return 0; fi
  mkdir -p "$(dirname "$2")"; cp "$HERE/shim/$1" "$2"; chmod 755 "$2"; echo "installed $2"; }
put PlistBuddy /usr/libexec/PlistBuddy
put plutil /usr/bin/plutil
put md5 /usr/bin/md5
