#!/bin/bash
# SPDX-License-Identifier: MIT
# acl_test.sh (audit F11): the daemon's ACL check (acl_bad and its patterns ACLA / ACLR / ACLS in
# tools/phxctl/phxboot-navi31.sh, extracted from it, not copied) against ACL entry lines in Apple ls -le's exact format,
# served by a stand-in ls. The format and the names are those of apple-oss-distributions/file_cmds ls/print.c
# printacl(): " %d: %s%s %s " (index, user:NAME / group:NAME or an upper-case UUID, " inherited", allow / deny /
# unknown), then the permissions that apply to the object's type in table order, then the flags, comma-separated. ls
# prints no name for the generic rights or SYNCHRONIZE: an entry may list nothing, or flags only.
#   tree   (the checked paths and what is below them): every allow entry is refused, whatever it lists;
#   above  (the directories above them): an allow entry is refused unless it lists at least one right and only
#          list, search, readattr, writeattr, readextattr, writeextattr, readsecurity (flags aside).
# Deny and unknown entries are never refused; a path ls fails on always is.
#   bash docs/audit/hosttests/acl_test.sh            (Linux or macOS; bash + grep -E)
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
D=${DAEMON:-$HERE/../../../tools/phxctl/phxboot-navi31.sh}
# The summary line is the last thing it prints: an exit before it (a sourced line that exits) is a failure, never a pass.
T=$(mktemp -d); DONE=0; trap 'rm -rf "$T"; [ $DONE = 1 ] || { echo "acl_test: stopped before the end" >&2; exit 2; }' EXIT
sed -n '/^ACLA=/p; /^ACLR=/p; /^ACLS=/p' "$D" >"$T/pat.sh"
# fn <name>: the function's first line and the indented lines after it, up to the next line that is not indented. Only
# a function, nothing else of the daemon: what is sourced below must not run any of it.
fn(){ awk -v f="$1(){" 'index($0, f) == 1 {p = 1; print; next} p && /^[^[:space:]]/ {exit} p {print}' "$D"; }
{ fn acl_bad; fn acl_selftest; } >"$T/fn.sh"
[ "$(grep -c '^ACL[ARS]=' "$T/pat.sh")" = 3 ] && [ "$(grep -c '^acl_[a-z]*(){' "$T/fn.sh")" = 2 ] && [ "$(wc -l <"$T/fn.sh")" -le 20 ] &&
  ! grep -Eq 'unsafe_install|exit|LSACL=' "$T/fn.sh" && bash -n "$T/fn.sh" ||
  { echo "acl_test: ACLA / ACLR / ACLS, acl_bad or acl_selftest not found (as expected) in $D" >&2; DONE=1; exit 2; }
. "$T/pat.sh"; . "$T/fn.sh"
# the stand-in ls -led: the long line of the path, then the lines in $T/lines (or a failure)
cat >"$T/ls" <<'EOF'
#!/bin/bash
shift; [ -e "$LSFAIL" ] && { echo "ls: $1: Operation not permitted" >&2; exit 1; }
echo "-rwxr-xr-x+ 1 root  wheel  12 Dec  4 10:00 $1"; cat "$ACLT_LINES"
EOF
chmod +x "$T/ls"; export ACLT_LINES=$T/lines LSFAIL=$T/fail
# shellcheck disable=SC2034  # read by the acl_bad sourced above
LSACL=$T/ls
PASSN=0; FAILN=0
t(){ # t <0|1 expected refused> <tree|above> <line>...
  local want=$1 m=$2 got=0 out; shift 2
  printf '%s\n' "$@" >"$T/lines"
  out=$(acl_bad "$m" /x); [ -n "$out" ] && got=1
  if [ "$got" = "$want" ]; then PASSN=$((PASSN + 1)); else FAILN=$((FAILN + 1)); echo "FAIL $m want $want got $got: [$*] -> [$out]"; fi; }
# file_cmds print.c acl_perms[] in table order, with the object types they are printed for (F file, D directory)
PERMS="read:F list:D write:F add_file:D execute:F search:D delete:FD append:F add_subdirectory:D delete_child:D
readattr:FD writeattr:FD readextattr:FD writeextattr:FD readsecurity:FD writesecurity:FD chown:FD"
# ord <right>...: the rights comma-separated in table order, once each, as ls prints them
ord(){ local pt r out=""; for pt in $PERMS; do r=${pt%%:*}; case " $* " in *" $r "*) out=${out:+$out,}$r;; esac; done; echo "$out"; }
FLAGS_D="file_inherit,directory_inherit,limit_inherit,only_inherit"; FLAGS_F="limit_inherit"
SAFE_ABOVE=" list search readattr writeattr readextattr writeextattr readsecurity "
for pt in $PERMS; do
  p=${pt%%:*}; types=${pt#*:}
  for ty in F D; do
    case "$types" in *$ty*) ;; *) continue;; esac
    fl=$FLAGS_F; [ $ty = D ] && fl=$FLAGS_D
    first="read"; [ $ty = D ] && first="list"; last="readsecurity"
    # tree: every allow entry, alone or among others, inherited or not, with flags or not
    t 1 tree " 0: user:alice allow $p"
    t 1 tree " 7: group:staff inherited allow $p"
    t 1 tree " 12: FFFFEEEE-DDDD-CCCC-BBBB-AAAA000001F5 allow $p,$fl"   # a principal ls cannot name: the bare UUID
    t 1 tree " 13: user:FFFFEEEE-DDDD-CCCC-BBBB-AAAA000001F5 allow $p"
    t 1 tree " 1: group:everyone allow $(ord "$first" "$p")"
    t 1 tree " 2: user:alice inherited allow $(ord "$p" "$last"),$fl"
    for m in tree above; do
      t 0 $m " 0: user:alice deny $p"
      t 0 $m " 0: group:everyone inherited deny $p,$fl"
      t 0 $m " 0: user:alice unknown $p"
    done
    # above (directories only): refused unless every right is a safe one
    [ $ty = D ] || continue
    want=1; case "$SAFE_ABOVE" in *" $p "*) want=0;; esac
    t $want above " 0: user:alice allow $p"
    t $want above " 3: group:staff inherited allow $p,$fl"
    t $want above " 4: FFFFEEEE-DDDD-CCCC-BBBB-AAAA000001F5 allow $p"
    t $want above " 1: group:everyone allow $(ord list "$p")"
    t $want above " 2: user:alice allow $(ord search "$p" readsecurity),file_inherit"
  done
