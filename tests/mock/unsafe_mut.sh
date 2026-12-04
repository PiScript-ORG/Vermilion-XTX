#!/bin/bash
# SPDX-License-Identifier: MIT
# unsafe_mut.sh (XTX fork): mutation check of the daemon's unsafe-install refusal (unsafe_install / UNSAFE in
# tools/phxctl/phxboot-navi31.sh). Each mutation breaks one property on a copy of the daemon; run.sh must then FAIL at
# least one of the named unsafe_* scenarios. A mutation whose text is not found is an error. Exit 0 iff all are caught.
#   PAR=1 nice -n 19 bash tests/mock/unsafe_mut.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${DAEMON:-$HERE/../../tools/phxctl/phxboot-navi31.sh}
TMP=$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/unsafe-mut.XXXXXX") && [ -n "$TMP" ] && [ -d "$TMP" ] || { echo "mock: mktemp failed (TMP): refusing to run" >&2; exit 1; }
. "$HERE/mutlib.sh"
mut() {
  local name=$1 scen=$2 f=$TMP/$1.sh
  mut_make "$SRC" "$f" "$3" "$4" || { mut_bg echo "BAD     $name: text not found exactly once"; return; }
  mut_bg mut_check "$name" "$scen" "$f"; }
mut_check() { local out
  out=$(SCR=$TMP/mock.$1 DAEMON=$3 PAR=1 nice -n 19 bash "$HERE/run.sh" $2 2>&1)
  if echo "$out" | grep -q '^FAIL'; then echo "CAUGHT  $1 ($(echo "$out" | grep '^FAIL' | awk '{print $2}' | tr '\n' ' '))"
  else echo "MISSED  $1 (all of: $2 passed)"; fi; }
mut never_unsafe        "unsafe_refused unsafe_squat" 'UNSAFE=$(unsafe_install)' 'UNSAFE='
mut no_group_write      "unsafe_refused"        '\( -type l -o ! -user root -o -perm -0020 -o -perm -0002 \)' '\( -type l -o ! -user root -o -perm -0002 \)'
mut no_other_write_dir  "unsafe_squat"          '\( -type l -o ! -user root -o -perm -0020 -o -perm -0002 \)' '\( -type l -o ! -user root -o \( ! -type d \( -perm -0020 -o -perm -0002 \) \) \)'
mut symlink_trusted     "audit_unsafe_symlink audit_unsafe_symlink_mb" '\( -type l -o ! -user root -o -perm -0020 -o -perm -0002 \)' '\( ! -user root -o \( ! -type l \( -perm -0020 -o -perm -0002 \) \) \)'
mut guard_before_check  "audit_unsafe_b21_leak audit_unsafe_b21_create" 'if [ $REFUSE = 1 ]; then echo "b21guard: not run (unsafe install, refused below)"
elif b21_ok' 'if b21_ok'
mut tools_dir_skipped   "unsafe_refused unsafe_squat" 'for p in "$0" "$G" "$MB" "$PHXCTL"; do' 'for p in "$0" "$MB" "$PHXCTL"; do'
mut squat_no_reboot     "unsafe_squat"          '[ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }' ':'
mut refusal_goes_on     "unsafe_refused"        '    [ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }
    exit 0' '    [ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }'
mut allow_ignored       "unsafe_allowed"        'if [ "${PHXBOOT_ALLOW_INSECURE:-0}" = 1 ]; then' 'if false; then'
mut_end
echo "-----------------------------------------------------------"
echo "unsafe-install mutations: $CAUGHT caught, $MISSED missed, $BAD bad"
rm -rf "$TMP"
[ "$MISSED" = 0 ] && [ "$BAD" = 0 ]
