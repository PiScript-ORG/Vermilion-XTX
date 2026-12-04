#!/bin/bash
# SPDX-License-Identifier: MIT
# mock.sh [repo] [suite args...]: run one tests/mock suite on Linux, with the macOS-tool stand-ins of ./shim.
#   SUITE=run.sh (default) | b15test.sh | m7test.sh | dettest.sh | wm144_guard_test.sh | unsafe_mut.sh | *_mut.sh ...
# Always run the mock suites through this wrapper on Linux: it gives them a scratch dir (PHX_MOCK_TMP, SCR). The
# harness writes fake sleep/sync/who/pgrep/killall/... into $SCR/bin; upstream's run.sh, with no scratch dir, wrote them
# into /bin (a fake sleep calling /bin/sleep = a fork bomb). This fork's run.sh refuses that, but stay on the wrapper.
# One-time setup (root, Linux only): sudo ./install-shims.sh (PlistBuddy, plutil and md5 must sit where the harness
# and the daemon look for them, /usr/libexec and /usr/bin).
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
R=$(cd "${1:-$HERE/../../..}" && pwd); [ $# -gt 0 ] && shift
[ -x /usr/libexec/PlistBuddy ] && command -v plutil >/dev/null && command -v md5 >/dev/null || {
  echo "mock: PlistBuddy / plutil / md5 missing: run sudo $HERE/install-shims.sh first (Linux)" >&2; exit 2; }
export PHX_MOCK_TMP=${TMPDIR:-/tmp}
SCR=$(mktemp -d "$PHX_MOCK_TMP/phxmock.XXXXXX") && [ -n "$SCR" ] && [ -d "$SCR" ] || { echo "mock: no scratch dir" >&2; exit 1; }
export SCR
mkdir -p "$SCR/shim-path" && ln -sf "$HERE/shim/sed" "$SCR/shim-path/sed"   # BSD `sed -i ''` for the suites
export PATH="$SCR/shim-path:$PATH"
cd "$R/tests/mock" && bash "${SUITE:-run.sh}" "$@"