done
# above: every safe right together, with every flag; and with one unsafe right among them, wherever it is (also out of
# ls's table order: the check must not depend on the order)
t 0 above " 0: group:admin inherited allow list,search,readattr,writeattr,readextattr,writeextattr,readsecurity,file_inherit,directory_inherit,limit_inherit,only_inherit"
for bad in add_file add_subdirectory delete_child delete writesecurity chown; do
  t 1 above " 0: user:alice allow $bad,list,search"
  t 1 above " 0: user:alice allow list,$bad,search"
  t 1 above " 0: user:alice allow list,search,$bad"
  t 1 above " 0: user:alice allow list,search,$bad,file_inherit"
done
# nothing listed, or flags only: generic rights (not printed) may be all it grants
for m in tree above; do
  t 1 $m " 0: user:alice allow "
  t 1 $m " 0: user:alice allow"
  t 1 $m " 0: user:alice allow file_inherit,directory_inherit"
  t 1 $m " 0: group:staff inherited allow only_inherit"
done
# a later entry is still seen; a deny entry before it changes nothing
t 1 above " 0: group:everyone deny delete" " 1: user:alice allow list,add_file"
t 1 tree " 0: group:everyone deny delete" " 1: user:alice allow read"
t 0 above " 0: group:everyone deny delete" " 1: user:alice allow list,search"
# principals that contain "allow" or a right's name; spaces in a group name (a directory-service group)
t 0 tree " 0: user:allowed deny write"
t 0 above " 0: group:write_allow deny add_file,delete_child"
t 1 tree " 0: user:allowed allow read"
t 1 above " 0: group:DOMAIN\\Domain Users allow list,add_file"
t 0 above " 0: group:DOMAIN\\Domain Users allow list,search"
# extra text after the list (not ls's format) is not taken as safe
t 1 above " 0: user:alice allow list,search delete_child"
# not entry lines: an extended-attribute line of ls -@
t 0 tree "	com.apple.provenance	11 allow write"
# a path ls fails on is refused in both modes, and the reason says so
: >"$T/fail"
for m in tree above; do
  out=$(acl_bad $m /x)
  if [ "$out" = "/x (ls -led failed)" ]; then PASSN=$((PASSN + 1)); else FAILN=$((FAILN + 1)); echo "FAIL $m ls failure: [$out]"; fi
done
rm -f "$T/fail"
# a name that looks like an entry line, on the long line ls prints first, is not taken as one
printf '' >"$T/lines"
for m in tree above; do
  out=$(acl_bad $m "/Library/Vermilion/x 1: y allow write")
  if [ -z "$out" ]; then PASSN=$((PASSN + 1)); else FAILN=$((FAILN + 1)); echo "FAIL $m entry-like name: [$out]"; fi
done
# a newline in the name is shown as ?
nl='
'
printf '%s\n' " 0: user:alice allow write" >"$T/lines"
out=$(acl_bad tree "/a${nl}b")
if [ "$out" = "/a?b (ACL entry 0: user:alice allow write)" ]; then PASSN=$((PASSN + 1)); else FAILN=$((FAILN + 1)); echo "FAIL newline: [$out]"; fi
# acl_selftest passes with the daemon's patterns, and fails when grep cannot compile one, or one matches the wrong lines
st(){ # st <0|1 expected status> <ACLA> <ACLS>
  local got=0; ( ACLA=$2; ACLS=$3; acl_selftest ) 2>/dev/null || got=1
  if [ "$got" = "$1" ]; then PASSN=$((PASSN + 1)); else FAILN=$((FAILN + 1)); echo "FAIL selftest want $1 got $got: [$2] [$3]"; fi; }
st 0 "$ACLA" "$ACLS"
st 1 '(unclosed' "$ACLS"
st 1 "$ACLA" '(unclosed'
st 1 'allow[[:space:]]' "$ACLS"                                   # misses an entry with nothing listed
st 1 '[[:space:]](allow|deny)([[:space:]]|$)' "$ACLS"            # takes deny entries
st 1 "$ACLA" 'x^'                                                  # matches nothing: every entry above refused
st 1 "$ACLA" 'allow'                                               # matches everything: nothing above refused
# the reason names the entry, spaces squeezed
printf '%s\n' "  3:  user:alice   allow   read,write" >"$T/lines"
out=$(acl_bad tree /x)
if [ "$out" = "/x (ACL entry 3: user:alice allow read,write)" ]; then PASSN=$((PASSN + 1)); else FAILN=$((FAILN + 1)); echo "FAIL reason: [$out]"; fi
DONE=1
echo "acl_test: $PASSN passed, $FAILN failed"
[ "$FAILN" = 0 ]
