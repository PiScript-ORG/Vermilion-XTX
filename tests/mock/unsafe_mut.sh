#!/bin/bash
# SPDX-License-Identifier: MIT
# unsafe_mut.sh (XTX fork): mutation check of the daemon's unsafe-install refusal (unsafe_install / UNSAFE in
# tools/phxctl/phxboot-navi31.sh). Each mutation breaks one property on a copy of the daemon; run.sh must then FAIL at
# least one of the named unsafe_* scenarios. A mutation whose text is not found is an error. Exit 0 iff all are caught.
# It also runs acl_test.sh (the ACL patterns, entry by entry; kept in the private development repository at
# docs/audit/hosttests/, or ACL_TEST=<path>; skipped when absent) and checks that the daemon lists ACLs with /bin/ls
# when PHXBOOT_LS is not set. As root only: run.sh skips the unsafe_* / acl_* scenarios otherwise.
#   PAR=1 nice -n 19 sudo bash tests/mock/unsafe_mut.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${DAEMON:-$HERE/../../tools/phxctl/phxboot-navi31.sh}
[ "$(id -u)" = 0 ] || { echo "unsafe_mut: the scenarios it runs need a root-owned fake root: run it as root (sudo)" >&2; exit 2; }
PRE=0
ACL_TEST=${ACL_TEST:-$HERE/../../docs/audit/hosttests/acl_test.sh}
if ! [ -e "$ACL_TEST" ]; then echo "SKIP    acl_test.sh (not in this checkout; ACL_TEST=<path> runs it)"
elif out=$(DAEMON=$SRC bash "$ACL_TEST" 2>&1); then echo "OK      ${out##*$'\n'}"
else echo "$out" | tail -20; echo "BAD     acl_test.sh failed"; PRE=1; fi
if grep -qx 'LSACL=${PHXBOOT_LS:-/bin/ls}' "$SRC"; then echo "OK      LSACL defaults to /bin/ls"
else echo "BAD     the daemon has no line LSACL=\${PHXBOOT_LS:-/bin/ls}"; PRE=1; fi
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
mut tools_dir_skipped   "unsafe_refused unsafe_squat" 'for p in "$0" "$G" "$MB" "$PHXCTL" "$ACCEL"; do' 'for p in "$0" "$MB" "$PHXCTL" "$ACCEL"; do'
mut squat_no_reboot     "unsafe_squat"          '[ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }' ':'
mut refusal_goes_on     "unsafe_refused"        '    [ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }
    exit 0' '    [ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }'
mut allow_ignored       "unsafe_allowed"        'if [ "${PHXBOOT_ALLOW_INSECURE:-0}" = 1 ]; then' 'if false; then'
# audit F11: the ACL check. In the trees every allow entry is refused, above them all but the read-only ones; the
# patterns themselves are covered entry by entry by acl_test.sh, these break the wiring
mut acl_never          "acl_write acl_add_file acl_squat" 'if ! o=$(find "$p" -maxdepth 4 -exec "$LSACL" -led {} + 2>/dev/null) || echo "$o" | grep -Eq "$ACLA"; then' 'if false; then'
mut acl_tree_fail_open "acl_ls_fails" 'if ! o=$(find "$p" -maxdepth 4 -exec "$LSACL" -led {} + 2>/dev/null) || echo' 'o=$(find "$p" -maxdepth 4 -exec "$LSACL" -led {} + 2>/dev/null); if echo'
mut acl_path_fail_open "acl_ls_fails" 'o=$("$LSACL" -led "$f" 2>/dev/null) || { echo "${f//$nl/?} (ls -led failed)"; continue; }' 'o=$("$LSACL" -led "$f" 2>/dev/null) || continue'
mut acl_parents_skipped "acl_parent acl_parent_mb" '    acl_bad above "$d"
    [ "$d" = / ] && break' '    [ "$d" = / ] && break'
mut acl_parent_fail_open "acl_parent_ls_fails" '    acl_bad above "$d"
    [ "$d" = / ] && break' '    e=$("$LSACL" -led "$d" 2>/dev/null | grep -E "$ACLA" | grep -Ev "$ACLS" | head -1); [ -z "$e" ] || echo "$d (ACL entry$e)"
    [ "$d" = / ] && break'
mut acl_parent_not_first "acl_parent_mb" '    acl_bad above "$d"
    [ "$d" = / ] && break' '    [ "$d" = "${p%/*}" ] || acl_bad above "$d"
    [ "$d" = / ] && break'
mut acl_root_skipped   "acl_root" '    acl_bad above "$d"
    [ "$d" = / ] && break
' '    [ "$d" = / ] && break
    acl_bad above "$d"
'
mut acl_self_skipped   "acl_self" 'for p in "$0" "$G" "$MB" "$PHXCTL" "$ACCEL"; do' 'for p in "$G" "$MB" "$PHXCTL" "$ACCEL"; do'
mut acl_phxctl_skipped "acl_phxctl" 'for p in "$0" "$G" "$MB" "$PHXCTL" "$ACCEL"; do' 'for p in "$0" "$G" "$MB" "$ACCEL"; do'
# found in F11's review: absent paths, symbolic links on the way to a path, the kext
mut accel_skipped      "audit_unsafe_accel acl_accel" 'for p in "$0" "$G" "$MB" "$PHXCTL" "$ACCEL"; do' 'for p in "$0" "$G" "$MB" "$PHXCTL"; do'
mut absent_skipped     "audit_unsafe_mb_absent audit_unsafe_phxctl_absent" '    if ! [ -e "$p" ] && ! [ -L "$p" ]; then' '    [ -e "$p" ] || [ -L "$p" ] || continue
    if false; then'
