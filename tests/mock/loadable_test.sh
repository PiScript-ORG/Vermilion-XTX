#!/bin/bash
# SPDX-License-Identifier: MIT
# loadable_test.sh: the environment of a program must not decide which code the plugin and the video decoder load into it: the rule
# (loadable_test.c), that every place asks it, and mutations. On Linux through tools/dev/linux-check/hostsuite.sh.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); P=$HERE/../../src/metal-plugin; V=$HERE/../../src/video-decoder; CC=${CC:-cc}
T=$(mktemp -d "${PHX_MOCK_TMP:-${TMPDIR:-/tmp}}/loadable.XXXXXX") && [ -d "$T" ] || exit 1; trap 'rm -rf "$T"' EXIT
PASSN=0; FAILN=0
ok() { local n=$1; shift; if eval "$*"; then PASSN=$((PASSN+1)); echo "PASS  $n"; else FAILN=$((FAILN+1)); echo "FAIL  $n ($*)"; fi; }
unit() { local i=$1 o=$2; shift 2; $CC -std=gnu11 -O1 "$@" -I"$i" "$HERE/loadable_test.c" -o "$o" 2>"$o.log" || return 2; timeout 20 "$o" >"$o.out" 2>&1 || return 1; }
unit "$P" "$T/u" -g -Wall -Wextra -Werror -fsanitize=address,undefined; rc=$?; cat "$T/u.log" "$T/u.out" | sed 's/^/  /'
ok unit '[ $rc = 0 ]'
# what names code: never read with a bare getenv
ok asked_everywhere '! grep -nE "getenv\(\"(NVMTL_ICD_LIB|NVMTL_NVK_DYLIB|NVMTL_VENDOR_PLUGIN_PATH|NVMTL_SPV_OVERRIDE_DIR|PHXDEC_ICD|VK_ICD_FILENAMES)\"" "$P"/*.m "$P"/*.c "$P"/*.h "$V"/*.c'
ok no_library_from_a_variable '! grep -nE "dlopen\([^;]*getenv" "$P"/*.m "$P"/*.c "$V"/*.c'
ok decoder_overwrites 'grep -q "setenv(\"FFPHX_VK_ICD\", icd ? icd : PHXDEC_DEFAULT_ICD, 1);" "$V/phxdec_hevc.c"'
ok loader_ours_only 'grep -q "setenv(\"VK_ICD_FILENAMES\", NVMTL_ICD, 1);" "$P/nvmtl_vk.c" && grep -q "setenv(\"VK_LOADER_LAYERS_DISABLE\", \"~all~\", 1);" "$P/nvmtl_vk.c" && [ "$(grep -c "NVMTL_LOADER, RTLD_NOW" "$P/nvmtl_vk.c")" = 1 ]'
caught=0; total=0
mut() { local d=$T/$1; mkdir -p "$d"; total=$((total+1))
  python3 -I - "$P/nvmtl_loadable.h" "$d/nvmtl_loadable.h" "$2" "$3" <<'PY' || { echo "BAD     $1: text not found exactly once"; return; }
import sys
p, q, a, b = sys.argv[1:]
s = open(p).read()
if s.count(a) != 1: sys.exit(1)
open(q, 'w').write(s.replace(a, b))
PY
  unit "$d" "$d/u" -w; case $? in 1) caught=$((caught+1));; 2) echo "BAD     $1: does not compile";; *) echo "MISSED  $1";; esac; }
mut relative "path[0] != '/'" 'false'
mut long ' || n >= sizeof p' ' || n >= 1u << 20'
mut link ': S_ISREG(st.st_mode)) || st.st_uid' ': true) || st.st_uid'
mut owner 'S_ISREG(st.st_mode)) || st.st_uid != 0 || ' 'S_ISREG(st.st_mode)) || '
mut writable '|| st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH))) return false;
    for' '|| st.st_uid != 0) return false;
    for'
mut dots 'if (!strcmp(cut, "/..") || !strcmp(cut, "/.")) return false;' ''
mut above_owner 'S_ISDIR(st.st_mode) || st.st_uid != 0 || (' 'S_ISDIR(st.st_mode) || ('
mut above_link '!S_ISDIR(st.st_mode) || st.st_uid != 0' 'st.st_uid != 0'
mut only_parent '    for (;;) {' '    for (int i = 0; i < 1; i++) {'
mut top ' && !(st.st_mode & (S_IWGRP | S_IWOTH));' ';'
mut any_value 'nvmtl_root_only_kind(v, false) ? v : NULL' 'v'
mut any_dir 'nvmtl_root_only_kind(v, true) ? v : NULL' 'v'
ok mutations "[ $caught = $total ]"
echo "RESULT: $PASSN passed, $FAILN failed ($caught of $total mutations caught)"; [ $FAILN = 0 ]
