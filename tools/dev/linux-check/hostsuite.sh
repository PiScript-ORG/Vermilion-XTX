#!/bin/bash
# SPDX-License-Identifier: MIT
# hostsuite.sh [repo]: run a tests/mock suite that builds host C++ with `xcrun clang++` (and ASan/UBSan) on Linux.
#   SUITE=recover_test.sh (default) | faultdef_test.sh | regguard_test.sh | tempguard_test.sh | bringup_test.sh | ...
# xcrun becomes a pass-through in a scratch dir. clang++ needs the sanitizer runtimes (Ubuntu 24.04:
# sudo apt-get install -y libclang-rt-18-dev). These suites write only into their own mktemp dir under PHX_MOCK_TMP.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
R=$(cd "${1:-$HERE/../../..}" && pwd)
command -v clang++ >/dev/null || { echo "hostsuite: clang++ missing" >&2; exit 2; }
export PHX_MOCK_TMP=${TMPDIR:-/tmp}
X=$(mktemp -d "$PHX_MOCK_TMP/phxhost.XXXXXX") || X=
if [ -z "$X" ] || [ ! -d "$X" ]; then echo "hostsuite: no scratch dir" >&2; exit 1; fi
printf '#!/bin/sh\nexec "$@"\n' > "$X/xcrun" && chmod +x "$X/xcrun"
PATH="$X:$PATH" bash "$R/tests/mock/${SUITE:-recover_test.sh}"
rc=$?
rm -f -- "$X/xcrun" && rmdir -- "$X"
exit $rc