mut absent_sticky_ok   "audit_unsafe_mb_absent audit_unsafe_phxctl_absent" 'o=$({ find "$d" -maxdepth 0 \( ! -user root -o -perm -0020 -o -perm -0002 \) -print' 'o=$({ find "$d" -maxdepth 0 \( ! -user root -o \( \( -perm -0020 -o -perm -0002 \) ! -perm -1000 \) \) -print'
mut absent_one_level   "audit_unsafe_phxctl_absent" 'a=$(dirname "$p"); while ! [ -e "$a" ] && ! [ -L "$a" ]; do a=$(dirname "$a"); done' 'a=$(dirname "$p")'
mut absent_above_skipped "audit_unsafe_mb_absent_above" '      [ "$d" = / ] || above_bad "$(dirname "$d")"' '      :'
mut links_skipped      "audit_unsafe_link_dir audit_unsafe_link_owner" '    links_bad "$p"
' ''
mut link_owner_skipped "audit_unsafe_link_owner" '    [ -z "$(find "$c" -maxdepth 0 ! -user root -print 2>/dev/null)" ] ||' '    true ||'
mut link_dir_skipped   "audit_unsafe_link_dir" '    o=$(above_bad "$d" | head -1); [ -z "$o" ]' '    o=; [ -z "$o" ]'
mut acl_shallow        "acl_depth4 acl_append" '-maxdepth 4 -exec' '-maxdepth 3 -exec'
mut acl_shallow_names  "acl_depth4" 'find "$p" -maxdepth 4 -print0' 'find "$p" -maxdepth 3 -print0'
mut acl_tree_as_above  "acl_tree_reads" 'do acl_bad tree "$o"; done' 'do acl_bad above "$o"; done'
mut acl_tree_lenient   "acl_tree_reads acl_tree_empty" 'if [ "$m" = tree ]; then e=' 'if false; then e='
mut acl_above_as_tree  "acl_tolerated" '    acl_bad above "$d"
    [ "$d" = / ] && break' '    acl_bad tree "$d"
    [ "$d" = / ] && break'
mut acl_tree_fast_lenient "acl_tree_reads" '2>/dev/null) || echo "$o" | grep -Eq "$ACLA"; then' '2>/dev/null) || echo "$o" | grep -E "$ACLA" | grep -Evq "$ACLS"; then'
mut acl_deny_counted   "acl_tolerated" '[[:space:]]allow([[:space:]]|$)'\''' '[[:space:]](allow|deny)([[:space:]]|$)'\'''
mut acl_no_inherited   "acl_add_subdir acl_tree_empty" 'ACLA='\''^[[:space:]]*[0-9]+:[[:space:]].*[[:space:]]allow' 'ACLA='\''^[[:space:]]*[0-9]+:[[:space:]][^[:space:]]+[[:space:]]allow'
mut acl_above_empty_ok "acl_parent_empty" 'allow[[:space:]]+$ACLR(,$ACLR)*(,(' 'allow[[:space:]]+($ACLR(,$ACLR)*)?(,('
mut acl_above_flags_ok "acl_parent_flags" "ACLR='(list|search|" "ACLR='(file_inherit|directory_inherit|list|search|"
mut acl_above_delete_child "acl_parent" "ACLR='(list|search|" "ACLR='(delete_child|list|search|"
mut acl_above_add_file "acl_parent_mb" "ACLR='(list|search|" "ACLR='(add_file|list|search|"
mut acl_above_unanchored "acl_parent acl_parent_mb" 'only_inherit))*[[:space:]]*\$"' 'only_inherit))*"'
mut acl_above_no_flags "acl_tolerated" '(,(file_inherit|directory_inherit|limit_inherit|only_inherit))*[[:space:]]' '[[:space:]]'
mut acl_lines_reader   "acl_newline" "-print0 2>/dev/null | while IFS= read -r -d '' o; do" "-print 2>/dev/null | while IFS= read -r o; do"
mut acl_unnamed_passes "acl_unnamed" 'echo "${o:-$p (an allow ACL entry or an ls failure in it that no single listing named)}"' 'echo "$o"'
mut acl_reason_dropped "acl_write" '[ -z "$e" ] || echo "${f//$nl/?} (ACL entry' '[ -z "$e" ] || echo "${f//$nl/?}" || echo "(ACL entry'
mut_end
echo "-----------------------------------------------------------"
echo "unsafe-install mutations: $CAUGHT caught, $MISSED missed, $BAD bad$([ $PRE = 0 ] || echo "; acl_test.sh or the /bin/ls check FAILED (above)")"
rm -rf "$TMP"
[ "$MISSED" = 0 ] && [ "$BAD" = 0 ] && [ $PRE = 0 ]
