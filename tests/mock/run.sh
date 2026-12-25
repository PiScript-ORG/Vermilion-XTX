#!/bin/bash
# SPDX-License-Identifier: MIT
# run.sh — MOCK HARNESS for phxboot-navi31.sh. NO hardware, NO reboot, NO real box.
# Drives the REAL daemon logic against a fake root: every path is redirected (PHXBOOT_*), every external command is a
# shim on PATH driven by SIM_* scenario config, `sleep` is near-instant, `shutdown` is RECORDED not executed, and
# `killall` just flags state. One scenario per failure mode we actually hit (each cost a physical reboot before).
#
#   ./run.sh            run every scenario
#   ./run.sh -k         keep per-scenario work dirs (for debugging a FAIL)
#   ./run.sh name ...   run only the named scenarios
#   PAR=1 ./run.sh      serial (default PAR=2: two shards at once, the output still in scenario order)
#
# Exit 0 iff every scenario passes. Modelled on Cobalt64 tools/pc/m6-stage2-sim/run-scenarios.sh.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
DAEMON=${DAEMON:-$HERE/../../tools/phxctl/phxboot-navi31.sh}
SCR=${SCR:-$(mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/phxboot-mock.XXXXXX")}
# Never run without a scratch dir: with SCR empty, BIN would be /bin and the fakes below (sleep, sync, who, pgrep,
# killall, ...) would overwrite the real tools there (a fake sleep that calls /bin/sleep is then a fork bomb).
[ -n "$SCR" ] && [ "$SCR" != / ] && mkdir -p "$SCR" && [ -d "$SCR" ] || { echo "run.sh: no scratch directory (mktemp failed): refusing to run" >&2; exit 1; }
BIN=$SCR/bin
KEEP=0; [ "${1:-}" = "-k" ] && { KEEP=1; shift; }
PASSN=0; FAILN=0; SKIPN=0; FAILED=""
# The daemon refuses to run when its own file is not root-owned (unsafe_install checks "$0"): it runs from a copy in the
# scratch dir, so that a checkout owned by the user does not decide the unsafe_* / audit_unsafe_* / acl_* scenarios.
# PHX_USER is passed as the daemon would take it from the original (the owner of the file).
DAEMON_SRC=$DAEMON; cp "$DAEMON_SRC" "$SCR/phxboot-navi31.sh" || { echo "run.sh: cannot copy $DAEMON_SRC" >&2; exit 1; }
DAEMON=$SCR/phxboot-navi31.sh; DAEMON_USER=${PHX_USER:-$(/usr/bin/stat -f %Su "$DAEMON_SRC" 2>/dev/null)}

# ---------------------------------------------------------------------------------------------- fake tools (generated once)
mkdir -p "$BIN"
make_fakes() {
  cat >"$BIN/ioreg" <<'EOF'
#!/bin/bash
rd(){ RV=$2; [ -r "$1" ] && IFS= read -r RV <"$1"; return 0; }   # = $(cat <file> 2>/dev/null || echo <default>) without a process
st="${SIM_STATE:-/tmp}"; claimed=0; [ -e "$st/claimed" ] && claimed=1; a="$*"
case "$a" in
  *PhxFBSquatter*) rd "$st/sqpolls" 0; n=$RV; echo $((n+1)) > "$st/sqpolls"
                   [ "${SIM_SQUAT:-0}" = 1 ] && [ "$n" -ge "${SIM_SQUAT_LATE:-0}" ] && echo '  +-o PhxFBSquatter  <class PhxFBSquatter, !registered, !matched, active>';;
  *IOFramebuffer*) [ "${SIM_FB:-1}" = 1 ] && echo '  +-o PhxAMDFB  <class IOFramebuffer, registered, matched, active>';;
  *NMXAccel*)      [ "$claimed" = 1 ] && [ "${SIM_NMXACCEL:-1}" = 1 ] && echo '  +-o NMXAccel  <class NMXAccel, registered, matched, active>';;
  *PhxAMDFB*)      [ "$claimed" = 1 ] && [ "${SIM_PHXFB:-1}" = 1 ] && echo '  +-o PhxAMDFB  <class PhxAMDFB, registered, matched, active>';;
  *-l*)            [ "${SIM_BRINGUP:-1}" = 1 ] && echo '    "phx-build" = "navi31-build-42"';;
esac
exit 0
EOF
  cat >"$BIN/metaltest" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; claimed=0; [ -e "$st/claimed" ] && claimed=1
# logs via stderr, exactly like the real NSLog-based metaltest (guards the 2>&1 vs 2>/dev/null bug)
if [ "$claimed" != 1 ] || [ "${SIM_METAL:-1}" != 1 ]; then echo "metaltest: Metal devices: 0" >&2; exit 1; fi
echo "metaltest: Metal devices: 1" >&2
# SIM_SHADER: how the compute check ends (the real tool's exit codes), or where it hangs
case "${SIM_SHADER:-0}" in
  2) echo "metaltest: LIBRARY COMPILE FAILED: mock" >&2; echo "nvmtl: some other line" >&2; exit 2;; 3) echo "metaltest: PIPELINE FAILED: mock" >&2; exit 3;;
  hang_compile) exec /bin/sleep 12;; esac
echo "metaltest: shader compiled, running it on the GPU" >&2
case "${SIM_SHADER:-0}" in
  4) echo "metaltest: GPU EXEC ERROR: mock" >&2; exit 4;; 5) echo "metaltest: COMPUTE RESULT: 4000/4096 correct  (c[100]=0.0 expect 300)" >&2; exit 5;;
  hang_gpu) exec /bin/sleep 12;; esac
echo "metaltest: COMPUTE RESULT: 4096/4096 correct  (c[100]=300.0 expect 300)" >&2; echo "nvmtl: some other line" >&2
exit 0
EOF
  cat >"$BIN/mesboot" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"
case "${1:-}" in claim) [ "${SIM_CLAIM:-1}" = 1 ] && : >>"$st/claimed"; echo "claim: nmxgpu-claimed=Yes"
  grep -q "debug.phxpipe0_modes=1" "$st/sysctl.log" 2>/dev/null && echo "claim: phxpipe0_modes was set before the claim"
  # 11-03 PhxAccel offer gate (SIM_OFFER_GATE=1, kernel-offer-gate.patch): closed at the head-0 start with a mode list
  if [ "${SIM_OFFER_GATE:-0}" = 1 ]; then
    if grep -q "debug.phxpipe0_modes=1" "$st/sysctl.log" 2>/dev/null && [ "${SIM_HEAD0_SINGLE:-0}" != 1 ] && ! echo " ${SIM_BOOTARGS:-} " | grep -q " -phxfb0open "; then echo 0 >"$st/val.offer"; else echo 1 >"$st/val.offer"; fi
  fi;; *) echo "mesboot $*";; esac
exit 0
EOF
  cat >"$BIN/navi31_up.sh" <<'EOF'
#!/bin/bash
# SIM_REFUSE=<text>: the start-up refuses (nothing written to the card), as navi31_up.sh ends then
[ -z "${SIM_REFUSE:-}" ] || { echo "refused: $SIM_REFUSE: nothing was written to the card"; exit 3; }
echo "navi31 bring-up: PSP/SMU/RLC/MES/KIQ queues ok"
echo "navi31 up: compute + gfx queues ready, power saving and temperature guard on"; exit 0   # the real script's success line
EOF
  cat >"$BIN/sysctl" <<'EOF'
#!/bin/bash
rd(){ RV=$2; [ -r "$1" ] && IFS= read -r RV <"$1"; return 0; }   # = $(cat <file> 2>/dev/null || echo <default>) without a process
st="${SIM_STATE:-/tmp}"
# SIM_AGDC_LATE=N: debug.phxagdc does not exist for the first N accesses (PhxAMDFB::start still running): a write then
# is lost, so the value reads 0 until a write lands after the oid appeared (the 10-29 m6ext race)
if [ -n "${SIM_AGDC_LATE:-}" ] && [ "${2:-}" = debug.phxagdc -o "${2%%=*}" = debug.phxagdc ]; then
  rd "$st/agdcn" 0; n=$((RV + 1)); echo $n >"$st/agdcn"
  [ $n -le "$SIM_AGDC_LATE" ] && { echo "sysctl: unknown oid 'debug.phxagdc'" >&2; exit 1; }
  case "$1" in -w) echo "$*" >>"$st/sysctl.log"; : >>"$st/agdc_armed"; exit 0;;
    -n) [ -e "$st/agdc_armed" ] && echo 1 || echo 0; exit 0;; esac
fi
# 11-03 offer gate: debug.phxfb0_offer / _opens exist only with SIM_OFFER_GATE=1; a write of 1 opens it (SIM_SYSCTL_FAIL
# refuses it), logged to stage.log with the boot state; a resync to another mode opens it too (the kernel's safety net)
# SIM_OFFER_LATE=N: the oids do not exist for the first N accesses (PhxAMDFB registers them at the end of its start,
# seconds after ioreg shows it)
if [ "${2%%=*}" = debug.phxfb0_offer ] || [ "${2:-}" = debug.phxfb0_offer_opens ]; then
  [ "${SIM_OFFER_GATE:-0}" = 1 ] || { echo "sysctl: unknown oid '${2%%=*}'" >&2; exit 1; }
  if [ -n "${SIM_OFFER_LATE:-}" ]; then rd "$st/offerlaten" 0; n=$((RV + 1)); echo $n >"$st/offerlaten"
    [ $n -le "$SIM_OFFER_LATE" ] && { echo "sysctl: unknown oid '${2%%=*}'" >&2; exit 1; }; fi
  case "$1" in
    -w) echo "$*" >>"$st/sysctl.log"; [ "${2%%=*}" = "${SIM_SYSCTL_FAIL:-}" ] && { echo "sysctl: $2: Operation not permitted" >&2; exit 1; }
        k=no; [ -e "$st/killed" ] && k=yes; echo "$2 killed=$k" >>"$st/stage.log"
        rd "$st/val.offer" "" && [ "$RV" = 0 ] && { echo 1 >"$st/val.offer"; rd "$st/val.opens" 0; echo $((RV + 1)) >"$st/val.opens"; }; exit 0;;
    -n) if [ "${2:-}" = debug.phxfb0_offer_opens ]; then rd "$st/val.opens" 0; echo "$RV"; else rd "$st/val.offer" 1; echo "$RV"; fi; exit 0;; esac
fi
# 11-02 boot rate: debug.phxfb_resync (PhxAccel; SIM_NO_RESYNC=1 = an older PhxAccel without it) answers SIM_RESYNC_ID (2)
# after a write, and the write is logged to stage.log like the boot flags; debug.phxfb_nmodes = SIM_NMODES (2)
if [ "${2:-}" = debug.phxfb_resync ] || [ "${2%%=*}" = debug.phxfb_resync ]; then
  [ "${SIM_NO_RESYNC:-0}" = 1 ] && { echo "sysctl: unknown oid 'debug.phxfb_resync'" >&2; exit 1; }
  case "$1" in -w) echo "$*" >>"$st/sysctl.log"; k=no; [ -e "$st/killed" ] && k=yes; b=no; [ -e "$st/bound" ] && b=yes
      echo "$2 killed=$k bound=$b" >>"$st/stage.log"; echo "${SIM_RESYNC_ID:-2}" >"$st/val.resync"
      if [ "${SIM_OFFER_GATE:-0}" = 1 ] && rd "$st/val.offer" "" && [ "$RV" = 0 ] && [ "${SIM_RESYNC_ID:-2}" -gt 1 ] 2>/dev/null; then
        echo 1 >"$st/val.offer"; rd "$st/val.opens" 0; echo $((RV + 1)) >"$st/val.opens"; fi; exit 0;;
    -n) rd "$st/val.resync" 0; echo "$RV"; exit 0;; esac
fi
[ "${2:-}" = debug.phxtrust_stat ] && { [ -n "${SIM_TRUST:-}" ] || { echo "sysctl: unknown oid 'debug.phxtrust_stat'" >&2; exit 1; }; echo "$SIM_TRUST"; exit 0; }
# debug.phxbo_vram* (kext b137): exist only with SIM_VRAM = what the self-test reads after it ran; the switch refuses before that
case "${2%%=*}" in debug.phxbo_vram*)
  [ -n "${SIM_VRAM:-}" ] || { echo "sysctl: unknown oid '${2%%=*}'" >&2; exit 1; }
  if [ "$1" = -w ]; then k=no; [ -e "$st/killed" ] && k=yes; echo "$*" >>"$st/sysctl.log"; echo "$2 killed=$k" >>"$st/stage.log"
    [ -z "${SIM_VRAM_CRASH:-}" ] || case "$2" in *selftest=1) kill -KILL "$PPID"; exit 1;; esac   # the PC is gone
    case "$2" in *selftest=1) echo "$SIM_VRAM" >"$st/val.vramtest";; debug.phxbo_vram=1) rd "$st/val.vramtest" 0; [ "$RV" = 1 ] || exit 1;; esac
  else case "$2" in *selftest) rd "$st/val.vramtest" 0; echo "$RV";; *) echo "stub";; esac; fi; exit 0;;
esac
# debug.phxheads (src/display-core): a write starts the screens, SIM_HEADS = how many are up then (empty: an older PhxAccel);
# SIM_HEADS_RC = the write's exit code. Logged to stage.log: was the AGDC armed, was WindowServer restarted?
if [ "${2%%=*}" = debug.phxheads ]; then
  [ -n "${SIM_HEADS:-}" ] || { echo "sysctl: unknown oid 'debug.phxheads'" >&2; exit 1; }
  case "$1" in -w) k=no; [ -e "$st/killed" ] && k=yes; a=no; grep -q "debug.phxagdc=1" "$st/sysctl.log" 2>/dev/null && a=yes
      echo "$*" >>"$st/sysctl.log"; echo "$2 agdc=$a killed=$k" >>"$st/stage.log"; exit "${SIM_HEADS_RC:-0}";;
    -n) echo "$SIM_HEADS"; exit 0;; esac
fi
[ "$1" = -n ] && [ "${2:-}" = debug.phxfb_nmodes ] && { echo "${SIM_NMODES:-2}"; exit 0; }
[ "${2:-}" = debug.phxpipe0_solo ] && [ "${SIM_NO_SOLO:-0}" = 1 ] && { echo "sysctl: unknown oid 'debug.phxpipe0_solo'" >&2; exit 1; }
[ "$1" = -n ] && [ "${2:-}" = debug.phxfb_refresh ] && { echo 144000; exit 0; }
# 11-01 boot flags: every debug.phxhotplug / debug.phxgamma write is also logged to stage.log with the boot state at that
# moment (WindowServer restarted? head 1 bound?); SIM_SYSCTL_FAIL=<oid> refuses that write (EPERM), SIM_GAMMA_BUSY=N answers
# the first N debug.phxgamma writes EBUSY (the kext's gP2Busy); a write that lands is read back by -n; SIM_BOOTARGS = kern.bootargs
# 11-03 first-WindowServer model (verified on the box 4/4 boots): the arm's
# debug.nvaccelfb=1 publishes the display pipe, the first WindowServer reconfigures and restores the stored one-display
# set; a set whose mode is not id 1 (head 0's boot mode) makes it call setDisplayMode, the refusal rebuilds the pipe
# resource and it dies (launchd respawns it as pid 1021). SIM_WSMODEL=1 turns the model on.
if [ "${SIM_WSMODEL:-0}" = 1 ] && [ "${1:-}" = -w ] && [ "${2:-}" = debug.nvaccelfb=1 ] && [ ! -e "$st/killed" ]; then
  pb=/usr/libexec/PlistBuddy; f="$st/ws0-snapshot.plist"; i=0; hit=""
  while [ -e "$f" ] && "$pb" -c "Print :DisplayAnyUserSets:$i" "$f" >/dev/null 2>&1; do
    if ! "$pb" -c "Print :DisplayAnyUserSets:$i:1" "$f" >/dev/null 2>&1; then
      id=$("$pb" -c "Print :DisplayAnyUserSets:$i:0:Mode:IODisplayModeID" "$f" 2>/dev/null)
      rr=$("$pb" -c "Print :DisplayAnyUserSets:$i:0:RefreshRate16.16" "$f" 2>/dev/null)
      rf=$("$pb" -c "Print :DisplayAnyUserSets:$i:0:Mode:RefreshRate" "$f" 2>/dev/null); rf=${rf%%.*}
      # any of: mode id, 16.16 refresh, mode refresh away from id 1 / 60 lets CoreDisplay land on the 144 mode
      { [ -n "$id" ] && [ "$id" != 1 ]; } || { [ -n "$rr" ] && [ "$rr" != 3932160 ]; } || { [ -n "$rf" ] && [ "$rf" != 60 ]; } && { hit="set $i id $id rr $rr refresh $rf"; break; }
    fi; i=$((i+1)); done
  rd "$st/wspid" 12345; old=$RV
  # head 0 offers id 2 only with its mode list armed before the claim and the offer gate not closed (CoreDisplay matches the
  # stored mode against the OFFERED list, refresh included: CGXCopyDisplayModeByMatchingDictionary)
  if [ -n "$hit" ] && { ! grep -q "debug.phxpipe0_modes=1" "$st/sysctl.log" 2>/dev/null || [ "${SIM_HEAD0_SINGLE:-0}" = 1 ]; }; then hit=""; echo "first WS: no head-0 mode list, nothing to restore" >>"$st/model.log"; fi
  if [ -n "$hit" ] && [ "${SIM_OFFER_GATE:-0}" = 1 ] && rd "$st/val.offer" "" && [ "$RV" = 0 ]; then hit=""; echo "first WS: stored 144 matches no offered mode (gate closed)" >>"$st/model.log"; fi
  if [ -n "$hit" ]; then echo "$old" >>"$st/corpses"; echo 1021 >"$st/wspid"; echo "first WS $old restored $hit -> refused -> SIGSEGV" >>"$st/model.log"
  else echo "first WS $old restored nothing away from id 1" >>"$st/model.log"; fi
fi
# 11-03 S3: debug.phxdpwatch (SIM_DPW_NOOID=1 = a kext without it; SIM_DPW_L2_EINVAL=1 = a kext that refuses level 2) and
# debug.phxdpwatch_stat: the k-th read prints $st/dpwstat.k (or the newest one before it; dpw_stat writes them)
if [ "${2%%=*}" = debug.phxdpwatch ] || [ "${2:-}" = debug.phxdpwatch_stat ]; then
  [ "${SIM_DPW_NOOID:-0}" = 1 ] && { echo "sysctl: unknown oid '${2%%=*}'" >&2; exit 1; }
  case "${1:-}" in
    -w) echo "$*" >>"$st/sysctl.log"; v=${2#*=}
        [ "$v" = 2 ] && [ "${SIM_DPW_L2_EINVAL:-0}" = 1 ] && { echo "sysctl: debug.phxdpwatch=2: Invalid argument" >&2; exit 1; }
        k=no; [ -e "$st/killed" ] && k=yes; echo "$2 killed=$k" >>"$st/stage.log"; echo "$v" >"$st/val.dpw"; echo "debug.phxdpwatch: 0 -> $v"; exit 0;;
    -n) if [ "$2" = debug.phxdpwatch ]; then rd "$st/val.dpw" 0; echo "$RV"; exit 0; fi
        rd "$st/dpwn" 0; n=$((RV + 1)); echo $n >"$st/dpwn"; f=""
        for ((i=n; i>=1; i--)); do [ -e "$st/dpwstat.$i" ] && { f="$st/dpwstat.$i"; break; }; done
        if [ -n "$f" ]; then cat "$f"; else rd "$st/val.dpw" 0; echo "dpwatch v1 level=$RV samples=0 span_ms=0 events=0"; fi; exit 0;;
  esac
fi
# 11-04: debug.phxhotplug0 (PhxAccel hp1+; SIM_HP0_NOOID=1 = a PhxAccel without it)
[ "${2%%=*}" = debug.phxhotplug0 ] && [ "${SIM_HP0_NOOID:-0}" = 1 ] && { echo "sysctl: unknown oid 'debug.phxhotplug0'" >&2; exit 1; }
case "${1:-}" in
  -w) echo "$*" >>"$st/sysctl.log"; oid=${2%%=*}
      case "$oid" in debug.phxhotplug|debug.phxhotplug0|debug.phxgamma)
        k=no; [ -e "$st/killed" ] && k=yes; b=no; [ -e "$st/bound" ] && b=yes; echo "$2 killed=$k bound=$b" >>"$st/stage.log"
        if [ "$oid" = debug.phxgamma ] && [ -n "${SIM_GAMMA_BUSY:-}" ]; then
          rd "$st/gbusyn" 0; n=$((RV + 1)); echo $n >"$st/gbusyn"
          [ $n -le "$SIM_GAMMA_BUSY" ] && { echo "sysctl: $2: Resource busy" >&2; exit 1; }
        fi
        [ "$oid" = "${SIM_SYSCTL_FAIL:-}" ] && { echo "sysctl: $2: Operation not permitted" >&2; exit 1; }
        echo "${2#*=}" >"$st/val.$oid"; echo "$oid: 0 -> ${2#*=}";;
      esac; exit 0;;
  -n) case "${2:-}" in debug.phxagdc) echo "${SIM_AGDC:-1}";; debug.nvaccel_iop_ok) echo 128;; kern.bootargs) echo "${SIM_BOOTARGS:-keepsyms=1} ${SIM_AMFI-amfi=0x80}";; kern.safeboot) echo "${SIM_SAFE:-0}";;
        debug.phxhotplug|debug.phxhotplug0|debug.phxgamma) rd "$st/val.$2" 0; echo "$RV";; *) echo 0;; esac; exit 0;;
esac
exit 0
EOF
  cat >"$BIN/who" <<'EOF'
#!/bin/bash
[ -n "${SIM_USERS:-}" ] && printf '%s\n' "$SIM_USERS"; exit 0
EOF
  cat >"$BIN/killall" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; echo "killall $*" >>"$st/killall.log"; : >>"$st/killed"; echo 23456 >"$st/wspid"
[ -e "$st/wsprefs.plist" ] && cp "$st/wsprefs.plist" "$st/prefs-at-kill.plist"; exit 0
EOF
  cat >"$BIN/pgrep" <<'EOF'
#!/bin/bash
rd(){ RV=$2; [ -r "$1" ] && IFS= read -r RV <"$1"; return 0; }   # = $(cat <file> 2>/dev/null || echo <default>) without a process
st="${SIM_STATE:-/tmp}"; name="${@: -1}"
if [ "$name" = WindowServer ]; then
  if [ "${SIM_WS_NORESTART:-0}" = 1 ] && [ -e "$st/killed" ]; then exit 1; fi
  case "${1:-}" in -q*) exit 0;; esac
  # 11-03: the WindowServer pid lives in $st/wspid (12345 = the first WindowServer, up since boot); killall, the
  # first-WS crash model (sysctl) and the silent-crash injector (sleep) change it
  rd "$st/wspid" 12345; echo "$RV"; exit 0
fi
exit 1
EOF
  # 11-03 (first-WindowServer fix): `defaults export|import <domain> <file>` on the fake system prefs $st/wsprefs.plist
  # (SIM_DEFAULTS_FAIL=export|import refuses that verb); every call is logged with the boot state at that moment
  cat >"$BIN/defaults" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; k=no; [ -e "$st/killed" ] && k=yes; c=no; [ -e "$st/claimed" ] && c=yes
# 11-04 login-window guard: read / write -bool / delete on the fake loginwindow domain (<domain>.plist via PlistBuddy, as cfprefsd
# would), logged to $st/lw.log with the boot state; SIM_LW_BROKEN_AT_TERM=1 = after launchd's TERM `defaults` no longer
# reaches cfprefsd (the v4 export at TERM returned no sets 3/3): read says absent, write returns 0 and changes nothing
case "${2:-}" in *com.apple.loginwindow)
  t=no; [ -e "$st/termed" ] && t=yes; echo "$1 ${3:-} ${4:-} ${5:-} killed=$k termed=$t" >>"$st/lw.log"; pb=/usr/libexec/PlistBuddy; f="$2.plist"
  [ "${SIM_LW_BROKEN_AT_TERM:-0}" = 1 ] && [ $t = yes ] && { [ "$1" = read ] && { echo "The domain/default pair of ($2, $3) does not exist" >&2; exit 1; }; exit 0; }
  [ -n "${SIM_LW_FAIL:-}" ] && [ "$SIM_LW_FAIL" = "$1" ] && { echo "defaults: $1 failed (mock)" >&2; exit 1; }   # SIM_LW_FAIL=<verb>: that verb refused
  case "$1" in
    read)   v=$("$pb" -c "Print :$3" "$f" 2>/dev/null) || { echo "The domain/default pair of ($2, $3) does not exist" >&2; exit 1; }
            case "$v" in true) echo 1;; false) echo 0;; *) echo "$v";; esac;;
    write)  [ "${4:-}" = -bool ] || exit 1; case "${5:-}" in true|YES|yes|1) b=true;; *) b=false;; esac
            "$pb" -c "Set :$3 $b" "$f" >/dev/null 2>&1 || "$pb" -c "Add :$3 bool $b" "$f" >/dev/null 2>&1;;
    delete) "$pb" -c "Delete :$3" "$f" >/dev/null 2>&1 || { echo "Domain ($2) not found." >&2; exit 1; };;
    *) exit 1;;
  esac; exit 0;;
esac
echo "defaults $1 $2 claimed=$c killed=$k" >>"$st/defaults.log"
case "$1" in export|import) echo "$1 ${3:-}" >>"$st/defaults-files.log";; esac   # the files, for audit_tmp_wsp
[ "${SIM_DEFAULTS_FAIL:-}" = "$1" ] && { echo "defaults: $1 failed (mock)" >&2; exit 1; }
case "$1" in
  export) [ -e "$st/wsprefs.plist" ] || { echo "Domain $2 does not exist" >&2; exit 1; }
          # SIM_WS_REWRITE=1: WindowServer rewrote the one-display set (id 7) after the claim, before the restore
          [ "${SIM_WS_REWRITE:-0}" = 1 ] && [ "$c" = yes ] && /usr/libexec/PlistBuddy -c "Set :DisplayAnyUserSets:2:0:Mode:IODisplayModeID 7" "$st/wsprefs.plist" >/dev/null
          cp "$st/wsprefs.plist" "$3";;
  import) cp "$3" "$st/wsprefs.plist";;
  *) exit 1;;
esac
exit 0
EOF
  # 11-03: /usr/bin/log show ... -> the kernel "WindowServer[pid] Corpse allowed" lines the mocks recorded in $st/corpses
  cat >"$BIN/log" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; echo "log $*" >>"$st/logcmd.log"
[ "${1:-}" = show ] && [ -e "$st/corpses" ] && while read -r p; do
  echo "2026-11-03 02:19:50.091 Df kernel[0:f1c] WindowServer[$p] Corpse allowed 1 of 5"; done <"$st/corpses"
: >"$st/corpses.seen"; exit 0
EOF
  cat >"$BIN/nvram" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"
# SIM_NVRAM_STUCK=1: a delete changes nothing (firmware or OpenCore that blocks NVRAM writes); then phxfb-squat still reads back
case "${1:-}" in -d) echo "nvram -d $2" >>"$st/nvram.log"; exit 0;; *=*) echo "nvram set $1" >>"$st/nvram.log"; exit 0;;
  phxfb-squat) [ "${SIM_NVRAM_STUCK:-0}" = 1 ] && { printf 'phxfb-squat\t1\n'; exit 0; }; exit 1;; *) exit 1;; esac
EOF
  cat >"$BIN/kmutil" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"
case "${1:-}" in showloaded) [ -e "$st/accel" ] && echo "  160 0 org.vermilion.accel (0.1)";; load) echo "kmutil $*" >>"$st/kmutil.log"; [ "${SIM_NO_ACCEL:-0}" = 1 ] || : >>"$st/accel";; esac
exit 0
EOF
  cat >"$BIN/phxctl" <<'EOF'
#!/bin/bash
# guard / guard stop / guard status: logged to $st/guard.log with the pipe 1 state; SIM_GUARD_DIES=1: gone at the first look
st="${SIM_STATE:-/tmp}"
if [ "${1:-}" = guard ]; then
  [ -e "$st/m7light" ] && l=yes || l=no
  case "${2:-}" in
    status) [ "${SIM_GUARD_DIES:-0}" = 1 ] && [ ! -e "$st/guarded" ] && { echo "guard: not running"; exit 1; }; echo "guard: running, pid 77"; exit 0;;
    *) echo "guard ${2:-start} light=$l" >>"$st/guard.log"; [ -n "${2:-}" ] || : >"$st/guarded"; echo "guard: ${2:-start} (mock)"; exit 0;; esac
fi
echo "GRBM_STATUS 0x02004: 0xa0003028 (mock)"; exit 0
EOF
  cat >"$BIN/launchctl" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; echo "launchctl $*" >>"$st/launchctl.log"; exit 0
EOF
  cat >"$BIN/shutdown" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; echo "shutdown $* @ $(date +%s)" >>"$st/shutdown.log"
# SIM_SHUTDOWN_TERM=1: launchd's TERM reaches the daemon while its own `shutdown -r now` is still running (m2_fail)
[ "${SIM_SHUTDOWN_TERM:-0}" = 1 ] && kill -TERM "$PPID"; exit 0
EOF
  cat >"$BIN/sleep" <<'EOF'
#!/bin/bash
rd(){ RV=$2; [ -r "$1" ] && IFS= read -r RV <"$1"; return 0; }   # = $(cat <file> 2>/dev/null || echo <default>) without a process
st="${SIM_STATE:-/tmp}"; dr="${SIM_DR:-/tmp}"
if [ "${1:-}" = 5 ] && [ "${SIM_CRASH_PER_STEP:-0}" = 1 ] && [ -e "$st/killed" ]; then
  rd "$st/crashn" 0; n=$RV; n=$((n+1)); echo "$n" >"$st/crashn"; : >"$dr/WindowServer-mock-$n.ips"
fi
# 11-03 silent crashes (no .ips): SIM_WS_SILENT=N: from the restart on, each `sleep 5`
# (the 120 s watch) replaces the WindowServer pid, up to N times, with a kernel corpse line and NO .ips;
# SIM_WS_LATE_SILENT=N / SIM_WS_LATE_LOGOUT=N: the same on each `sleep 15` (watch_hangs after done), with / without a corpse
wsbump(){ rd "$st/wspid" 12345; o=$RV; echo $((o+1)) >"$st/wspid"; [ "$1" = corpse ] && echo "$o" >>"$st/corpses"; }
if [ "${1:-}" = 5 ] && [ -n "${SIM_WS_SILENT:-}" ] && [ -e "$st/killed" ]; then
  rd "$st/silentn" 0; n=$RV; [ $n -lt "$SIM_WS_SILENT" ] && { echo $((n+1)) >"$st/silentn"; wsbump corpse; }
fi
if [ "${1:-}" = 15 ] && { [ -n "${SIM_WS_LATE_SILENT:-}" ] || [ -n "${SIM_WS_LATE_LOGOUT:-}" ]; }; then
  rd "$st/laten" 0; n=$RV; echo $((n+1)) >"$st/laten"
  [ -n "${SIM_WS_LATE_SILENT:-}" ] && [ $n -lt "$SIM_WS_LATE_SILENT" ] && wsbump corpse
  [ -n "${SIM_WS_LATE_LOGOUT:-}" ] && [ $n -lt "$SIM_WS_LATE_LOGOUT" ] && wsbump none
fi
# SIM_SHUTDOWN_W15=1: the session's WindowServer wrote its own copy of the prefs back ($SIM_RESAVE), then launchd's
# shutdown TERM reaches the daemon in watch_hangs (the first `sleep 15`)
if [ "${1:-}" = 15 ] && [ "${SIM_SHUTDOWN_W15:-0}" = 1 ] && [ ! -e "$st/termed" ]; then
  : >"$st/termed"; [ -n "${SIM_RESAVE:-}" ] && cp "$SIM_RESAVE" "$st/wsprefs.plist"; kill -TERM "$PPID"; /bin/sleep 0.2; exit 0
fi
if [ "${1:-}" = 5 ] && [ "${SIM_TERM_IN_WATCH:-0}" = 1 ] && [ -e "$st/killed" ] && [ ! -e "$st/termed" ]; then
  : >"$st/termed"; kill -TERM "$PPID"
fi
# SIM_TERM_LATE=<n>: the first `sleep <n>` while the in-progress mark exists models launchd's clean-shutdown TERM landing
# early in that sleep: TERM to the daemon, then the sleep goes on for SIM_SLEEP_REST s (3) while a mock launchd SIGKILLs
# the daemon SIM_EXIT_TIMEOUT s (1) after the TERM (the box: 5 s default ExitTimeOut vs a 5 s sleep, seen 11-02)
if [ -n "${SIM_TERM_LATE:-}" ] && [ "${1:-}" = "$SIM_TERM_LATE" ] && [ -e "${SIM_MARK:-/nonexistent}" ] && [ ! -e "$st/termed" ]; then
  : >"$st/termed"; d=$PPID; kill -TERM "$d"
  ( /bin/sleep "${SIM_EXIT_TIMEOUT:-1}"; kill -0 "$d" 2>/dev/null && { echo "SIGKILL after the exit timeout" >>"$st/launchd.log"; kill -9 "$d"; } ) &
  /bin/sleep "${SIM_SLEEP_REST:-3}"; exit 0
fi
/bin/sleep 0.01 2>/dev/null; exit 0
EOF
  cat >"$BIN/sync" <<'EOF'
#!/bin/bash
exit 0
EOF
  # audit F11: BSD `ls -led <path>...` for the daemon's ACL check (PHXBOOT_LS). Each path's real listing (`ls -led` on
  # macOS, `ls -ld` elsewhere: GNU ls has no -e), then the ACL entries $SIM_STATE/acl.txt gives that path
  # ("<path as printf %q writes it><TAB><entry>" lines), numbered from 0 in Apple ls's format (file_cmds ls/print.c printacl: " %d: %s%s %s ").
  # Every entry it prints is logged to acl.log, so a scenario can tell a tolerated entry from one never looked at.
  # SIM_LS_FAIL=<path>: the listing of that path fails (exit 1), as Apple ls does when it cannot stat a path (an ACL it
  # cannot read it lists as none, exit 0: file_cmds ls.c; no scenario can model that one, the daemon cannot see it).
  # SIM_LS_FAIL_BATCH=1: a listing of more than one path fails, one of a single path works (what changed in between).
  cat >"$BIN/lsacl" <<'EOF'
#!/bin/bash
st="${SIM_STATE:-/tmp}"; [ "${1:-}" = -led ] || { echo "lsacl: only -led is emulated" >&2; exit 2; }; shift
[ -n "${SIM_LS_FAIL_BATCH:-}" ] && [ $# -gt 1 ] && { echo "ls: listing failed" >&2; exit 1; }
real=(/bin/ls -ld); [ "$(uname -s)" = Darwin ] && real=(/bin/ls -led)
rc=0
for f in "$@"; do
  if [ -n "${SIM_LS_FAIL:-}" ] && [ "$f" = "$SIM_LS_FAIL" ]; then echo "ls: $f: Operation not permitted" >&2; rc=1; continue; fi
  "${real[@]}" -- "$f" || { rc=1; continue; }
  [ -r "$st/acl.txt" ] || continue
  i=0
  q=$(printf '%q' "$f")
  while IFS=$'\t' read -r p e; do [ "$p" = "$q" ] || continue
    echo " $i: $e"; printf '%s\t%s\n' "$f" "$e" >>"$st/acl.log"; i=$((i+1)); done <"$st/acl.txt"
done
exit $rc
EOF
  chmod +x "$BIN"/*
}
# the empty fake root every world() starts from (dirs + copies of the stubs the daemon runs from ~/gpu and /usr/local/sbin)
TPL=$SCR/world.tpl
make_world_tpl() { local FR=$TPL/fr
  mkdir -p "$FR/gpu/phxctl" "$FR/var/db" "$FR/Library/GPUBundles" "$FR/Library/Logs/DiagnosticReports" "$FR/usr/local/sbin" "$TPL/state"
  cp "$BIN/metaltest" "$FR/gpu/metaltest"; cp "$BIN/navi31_up.sh" "$FR/gpu/phxctl/navi31_up.sh"; cp "$BIN/mesboot" "$FR/usr/local/sbin/mesboot"
  chmod +x "$FR/gpu/metaltest" "$FR/gpu/phxctl/navi31_up.sh" "$FR/usr/local/sbin/mesboot"
  # the kext the daemon loads (PHXBOOT_ACCEL): a stand-in bundle (kmutil is a shim), checked like the rest
  mkdir -p "$FR/Library/Extensions/VermilionAccel.kext/Contents/MacOS"; : >"$FR/Library/Extensions/VermilionAccel.kext/Contents/Info.plist"
  : >"$FR/Library/Extensions/VermilionAccel.kext/Contents/MacOS/VermilionAccel"
  # what WindowServer needs besides the kexts (metal_missing): stand-ins, only looked for
  local f; mkdir -p "$FR/Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/air-runtime" "$FR/Library/GPUBundles/nvmtl"
  for f in NVMTLDriver.bundle/Contents/MacOS/{NVMTLDriver,libnvmtl_translate.dylib,air-runtime/libLLVM.dylib,air-runtime/libzstd.1.dylib} nvmtl/libvulkan_radeon.dylib; do echo x >"$FR/Library/GPUBundles/$f"; done
  # the loginwindow system prefs as on the box, without SHOWFULLNAME (login-window guard; a scenario sets the user's own value)
  mkdir -p "$FR/Library/Preferences"; /usr/libexec/PlistBuddy -c "Add :lastUserName string user" -c "Add :GuestEnabled bool false" "$FR/Library/Preferences/com.apple.loginwindow.plist" >/dev/null; }

# ---------------------------------------------------------------------------------------------- scenario DSL
world() {   # world: a fresh fake root + default-healthy SIM_* config
  W=$(mktemp -d "$SCR/scen.XXXXXX") && [ -d "$W" ] || { echo "run.sh: mktemp failed for a scenario world: refusing to run" >&2; exit 1; }; FR=$W/fr; ST=$W/state
  cp -Rp "$TPL/." "$W/"   # the fake root's dirs and stub copies, made once by make_world_tpl
  LOGF=$W/phxboot.log
  # SIM defaults = a healthy desktop-arm boot
  SIM_BRINGUP=1 SIM_CLAIM=1 SIM_NMXACCEL=1 SIM_PHXFB=1 SIM_FB=1 SIM_METAL=1 SIM_AGDC=1 SIM_USERS="" SIM_CRASH_PER_STEP=0 SIM_WS_NORESTART=0 SIM_SQUAT=0 SIM_SQUAT_LATE=0 SIM_AGDC_LATE=
  DESK=1; AUTOF=0   # default: desktop arm requested
  # fork: the unsafe-install refusal is off by default (the fake root belongs to whoever runs the harness, not root);
  # the unsafe_* scenarios turn it on (ALLOWINS=0)
  ALLOWINS=1
  MBP=$FR/usr/local/sbin/mesboot; PCP=$BIN/phxctl; ACCP=$FR/Library/Extensions/VermilionAccel.kext   # PHXBOOT_MB / _PHXCTL / _ACCEL
  X_RC=0; X_LOG=""; X_NOLOG=""; DISPOVR_WAIT=""; X_KILLALL=-1; X_REBOOT=-1; X_NVRAM=""; X_NONVRAM=""; X_WRITES=""; X_ORDER=""; X_STAGE=""
  SIM_BOOTARGS="keepsyms=1" SIM_SYSCTL_FAIL="" SIM_GAMMA_BUSY="" SIM_CDPREF=""
  SIM_NO_RESYNC=0 SIM_RESYNC_ID=2 SIM_NMODES=2 SIM_AOCBOOT_RC=0
  SIM_DPW_NOOID=0 SIM_DPW_L2_EINVAL=0   # 11-03 S3 dpwatch
  SIM_HP0_NOOID=0   # 11-04 hotplug0
  SIM_LW_BROKEN_AT_TERM=0 SIM_LW_FAIL=""   # 11-04 login-window guard
  SIM_LS_FAIL="" SIM_LS_FAIL_BATCH=""   # audit F11: the ACL listing of this path fails; listings of several paths fail
  SIM_TERM_LATE="" SIM_SHUTDOWN_TERM=0
  SIM_REFUSE="" SIM_SAFE=0 SIM_NVRAM_STUCK=0 SIM_NO_ACCEL=0 SIM_GUARD_DIES=0   # 2026-12 card safety
  SIM_SHADER=0; SHADERWAIT=""   # 2026-12: how metaltest's compute check ends
  # 11-03 first-WindowServer fix: its model off, no silent crashes, the watch after `done` off
  SIM_WSMODEL=0 SIM_WS_SILENT="" SIM_WS_LATE_SILENT="" SIM_WS_LATE_LOGOUT="" SIM_DEFAULTS_FAIL="" SIM_WS_REWRITE=0 SIM_SHUTDOWN_W15=0 SIM_RESAVE="" SIM_OFFER_GATE=0 SIM_OFFER_LATE="" SIM_HEAD0_SINGLE=0 SIM_NO_SOLO=0 SIM_AOCBOOT1_RC=0; NOWATCH=1; WATCHMAX=""
  X_DEFAULTS=""; X_PREFS_ORIG=0; X_PREFS=""
}
# 11-03 first-WindowServer fix helpers
FIXT=$HERE/fixtures/wsprefs-aoc144.plist
prefs_world(){ world; cp "$FIXT" "$ST/wsprefs.plist"; SIM_WSMODEL=1; touch "$FR/gpu/phxboot-m7-aocmodes"; }   # the box prefs of 11-03 (AOC alone at id 2 / 144)
expect_defaults(){ X_DEFAULTS="$X_DEFAULTS
$1"; }                                      # expect_defaults <ERE>: a defaults.log line (verb domain claimed= killed=) matches
expect_prefs_original(){ X_PREFS_ORIG=1; }
expect_cmd(){ X_CMDS="${X_CMDS:-}
$1"; }                                      # expect_cmd <shell test>: must succeed after the run (W/FR/ST are set)
expect_stash_val(){ X_STASH="${X_STASH:-}
$1	$2"; }                                  # expect_stash_val <key> <value>: the AOC's stash file holds that value  # the fake system prefs end byte-for-byte equal (as JSON) to the fixture
expect_prefs(){ X_PREFS="$X_PREFS
$1	$2"; }                                  # expect_prefs <PlistBuddy key> <value>: the final fake prefs hold that value
expect_writes()  { X_WRITES="$X_WRITES
$2	$1"; }                                  # expect_writes <ERE> <n>: exactly n sysctl -w lines match
expect_order()   { X_ORDER="$X_ORDER
$1	$2"; }                                  # expect_order <ERE a> <ERE b>: a's first log line comes before b's
expect_stage()   { X_STAGE="$X_STAGE
$1"; }                                      # expect_stage <ERE>: a stage.log line (oid=value killed= bound=) matches
expect_nvram()   { X_NVRAM="$X_NVRAM
$1"; }
expect_nonvram() { X_NONVRAM="$X_NONVRAM
$1"; }
expect_rc()      { X_RC=$1; }
expect_file()    { X_FILE="$1"; }      # expect_file <path>: must exist after the run
expect_nofile()  { X_NOFILE="$1"; }    # expect_nofile <path>: must not exist after the run
expect_log()     { X_LOG="$X_LOG
$1"; }
expect_nolog()   { X_NOLOG="$X_NOLOG
$1"; }
expect_killall() { X_KILLALL=1; }      # killall -9 WindowServer MUST have been issued
expect_no_killall(){ X_KILLALL=0; }    # killall MUST NOT have been issued (safety)
expect_reboot()  { X_REBOOT=1; }       # shutdown -r now, and no power-off: only before this boot started the card
expect_poweroff(){ X_REBOOT=2; }       # shutdown -h now, and no restart: a card that was started is not left running through one
expect_no_reboot(){ X_REBOOT=0; }      # neither

# boot: one daemon run on the current world (go = boot + the checks). 11-03: the first WindowServer (pid 12345) reads the
# fake system prefs ONCE, before the daemon runs (SkyLight create_server_preferences): its copy
# is $ST/ws0-snapshot.plist, the one the first-WindowServer model in the sysctl shim uses
boot() {
  [ "$DESK" = 1 ] && : >>"$FR/gpu/phxboot-desktop"
  [ "$AUTOF" = 1 ] && : >>"$FR/gpu/phxboot-auto"
  rm -f "$ST/ws0-snapshot.plist"; [ -e "$ST/wsprefs.plist" ] && cp "$ST/wsprefs.plist" "$ST/ws0-snapshot.plist"
  ( export SIM_STATE=$ST SIM_DR=$FR/Library/Logs/DiagnosticReports \
           SIM_BRINGUP SIM_CLAIM SIM_NMXACCEL SIM_PHXFB SIM_FB SIM_METAL SIM_AGDC SIM_USERS SIM_CRASH_PER_STEP SIM_TERM_IN_WATCH SIM_WS_NORESTART SIM_SQUAT SIM_SQUAT_LATE SIM_AGDC_LATE \
           SIM_BOOTARGS SIM_SYSCTL_FAIL SIM_GAMMA_BUSY SIM_CDPREF SIM_NO_RESYNC SIM_RESYNC_ID SIM_NMODES SIM_AOCBOOT_RC \
           SIM_TERM_LATE SIM_SHUTDOWN_TERM SIM_MARK="$FR/var/db/phxboot.pending" \
           SIM_WSMODEL SIM_WS_SILENT SIM_WS_LATE_SILENT SIM_WS_LATE_LOGOUT SIM_DEFAULTS_FAIL SIM_WS_REWRITE SIM_SHUTDOWN_W15 SIM_RESAVE SIM_OFFER_GATE SIM_OFFER_LATE SIM_HEAD0_SINGLE SIM_NO_SOLO SIM_AOCBOOT1_RC SIM_DPW_NOOID SIM_DPW_L2_EINVAL SIM_HP0_NOOID SIM_LW_BROKEN_AT_TERM SIM_LW_FAIL SIM_LS_FAIL SIM_LS_FAIL_BATCH SIM_SHADER SIM_REFUSE SIM_SAFE SIM_NVRAM_STUCK SIM_NO_ACCEL SIM_GUARD_DIES
    export PATH="$BIN:/usr/bin:/bin:/usr/sbin:/sbin"
    env PHXBOOT_G="$FR/gpu" PHXBOOT_HOME="$FR" PHXBOOT_LOG="$LOGF" PHXBOOT_MARK="$FR/var/db/phxboot.pending" \
        PHXBOOT_OFF="$FR/gpu/phxboot-off" PHXBOOT_DESKTOP="$FR/gpu/phxboot-desktop" \
        PHXBOOT_BUNDLES="$FR/Library/GPUBundles" PHXBOOT_DR="$FR/Library/Logs/DiagnosticReports" \
        PHXBOOT_MB="$MBP" PHXBOOT_ACCEL="$ACCP" PHXBOOT_BMARK="$FR/var/db/phxboot.bringup" PHXBOOT_ALLOW_INSECURE="$ALLOWINS" PHXBOOT_LS="$BIN/lsacl" PHXBOOT_NO_WATCH=$NOWATCH PHXBOOT_WATCH_MAX="$WATCHMAX" PHXBOOT_RUNAS="" \
        PHX_USER="$DAEMON_USER" PHXBOOT_WSPTMP="$W" PHXBOOT_LOGCMD="$BIN/log" PHXBOOT_SHADER_WAIT="${SHADERWAIT:-30}" PHXBOOT_DISPOVR_WAIT="${DISPOVR_WAIT:-10}" PHXBOOT_PHXCTL="$PCP" PHXBOOT_HANGDIR="$W/hang" PHXBOOT_DUMPSRC="$W/dumpsrc" PHXBOOT_PTWALK="$W/none.sh" PHXBOOT_AUTO="$FR/gpu/phxboot-auto" PHXBOOT_LWDOM="$FR/Library/Preferences/com.apple.loginwindow" \
        bash "$DAEMON" )
  local rc=$? p i=0   # b15_boot.sh runs on in the background: its line has to be in the log before anybody reads it
  p=$(sed -n 's/^b15: started (pid \([0-9]*\)).*/\1/p' "$LOGF" 2>/dev/null | tail -1)
  while [ -n "$p" ] && kill -0 "$p" 2>/dev/null && [ $i -lt 60 ]; do /bin/sleep 0.05; i=$((i + 1)); done
  return $rc
}
# reboot_world: the state a reboot resets (the WindowServer and kernel state), keeping the fake root (prefs, stash, flags)
reboot_world(){ rm -f "$ST/killed" "$ST/claimed" "$ST/wspid" "$ST/val.resync" "$ST/val.offer" "$ST/val.opens" "$ST/offerlaten" "$ST/sysctl.log" "$ST/stage.log" "$ST/silentn" "$ST/laten" "$ST/crashn" "$ST/corpses" "$ST/model.log" \
                      "$ST/killall.log" "$ST/shutdown.log" "$ST/defaults.log" "$ST/prefs-at-kill.plist" "$ST/termed" "$ST/lw.log"; }
# boot1: a first boot of a two-boot scenario (its log in $W/boot1.log, no checks), then the reboot
boot1(){ local l=$LOGF; LOGF=$W/boot1.log; boot; LOGF=$l; reboot_world; }
go() {   # go <name>
  local name=$1
  # The scenarios that check the unsafe-install refusal need a fake root owned by root, so a run that is not as root
  # cannot decide them: they are skipped (and counted), never passed. sudo bash tests/mock/run.sh runs them.
  if [ "$(id -u)" != 0 ]; then case "$name" in unsafe_*|audit_unsafe_*|acl_*)
    SKIPN=$((SKIPN+1)); printf 'SKIP  %-26s (the fake root must be root-owned: run as root)\n' "$name"; return 0;; esac; fi
  boot
  local rc=$?
  local ok=1 why=""
  [ "$rc" = "$X_RC" ] || { ok=0; why="$why rc $rc!=$X_RC;"; }
  local p
  while IFS= read -r p; do [ -n "$p" ] || continue; grep -Eq -- "$p" "$LOGF" || { ok=0; why="$why missing/$p/;"; }; done <<<"$X_LOG"
  while IFS= read -r p; do [ -n "$p" ] || continue; grep -Eq -- "$p" "$LOGF" && { ok=0; why="$why unexpected/$p/;"; }; done <<<"$X_NOLOG"
  if [ "$X_KILLALL" = 1 ]; then [ -e "$ST/killall.log" ] || { ok=0; why="$why killall NOT issued;"; }; fi
  if [ "$X_KILLALL" = 0 ]; then [ -e "$ST/killall.log" ] && { ok=0; why="$why killall WAS issued (unsafe!);"; }; fi
  if [ "$X_REBOOT" != -1 ]; then
    local down=0; [ -e "$ST/shutdown.log" ] && { grep -q '^shutdown -r now ' "$ST/shutdown.log" && down=1; grep -q '^shutdown -h now ' "$ST/shutdown.log" && down=$((down+2)); }
    [ $down = "$X_REBOOT" ] || { ok=0; why="$why went down: $down, not $X_REBOOT (0 not at all, 1 restart, 2 power-off, 3 both);"; }; fi
  : >>"$ST/nvram.log"
  while IFS= read -r p; do [ -n "$p" ] || continue; grep -Eq -- "$p" "$ST/nvram.log" || { ok=0; why="$why nvram missing/$p/;"; }; done <<<"$X_NVRAM"
  while IFS= read -r p; do [ -n "$p" ] || continue; grep -Eq -- "$p" "$ST/nvram.log" && { ok=0; why="$why nvram unexpected/$p/;"; }; done <<<"$X_NONVRAM"
  [ -n "${X_FILE:-}" ] && { [ -e "$X_FILE" ] || { ok=0; why="$why file missing $X_FILE;"; }; }; X_FILE=""
  [ -n "${X_NOFILE:-}" ] && { [ -e "$X_NOFILE" ] && { ok=0; why="$why file left $X_NOFILE;"; }; }; X_NOFILE=""
  [ -e "$ST/launchd.log" ] && { ok=0; why="$why SIGKILLed by the mock launchd (TERM trap too late);"; }
  [ "${X_NOMARK:-0}" = 1 ] && { [ -e "$FR/var/db/phxboot.pending" ] && { ok=0; why="$why in-progress mark left;"; }; }
  X_NOMARK=0
  : >>"$ST/sysctl.log"; : >>"$ST/stage.log"
  local n c a b la lb
  while IFS=$'\t' read -r n p; do [ -n "$p" ] || continue; c=$(grep -Ec -- "$p" "$ST/sysctl.log"); [ "$c" = "$n" ] || { ok=0; why="$why writes/$p/=$c!=$n;"; }; done <<<"$X_WRITES"
  while IFS=$'\t' read -r a b; do [ -n "$a" ] || continue
    la=$(grep -En -- "$a" "$LOGF" | head -1 | cut -d: -f1); lb=$(grep -En -- "$b" "$LOGF" | head -1 | cut -d: -f1)
    [ -n "$la" ] && [ -n "$lb" ] && [ "$la" -lt "$lb" ] || { ok=0; why="$why order/$a/(${la:-none})</$b/(${lb:-none});"; }; done <<<"$X_ORDER"
  while IFS= read -r p; do [ -n "$p" ] || continue; grep -Eq -- "$p" "$ST/stage.log" || { ok=0; why="$why stage missing/$p/;"; }; done <<<"$X_STAGE"
  grep -Eq '^(set|delete)' "$ST/cdpref.log" 2>/dev/null && { ok=0; why="$why the daemon CHANGED the CoreDisplay pref;"; }
  [ "${X_KMLOAD:-0}" = 1 ] && { grep -q "kmutil load" "$ST/kmutil.log" 2>/dev/null || { ok=0; why="$why PhxAccel not loaded;"; }; }
  X_KMLOAD=0
  : >>"$ST/defaults.log"
  while IFS= read -r p; do [ -n "$p" ] || continue; grep -Eq -- "$p" "$ST/defaults.log" || { ok=0; why="$why defaults missing/$p/;"; }; done <<<"$X_DEFAULTS"
  if [ "${X_KILLPREFS:-0}" = 1 ]; then
    [ "$(plutil -convert json -o - "$ST/prefs-at-kill.plist" 2>&1)" = "$(plutil -convert json -o - "$FIXT")" ] || { ok=0; why="$why prefs at the killall NOT the original;"; }; fi
  X_KILLPREFS=0
  while IFS=$'\t' read -r a b; do [ -n "$a" ] || continue
    c=$(awk -F'\t' -v k="$a" '$1==k{print $2}' "$FR/gpu/phxboot-wsprefs.stash.d/2026439080" 2>/dev/null); [ "$c" = "$b" ] || { ok=0; why="$why stash $a=$c!=$b;"; }; done <<<"${X_STASH:-}"
  X_STASH=""
  while IFS= read -r p; do [ -n "$p" ] || continue; ( eval "$p" ) >/dev/null 2>&1 || { ok=0; why="$why cmd failed/$p/;"; }; done <<<"${X_CMDS:-}"
  X_CMDS=""
  if [ "$X_PREFS_ORIG" = 1 ]; then
    [ "$(plutil -convert json -o - "$ST/wsprefs.plist" 2>&1)" = "$(plutil -convert json -o - "$FIXT")" ] || { ok=0; why="$why prefs NOT back to the original;"; }; fi
  while IFS=$'\t' read -r a b; do [ -n "$a" ] || continue
    c=$(/usr/libexec/PlistBuddy -c "Print :$a" "$ST/wsprefs.plist" 2>&1); [ "$c" = "$b" ] || { ok=0; why="$why prefs $a=$c!=$b;"; }; done <<<"$X_PREFS"
  if [ $ok = 1 ]; then PASSN=$((PASSN+1)); printf 'PASS  %-26s rc=%s\n' "$name" "$rc"
  else FAILN=$((FAILN+1)); FAILED="$FAILED $name"; printf 'FAIL  %-26s rc=%s %s\n        (log: %s)\n' "$name" "$rc" "$why" "$LOGF"; KEEP=1; fi
  [ $KEEP = 1 ] || rm -rf "$W"
}

# ---------------------------------------------------------------------------------------------- scenarios
sc_happy() {            world; expect_rc 0; expect_log 'PhxAMDFB on panel'; expect_log 'Metal device ready'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go happy; }
sc_metal_stderr_guard(){ world; expect_rc 0; expect_log 'Metal device ready after'; expect_log 'SUCCESS'; expect_nolog 'Metal device never came up'; expect_killall; go metal_stderr_guard; }   # proves the 2>&1 fix: metaltest logs only to stderr
sc_metal_fail() {       world; SIM_METAL=0; expect_rc 0; expect_log 'FAIL \(Metal device never came up\)'; expect_no_killall; expect_poweroff; go metal_fail; }
sc_phxfb_fail() {       world; SIM_PHXFB=0; expect_rc 0; expect_log 'FAIL \(PhxAMDFB never took the panel'; expect_no_killall; expect_poweroff; go phxfb_fail; }
sc_nmxaccel_fail() {    world; SIM_NMXACCEL=0; expect_rc 0; expect_log 'FAIL \(NMXAccel did not start\)'; expect_no_killall; expect_poweroff; go nmxaccel_fail; }
sc_user_logged() {      world; SIM_USERS="user console 2026 Oct 24"; expect_rc 0; expect_log 'a user is logged in'; expect_no_killall; expect_poweroff; go user_logged; }
sc_killswitch() {       world; touch "$FR/gpu/phxboot-off"; expect_rc 0; expect_log 'kill switch present'; expect_no_killall; expect_no_reboot; expect_nolog 'bring-up'; go killswitch; }
sc_mark_recovery() {    world; mkdir -p "$FR/var/db"; touch "$FR/var/db/phxboot.pending"; expect_rc 0; expect_log 'previous attempt did not finish'; expect_no_killall; expect_no_reboot; go mark_recovery; }
sc_not_desktop() {      world; DESK=0; expect_rc 0; expect_log 'no desktop arm: GOP'; expect_no_killall; expect_no_reboot; expect_nolog 'SUCCESS'; go not_desktop; }
sc_crash_loop() {       world; SIM_CRASH_PER_STEP=1; expect_rc 0; expect_log 'WindowServer crashed/hung'; expect_killall; expect_poweroff; expect_nolog 'SUCCESS'; go crash_loop; }
sc_ws_norestart() {     world; SIM_WS_NORESTART=1; expect_rc 0; expect_log 'no WindowServer after the restart'; expect_killall; expect_poweroff; go ws_norestart; }
sc_agdc_fail() {        world; SIM_AGDC=-6; expect_rc 0; expect_log 'AGDC failed to arm'; expect_no_killall; expect_poweroff; expect_nolog 'SUCCESS'; go agdc_fail; }        # M2: silent AGDC failure must NOT false-SUCCESS
sc_agdc_late() {        world; SIM_AGDC_LATE=3; expect_rc 0; expect_log 'AGDC up after'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go agdc_late; }   # oid appears late: the arm must be retried, not lost
sc_agdc_never() {       world; SIM_AGDC=0; expect_rc 0; expect_log 'AGDC never armed'; expect_no_killall; expect_poweroff; expect_nolog 'SUCCESS'; go agdc_never; }
# squat mode: desktop-arm comes from PhxFBSquatter being present (no phxboot-desktop file)
sc_squat_happy() {      world; DESK=0; SIM_SQUAT=1; AUTOF=1; expect_log 'squat boot .*: 1'; expect_log 'SUCCESS'; expect_log 'phxfb-squat re-armed'; expect_nvram 'set phxfb-boot=1'; expect_nvram 'set phxfb-squat=1'; expect_killall; expect_no_reboot; X_KMLOAD=1; go squat_happy; }
sc_squat_noauto() {     world; DESK=0; SIM_SQUAT=1; expect_log 'SUCCESS'; expect_nolog 're-armed'; expect_nonvram 'set phxfb-squat'; expect_killall; expect_no_reboot; go squat_noauto; }
# fork: an install a non-root user can change is refused like the kill switch (no bring-up; a squat boot reboots)
sc_unsafe_refused() {   world; ALLOWINS=0; chmod g+w "$FR/gpu/phxctl/navi31_up.sh"; expect_rc 0; expect_log 'refusing: .*navi31_up.sh can be changed by a non-root user'
                        expect_nolog 'bring-up'; expect_nolog 'SUCCESS'; expect_no_killall; expect_no_reboot; go unsafe_refused; }
sc_unsafe_squat() {     world; DESK=0; SIM_SQUAT=1; AUTOF=1; ALLOWINS=0; chmod o+w "$FR/gpu"; expect_log 'refusing: .*/gpu can be changed'
                        expect_log 'squat boot with an unsafe install: rebooting onto IONDRV'; expect_nvram '-d phxfb-squat'; expect_nolog 'bring-up'
                        expect_no_killall; expect_reboot; go unsafe_squat; }
sc_unsafe_allowed() {   world; ALLOWINS=1; chmod g+w "$FR/gpu/phxctl/navi31_up.sh"; expect_log 'WARNING: .*navi31_up.sh can be changed by a non-root user'
                        expect_log 'SUCCESS'; expect_killall; go unsafe_allowed; }
sc_squat_killswitch() { world; DESK=0; SIM_SQUAT=1; AUTOF=1; touch "$FR/gpu/phxboot-off"; expect_log 'rebooting onto IONDRV'; expect_nolog 'bring-up'; expect_no_killall; expect_reboot; go squat_killswitch; }
sc_squat_mark() {       world; DESK=0; SIM_SQUAT=1; AUTOF=1; touch "$FR/var/db/phxboot.pending"; expect_log 'previous attempt did not finish'; expect_log 'rebooting onto IONDRV'; expect_nvram '-d phxfb-squat'; expect_no_killall; expect_reboot; go squat_mark; }
sc_squat_metal_fail() { world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_METAL=0; expect_log 'FAIL \(Metal device never came up\)'; expect_nvram '-d phxfb-squat'; expect_nonvram 'set phxfb-squat'; expect_no_killall; expect_poweroff; go squat_metal_fail; }
sc_squat_user() {       world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_USERS="user console"; expect_log 'a user is logged in'; expect_nonvram 'set phxfb-squat'; expect_no_killall; expect_poweroff; go squat_user; }
sc_squat_crash() {      world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_CRASH_PER_STEP=1; expect_log 'WindowServer crashed/hung'; expect_log 'GPU state .*GRBM_STATUS|GRBM_STATUS'; expect_nonvram 'set phxfb-squat'; expect_poweroff; go squat_crash; }
vcn_stub(){ mkdir -p "$FR/gpu/vcnup"; printf '#!/bin/bash\necho "vcn_up stub"\nexit %s\n' "$1" > "$FR/gpu/vcnup/vcn_up.sh"; chmod +x "$FR/gpu/vcnup/vcn_up.sh"; }
sc_vcn_off() {          world; vcn_stub 0; expect_log 'SUCCESS'; expect_nolog 'vcn:'; expect_no_reboot; go vcn_off; }
sc_vcn_up() {           world; vcn_stub 0; touch "$FR/gpu/phxboot-vcn"; expect_log 'SUCCESS'; expect_log 'vcn: up, ring adopted, MMHUB VM on'; expect_no_reboot; go vcn_up; }
sc_vcn_fail() {         world; vcn_stub 1; touch "$FR/gpu/phxboot-vcn"; expect_log 'SUCCESS'; expect_log 'vcn: bring-up failed'; expect_nolog 'MMHUB VM on'; expect_no_reboot; go vcn_fail; }
b15_stub(){ printf '#!/bin/sh\necho "b15: stub ran"\n' > "$FR/gpu/b15_boot.sh"; }
sc_b15_off() {          world; b15_stub; expect_log 'SUCCESS'; expect_nolog 'b15:'; expect_no_reboot; go b15_off; }
sc_b15_on() {           world; b15_stub; touch "$FR/gpu/phxboot-b15"; expect_log 'SUCCESS'; expect_log 'b15: started'; expect_log 'b15: stub ran'; expect_no_reboot; go b15_on; }
sc_b15_missing() {      world; touch "$FR/gpu/phxboot-b15"; expect_log 'SUCCESS'; expect_log 'b15: .*b15_boot.sh missing'; expect_no_reboot; go b15_missing; }
sc_b15_nodesk() {       world; DESK=0; b15_stub; touch "$FR/gpu/phxboot-b15"; expect_log 'b15: not a desktop boot'; expect_nolog 'b15: stub ran'; expect_no_reboot; go b15_nodesk; }
# M7 boot bring-up: the stub prints whether the AGDC was armed and WindowServer restarted when it ran (order proof)
m7_stub(){ printf '#!/bin/sh\n[ "$1" = light ] && : >"$SIM_STATE/m7light"\nk=no; [ -e "$SIM_STATE/killed" ] && k=yes\na=no; grep -q "debug.phxagdc=1" "$SIM_STATE/sysctl.log" 2>/dev/null && a=yes\necho "m7: stub $1 agdc_written=$a killed=$k"\n[ "$1" = light ] && exit ${M7_LIGHT_RC:-0}\n[ "$1" = bind ] && { [ "${M7_BIND_RC:-0}" = 0 ] && touch "$SIM_STATE/bound"; exit ${M7_BIND_RC:-0}; }\nexit 0\n' > "$FR/gpu/m7_boot.sh"; }
# Every monitor with Display Core (src/display-core): the stub notes that it ran and what it was told
disp_stub(){ mkdir -p "$FR/gpu/fw/navi31"; echo fw > "$FR/gpu/fw/navi31/dcn_3_2_0_dmcub.bin"
  cat > "$FR/gpu/phxctl/phxdisplay" <<'EOF'
#!/bin/bash
echo "display: stub args=$*"
: >"$SIM_STATE/dispran"
[ -z "${DISP_HANG:-}" ] || exec /bin/sleep 8
[ -z "${DISP_CRASH:-}" ] || kill -SEGV $$
[ -z "${DISP_RC:-}" ] || exit $DISP_RC
echo "phxdisplay: 2 monitors lit"
[ -z "${DISP_ENDS:-}" ] || { echo "phxdisplay: the card does not answer any more"; exit 1; }
exec /bin/sleep ${DISP_STAYS:-3}
EOF
  chmod +x "$FR/gpu/phxctl/phxdisplay"; }
disp_world(){ world; disp_stub; m7_stub; b15_stub; export SIM_HEADS=2 PHXBOOT_DISPLAY_WAIT=2000; touch "$FR/gpu/phxboot-displays"; }
disp_done(){ go "$1"; unset SIM_HEADS SIM_HEADS_RC DISP_RC DISP_HANG DISP_CRASH DISP_ENDS DISP_STAYS PHXBOOT_DISPLAY_WAIT; }
disp_old_flags(){ local f; for f in m7 m7-aocmodes uclk hotplug hotplug0 gamma dpwatch b15 b15-2pipe; do touch "$FR/gpu/phxboot-$f"; done
  echo 144 >"$FR/gpu/phxboot-aoc-rate"; printf '#!/bin/sh\necho "uclk stub $*"\n' > "$FR/gpu/uclk.sh"; }
vram_world(){ world; export SIM_VRAM=1; touch "$FR/gpu/phxboot-vram"; expect_log 'SUCCESS'; expect_no_reboot; }
vram_off(){ expect_cmd '! grep -q "debug.phxbo_vram=1" "$ST/sysctl.log"'; go "$1"; unset SIM_VRAM; }
sc_vram_on() {          vram_world; expect_log 'vram: on for \* \(test passed\)'; expect_stage 'debug.phxbo_vram_selftest=1 killed=yes'; expect_stage 'debug.phxbo_vram_proc=\* killed=yes'; expect_stage 'debug.phxbo_vram=1 killed=yes'
                        expect_order 'SUCCESS' 'vram: on'; go vram_on; unset SIM_VRAM; }
sc_vram_names() {       vram_world; echo 'Safari, Music' >"$FR/gpu/phxboot-vram"; expect_log 'vram: on for Safari,Music'; go vram_names; unset SIM_VRAM; }
vram_flag(){ expect_cmd "[ -e \"\$FR/gpu/phxboot-vram$1\" ] && [ ! -e \"\$FR/gpu/phxboot-vram$2\" ]"; }
sc_vram_trying() {      vram_world; NOWATCH=0; WATCHMAX=3; expect_log 'vram: on for'; vram_flag .failed ''; go vram_trying; unset SIM_VRAM; }
sc_vram_kept() {        vram_world; NOWATCH=0; WATCHMAX=22; expect_log 'vram: on for'; vram_flag '' .failed; go vram_kept; unset SIM_VRAM; }
sc_vram_shutdown() {    vram_world; NOWATCH=0; WATCHMAX=4; SIM_SHUTDOWN_W15=1; expect_rc 143; expect_log 'vram: on for'; vram_flag '' .failed; go vram_shutdown; unset SIM_VRAM; }
sc_vram_crash() {       vram_world; export SIM_VRAM_CRASH=1; X_LOG=""; X_RC=137; expect_nolog 'vram: on'; vram_flag .failed ''; go vram_crash; unset SIM_VRAM SIM_VRAM_CRASH; }
sc_vram_after_crash() { vram_world; mv "$FR/gpu/phxboot-vram" "$FR/gpu/phxboot-vram.failed"; expect_nolog 'vram:'; vram_off vram_after_crash; }
sc_vram_noflag() {      vram_world; rm "$FR/gpu/phxboot-vram"; expect_nolog 'vram:'; vram_off vram_noflag; }
sc_vram_fails() {       vram_world; SIM_VRAM=-3; NOWATCH=0; WATCHMAX=1; vram_flag '' .failed; expect_log "vram: the test of clearing video memory reads '-3'"; vram_off vram_fails; }
sc_vram_oldkext() {     vram_world; SIM_VRAM=; expect_log 'vram: a boot kext before b137'; vram_off vram_oldkext; }
sc_vram_badlist() {     vram_world; echo 'a;b' >"$FR/gpu/phxboot-vram"; expect_log 'something else than names'; vram_off vram_badlist; }
sc_vram_nodesk() {      vram_world; X_LOG=""; DESK=0; expect_log 'vram: not a desktop boot'; vram_off vram_nodesk; }
sc_disp_off() {         world; disp_stub; expect_nolog 'displays:'; expect_cmd '[ ! -e "$ST/dispran" ]'; expect_log 'SUCCESS'; expect_no_reboot; go disp_off; }
sc_disp_on() {          disp_world; expect_order 'display: stub' 'NMXAccel up'; expect_log 'displays: lit with Display Core'; expect_log 'displays: 2 screen\(s\) for macOS \(rc 0\)'; expect_stage 'debug.phxheads=1 agdc=yes killed=no'
                        expect_nolog 'only-boot-monitor'; expect_cmd '[ -e "$FR/gpu/phxboot-displays" ] && [ ! -e "$FR/gpu/phxboot-displays.failed" ]'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; disp_done disp_on; }
sc_disp_nothing() {     disp_world; export DISP_RC=0; expect_log 'it ended without lighting anything'; disp_bad disp_nothing; }
sc_disp_stays() {       disp_world; NOWATCH=0; WATCHMAX=2; export DISP_STAYS=8; expect_log 'display: stub .*--stay'; expect_nolog 'phxdisplay has ended'; expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_stays; }
sc_disp_ends() {        disp_world; NOWATCH=0; WATCHMAX=3; export DISP_ENDS=1; expect_log 'displays: 2 screen'; expect_log 'phxdisplay has ended \(phxdisplay: the card does not answer any more\)'; expect_cmd '[ $(grep -c "phxdisplay has ended" "$LOGF") = 1 ]'
                        expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_ends; }
sc_disp_only_boot() {   disp_world; echo boot >"$FR/gpu/phxboot-displays"; expect_log 'display: stub .*--only-boot-monitor'; expect_cmd 'grep -qx boot "$FR/gpu/phxboot-displays"'; expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_only_boot; }
sc_disp_no_old() {      disp_world; disp_old_flags; expect_nolog 'm7:|aoc:|aocboot:|uclk|hotplug|dpwatch:|gamma:|b15:'; expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_no_old; }
sc_disp_refused() {     disp_world; touch "$FR/gpu/phxboot-m7"; export DISP_RC=3; expect_log 'displays: rc 3, nothing was changed'; expect_log 'm7: stub bind'; expect_nolog 'screen\(s\)'; expect_cmd '[ -e "$FR/gpu/phxboot-displays" ]'
                        expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_refused; }
disp_bad(){             expect_log 'displays: FAILED'; expect_log 'FAIL \(the monitors are not as they should be\)'; expect_nolog 'NMXAccel up'; expect_no_killall; expect_log 'switches off instead of restarting'
                        expect_cmd '[ ! -e "$FR/gpu/phxboot-displays" ] && [ -e "$FR/gpu/phxboot-displays.failed" ] && [ ! -e "$FR/var/db/phxboot.bringup" ] && [ ! -e "$FR/gpu/phxboot-off" ]'; disp_done "$1"; }
sc_disp_fail() {        disp_world; export DISP_RC=1; disp_bad disp_fail; }
sc_disp_crash() {       disp_world; export DISP_CRASH=1; disp_bad disp_crash; }
sc_disp_hang() {        disp_world; export DISP_HANG=1 PHXBOOT_DISPLAY_WAIT=2; expect_log 'FAILED \(not done within 2 s\)'; disp_bad disp_hang; }
sc_disp_nodesk() {      disp_world; DESK=0; expect_log 'displays: not a desktop boot'; expect_cmd '[ ! -e "$ST/dispran" ]'; expect_no_reboot; disp_done disp_nodesk; }
sc_disp_missing() {     disp_world; rm "$FR/gpu/phxctl/phxdisplay"; expect_log 'displays: .*phxdisplay missing'; expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_missing; }
sc_disp_no_fw() {       disp_world; rm "$FR/gpu/fw/navi31/dcn_3_2_0_dmcub.bin"; expect_log 'displays: .*dmcub.bin missing'; expect_cmd '[ ! -e "$ST/dispran" ]'; expect_log 'SUCCESS'; disp_done disp_no_fw; }
sc_disp_one_head() {    disp_world; export SIM_HEADS=1 SIM_HEADS_RC=1; expect_log 'displays: 1 screen\(s\) for macOS \(rc 1'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; disp_done disp_one_head; }
sc_disp_gpu_present() { disp_world; touch "$W/gpupres"; export PHXBOOT_GPUPRESENT="$W/gpupres"; expect_log 'gpu present allowed \(debug.phxscan=1\) on 2 screen\(s\)'; expect_log 'flip on \(debug.phxfb_flip=1\)'; expect_nolog 'flip left off|gpu present: off'
                          expect_order 'gpu present allowed' 'restarting WindowServer once'; expect_cmd 'grep -q "debug.phxscan=1" "$ST/sysctl.log"'; expect_log 'SUCCESS'; disp_done disp_gpu_present; unset PHXBOOT_GPUPRESENT; }
sc_disp_gpu_present_one() { disp_world; export SIM_HEADS=1; touch "$W/gpupres"; export PHXBOOT_GPUPRESENT="$W/gpupres"; expect_log 'gpu present allowed \(debug.phxscan=1\) on 1 screen\(s\)'; expect_log 'flip on \(debug.phxfb_flip=1\)'; expect_log 'SUCCESS'; disp_done disp_gpu_present_one; unset PHXBOOT_GPUPRESENT; }
sc_disp_gpu_present_off() { disp_world; export PHXBOOT_GPUPRESENT="$W/gpupres"; expect_nolog 'gpu present'; expect_cmd '! grep -q "debug.phxscan=1" "$ST/sysctl.log"'; expect_log 'flip on \(debug.phxfb_flip=1\)'; expect_log 'SUCCESS'; disp_done disp_gpu_present_off; unset PHXBOOT_GPUPRESENT; }
sc_gpu_present_old() {      world; disp_stub; touch "$W/gpupres"; export PHXBOOT_GPUPRESENT="$W/gpupres"; expect_log 'gpu present allowed \(debug.phxscan=1\)$'; expect_log 'flip left off'; expect_cmd '! grep -q "debug.phxfb_flip=1" "$ST/sysctl.log"'; expect_log 'SUCCESS'; go gpu_present_old; unset PHXBOOT_GPUPRESENT; }
sc_disp_old_accel() {   disp_world; export SIM_HEADS=; expect_log 'displays: 0 screen\(s\) for macOS \(rc 1: .*unknown oid'; expect_log 'SUCCESS'; expect_no_reboot; disp_done disp_old_accel; }
sc_m7_off() {           world; m7_stub; expect_log 'SUCCESS'; expect_nolog 'm7:'; expect_killall; expect_no_reboot; go m7_off; }
sc_m7_on() {            world; m7_stub; touch "$FR/gpu/phxboot-m7"; expect_log 'm7: stub light agdc_written=no killed=no'; expect_log 'm7: stub bind agdc_written=yes killed=no'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go m7_on; }
sc_m7_light_fail() {    world; m7_stub; touch "$FR/gpu/phxboot-m7"; export M7_LIGHT_RC=1; expect_log 'm7: stub light'; expect_nolog 'm7: stub bind'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go m7_light_fail; unset M7_LIGHT_RC; }
sc_m7_bind_fail() {     world; m7_stub; touch "$FR/gpu/phxboot-m7"; export M7_BIND_RC=1; expect_log 'm7: stub bind'; expect_log 'm7: bind failed: one monitor'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go m7_bind_fail; unset M7_BIND_RC; }
sc_m7_unaligned() {     world; m7_stub; vcn_stub 0; touch "$FR/gpu/phxboot-m7" "$FR/gpu/phxboot-vcn" "$FR/gpu/phxboot-uclk"; printf '#!/bin/sh\necho "uclk stub $*"\n' > "$FR/gpu/uclk.sh"; export M7_LIGHT_RC=3; expect_log 'the second monitor stays off this boot'; expect_log 'm7: stub undo'; expect_nolog 'm7: stub bind'; expect_log 'vcn: up, ring adopted'; expect_log 'uclk stub'; expect_log 'SUCCESS'; expect_no_reboot; go m7_unaligned; unset M7_LIGHT_RC; }
sc_m7_phase_ok_smu() {  world; m7_stub; vcn_stub 0; touch "$FR/gpu/phxboot-m7" "$FR/gpu/phxboot-vcn" "$FR/gpu/phxboot-uclk"; printf '#!/bin/sh\necho "uclk stub $*"\n' > "$FR/gpu/uclk.sh"; expect_log 'm7: stub bind'; expect_log 'vcn: up, ring adopted'; expect_log 'uclk stub'; expect_log 'SUCCESS'; expect_no_reboot; go m7_phase_ok_smu; }
sc_m7_light_fail_vcn() { world; m7_stub; vcn_stub 0; touch "$FR/gpu/phxboot-m7" "$FR/gpu/phxboot-vcn"; export M7_LIGHT_RC=1; expect_log 'vcn: up, ring adopted'; expect_log 'SUCCESS'; expect_no_reboot; go m7_light_fail_vcn; unset M7_LIGHT_RC; }
sc_m7_missing() {       world; touch "$FR/gpu/phxboot-m7"; expect_log 'm7: .*m7_boot.sh missing'; expect_log 'SUCCESS'; expect_no_reboot; go m7_missing; }
# AOC at 144: the head-0 mode list flag goes to the kext before the claim (PhxAMDFB head 0 reads it when it starts there)
sc_aoc_off() {          world; expect_log 'SUCCESS'; expect_nolog 'aoc:'; expect_nolog 'phxpipe0_modes was set'; expect_no_reboot; go aoc_off; }
sc_aoc_modes() {        world; touch "$FR/gpu/phxboot-m7-aocmodes"; expect_log 'aoc: head-0 mode list armed'; expect_log 'claim: phxpipe0_modes was set before the claim'; expect_log 'SUCCESS'; expect_no_reboot; go aoc_modes; }
sc_aoc_144flag() {      world; touch "$FR/gpu/phxboot-m7-aoc144"; expect_log 'aoc: head-0 mode list armed'; expect_log 'claim: phxpipe0_modes was set before the claim'; expect_log 'SUCCESS'; expect_no_reboot; go aoc_144flag; }
# 11-01 boot flags: ~/gpu/phxboot-hotplug -> debug.phxhotplug=2 and
# ~/gpu/phxboot-gamma -> debug.phxgamma=1, each written once after `done` (WindowServer restarted, head 1 bound) and before
# b15_boot starts; boot-arg -phxhotplugoff, no head 1, not a desktop boot = no write; a refused write is logged, the boot goes on
cdpref_stub(){ printf '#!/bin/sh\necho "$*" >> "$SIM_STATE/cdpref.log"\ncase "${SIM_CDPREF:-false}" in false) echo "uid 0 useIOP_gamma_onAMD = false"; exit 0;; true) echo "uid 0 useIOP_gamma_onAMD = true"; exit 0;; *) echo "uid 0 useIOP_gamma_onAMD = (absent)"; exit 1;; esac\n' > "$FR/gpu/cdpref"; chmod +x "$FR/gpu/cdpref"; }
flags_world(){ world; m7_stub; b15_stub; touch "$FR/gpu/phxboot-m7" "$FR/gpu/phxboot-b15"; }   # two monitors, b15 on (order witness)
sc_hotplug_off() {      flags_world; expect_log 'SUCCESS'; expect_nolog 'hotplug:'; expect_writes 'debug.phxhotplug' 0; expect_no_reboot; go hotplug_off; }
sc_hotplug_on() {       flags_world; touch "$FR/gpu/phxboot-hotplug"; expect_writes '^-w debug.phxhotplug=2$' 1; expect_writes 'debug.phxhotplug' 1
                        expect_stage '^debug.phxhotplug=2 killed=yes bound=yes$'; expect_log 'hotplug: .*debug.phxhotplug=2 rc 0, reads 2'
                        expect_order '^SUCCESS' 'hotplug: '; expect_order '^done ' 'hotplug: '; expect_order 'hotplug: ' 'b15: started'
                        expect_nolog 'gamma:'; expect_writes 'debug.phxgamma' 0; expect_killall; expect_no_reboot; go hotplug_on; }
sc_hotplug_bootarg() {  flags_world; touch "$FR/gpu/phxboot-hotplug"; SIM_BOOTARGS="keepsyms=1 -phxhotplugoff -v"; expect_log 'hotplug: boot-arg -phxhotplugoff'; expect_writes 'debug.phxhotplug' 0; expect_log 'b15: started'; expect_no_reboot; go hotplug_bootarg; }
sc_hotplug_bootarg_like(){ flags_world; touch "$FR/gpu/phxboot-hotplug"; SIM_BOOTARGS="-phxhotplugoffx keepsyms=1"; expect_nolog 'boot-arg'; expect_writes '^-w debug.phxhotplug=2$' 1; go hotplug_bootarg_like; }
sc_hotplug_fail() {     flags_world; touch "$FR/gpu/phxboot-hotplug" "$FR/gpu/phxboot-gamma"; cdpref_stub; SIM_SYSCTL_FAIL=debug.phxhotplug
                        expect_writes 'debug.phxhotplug' 1; expect_log 'hotplug: .*debug.phxhotplug=2 rc 1, reads 0 \(sysctl: .*Operation not permitted\)'
                        expect_writes '^-w debug.phxgamma=1$' 1; expect_order 'hotplug: ' 'b15: started'; expect_log 'b15: stub ran'; expect_rc 0; expect_no_reboot; go hotplug_fail; }
sc_hotplug_nohead1() {  flags_world; touch "$FR/gpu/phxboot-hotplug"; export M7_BIND_RC=1; expect_log 'm7: bind failed'; expect_log 'hotplug: head 1 not up'; expect_writes 'debug.phxhotplug' 0; expect_log 'b15: started'; expect_no_reboot; go hotplug_nohead1; unset M7_BIND_RC; }
sc_hotplug_nom7() {     world; b15_stub; touch "$FR/gpu/phxboot-b15" "$FR/gpu/phxboot-hotplug"; expect_log 'hotplug: head 1 not up'; expect_writes 'debug.phxhotplug' 0; expect_no_reboot; go hotplug_nom7; }
sc_hotplug_nodesk() {   world; DESK=0; m7_stub; touch "$FR/gpu/phxboot-m7" "$FR/gpu/phxboot-hotplug"; expect_log 'no desktop arm'; expect_log 'hotplug: not a desktop boot'; expect_writes 'debug.phxhotplug' 0; expect_no_killall; expect_no_reboot; go hotplug_nodesk; }
sc_gamma_off() {        flags_world; cdpref_stub; expect_log 'SUCCESS'; expect_nolog 'gamma:'; expect_writes 'debug.phxgamma' 0; expect_no_reboot; go gamma_off; }
sc_gamma_on() {         flags_world; cdpref_stub; touch "$FR/gpu/phxboot-gamma"; expect_writes '^-w debug.phxgamma=1$' 1; expect_writes 'debug.phxgamma' 1
                        expect_stage '^debug.phxgamma=1 killed=yes bound=yes$'; expect_log 'gamma: CoreDisplay useIOP_gamma_onAMD = false: head-1 tables reach the kext'
                        expect_log 'gamma: .*debug.phxgamma=1 rc 0 after 1 write\(s\), reads 1'; expect_order '^done ' 'gamma: CoreDisplay'; expect_order 'gamma: .*debug.phxgamma=1' 'b15: started'
                        expect_nolog 'hotplug:'; expect_writes 'debug.phxhotplug' 0; expect_killall; expect_no_reboot; go gamma_on; }
sc_gamma_pref_true() {  flags_world; cdpref_stub; SIM_CDPREF=true; touch "$FR/gpu/phxboot-gamma"; expect_log 'gamma: CoreDisplay useIOP_gamma_onAMD is not false \(uid 0 useIOP_gamma_onAMD = true\)'; expect_writes '^-w debug.phxgamma=1$' 1; expect_no_reboot; go gamma_pref_true; }
sc_gamma_pref_absent(){ flags_world; cdpref_stub; SIM_CDPREF=absent; touch "$FR/gpu/phxboot-gamma"; expect_log 'gamma: CoreDisplay useIOP_gamma_onAMD is not false \(.*\(absent\)\)'; expect_writes '^-w debug.phxgamma=1$' 1; expect_no_reboot; go gamma_pref_absent; }
sc_gamma_nocdpref() {   flags_world; touch "$FR/gpu/phxboot-gamma"; expect_log 'gamma: .*cdpref missing: CoreDisplay useIOP_gamma_onAMD not checked'; expect_writes '^-w debug.phxgamma=1$' 1; expect_no_reboot; go gamma_nocdpref; }
sc_gamma_busy() {       flags_world; cdpref_stub; touch "$FR/gpu/phxboot-gamma"; SIM_GAMMA_BUSY=1; expect_writes '^-w debug.phxgamma=1$' 2; expect_log 'gamma: .*debug.phxgamma=1 rc 0 after 2 write\(s\), reads 1'; expect_no_reboot; go gamma_busy; }
sc_gamma_busy_stuck() { flags_world; cdpref_stub; touch "$FR/gpu/phxboot-gamma"; SIM_GAMMA_BUSY=9; expect_writes '^-w debug.phxgamma=1$' 3; expect_log 'gamma: .*debug.phxgamma=1 rc 1 after 3 write\(s\), reads 0 \(sysctl: .*Resource busy\)'; expect_log 'b15: started'; expect_rc 0; expect_no_reboot; go gamma_busy_stuck; }
sc_gamma_fail() {       flags_world; cdpref_stub; touch "$FR/gpu/phxboot-gamma"; SIM_SYSCTL_FAIL=debug.phxgamma; expect_writes '^-w debug.phxgamma=1$' 1; expect_log 'gamma: .*debug.phxgamma=1 rc 1 after 1 write\(s\), reads 0 \(sysctl: .*Operation not permitted\)'; expect_order 'gamma: .*debug.phxgamma=1' 'b15: started'; expect_log 'b15: stub ran'; expect_rc 0; expect_no_reboot; go gamma_fail; }
sc_gamma_nohead1() {    flags_world; cdpref_stub; touch "$FR/gpu/phxboot-gamma"; export M7_BIND_RC=1; expect_log 'gamma: head 1 not up'; expect_writes 'debug.phxgamma' 0; expect_nolog 'gamma: CoreDisplay'; expect_no_reboot; go gamma_nohead1; unset M7_BIND_RC; }
sc_gamma_nodesk() {     world; DESK=0; cdpref_stub; touch "$FR/gpu/phxboot-gamma"; expect_log 'gamma: not a desktop boot'; expect_writes 'debug.phxgamma' 0; expect_no_killall; expect_no_reboot; go gamma_nodesk; }
sc_flags_both() {       flags_world; cdpref_stub; touch "$FR/gpu/phxboot-hotplug" "$FR/gpu/phxboot-gamma"; expect_writes 'debug.phxhotplug' 1; expect_writes 'debug.phxgamma' 1
                        expect_order 'hotplug: ' 'gamma: CoreDisplay'; expect_order 'gamma: .*debug.phxgamma=1' 'b15: started'; expect_stage '^debug.phxgamma=1 killed=yes bound=yes$'; expect_stage '^debug.phxhotplug=2 killed=yes bound=yes$'; expect_no_reboot; go flags_both; }
sc_flags_term() {       flags_world; touch "$FR/gpu/phxboot-hotplug" "$FR/gpu/phxboot-gamma"; SIM_TERM_IN_WATCH=1; expect_log 'clean shutdown \(TERM\)'; expect_writes 'debug.phxhotplug' 0; expect_writes 'debug.phxgamma' 0; expect_no_reboot; X_NOMARK=1; go flags_term; SIM_TERM_IN_WATCH=0; }
sc_term_in_watch() {    world; SIM_TERM_IN_WATCH=1; expect_rc 0; expect_log 'clean shutdown \(TERM\)'; expect_nolog 'SUCCESS'; expect_nolog 'FAIL'; expect_killall; expect_no_reboot; X_NOMARK=1; go term_in_watch; SIM_TERM_IN_WATCH=0; }
sc_squat_term_in_watch(){ world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_TERM_IN_WATCH=1; expect_log 'clean shutdown \(TERM\)'; expect_log 'phxfb-squat re-armed'; expect_nvram 'set phxfb-squat=1'; expect_nolog 'SUCCESS'; expect_no_reboot; X_NOMARK=1; go squat_term_in_watch; SIM_TERM_IN_WATCH=0; }
# 11-02: a GUI restart at 18:05:16 landed early in a watch `sleep 5`; bash ran the TERM
# trap only when that sleep ended, after launchd's 5 s exit timeout: no 'clean shutdown' line, mark left, next boot GOP.
# term_late_* = TERM early in each in-window sleep (arm, restart, watch) with a mock launchd SIGKILL 1 s later (sleep goes on 3 s).
sc_term_late_watch() {  world; SIM_TERM_LATE=5; expect_rc 0; expect_log 'clean shutdown \(TERM\)'; expect_nolog 'SUCCESS'; expect_nolog 'FAIL'; expect_killall; expect_no_reboot; X_NOMARK=1; go term_late_watch; }
sc_squat_term_late_watch(){ world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_TERM_LATE=5; expect_rc 0; expect_log 'clean shutdown \(TERM\)'; expect_log 'phxfb-squat re-armed'; expect_nvram 'set phxfb-squat=1'; expect_nolog 'SUCCESS'; expect_no_reboot; X_NOMARK=1; go squat_term_late_watch; }
sc_term_late_restart(){ world; SIM_TERM_LATE=6; expect_rc 0; expect_log 'clean shutdown \(TERM\)'; expect_nolog 'watching 120s'; expect_killall; expect_no_reboot; X_NOMARK=1; go term_late_restart; }
sc_term_late_arm() {    world; SIM_TERM_LATE=2; expect_rc 0; expect_log 'clean shutdown \(TERM\)'; expect_nolog 'AGDC up after'; expect_no_killall; expect_no_reboot; X_NOMARK=1; go term_late_arm; }
# m2_fail's own reboot TERM must not run the clean-shutdown trap (it re-armed phxfb-squat after a crash loop)
sc_squat_crash_shutdown_term(){ world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_CRASH_PER_STEP=1; SIM_SHUTDOWN_TERM=1; expect_rc 143; expect_log 'WindowServer crashed/hung'; expect_nolog 'clean shutdown'; expect_nonvram 'set phxfb-squat'; expect_nvram '-d phxfb-squat'; expect_poweroff; X_NOMARK=1; go squat_crash_shutdown_term; }
# 11-02 boot rate: ~/gpu/phxboot-aoc-rate = 144 / last -> b15_boot.sh aocboot after
# m7_bind and before the WindowServer restart, then debug.phxfb_resync=1 (id 2 = done; else b15_boot.sh aocback); every gate
# (rate, mode-list flag, b15 two-display flags, head 1 bound, b15 script, PhxAccel oid, 2 head-0 modes) skips it
aocb15_stub(){ printf '#!/bin/sh
k=no; [ -e "$SIM_STATE/killed" ] && k=yes
case "${1:-}" in aocboot) echo "b15: stub aocboot killed=$k"; exit ${SIM_AOCBOOT_RC:-0};; aocboot1) echo "b15: stub aocboot1 killed=$k"; exit ${SIM_AOCBOOT1_RC:-0};; aocback) echo "b15: stub aocback killed=$k"; exit 0;; esac
echo "b15: stub ran"
' > "$FR/gpu/b15_boot.sh"; }
rate_world(){ flags_world; aocb15_stub; touch "$FR/gpu/phxboot-b15-2pipe" "$FR/gpu/phxboot-m7-aocmodes"; echo "${1:-144}" > "$FR/gpu/phxboot-aoc-rate"; }
sc_aocrate_off() {      flags_world; aocb15_stub; touch "$FR/gpu/phxboot-b15-2pipe" "$FR/gpu/phxboot-m7-aocmodes"; expect_log 'SUCCESS'; expect_nolog 'aocboot'; expect_writes 'debug.phxfb_resync' 0; expect_no_reboot; go aocrate_off; }
sc_aocrate_144() {      rate_world 144; expect_log 'aocboot: .* boot rate 144 \(.*phxboot-aoc-rate\): the AOC to 144 before the WindowServer restart'; expect_log 'b15: stub aocboot killed=no'
                        expect_log 'aocboot: .* head 0 resynced: id 2, VBL 144000 mHz'; expect_writes '^-w debug.phxfb_resync=1$' 1; expect_stage '^debug.phxfb_resync=1 killed=no bound=yes$'
                        expect_order 'm7: stub bind' 'aocboot: .*boot rate 144'; expect_order 'head 0 resynced' 'restarting WindowServer once'; expect_order 'armed at ' 'aocboot: '
                        expect_nolog 'aocback'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go aocrate_144; }
sc_aocrate_144_space(){ rate_world " 144 "; expect_log 'head 0 resynced: id 2'; expect_no_reboot; go aocrate_144_space; }
sc_aocrate_60() {       rate_world 60; expect_log "aocboot: boot rate '60' \(.*phxboot-aoc-rate\): the AOC stays at 60"; expect_nolog 'stub aocboot'; expect_writes 'debug.phxfb_resync' 0; expect_log 'SUCCESS'; expect_no_reboot; go aocrate_60; }
sc_aocrate_last_60() {  rate_world last; echo "aoc=60 acer=165 at 2026-11-02" > "$FR/gpu/phxboot-rate-last"; expect_log "aocboot: boot rate '60' \(remembered in .*phxboot-rate-last\)"; expect_nolog 'stub aocboot'; expect_writes 'debug.phxfb_resync' 0; expect_no_reboot; go aocrate_last_60; }
sc_aocrate_last_144() { rate_world last; echo "aoc=144 acer=165 at 2026-11-02" > "$FR/gpu/phxboot-rate-last"; expect_log 'aocboot: .* boot rate 144 \(remembered in '; expect_log 'head 0 resynced: id 2'; expect_no_reboot; go aocrate_last_144; }
sc_aocrate_last_none(){ rate_world last; expect_log 'aocboot: .* boot rate 144 \(no remembered rate in '; expect_log 'b15: stub aocboot'; expect_writes '^-w debug.phxfb_resync=1$' 1; expect_no_reboot; go aocrate_last_none; }
sc_aocrate_last_bad() { rate_world last; echo "aoc=165 acer=60" > "$FR/gpu/phxboot-rate-last"; expect_log 'boot rate 144 \(no remembered rate in '; expect_no_reboot; go aocrate_last_bad; }
sc_aocrate_nolist() {   rate_world 144; rm "$FR/gpu/phxboot-m7-aocmodes"; expect_log 'aocboot: no head-0 mode list flag'; expect_nolog 'stub aocboot'; expect_writes 'debug.phxfb_resync' 0; expect_log 'SUCCESS'; expect_no_reboot; go aocrate_nolist; }
sc_aocrate_aoc144flag(){ rate_world 144; rm "$FR/gpu/phxboot-m7-aocmodes"; touch "$FR/gpu/phxboot-m7-aoc144"; expect_log 'b15: stub aocboot'; expect_log 'head 0 resynced'; expect_no_reboot; go aocrate_aoc144flag; }
sc_aocrate_nob15flags(){ rate_world 144; rm "$FR/gpu/phxboot-b15-2pipe"; expect_log 'aocboot: b15 two-display flags missing'; expect_nolog 'stub aocboot'; expect_no_reboot; go aocrate_nob15flags; }
sc_aocrate_nohead1() {  rate_world 144; export M7_BIND_RC=1; expect_log 'm7: bind failed'; expect_log 'aocboot: head 1 not up this boot'; expect_nolog 'stub aocboot'; expect_writes 'debug.phxfb_resync' 0; expect_log 'SUCCESS'; expect_no_reboot; go aocrate_nohead1; unset M7_BIND_RC; }
sc_aocrate_unaligned(){ rate_world 144; export M7_LIGHT_RC=3; expect_log 'm7: stub undo'; expect_log 'aocboot: head 1 not up this boot'; expect_nolog 'stub aocboot'; expect_no_reboot; go aocrate_unaligned; unset M7_LIGHT_RC; }
sc_aocrate_nom7() {     world; aocb15_stub; touch "$FR/gpu/phxboot-b15" "$FR/gpu/phxboot-b15-2pipe" "$FR/gpu/phxboot-m7-aocmodes"; echo 144 > "$FR/gpu/phxboot-aoc-rate"; expect_log "aocboot: one display: no $FR/gpu/phxboot-m7 "; expect_nolog 'stub aocboot'; expect_no_reboot; go aocrate_nom7; }
sc_aocrate_old_accel(){ rate_world 144; SIM_NO_RESYNC=1; expect_log 'aocboot: PhxAccel without debug.phxfb_resync'; expect_nolog 'stub aocboot'; expect_log 'SUCCESS'; expect_no_reboot; go aocrate_old_accel; }
sc_aocrate_nmodes() {   rate_world 144; SIM_NMODES=0; expect_log 'aocboot: head 0 has no 60/144 mode list \(debug.phxfb_nmodes 0\)'; expect_nolog 'stub aocboot'; expect_no_reboot; go aocrate_nmodes; }
sc_aocrate_b15_gone() { rate_world 144; rm "$FR/gpu/b15_boot.sh"; expect_log 'aocboot: .*b15_boot.sh missing: the AOC stays at 60'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go aocrate_b15_gone; }
sc_aocrate_set_fail() { rate_world 144; SIM_AOCBOOT_RC=1; expect_log 'b15: stub aocboot'; expect_log 'aocboot: b15_boot.sh aocboot rc 1: the AOC stays at 60'; expect_writes 'debug.phxfb_resync' 0; expect_nolog 'aocback'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go aocrate_set_fail; }
sc_aocrate_resync_bad(){ rate_world 144; SIM_RESYNC_ID=-3; expect_writes '^-w debug.phxfb_resync=1$' 1; expect_log "aocboot: head 0 resync answered '-3', not id 2: the AOC back to 60"; expect_log 'b15: stub aocback killed=no'; expect_order 'stub aocback' 'restarting WindowServer once'; expect_log 'SUCCESS'; expect_no_reboot; go aocrate_resync_bad; }
sc_aocrate_nodesk() {   rate_world 144; DESK=0; expect_log 'no desktop arm'; expect_nolog 'aocboot'; expect_writes 'debug.phxfb_resync' 0; expect_no_killall; expect_no_reboot; go aocrate_nodesk; }
sc_aocrate_user() {     rate_world 144; SIM_USERS="user console"; expect_log 'a user is logged in before arming'; expect_nolog 'stub aocboot'; expect_no_killall; expect_poweroff; go aocrate_user; }
sc_nodesk_no_boot_arm(){ world; DESK=0; expect_log 'no desktop arm'; expect_nonvram 'set phxfb-boot'; expect_no_killall; expect_no_reboot; go nodesk_no_boot_arm; }

sc_nodesk_rearm() {     world; DESK=0; AUTOF=1; expect_log 'no desktop arm'; expect_log 're-armed for the next boot \(GOP boot'; expect_nvram 'set phxfb-squat=1'; expect_no_killall; expect_no_reboot; go nodesk_rearm; }
sc_nodesk_failed() {    world; DESK=0; AUTOF=1; touch "$FR/gpu/phxboot-failed"; expect_log 'NOT re-armed: the last accelerated attempt failed'; expect_nonvram 'set phxfb-squat'; expect_no_killall; expect_no_reboot; go nodesk_failed; }
sc_nodesk_noauto() {    world; DESK=0; expect_log 'no desktop arm'; expect_nonvram 'set phxfb-squat'; expect_nolog 're-armed'; go nodesk_noauto; }
sc_fail_marks() {       world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_METAL=0; expect_log 'FAIL'; expect_poweroff; expect_file "$FR/gpu/phxboot-failed"; go fail_marks; }
sc_success_clears() {   world; DESK=0; SIM_SQUAT=1; AUTOF=1; touch "$FR/gpu/phxboot-failed"; expect_log 'SUCCESS'; expect_log 're-armed .*phxboot-auto present'; expect_nofile "$FR/gpu/phxboot-failed"; go success_clears; }
sc_squat_late() {       world; DESK=0; SIM_SQUAT=1; SIM_SQUAT_LATE=5; SIM_FB=0; AUTOF=1; expect_log 'squat boot .*: 1 \(decided by PhxFBSquatter after 5s\)'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go squat_late; }
sc_fb_first() {         world; DESK=0; AUTOF=1; expect_log 'squat boot .*: 0 \(decided by IOFramebuffer after 0s\)'; expect_log 'no desktop arm'; go fb_first; }
sc_squat_neither() {    world; DESK=0; SIM_FB=0; expect_log 'squat boot .*: 0 \(decided by neither in 60s\)'; go squat_neither; }
# 11-03 first-WindowServer fix: the first WindowServer and the stored display sets
# (prefs_world = the box prefs of 11-03 + the first-WindowServer model in the sysctl shim, which reads the prefs as they were
# BEFORE the daemon ran and needs id 2 OFFERED by head 0), the kernel offer gate (SIM_OFFER_GATE=1), and the silent-crash
# watches. Two-boot scenarios run boot1 (log $W/boot1.log), then go = boot 2.
expect_kill_prefs_original(){ X_KILLPREFS=1; }   # the prefs the restarted WindowServer reads (at the killall) = the original
# v4 leftover: set 2 neutral on disk, its values in the stash (what daemon 04c751b1 left after a SUCCESS)
v4_leftover(){ local k v; mkdir -p "$FR/gpu/phxboot-wsprefs.stash.d"; : >"$FR/gpu/phxboot-wsprefs.stash.d/2026439080"
  for k in Mode:IODisplayModeID Mode:RefreshRate Mode:IOFlags UnmirroredMode:IODisplayModeID UnmirroredMode:RefreshRate UnmirroredMode:IOFlags IOFlags RefreshRate16.16; do
    v=$(/usr/libexec/PlistBuddy -c "Print :DisplayAnyUserSets:2:0:$k" "$FIXT"); printf '%s\t%s\n' "$k" "$v" >>"$FR/gpu/phxboot-wsprefs.stash.d/2026439080"
    case "$k" in *IODisplayModeID) v=1;; *RefreshRate) v=60;; *IOFlags) v=1048583;; RefreshRate16.16) v=3932160;; esac
    /usr/libexec/PlistBuddy -c "Set :DisplayAnyUserSets:2:0:$k $v" "$ST/wsprefs.plist"; done; }
# a logged-in session's display change: SkyLight copies the user's DisplaySets (AOC alone at 144) into DisplayAnyUserSets
session_saves(){ cp "$FIXT" "$ST/wsprefs.plist"; }
sc_ws_crash_oldkext() { prefs_world; expect_log 'head-0 offer gate: absent after'; expect_log 'first WindowServer died before the restart \(pid 12345 -> 1021;'
                        expect_log 'SUCCESS'; expect_nolog 'wsprefs:'; expect_prefs_original; expect_killall; expect_no_reboot; go ws_crash_oldkext; }
# no resync this boot (prefs_world has no aocboot): the daemon itself must open the gate before the restart
sc_gate_fix() {         prefs_world; SIM_OFFER_GATE=1; expect_nolog 'offer gate: absent'; expect_log 'first WindowServer survived to the restart \(pid 12345\)'
                        expect_log 'head-0 offer gate open \(was closed; debug.phxfb0_offer=1'; expect_order 'offer gate open' 'restarting WindowServer once'
                        expect_stage '^debug.phxfb0_offer=1 killed=no$'; expect_prefs_original; expect_kill_prefs_original; expect_killall; expect_no_reboot; go gate_fix; }
# the v4 shutdown race: the session between the boots rewrote the AnyUser sets (id 2 again); the gate does not care
sc_gate_session_race(){ prefs_world; SIM_OFFER_GATE=1; boot1; session_saves; expect_log 'first WindowServer survived to the restart'; expect_log 'head-0 offer gate open'
                        expect_log 'SUCCESS'; expect_prefs_original; go gate_session_race; }
sc_gate_cold_twice(){   prefs_world; SIM_OFFER_GATE=1; boot1; expect_log 'first WindowServer survived'; expect_nolog 'died before the restart'; go gate_cold_twice; }
sc_gate_bootarg() {     prefs_world; SIM_OFFER_GATE=1; SIM_BOOTARGS="keepsyms=1 -phxfb0open"; expect_log 'first WindowServer died'
                        expect_log 'head-0 offer gate open \(verified; already opened before the restart: 0 opening'; expect_log 'SUCCESS'; go gate_bootarg; }
sc_gate_no_list() {     prefs_world; SIM_OFFER_GATE=1; rm -f "$FR/gpu/phxboot-m7-aocmodes"; expect_log 'head-0 offer gate open \(verified'; expect_log 'first WindowServer survived'; go gate_no_list; }
sc_gate_open_fails() {  prefs_world; SIM_OFFER_GATE=1; SIM_SYSCTL_FAIL=debug.phxfb0_offer; expect_log 'first WindowServer survived'
                        expect_log 'head-0 offer gate: debug.phxfb0_offer=1 FAILED'; expect_log 'SUCCESS'; go gate_open_fails; }
sc_gate_resync_opens(){ rate_world 144; cp "$FIXT" "$ST/wsprefs.plist"; SIM_WSMODEL=1; SIM_OFFER_GATE=1; expect_log 'head 0 resynced: id 2'; expect_log 'first WindowServer survived'
                        expect_log 'head-0 offer gate open \(verified; already opened before the restart: 1 opening'; expect_stage '^debug.phxfb0_offer=1 killed=no$'
                        expect_nolog 'debug.phxfb0_offer=1 FAILED'; go gate_resync_opens; }
# a late oid: it appears seconds after PhxAMDFB is up; the daemon waits for it before the restart and opens the gate
sc_gate_late_oid() {    prefs_world; SIM_OFFER_GATE=1; SIM_OFFER_LATE=4; expect_nolog 'offer gate: absent'; expect_log 'first WindowServer survived'
                        expect_log 'head-0 offer gate open \(was closed; debug.phxfb0_offer=1'; expect_stage '^debug.phxfb0_offer=1 killed=no$'; expect_log 'SUCCESS'; go gate_late_oid; }
# no resync and a late oid on a rate boot whose aocboot was refused (the AOC stays at 60): the daemon opens the gate itself
sc_gate_noresync_rate(){ rate_world 144; cp "$FIXT" "$ST/wsprefs.plist"; SIM_WSMODEL=1; SIM_OFFER_GATE=1; SIM_OFFER_LATE=2; SIM_AOCBOOT_RC=1
                        expect_log 'aocboot: b15_boot.sh aocboot rc 1'; expect_log 'first WindowServer survived'; expect_log 'head-0 offer gate open \(was closed'
                        expect_stage '^debug.phxfb0_offer=1 killed=no$'; go gate_noresync_rate; }
# the v4 shutdown race reproduced without the gate: the at-rest prefs trick of v4 is undone by any session save
sc_v4_race_repro(){     prefs_world; touch "$FR/gpu/phxboot-wsprefs"; boot1; session_saves; expect_log 'head-0 offer gate: absent'; expect_log 'first WindowServer died before the restart'; go v4_race_repro; }
sc_v4_leftover() {      prefs_world; SIM_OFFER_GATE=1; v4_leftover; touch "$FR/gpu/phxboot-wsprefs"; expect_log 'restored 1 set\(s\) \(v4 leftover'; expect_log 'is no longer used'
                        expect_nolog 'neutralized'; expect_kill_prefs_original; expect_prefs_original; expect_nofile "$FR/gpu/phxboot-wsprefs.stash.d"; expect_log 'SUCCESS'; go v4_leftover; }
# audit fix (F11 review): wsp_restore and disp_ovr keep their files in a new private directory (mktemp -d), never at a
# fixed name in $WSPTMP (/tmp) where a user could plant a link for root to write through or a list for root to delete
sc_audit_tmp_wsp(){     prefs_world; SIM_OFFER_GATE=1; v4_leftover; touch "$FR/gpu/phxboot-wsprefs"; expect_log 'restored 1 set\(s\) \(v4 leftover'
                        expect_cmd 'grep -q . "$ST/defaults-files.log" && ! grep -Ev "^(export|import) $W/phxboot-wsprefs\.[A-Za-z0-9]{6}/cur\.plist\$" "$ST/defaults-files.log" | grep -q .'
                        expect_cmd '! ls -d "$W"/phxboot-wsprefs* 2>/dev/null | grep -q .'; expect_log 'SUCCESS'; go audit_tmp_wsp; }
sc_audit_tmp_dispovr(){ prefs_world; SIM_OFFER_GATE=1
                        dispovr_stub "set -- $W/phxboot-dispovr.*; if [ \$# = 1 ] && [ -d \"\$1\" ] && [ -n \"\$(find \"\$1\" -maxdepth 0 -perm 700)\" ] && [ -e \"\$1/log\" ]; then echo 'dispovr: in a private directory'; else echo \"dispovr: log at \$*\"; fi"
                        expect_log '^  dispovr: in a private directory'; expect_cmd '! ls -d "$W"/phxboot-dispovr* 2>/dev/null | grep -q .'; expect_log 'SUCCESS'; go audit_tmp_dispovr; }
sc_v4_leftover_import_fail(){ prefs_world; SIM_OFFER_GATE=1; v4_leftover; SIM_DEFAULTS_FAIL=import; expect_log 'restore \(v4 leftover, before the WindowServer restart\): import failed: values kept'
                        expect_file "$FR/gpu/phxboot-wsprefs.stash.d/2026439080"; expect_log 'SUCCESS'; go v4_leftover_import_fail; }
sc_v4_leftover_moved(){ prefs_world; SIM_OFFER_GATE=1; v4_leftover; SIM_WS_REWRITE=1; expect_log 'no live one-display set of display 2026439080 at id 1: left as is, values kept'
                        expect_file "$FR/gpu/phxboot-wsprefs.stash.d/2026439080"; expect_log 'SUCCESS'; go v4_leftover_moved; }
# 11-03 rotation rot15: disp_ovr runs
# ~/gpu/dispovr.sh once, after offer_open and before the one WindowServer restart, never blocking it. dispovr_real runs the
# real tool (tools/phxctl/dispovr.sh) against a fake ioreg (two displays) and a fake overrides dir holding a foreign
# override for one of them.
dispovr_stub(){ printf '#!/bin/sh\n%s\n' "$1" > "$FR/gpu/dispovr.sh"; chmod +x "$FR/gpu/dispovr.sh"; touch "$FR/gpu/phxboot-dispovr"; }
dispovr_real_world(){ prefs_world; SIM_OFFER_GATE=1; touch "$FR/gpu/phxboot-dispovr"; mkdir -p "$W/ovr/DisplayVendorID-472"
  printf '#!/bin/sh\nprintf %s\n' "'    \"DisplayVendorID\" = 1507\n    \"DisplayProductID\" = 9218\n    \"DisplayVendorID\" = 1138\n    \"DisplayProductID\" = 1869\n'" > "$W/fakeioreg"; chmod +x "$W/fakeioreg"
  printf '<?xml version="1.0" encoding="UTF-8"?>\n<plist version="1.0"><dict><key>DisplayProductID</key><integer>1869</integer><key>user</key><string>mine</string></dict></plist>\n' > "$W/ovr/DisplayVendorID-472/DisplayProductID-74d"
  md5 -q "$W/ovr/DisplayVendorID-472/DisplayProductID-74d" > "$W/foreign.md5"
  printf '#!/bin/sh\nPHX_OVR_DIR=%s PHX_OVR_IOREG=%s exec sh %s "$@"\n' "$W/ovr" "$W/fakeioreg" "$HERE/../../tools/phxctl/dispovr.sh" > "$FR/gpu/dispovr.sh"; chmod +x "$FR/gpu/dispovr.sh"; }
sc_dispovr_off() {      prefs_world; SIM_OFFER_GATE=1; dispovr_stub 'echo "dispovr: ran" > "$0.ran"'; rm "$FR/gpu/phxboot-dispovr"; expect_nolog 'dispovr:'; expect_nofile "$FR/gpu/dispovr.sh.ran"; expect_log 'SUCCESS'; go dispovr_off; }
sc_dispovr_on() {       prefs_world; SIM_OFFER_GATE=1; dispovr_stub 'echo "dispovr: 2 display(s), 2 written, 0 foreign override(s) left alone"'
                        expect_log '^  dispovr: 2 display\(s\), 2 written'; expect_order 'offer gate open' 'dispovr: 2 display'; expect_order 'dispovr: 2 display' 'restarting WindowServer once'
                        expect_log 'SUCCESS'; expect_log '^done'; expect_killall; go dispovr_on; }
sc_dispovr_missing() {  prefs_world; SIM_OFFER_GATE=1; touch "$FR/gpu/phxboot-dispovr"; expect_log 'dispovr: .*dispovr.sh missing \(flag set\)'; expect_log 'SUCCESS'; expect_killall; go dispovr_missing; }
sc_dispovr_fail() {     prefs_world; SIM_OFFER_GATE=1; dispovr_stub 'echo "dispovr: writing x FAILED"; exit 2'; expect_log '^  dispovr: writing x FAILED'
                        expect_log 'dispovr: .* exit 2: some overrides not written, the restart goes on'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go dispovr_fail; }
sc_dispovr_hang() {     prefs_world; SIM_OFFER_GATE=1; DISPOVR_WAIT=3; dispovr_stub 'echo "dispovr: stuck"; /bin/sleep 30'; expect_log 'still running after 3s: killed, the restart goes on'
                        expect_order 'killed, the restart goes on' 'restarting WindowServer once'; expect_log 'SUCCESS'; expect_killall; go dispovr_hang; }
sc_dispovr_real() {     dispovr_real_world; expect_log '^  dispovr: .*DisplayVendorID-5e3/DisplayProductID-2402 written'; expect_log '^  dispovr: .*DisplayVendorID-472/DisplayProductID-74d exists and is not ours: left alone'
                        expect_log '^  dispovr: 2 display\(s\), 1 written, 1 foreign'; expect_cmd '[ "$(md5 -q "$W/ovr/DisplayVendorID-472/DisplayProductID-74d")" = "$(cat "$W/foreign.md5")" ]'
                        expect_cmd '[ "$(plutil -extract default-resolution raw -o - "$W/ovr/DisplayVendorID-5e3/DisplayProductID-2402")" = AAAAAAAAAAAA/wAA ]'
                        expect_cmd 'plutil -lint "$W/ovr/DisplayVendorID-5e3/DisplayProductID-2402"'; expect_cmd '! ls "$W/ovr"/*/*.new.* 2>/dev/null | grep -q .'; expect_log 'SUCCESS'; go dispovr_real; }
sc_dispovr_real_twice(){ dispovr_real_world; boot1; expect_log '^  dispovr: .*DisplayProductID-2402 current'; expect_log '^  dispovr: 2 display\(s\), 0 written, 1 foreign'
                        expect_cmd '[ "$(md5 -q "$W/ovr/DisplayVendorID-472/DisplayProductID-74d")" = "$(cat "$W/foreign.md5")" ]'; go dispovr_real_twice; }
# 11-03 single-monitor boots, daily flags (m7, aoc rate 144, b15):
# (a) only the AOC: m7 light refused (survey requirement HPD0 sense = the Acer's HDMI HPD) -> one monitor; no aocboot; the
#     stored AOC-alone 144 set cannot reach the first WindowServer (gate closed); the daemon opens the gate; SUCCESS
# (b) only the Acer, lit by the GOP on pipe 0: head 0 builds no list from its EDID (single mode), the gate never closes;
#     m7 refused (survey/C3: OTG0 is not at a known AOC mode); SUCCESS
# 11-03 p0solo: the AOC alone now goes to 144 before the restart (b15_boot.sh aocboot1; resync opens the offer gate)
sc_one_aoc() {          rate_world 144; AUTOF=1; cp "$FIXT" "$ST/wsprefs.plist"; SIM_WSMODEL=1; SIM_OFFER_GATE=1; export M7_LIGHT_RC=1
                        expect_log 'm7: stub light'; expect_nolog 'm7: stub bind'; expect_log 'aocboot: .* boot rate 144 .*: the AOC \(alone\) to 144 before the WindowServer restart'
                        expect_log 'b15: stub aocboot1 killed=no'; expect_nolog 'stub aocboot killed'; expect_stage '^debug.phxfb_resync=1 killed=no'; expect_log 'head 0 resynced: id 2'
                        expect_log 'first WindowServer survived'; expect_log 'head-0 offer gate open \(verified; already opened before the restart: 1 opening'
                        expect_order 'stub aocboot1' 'restarting WindowServer once'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; expect_nvram 'set phxfb-squat=1'; go one_aoc; unset M7_LIGHT_RC; }
sc_one_aoc_m7off() {    rate_world 144; rm "$FR/gpu/phxboot-m7"; expect_nolog 'm7: stub'; expect_log "aocboot: one display: no $FR/gpu/phxboot-m7 "; expect_nolog 'stub aocboot1'; expect_writes 'debug.phxfb_resync' 0; expect_log 'SUCCESS'; go one_aoc_m7off; }
sc_one_aoc_no_solo() {  rate_world 144; SIM_NO_SOLO=1; export M7_LIGHT_RC=1; expect_log 'aocboot: one display: PhxBringup without debug.phxpipe0_solo'; expect_nolog 'stub aocboot1'
                        expect_writes 'debug.phxfb_resync' 0; expect_log 'SUCCESS'; go one_aoc_no_solo; unset M7_LIGHT_RC; }
sc_one_aoc_refused() {  rate_world 144; SIM_AOCBOOT1_RC=1; export M7_LIGHT_RC=1; expect_log 'aocboot: b15_boot.sh aocboot1 rc 1: the AOC stays at 60'; expect_writes 'debug.phxfb_resync' 0
                        expect_log 'SUCCESS'; go one_aoc_refused; unset M7_LIGHT_RC; }
sc_one_aoc_noflag() {   rate_world 144; rm "$FR/gpu/phxboot-b15"; export M7_LIGHT_RC=1; expect_log "aocboot: one display: no $FR/gpu/phxboot-b15: the AOC stays at 60"; expect_nolog 'stub aocboot1'; go one_aoc_noflag; unset M7_LIGHT_RC; }
sc_one_aoc_resync_bad(){ rate_world 144; SIM_RESYNC_ID=-3; export M7_LIGHT_RC=1; expect_log 'stub aocboot1'; expect_log "head 0 resync answered '-3', not id 2: the AOC back to 60"; expect_log 'stub aocback'; go one_aoc_resync_bad; unset M7_LIGHT_RC; }
sc_two_unaligned_no_solo(){ rate_world 144; export M7_LIGHT_RC=3; expect_log 'aocboot: head 1 not up this boot'; expect_nolog 'stub aocboot1'; go two_unaligned_no_solo; unset M7_LIGHT_RC; }
sc_one_acer() {         rate_world 144; AUTOF=1; expect_nvram "set phxfb-squat=1"; cp "$FIXT" "$ST/wsprefs.plist"; SIM_WSMODEL=1; SIM_OFFER_GATE=1; SIM_HEAD0_SINGLE=1; SIM_NMODES=0; export M7_LIGHT_RC=1
                        expect_log 'aocboot: head 0 has no 60/144 mode list \(debug.phxfb_nmodes 0\): the AOC stays at 60'; expect_nolog 'stub aocboot1'; expect_log 'first WindowServer survived'; expect_log 'head-0 offer gate open \(verified; already opened before the restart: 0 opening'
                        expect_log 'SUCCESS'; expect_killall; expect_no_reboot; expect_prefs_original; go one_acer; unset M7_LIGHT_RC; }
sc_silent_crash_loop(){ world; SIM_WS_SILENT=5; expect_log 'watch: WindowServer pid 23456 -> 23457'; expect_log 'WindowServer crashed/hung 3 times'; expect_nolog 'SUCCESS'; expect_killall; expect_poweroff; go silent_crash_loop; }
sc_silent_crash_once(){ world; SIM_WS_SILENT=1; expect_log 'watch: WindowServer pid 23456 -> 23457'; expect_log 'SUCCESS'; expect_no_reboot; go silent_crash_once; }
sc_late_silent() {      world; NOWATCH=0; WATCHMAX=4; SIM_WS_LATE_SILENT=2; expect_log 'WindowServer pid 23456 crashed \(kernel corpse'; expect_log 'WindowServer hung 2x on GPU: reverting to GOP'; expect_poweroff; go late_silent; }
sc_late_logout() {      world; NOWATCH=0; WATCHMAX=4; SIM_WS_LATE_LOGOUT=2; expect_log 'WindowServer pid 23456 -> 23457 with no kernel corpse'; expect_nolog 'reverting to GOP'; expect_no_reboot; go late_logout; }
# 11-03 S3: ~/gpu/phxboot-dpwatch (level 1 / 2) after `done`, and watch_hangs'
# event lines. dpw_stat <read #> <DP-B STUCK> <recovered> <ended off> <fix ok> <fail> <refused> [<event kind>]: the stat text the
# kext prints (PhxDpWatch.h format), served from that read of debug.phxdpwatch_stat on
dpw_stat(){ { echo "dpwatch v1 level=2 samples=$((100 * $1)) span_ms=1 events=1 out0=0x0 out0_quiet_ms=0 (reads only, nothing acked)"
  echo "DP-B: hpd=1 on=1 status=1 stuck=0 plugs=1 unplugs=1 rx_int=0 starts=1 status_up=0 STUCK=$2 recovered=$3 stuck_ended_off=$4 lat_ms last=0 max=0 | be_en=0x101 link=0x110 vid=0x00010201 fe=0x01000000 fifo=0x0000001d be_cntl=0x20000200 hpd_st=0xff0ff012"
  echo "DP-B fix (level 2): tried_this_plug=1 runs=$(($5 + $6)) ok=$5 fail=$6 refused=$7 busy_skips=0 last_wait_us=3000"
  echo "DP-A: hpd=0 on=0 status=0 stuck=0 plugs=0 unplugs=0 rx_int=0 starts=0 status_up=0 STUCK=0 recovered=0 stuck_ended_off=0 lat_ms last=0 max=0 | be_en=0x100 link=0x0 vid=0x00100000 fe=0x00000000 fifo=0x0000001c be_cntl=0x00000000 hpd_st=0x000ff000"
  echo "DP-E: hpd=0 on=0 status=0 stuck=0 plugs=0 unplugs=0 rx_int=0 starts=0 status_up=0 STUCK=0 recovered=0 stuck_ended_off=0 lat_ms last=0 max=0 | be_en=0x100 link=0x0 vid=0x00100000 fe=0x00000000 fifo=0x0000001c be_cntl=0x00000000 hpd_st=0x000ff000"
  [ -n "${8:-}" ] && echo "ev t=-1200ms DP-B ${8} dt_ms=500 vid=0x00000201 be_en=0x101 link=0x110 fe=0x01000000 fifo=0x2000001d be_cntl=0x20000200 out0=0xbea0 out0_quiet_ms=900"
  } >"$ST/dpwstat.$1"; }
# 11-04 head-0 hot-plug flag: ~/gpu/phxboot-hotplug0 (1 / 2, empty = 1) -> debug.phxhotplug0 once after `done`, after the
# Acer's debug.phxhotplug and before b15; no flag / not a desktop boot / -phxhotplugoff / bad flag / no oid = no write
sc_hp0_off() {          flags_world; expect_log 'SUCCESS'; expect_nolog 'hotplug0:'; expect_writes 'debug.phxhotplug0' 0; expect_no_reboot; go hp0_off; }
sc_hp0_on() {           flags_world; touch "$FR/gpu/phxboot-hotplug" "$FR/gpu/phxboot-hotplug0"; expect_writes '^-w debug.phxhotplug0=1$' 1; expect_writes 'debug.phxhotplug0' 1
                        expect_stage '^debug.phxhotplug0=1 killed=yes bound=yes$'; expect_log 'hotplug0: .*debug.phxhotplug0=1 rc 0, reads 1'
                        expect_order '^done ' 'hotplug0: '; expect_order 'hotplug: ' 'hotplug0: '; expect_order 'hotplug0: ' 'b15: started'; expect_no_reboot; go hp0_on; }
sc_hp0_l2() {           flags_world; echo 2 >"$FR/gpu/phxboot-hotplug0"; expect_writes '^-w debug.phxhotplug0=2$' 1; expect_writes 'debug.phxhotplug0' 1; expect_writes '^-w debug.phxhotplug=' 0
                        expect_log 'hotplug0: .*debug.phxhotplug0=2 rc 0, reads 2'; expect_order 'hotplug0: ' 'b15: started'; expect_no_reboot; go hp0_l2; }
sc_hp0_badflag() {      flags_world; echo 3 >"$FR/gpu/phxboot-hotplug0"; expect_log "hotplug0: $FR/gpu/phxboot-hotplug0 holds '3', not 1 or 2"; expect_writes 'debug.phxhotplug0' 0; expect_no_reboot; go hp0_badflag; }
sc_hp0_nooid() {        flags_world; echo 2 >"$FR/gpu/phxboot-hotplug0"; SIM_HP0_NOOID=1; expect_log 'hotplug0: PhxAccel without debug.phxhotplug0 \(hp1\+\): nothing armed'; expect_writes 'debug.phxhotplug0' 0; expect_log 'b15: started'; expect_no_reboot; go hp0_nooid; }
sc_hp0_bootarg() {      flags_world; touch "$FR/gpu/phxboot-hotplug"; echo 2 >"$FR/gpu/phxboot-hotplug0"; SIM_BOOTARGS="keepsyms=1 -phxhotplugoff"; expect_log 'hotplug0: boot-arg -phxhotplugoff'; expect_writes 'debug.phxhotplug0' 0; expect_writes 'debug.phxhotplug=' 0; expect_no_reboot; go hp0_bootarg; }
sc_hp0_nodesk() {       world; DESK=0; echo 2 >"$FR/gpu/phxboot-hotplug0"; expect_log 'hotplug0: not a desktop boot'; expect_writes 'debug.phxhotplug0' 0; expect_no_reboot; go hp0_nodesk; }
sc_hp0_fail() {         flags_world; echo 2 >"$FR/gpu/phxboot-hotplug0"; SIM_SYSCTL_FAIL=debug.phxhotplug0; expect_writes 'debug.phxhotplug0' 1
                        expect_log 'hotplug0: .*debug.phxhotplug0=2 rc 1, reads 0 \(sysctl: .*Operation not permitted\)'; expect_log 'b15: stub ran'; expect_rc 0; expect_no_reboot; go hp0_fail; }
sc_dpwatch_off() {      world; expect_log 'SUCCESS'; expect_nolog 'dpwatch:'; expect_writes 'debug.phxdpwatch' 0; expect_no_reboot; go dpwatch_off; }
sc_dpwatch_on() {       flags_world; echo 1 >"$FR/gpu/phxboot-dpwatch"; expect_writes '^-w debug.phxdpwatch=1$' 1; expect_writes 'debug.phxdpwatch' 1
                        expect_stage '^debug.phxdpwatch=1 killed=yes$'; expect_log 'dpwatch: .*debug.phxdpwatch=1 rc 0, reads 1'
                        expect_order '^SUCCESS' 'dpwatch: '; expect_order '^done ' 'dpwatch: '; expect_order 'dpwatch: ' 'b15: started'; expect_killall; expect_no_reboot; go dpwatch_on; }
sc_dpwatch_empty() {    flags_world; : >"$FR/gpu/phxboot-dpwatch"; expect_writes '^-w debug.phxdpwatch=1$' 1; expect_log 'dpwatch: .*debug.phxdpwatch=1 rc 0, reads 1'; expect_no_reboot; go dpwatch_empty; }
sc_dpwatch_l2() {       flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; expect_writes '^-w debug.phxdpwatch=2$' 1; expect_writes 'debug.phxdpwatch' 1; expect_log 'dpwatch: .*debug.phxdpwatch=2 rc 0, reads 2'; expect_no_reboot; go dpwatch_l2; }
sc_dpwatch_l2_old() {   flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; SIM_DPW_L2_EINVAL=1; expect_writes '^-w debug.phxdpwatch=2$' 1; expect_writes '^-w debug.phxdpwatch=1$' 1
                        expect_log 'dpwatch: level 2 refused \(sysctl: debug.phxdpwatch=2: Invalid argument\): a kext before b121\? level 1'; expect_log 'dpwatch: .*debug.phxdpwatch=1 rc 0, reads 1'; expect_log 'b15: started'; expect_no_reboot; go dpwatch_l2_old; }
sc_dpwatch_nooid() {    flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; SIM_DPW_NOOID=1; expect_log 'dpwatch: PhxBringup without debug.phxdpwatch \(kext b120\+\): nothing armed'; expect_writes 'debug.phxdpwatch' 0; expect_log 'b15: started'; expect_no_reboot; go dpwatch_nooid; }
sc_dpwatch_badflag() {  flags_world; echo 7 >"$FR/gpu/phxboot-dpwatch"; expect_log "dpwatch: $FR/gpu/phxboot-dpwatch holds '7', not 1 or 2"; expect_writes 'debug.phxdpwatch' 0; expect_no_reboot; go dpwatch_badflag; }
sc_dpwatch_bootarg() {  flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; SIM_BOOTARGS="keepsyms=1 -phxdpwatchoff"; expect_log 'dpwatch: boot-arg -phxdpwatchoff'; expect_writes 'debug.phxdpwatch' 0; expect_no_reboot; go dpwatch_bootarg; }
sc_dpwatch_nodesk() {   world; DESK=0; echo 1 >"$FR/gpu/phxboot-dpwatch"; expect_log 'dpwatch: not a desktop boot'; expect_writes 'debug.phxdpwatch' 0; expect_no_killall; expect_no_reboot; go dpwatch_nodesk; }
sc_dpwatch_events() {   flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; NOWATCH=0; WATCHMAX=4
                        dpw_stat 1 0 0 0 0 0 0; dpw_stat 2 1 0 0 0 0 0 STUCK; dpw_stat 3 1 1 0 1 0 0 FIX-OK; dpw_stat 4 1 1 0 1 0 0
                        expect_log 'dpwatch: .* DP-B STUCK 0 -> 1 \| ev t=-1200ms DP-B STUCK dt_ms=500 vid=0x00000201'; expect_log 'dpwatch: .* DP-B recovered 0 -> 1'
                        expect_log 'dpwatch: .* DP-B FIX-OK 0 -> 1 \| ev .* DP-B FIX-OK'; expect_nolog 'DP-B STUCK 1 -> '; expect_nolog 'DP-[AE] '; expect_nolog 'FIX-FAIL [0-9]'
                        expect_order 'DP-B STUCK 0 -> 1' 'DP-B FIX-OK 0 -> 1'; expect_no_reboot; go dpwatch_events; }
sc_dpwatch_fail_ev() {  flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; NOWATCH=0; WATCHMAX=3
                        dpw_stat 1 1 0 0 0 1 0 FIX-FAIL; expect_log 'dpwatch: .* DP-B STUCK 0 -> 1'; expect_log 'dpwatch: .* DP-B FIX-FAIL 0 -> 1 \| ev .* DP-B FIX-FAIL'
                        expect_nolog 'recovered 0 -> '; expect_no_reboot; go dpwatch_fail_ev; }
sc_dpwatch_quiet() {    flags_world; echo 1 >"$FR/gpu/phxboot-dpwatch"; NOWATCH=0; WATCHMAX=4; dpw_stat 1 0 0 0 0 0 0
                        expect_log 'dpwatch: .*debug.phxdpwatch=1 rc 0'; expect_nolog 'dpwatch: [0-9-]+ [0-9:]+ DP-'; expect_no_reboot; go dpwatch_quiet; }
sc_dpwatch_unarmed_ev(){ flags_world; echo 2 >"$FR/gpu/phxboot-dpwatch"; SIM_DPW_NOOID=1; NOWATCH=0; WATCHMAX=3; dpw_stat 1 1 0 0 0 0 0 STUCK
                        expect_log 'nothing armed'; expect_nolog 'dpwatch: [0-9-]+ [0-9:]+ DP-'; expect_no_reboot; go dpwatch_unarmed_ev; }
# 11-04 login-window guard: SHOWFULLNAME true at the daemon start, at a shutdown TERM and at
# every revert to GOP; back to the user's value (absent = deleted, the user's own true / false kept) right before the Metal
# WindowServer restart; ~/gpu/phxboot-b21guard = 0: the key is never touched. The fake domain is $FR/Library/Preferences/
# com.apple.loginwindow.plist (no SHOWFULLNAME by default), the defaults calls on it are in $ST/lw.log
sfn(){ /usr/libexec/PlistBuddy -c 'Print :SHOWFULLNAME' "$FR/Library/Preferences/com.apple.loginwindow.plist" 2>/dev/null || echo absent; }
sfn_set(){ /usr/libexec/PlistBuddy -c "Add :SHOWFULLNAME bool $1" "$FR/Library/Preferences/com.apple.loginwindow.plist" >/dev/null; }   # the user's own value
expect_sfn(){ expect_cmd "[ \"\$(sfn)\" = $1 ]"; }                      # the key at the end: true / false / absent
expect_b21orig(){ expect_cmd "[ \"\$(cat \"\$FR/gpu/phxboot-b21guard.orig\" 2>/dev/null || echo none)\" = $1 ]"; }   # the recorded user value (none = no state file)
expect_lw(){ expect_cmd "grep -Eq -- '$1' \"\$ST/lw.log\""; }           # a defaults call on the domain (verb key -bool value killed= termed=)
expect_nolw(){ expect_cmd "! grep -Eq -- '$1' \"\$ST/lw.log\""; }
sc_b21_start() {        world; touch "$FR/gpu/phxboot-off"; expect_log "b21guard: .* ON \(daemon start\): SHOWFULLNAME was .absent., set true \(defaults rc 0\); the user.s value .absent. recorded now"
                        expect_order 'b21guard: .* ON \(daemon start\)' 'kill switch present'; expect_lw '^write SHOWFULLNAME -bool true killed=no termed=no'; expect_sfn true; expect_b21orig absent; expect_no_killall; expect_no_reboot; go b21_start; }
sc_b21_happy() {        world; expect_log 'ON \(daemon start\)'; expect_log "b21guard: .* OFF before the Metal WindowServer restart: SHOWFULLNAME back to the user.s .absent. \(rc 0, reads .absent.\)"
                        expect_order 'Metal device ready' 'b21guard: .* OFF before'; expect_order 'AGDC up after' 'b21guard: .* OFF before'; expect_order 'b21guard: .* OFF before' 'restarting WindowServer once'
                        expect_lw '^delete SHOWFULLNAME +killed=no'; expect_nolw 'killed=yes'; expect_nolog 'No such file'; expect_sfn absent; expect_b21orig none; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go b21_happy; }
sc_b21_user_true() {    world; sfn_set true; expect_log "the user.s value .1. recorded now"; expect_log "OFF before the Metal WindowServer restart: SHOWFULLNAME back to the user.s .1. \(rc 0, reads .1.\)"
                        expect_nolw '^delete'; expect_nolw 'false'; expect_sfn true; expect_b21orig none; expect_killall; go b21_user_true; }
sc_b21_user_false() {   world; sfn_set false; expect_log "SHOWFULLNAME was .0., set true"; expect_log "OFF before the Metal WindowServer restart: SHOWFULLNAME back to the user.s .0. \(rc 0, reads .0.\)"
                        expect_lw '^write SHOWFULLNAME -bool false killed=no'; expect_nolw '^delete'; expect_sfn false; expect_b21orig none; expect_killall; go b21_user_false; }
sc_b21_gop() {          world; DESK=0; expect_log 'no desktop arm: GOP'; expect_log 'ON \(daemon start\)'; expect_nolog 'b21guard: .* OFF'; expect_nolw '^delete'; expect_sfn true; expect_b21orig absent; expect_no_killall; go b21_gop; }
sc_b21_metal_fail() {   world; SIM_METAL=0; expect_log 'FAIL \(Metal device never came up\)'; expect_log 'ON \(FAIL: the next boot is GOP\)'; expect_nolog 'b21guard: .* OFF'; expect_nolw '^delete'
                        expect_sfn true; expect_b21orig absent; expect_no_killall; expect_poweroff; go b21_metal_fail; }
sc_b21_crash_loop() {   world; SIM_CRASH_PER_STEP=1; expect_order 'b21guard: .* OFF before' 'restarting WindowServer once'; expect_order 'restarting WindowServer once' 'ON \(FAIL: the next boot is GOP\)'
                        expect_lw '^write SHOWFULLNAME -bool true killed=yes'; expect_log "ON \(FAIL: the next boot is GOP\): SHOWFULLNAME was .absent., set true .*recorded now"; expect_sfn true; expect_b21orig absent; expect_poweroff; go b21_crash_loop; }
sc_b21_late_revert() {  world; NOWATCH=0; WATCHMAX=4; SIM_WS_LATE_SILENT=2; expect_log 'WindowServer hung 2x on GPU: reverting to GOP'; expect_order 'reverting to GOP' 'ON \(revert to GOP after the hangs\)'
                        expect_sfn true; expect_b21orig absent; expect_poweroff; go b21_late_revert; }
sc_b21_shutdown() {     world; NOWATCH=0; WATCHMAX=4; SIM_SHUTDOWN_W15=1; expect_rc 143; expect_log 'SUCCESS'
                        expect_log "ON \(shutdown \(TERM\)\): SHOWFULLNAME was .absent., set true \(defaults rc 0\); the user.s value .absent. recorded now"
                        expect_lw '^write SHOWFULLNAME -bool true killed=yes termed=yes'; expect_sfn true; expect_b21orig absent; expect_no_reboot; go b21_shutdown; }
sc_b21_term_nocfp_false(){ world; sfn_set false; NOWATCH=0; WATCHMAX=4; SIM_SHUTDOWN_W15=1; SIM_LW_BROKEN_AT_TERM=1; expect_rc 143
                        expect_log "ON \(shutdown \(TERM\)\): SHOWFULLNAME was .absent., set true \(defaults rc 0, file was false: written directly, now true\); the user.s value .0. recorded now"
                        expect_sfn true; expect_b21orig 0; go b21_term_nocfp_false; }
sc_b21_term_nocfp_true(){ world; sfn_set true; NOWATCH=0; WATCHMAX=4; SIM_SHUTDOWN_W15=1; SIM_LW_BROKEN_AT_TERM=1; expect_rc 143
                        expect_log "ON \(shutdown \(TERM\)\): SHOWFULLNAME was .absent., set true \(defaults rc 0\); the user.s value .1. recorded now"; expect_sfn true; expect_b21orig 1; go b21_term_nocfp_true; }
sc_b21_attempt_term() { world; SIM_TERM_IN_WATCH=1; expect_log 'clean shutdown \(TERM\)'; expect_order 'b21guard: .* OFF before' 'ON \(shutdown \(TERM\) during the desktop attempt\)'
                        expect_lw '^write SHOWFULLNAME -bool true killed=yes termed=yes'; expect_sfn true; expect_b21orig absent; expect_no_reboot; X_NOMARK=1; go b21_attempt_term; SIM_TERM_IN_WATCH=0; }
sc_b21_flag_off() {     world; echo 0 >"$FR/gpu/phxboot-b21guard"; NOWATCH=0; WATCHMAX=4; SIM_SHUTDOWN_W15=1; expect_rc 143; expect_log "b21guard: off \\($FR/gpu/phxboot-b21guard = 0\\): SHOWFULLNAME not managed\$"
                        expect_nolog 'b21guard: .* (ON|OFF)'; expect_cmd '[ ! -s "$ST/lw.log" ]'; expect_sfn absent; expect_b21orig none; expect_log 'SUCCESS'; expect_killall; go b21_flag_off; }
sc_b21_flag_off_left(){ world; DESK=0; boot1; echo 0 >"$FR/gpu/phxboot-b21guard"; DESK=1; expect_log "b21guard: off .*a guard ON left by an earlier boot stays: the user.s value .absent. is in"
                        expect_cmd '[ ! -s "$ST/lw.log" ]'; expect_sfn true; expect_b21orig absent; go b21_flag_off_left; }
sc_b21_two_boots() {    world; NOWATCH=0; WATCHMAX=4; SIM_SHUTDOWN_W15=1; boot1; NOWATCH=1; SIM_SHUTDOWN_W15=0
                        expect_cmd 'grep -q "b21guard: .* ON (shutdown (TERM)): SHOWFULLNAME was .absent., set true" "$W/boot1.log"'
                        expect_log "ON \(daemon start\): SHOWFULLNAME was .1., set true \(defaults rc 0\); the user.s value .absent. recorded earlier"
                        expect_log "OFF before the Metal WindowServer restart: SHOWFULLNAME back to the user.s .absent."; expect_sfn absent; expect_b21orig none; expect_killall; go b21_two_boots; }
sc_b21_off_fails() {    world; sfn_set true; echo absent >"$FR/gpu/phxboot-b21guard.orig"; SIM_LW_FAIL=delete
                        expect_log "OFF FAILED: SHOWFULLNAME reads .1., not the user.s .absent. \(rc 1\)"; expect_sfn true; expect_b21orig absent; expect_log 'SUCCESS'; expect_killall; go b21_off_fails; }
# ---- audit (2026-12, boot/user-space audit): reproductions of audit findings A1 (bring-up reboot loop), A2 (symlinks pass
# the unsafe-install check), A3 (the login-window guard reads/writes the tools dir before that check)
up_fail_stub(){ cat >"$FR/gpu/phxctl/navi31_up.sh" <<'EOF'
#!/bin/bash
echo "== timer: the PC switches itself off in 3 minutes unless navi31_up.sh cancels that =="; shutdown -h +3
echo "FAILED: the sOS did not start"; echo "navi31 NOT up: the sOS did not start. The PC switches itself off within 3 minutes."; exit 1
EOF
chmod +x "$FR/gpu/phxctl/navi31_up.sh"; }
sc_audit_upfail_loop(){ world; DESK=0; up_fail_stub; boot1; expect_log 'kill switch present'; expect_nolog '== bring-up \+ claim =='
                        expect_no_reboot; expect_file "$FR/gpu/phxboot-off"; go audit_upfail_loop; }
sc_audit_upfail_squat(){ world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_CLAIM=0; SIM_NMXACCEL=0; up_fail_stub; boot1; SIM_SQUAT=0
                        expect_log 'previous bring-up did not finish|kill switch present'; expect_nolog '== bring-up \+ claim =='; expect_no_reboot; go audit_upfail_squat; }
sc_audit_unsafe_symlink(){ world; ALLOWINS=0; mkdir -p "$W/userdir"; chmod 0777 "$W/userdir"
                        mv "$FR/gpu/phxctl/navi31_up.sh" "$W/userdir/navi31_up.sh"; chmod 0777 "$W/userdir/navi31_up.sh"
                        ln -s "$W/userdir/navi31_up.sh" "$FR/gpu/phxctl/navi31_up.sh"
                        expect_log 'refusing: '; expect_nolog '== bring-up \+ claim =='; expect_no_killall; go audit_unsafe_symlink; }
sc_audit_unsafe_symlink_mb(){ world; ALLOWINS=0; mkdir -p "$W/userdir"; chmod 0777 "$W/userdir"
                        mv "$FR/usr/local/sbin/mesboot" "$W/userdir/mesboot"; chmod 0777 "$W/userdir/mesboot"; ln -s "$W/userdir/mesboot" "$FR/usr/local/sbin/mesboot"
                        expect_log 'refusing: '; expect_nolog '== bring-up \+ claim =='; go audit_unsafe_symlink_mb; }
sc_audit_unsafe_b21_leak(){ world; ALLOWINS=0; chmod o+w "$FR/gpu"; echo "TOPSECRET-0123" >"$W/secret"; chmod 600 "$W/secret"
                        ln -s "$W/secret" "$FR/gpu/phxboot-b21guard.orig"; expect_log 'refusing: '; expect_nolog 'TOPSECRET'; go audit_unsafe_b21_leak; }
sc_audit_unsafe_b21_create(){ world; ALLOWINS=0; chmod o+w "$FR/gpu"; ln -s "$W/created-by-root" "$FR/gpu/phxboot-b21guard.orig"
                        expect_log 'refusing: '; expect_nofile "$W/created-by-root"; go audit_unsafe_b21_create; }
# found in F11's review: a path that does not exist is judged by the directory it would be created in, with no sticky
# exception (a user can create a new name in a sticky directory); its directories above, as usual; an absent path in a
# safe place is fine
au_refused(){ expect_log "refusing: .*$1 \\($2\\) can be changed by a non-root user"; expect_nolog '== bring-up \+ claim =='
              expect_nolog 'SUCCESS'; expect_no_killall; }   # au_refused <path regex> <reason regex>
sc_audit_unsafe_mb_absent(){ world; ALLOWINS=0; rm -f "$FR/usr/local/sbin/mesboot"; chmod 1777 "$FR/usr/local/sbin"
                        au_refused '/usr/local/sbin' 'the absent mesboot could be created there'; go audit_unsafe_mb_absent; }
sc_audit_unsafe_mb_absent_above(){ world; ALLOWINS=0; rm -f "$FR/usr/local/sbin/mesboot"; chmod o+w "$FR/usr/local"
                        expect_log 'refusing: .*/usr/local can be changed by a non-root user'; expect_nolog '== bring-up \+ claim =='
                        expect_no_killall; go audit_unsafe_mb_absent_above; }
sc_audit_unsafe_phxctl_absent(){ world; ALLOWINS=0; mkdir -p "$W/psbin"; chmod 1777 "$W/psbin"; PCP=$W/psbin/none/more/phxctl   # 2 levels missing
                        au_refused '/psbin' 'the absent phxctl could be created there'; go audit_unsafe_phxctl_absent; }
sc_audit_unsafe_accel_absent_ok(){ world; ALLOWINS=0; rm -rf "$FR/Library/Extensions/VermilionAccel.kext"
                        expect_nolog 'refusing:'; expect_log 'SUCCESS'; expect_killall; go audit_unsafe_accel_absent_ok; }
# the kext the daemon loads into the kernel
sc_audit_unsafe_accel(){ world; ALLOWINS=0; chmod g+w "$ACCP/Contents/MacOS/VermilionAccel"
                        expect_log 'refusing: .*VermilionAccel.kext/Contents/MacOS/VermilionAccel can be changed'
                        expect_nolog '== bring-up \+ claim =='; expect_no_killall; go audit_unsafe_accel; }
# a symbolic link on the way to a path, as the LaunchDaemon names it: root-owned, in a directory only root can change
sc_audit_unsafe_link_dir(){ world; ALLOWINS=0; mkdir -p "$W/userdir"; chmod 0777 "$W/userdir"; ln -s "$FR/usr/local/sbin" "$W/userdir/sbin"
                        MBP=$W/userdir/sbin/mesboot
                        au_refused '/userdir' 'above the symbolic link .*/userdir/sbin on the way to mesboot'; go audit_unsafe_link_dir; }
sc_audit_unsafe_link_owner(){ world; ALLOWINS=0; ln -s "$FR/usr/local/sbin" "$FR/sbinlink"; chown -h nobody "$FR/sbinlink"
                        MBP=$FR/sbinlink/mesboot
                        au_refused '/sbinlink' 'a symbolic link on the way to mesboot, not owned by root'; go audit_unsafe_link_owner; }
sc_audit_unsafe_link_ok(){ world; ALLOWINS=0; ln -s "$FR/usr/local/sbin" "$FR/sbinlink"; MBP=$FR/sbinlink/mesboot
                        expect_nolog 'refusing:'; expect_log 'SUCCESS'; expect_killall; go audit_unsafe_link_ok; }
# the bring-up hangs (the daemon dies with it: its timer or a hard reset ends the boot): the next boot must not retry
up_hang_stub(){ cat >"$FR/gpu/phxctl/navi31_up.sh" <<'EOF'
#!/bin/bash
echo "== timer: the PC switches itself off in 3 minutes unless navi31_up.sh cancels that =="; shutdown -h +3
# the daemon dies mid-bring-up (a hang ended by the timer or a reset): SIGKILL the topmost ancestor running the daemon
a=$(ps -o args= -p $PPID); t=$PPID; p=$(ps -o ppid= -p $PPID | tr -d ' ')
while [ -n "$p" ] && [ "$(ps -o args= -p "$p")" = "$a" ]; do t=$p; p=$(ps -o ppid= -p "$p" | tr -d ' '); done
kill -KILL "$t"; exit 1
EOF
chmod +x "$FR/gpu/phxctl/navi31_up.sh"; }
sc_audit_upfail_hang(){ world; DESK=0; up_hang_stub; boot1; expect_log 'previous bring-up did not finish'; expect_nolog '== bring-up \+ claim =='
                        expect_no_reboot; expect_file "$FR/gpu/phxboot-off"; go audit_upfail_hang; }
# a failed bring-up is not claimed: no Metal for every app on a GPU whose queues failed their tests; a desktop boot reverts
sc_audit_upfail_noclaim(){ world; DESK=0; up_fail_stub; expect_log 'bring-up FAILED'; expect_nolog 'NMXAccel up'; expect_nolog 'claim: '
                        expect_cmd '! grep -qx "[*]" "$FR/Library/GPUBundles/nvmtl-allow.txt"'; expect_file "$FR/gpu/phxboot-off"; go audit_upfail_noclaim; }
sc_audit_upfail_desk(){ world; up_fail_stub; expect_log 'FAIL \(bring-up failed\)'; expect_nolog 'NMXAccel up'; expect_no_killall; expect_poweroff; go audit_upfail_desk; }
# the box hangs in the memory-clock step right after a good bring-up (hard reset): the next boot must not run it again
sc_audit_uclk_hang(){ world; DESK=0; touch "$FR/gpu/phxboot-uclk"
                        cat >"$FR/gpu/uclk.sh" <<'EOF'
#!/bin/sh
a=$(ps -o args= -p $PPID); t=$PPID; p=$(ps -o ppid= -p $PPID | tr -d ' ')
while [ -n "$p" ] && [ "$(ps -o args= -p "$p")" = "$a" ]; do t=$p; p=$(ps -o ppid= -p "$p" | tr -d ' '); done
kill -KILL "$t"; exit 1
EOF
                        boot1; expect_log 'previous bring-up did not finish'; expect_nolog '== bring-up \+ claim =='; expect_file "$FR/gpu/phxboot-off"; go audit_uclk_hang; }
# the bring-up hangs and its timer (`shutdown -h +3`) ends: launchd TERMs the daemon (a clean shutdown); that must
# count as an unfinished bring-up too (a TERM handler that cleared the mark would bring the reboot loop back)
sc_audit_upfail_term(){ world; DESK=0; up_hang_stub; sed -i 's/kill -KILL "\$t"/kill -TERM "$t"/' "$FR/gpu/phxctl/navi31_up.sh"; boot1
                        expect_log 'previous bring-up did not finish'; expect_nolog '== bring-up \+ claim =='; expect_file "$FR/gpu/phxboot-off"; go audit_upfail_term; }
# 2026-12 card safety: a start-up that refuses is not a failure (nothing was written to the card); once a boot started the
# card, the box goes off and never restarts; the temperature guard stays on
WARM='warm card (its secure OS already runs, C2PMSG_81=0x08166787); shut the PC down (off, not a restart) and start it again'
sc_refused_warm(){      world; DESK=0; AUTOF=1; SIM_REFUSE=$WARM; expect_log 'bring-up refused: no claim this boot, no kill switch'; expect_log 're-armed for the next boot \(for the start after a full power-off'
                        expect_nvram 'set phxfb-squat=1'; expect_nolog 'claim: '; expect_nolog 'NMXAccel up'; expect_nofile "$FR/gpu/phxboot-off"
                        expect_cmd '[ ! -e "$FR/var/db/phxboot.bringup" ]'; expect_no_killall; expect_no_reboot; go refused_warm; }
sc_refused_then_cold(){ world; SIM_REFUSE=$WARM; boot1; SIM_REFUSE=""; expect_cmd 'grep -q "bring-up refused" "$W/boot1.log"'; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go refused_then_cold; }
sc_refused_desk(){      world; AUTOF=1; SIM_REFUSE='the temperature guard switched this PC off: 2026-12-24 12:00:00, the card is at or above 105 C'
                        expect_log 'bring-up refused'; expect_nvram '-d phxfb-boot'; expect_nonvram 'set phxfb-squat'; expect_nofile "$FR/gpu/phxboot-failed"
                        expect_file "$FR/gpu/phxboot-desktop"; expect_no_killall; expect_no_reboot; go refused_desk; }
sc_refused_warm_failed(){ world; DESK=0; AUTOF=1; touch "$FR/gpu/phxboot-failed"; SIM_REFUSE=$WARM; expect_log 'bring-up refused'; expect_nonvram 'set phxfb-squat'; expect_no_reboot; go refused_warm_failed; }
sc_refused_squat(){     world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_REFUSE=$WARM; expect_log 'squat boot: rebooting onto IONDRV'; expect_nvram '-d phxfb-squat'; expect_nonvram 'set phxfb-squat'
                        expect_nofile "$FR/gpu/phxboot-off"; expect_no_killall; expect_reboot; go refused_squat; }
sc_safe_mode(){         world; SIM_SAFE=1; expect_log 'safe mode: the card is not started'; expect_nolog '== bring-up \+ claim =='; expect_no_killall; expect_no_reboot; go safe_mode; }
sc_safe_mode_squat(){   world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_SAFE=1; expect_log 'squat boot in safe mode: rebooting onto IONDRV'; expect_nvram '-d phxfb-squat'; expect_nolog '== bring-up \+ claim =='
                        expect_no_killall; expect_reboot; go safe_mode_squat; }
# a squat boot restarts onto the firmware display; when phxfb-squat cannot be deleted that would never end
sc_nvram_stuck(){       world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_NVRAM_STUCK=1; touch "$FR/gpu/phxboot-off"; expect_log 'switches off instead of restarting: phxfb-squat cannot be cleared'; expect_poweroff; go nvram_stuck; }
sc_accel_missing(){     world; DESK=0; SIM_NO_ACCEL=1; expect_log 'VermilionAccel is not loaded: nothing could use the card, so it is not started'; expect_nolog '== bring-up \+ claim =='
                        expect_no_killall; expect_no_reboot; go accel_missing; }
sc_accel_missing_squat(){ world; DESK=0; SIM_SQUAT=1; AUTOF=1; SIM_NO_ACCEL=1; expect_log 'FAIL \(VermilionAccel not loaded\)'; expect_nolog '== bring-up \+ claim =='; expect_no_killall; expect_reboot; go accel_missing_squat; }
# a desktop boot without a part of the Metal driver: the card is not started, the firmware display stays, no failed login
no_metal(){ # no_metal <name> <what the log names> <file under /Library/GPUBundles> ...
  local n=$1 what=$2 f; shift 2; world; AUTOF=1; for f in "$@"; do rm -f "$FR/Library/GPUBundles/$f"; done
  expect_log "no accelerated desktop: $what \(.*\) is missing, so the card is not started"; expect_nolog '== bring-up \+ claim =='; expect_no_killall; expect_no_reboot
  expect_file "$FR/gpu/phxboot-failed"; expect_nofile "$FR/gpu/phxboot-desktop"; expect_nonvram 'phxfb-(boot|squat)=1'; expect_cmd '[ ! -e "$FR/gpu/phxboot-off" ]'; go "$n"; }
MACOS=NVMTLDriver.bundle/Contents/MacOS
# macOS' library check (libs_refused): SIM_AMFI = the boot-arg, SIM_TRUST = what an exception for our files says about itself
lib_world(){ world; export SIM_AMFI="$1"; }
lib_no(){ expect_log 'no accelerated desktop: macOS. library check is on'; expect_nolog '== bring-up'; expect_no_killall; go "$1"; unset SIM_AMFI SIM_TRUST; }
lib_yes(){ expect_nolog 'library check'; expect_log 'SUCCESS'; expect_no_reboot; go "$1"; unset SIM_AMFI SIM_TRUST; }
sc_lib_on(){            lib_world ''; expect_no_reboot; expect_cmd '[ -e "$FR/gpu/phxboot-failed" ] && [ ! -e "$FR/gpu/phxboot-desktop" ]'; lib_no lib_on; }
sc_lib_on_squat(){      lib_world ''; DESK=0; SIM_SQUAT=1; AUTOF=1; expect_log 'FAIL \(macOS would refuse the Metal plugin\)'; lib_no lib_on_squat; }
sc_lib_other_bits(){    lib_world 'amfi=0x3'; expect_no_reboot; lib_no lib_other_bits; }
sc_lib_nonsense(){      lib_world 'amfi=0x80;id xamfi=0x80 amfi='; expect_no_reboot; lib_no lib_nonsense; }
sc_lib_more_bits(){     lib_world 'amfi=0xff'; lib_yes lib_more_bits; }
sc_lib_decimal(){       lib_world 'amfi=128'; lib_yes lib_decimal; }
sc_lib_old_name(){      lib_world 'amfi_get_out_of_my_way=1'; lib_yes lib_old_name; }
sc_lib_exception(){     lib_world ''; export SIM_TRUST='state=installed files=5'; lib_yes lib_exception; }
sc_lib_exception_off(){ lib_world ''; export SIM_TRUST='state=refused layout'; expect_no_reboot; lib_no lib_exception_off; }
sc_lib_override(){      lib_world ''; touch "$FR/gpu/phxboot-anylib"; lib_yes lib_override; }
sc_lib_apps_only(){     lib_world ''; DESK=0; expect_nolog 'library check'; expect_log '== bring-up \+ claim =='; expect_no_reboot; go lib_apps_only; unset SIM_AMFI; }
sc_no_plugin(){         no_metal no_plugin 'the Metal plugin' $MACOS/NVMTLDriver; }
sc_no_translator(){     no_metal no_translator 'the shader translator' $MACOS/libnvmtl_translate.dylib; }
sc_no_vulkan(){         no_metal no_vulkan 'the Vulkan driver' nvmtl/libvulkan_radeon.dylib; }
sc_no_reader(){         no_metal no_reader 'the shader reader' $MACOS/air-runtime/libLLVM.dylib; }
sc_no_reader_zstd(){    no_metal no_reader_zstd 'the shader reader' $MACOS/air-runtime/libzstd.1.dylib; }
sc_no_reader_squat(){   world; DESK=0; SIM_SQUAT=1; AUTOF=1; rm "$FR/Library/GPUBundles/$MACOS/air-runtime/libLLVM.dylib"
                        expect_log 'FAIL \(a part of the Metal driver is missing\)'; expect_nolog '== bring-up \+ claim =='; expect_no_killall; expect_reboot
                        expect_nvram '-d phxfb-squat'; expect_nonvram 'set phxfb-squat'; go no_reader_squat; }
# the second place the plugin looks at is enough, each time
sc_metal_elsewhere(){   world; local B=$FR/Library/GPUBundles; mv "$B/$MACOS/libnvmtl_translate.dylib" "$B/nvmtl/"; mv "$B/nvmtl/libvulkan_radeon.dylib" "$B/nvmtl/libvulkan.dylib"
                        mv "$B/$MACOS/air-runtime/libLLVM.dylib" "$B/nvmtl/air-opt"; chmod +x "$B/nvmtl/air-opt"; expect_log 'SUCCESS'; expect_nolog 'is missing'; go metal_elsewhere; }
sc_no_reader_no_desk(){ world; DESK=0; rm "$FR/Library/GPUBundles/$MACOS/air-runtime/libLLVM.dylib"; expect_log '== bring-up \+ claim =='; expect_nolog 'no accelerated desktop'; expect_no_reboot; go no_reader_no_desk; }
# the whole shader chain once before the restart: a card that computes wrong or hangs gets no desktop, a compiler problem is only named
bad_card(){ # bad_card <name> <SIM_SHADER> <what m2_fail names>
  world; SIM_SHADER=$2; SHADERWAIT=2; expect_log "FAIL \\(the card does not compute right \\(metaltest: $3\\)\\)"; expect_nolog 'armed at'; expect_no_killall; expect_poweroff
  expect_file "$FR/gpu/phxboot-failed"; go "$1"; }
sc_shader_ok(){         world; expect_log 'shader check: 4096/4096 correct'; expect_order 'Metal device ready' 'shader check: '; expect_order 'shader check: ' 'armed at'; expect_log 'SUCCESS'; go shader_ok; }
sc_shader_gpu_error(){  bad_card shader_gpu_error 4 4; }
sc_shader_wrong(){      bad_card shader_wrong 5 5; }
sc_shader_hang(){       bad_card shader_hang hang_gpu hung; }
no_compile(){ # no_compile <name> <SIM_SHADER> <what the log names> <the line it quotes>
  world; SIM_SHADER=$2; SHADERWAIT=2; expect_log "shader check: NOT PASSED \\(metaltest: $3\\): metaltest: $4"; expect_log 'SUCCESS'; expect_killall; expect_no_reboot; go "$1"; }
sc_shader_no_compile(){ no_compile shader_no_compile 2 2 'LIBRARY COMPILE FAILED: mock'; }
sc_shader_no_pipeline(){ no_compile shader_no_pipeline 3 3 'PIPELINE FAILED: mock'; }
sc_shader_compiler_hang(){ no_compile shader_compiler_hang hang_compile none 'Metal devices: 1'; }
sc_guard_left_alone(){  world; NOWATCH=0; WATCHMAX=2; expect_log 'SUCCESS'; expect_nolog 'guard is gone'; expect_cmd '[ ! -e "$ST/guard.log" ]'; expect_no_reboot; go guard_left_alone; }
sc_guard_gone(){        world; NOWATCH=0; WATCHMAX=2; SIM_GUARD_DIES=1; expect_log 'the temperature guard is gone: starting it again'; expect_cmd '[ "$(cat "$ST/guard.log")" = "guard start light=no" ]'; go guard_gone; }
# the second monitor and the guard: it is off only while pipe 1 is lit, and back on whatever comes of it
guard_m7(){ # guard_m7 <name> <what guard.log holds, one word per line of it>
  world; m7_stub; touch "$FR/gpu/phxboot-m7"; expect_cmd '[ "$(sed "s/^guard //; s/ light=no//; s/ light=yes/-after/" "$ST/guard.log" | tr "\n" " ")" = "'"$2"' " ]'; G7=$1; }
sc_guard_m7(){          guard_m7 guard_m7 "stop start-after"; expect_log 'SUCCESS'; expect_order 'guard: start' 'm7: stub bind'; go $G7; }
sc_guard_m7_unlit(){    guard_m7 guard_m7_unlit "stop start-after"; export M7_LIGHT_RC=1; expect_log 'SUCCESS'; expect_nolog 'm7: stub undo'; go $G7; unset M7_LIGHT_RC; }
sc_guard_m7_phase(){    guard_m7 guard_m7_phase "stop start-after"; export M7_LIGHT_RC=3; NOWATCH=0; WATCHMAX=2; SIM_GUARD_DIES=1; expect_order 'm7: stub undo' 'guard: start'
                        expect_nolog 'guard is gone'; expect_log 'SUCCESS'; go $G7; unset M7_LIGHT_RC; }
sc_guard_m7_late(){     guard_m7 guard_m7_late "stop start-after"; export M7_LIGHT_RC=4; expect_order 'm7: stub bind' 'guard: start'; expect_order 'guard: start' 'restarting WindowServer once'; expect_log 'SUCCESS'; go $G7; unset M7_LIGHT_RC; }
sc_guard_m7_late_nobind(){ guard_m7 guard_m7_late_nobind "stop start-after"; export M7_LIGHT_RC=4 M7_BIND_RC=1; expect_order 'm7: bind failed' 'guard: start'; expect_log 'SUCCESS'; go $G7; unset M7_LIGHT_RC M7_BIND_RC; }
sc_guard_m7_late_fail(){ guard_m7 guard_m7_late_fail "stop start-after"; export M7_LIGHT_RC=4; SIM_AGDC=-6; expect_log 'AGDC failed to arm'; expect_poweroff; go $G7; unset M7_LIGHT_RC; }
# the hang dump copies the plugin logs as root: a FIFO named like one (any user can make one in /tmp) must not block it,
# and with it the revert to GOP (the original cp blocked forever on it)
sc_audit_dump_fifo(){ world; SIM_CRASH_PER_STEP=1; mkdir -p "$W/dumpsrc"; echo "plugin log" >"$W/dumpsrc/nvmtl-1.log"; mkfifo "$W/dumpsrc/nvmtl-fifo.log"
                        expect_log 'WindowServer crashed/hung'; expect_poweroff; expect_cmd 'ls "$W"/hang/phxhang-*/*nvmtl-1.log'; go audit_dump_fifo; }
# ---- audit F11: ACLs. A macOS ACL can let a user change a root-owned 0755 path, and find -perm does not see it. The
# entries are served by the lsacl fake (acl.txt). In the checked trees any allow entry is refused (ls does not print the
# generic rights, so one that lists only reads, or nothing, may still grant write); a directory above them may keep
# allow entries that list only list / search / attribute rights. The refusal names the entry.
# acl_add <path> <entry, as Apple ls -le prints it after "N: ">; the path's directory resolved (cd -P), as the daemon lists it
acl_add(){ local p=$1 d; [ "$p" = / ] || { d=$(cd -P "$(dirname "$p")" && pwd -P) || return 1; p=${d%/}/${p##*/}; }
           printf '%q\t%s\n' "$p" "$2" >>"$ST/acl.txt"; }
acl_refused(){ expect_log "refusing: .*$1 \\($2\\) can be changed by a non-root user"; expect_nolog '== bring-up \+ claim =='
               expect_nolog 'SUCCESS'; expect_no_killall; expect_no_reboot; }   # acl_refused <path regex> <reason regex>
sc_acl_write(){        world; ALLOWINS=0; acl_add "$FR/gpu/phxctl/navi31_up.sh" 'user:alice allow read,write'
                       acl_refused '/gpu/phxctl/navi31_up.sh' 'ACL entry 0: user:alice allow read,write'; go acl_write; }
sc_acl_append(){       world; ALLOWINS=0; mkdir -p "$FR/gpu/fw/navi31"; : >"$FR/gpu/fw/navi31/psp_13_0_0_sos.bin"   # 3 levels down
                       acl_add "$FR/gpu/fw/navi31/psp_13_0_0_sos.bin" 'group:everyone deny delete'
                       acl_add "$FR/gpu/fw/navi31/psp_13_0_0_sos.bin" 'user:alice allow read,append'
                       acl_refused '/gpu/fw/navi31/psp_13_0_0_sos.bin' 'ACL entry 1: user:alice allow read,append'; go acl_append; }
sc_acl_add_file(){     world; ALLOWINS=0; acl_add "$FR/gpu" 'group:staff allow list,add_file,search'; acl_refused '/gpu' 'ACL entry 0: .*add_file.*'; go acl_add_file; }
sc_acl_add_subdir(){   world; ALLOWINS=0; acl_add "$FR/gpu/phxctl" 'user:alice inherited allow list,search,add_subdirectory,file_inherit,directory_inherit'
                       acl_refused '/gpu/phxctl' 'ACL entry 0: user:alice inherited allow .*'; go acl_add_subdir; }
sc_acl_delete(){       world; ALLOWINS=0; acl_add "$FR/gpu/metaltest" 'user:alice allow read,delete'; acl_refused '/gpu/metaltest' 'ACL entry 0: .*'; go acl_delete; }
sc_acl_writesecurity(){ world; ALLOWINS=0; acl_add "$FR/gpu/metaltest" 'FFFFEEEE-DDDD-CCCC-BBBB-AAAA000001F5 allow readsecurity,writesecurity'
                       acl_refused '/gpu/metaltest' 'ACL entry 0: .*'; go acl_writesecurity; }
sc_acl_chown_mb(){     world; ALLOWINS=0; acl_add "$FR/usr/local/sbin/mesboot" 'group:admin allow execute,chown'
                       acl_refused '/usr/local/sbin/mesboot' 'ACL entry 0: .*'; go acl_chown_mb; }
# in the trees, an allow entry that lists only reads, or nothing (generic rights are not printed), is refused too: this
# one, on a directory, would be fine above the tree
sc_acl_tree_reads(){   world; ALLOWINS=0; acl_add "$FR/gpu/phxctl" 'user:alice allow list,search,readattr,readextattr,readsecurity,file_inherit,directory_inherit'
                       acl_refused '/gpu/phxctl' 'ACL entry 0: user:alice allow list,search,readattr,readextattr,readsecurity,file_inherit,directory_inherit'; go acl_tree_reads; }
sc_acl_tree_empty(){   world; ALLOWINS=0; acl_add "$FR/gpu/phxctl" 'group:staff inherited allow '
                       acl_refused '/gpu/phxctl' 'ACL entry 0: group:staff inherited allow ?'; go acl_tree_empty; }
# a directory above: an entry with a right that changes what is in it, or one that lists no right
sc_acl_parent(){       world; ALLOWINS=0; acl_add "$FR" 'user:alice allow list,search,delete_child'; acl_refused '/fr' 'ACL entry 0: .*delete_child'; go acl_parent; }
sc_acl_parent_mb(){    world; ALLOWINS=0; acl_add "$FR/usr/local/sbin" 'group:admin allow list,add_file,search'
                       acl_refused '/usr/local/sbin' 'ACL entry 0: .*add_file.*'; go acl_parent_mb; }
sc_acl_parent_empty(){ world; ALLOWINS=0; acl_add "$FR" 'user:alice allow '; acl_refused '/fr' 'ACL entry 0: user:alice allow ?'; go acl_parent_empty; }
sc_acl_parent_flags(){ world; ALLOWINS=0; acl_add "$FR" 'user:alice allow file_inherit,directory_inherit'
                       acl_refused '/fr' 'ACL entry 0: user:alice allow file_inherit,directory_inherit'; go acl_parent_flags; }
# deny entries (the stock group:everyone deny delete) anywhere, and above the trees allow entries that only list, search
# or touch attributes, are fine; every entry must have been listed (acl.log), so a check that never looked cannot pass
sc_acl_tolerated(){    world; ALLOWINS=0
                       acl_add "$FR/gpu" 'group:everyone deny delete'
                       acl_add "$FR/gpu/phxctl" 'group:everyone inherited deny add_file,add_subdirectory,delete_child'
                       acl_add "$FR/gpu/metaltest" 'user:allowed_writer deny write,delete,append,writesecurity,chown'
                       acl_add "$FR" 'user:alice allow list,search,readattr,writeattr,readextattr,writeextattr,readsecurity,file_inherit,directory_inherit,limit_inherit,only_inherit'
                       acl_add "$FR" 'group:everyone inherited deny add_file,add_subdirectory,delete_child'
                       acl_add "$FR/usr/local/sbin" 'group:admin inherited allow search'
                       expect_nolog 'refusing'; expect_nolog 'WARNING'; expect_log 'SUCCESS'; expect_killall
                       expect_cmd '[ "$(sort -u "$ST/acl.log" | wc -l)" -eq 6 ]'; go acl_tolerated; }
# a name with a newline in it: listed whole (a line-by-line reader got "<dir>/" and ".", both clean), shown with a ?
sc_acl_newline(){      world; ALLOWINS=0; nm=$'\n.'; : >"$FR/gpu/phxctl/$nm"; acl_add "$FR/gpu/phxctl/$nm" 'user:alice allow read,write'
                       acl_refused '/gpu/phxctl/\?\.' 'ACL entry 0: user:alice allow read,write'; go acl_newline; }
# the one-ls pass over the tree fails, and no single listing names why: refused all the same
sc_acl_unnamed(){      world; ALLOWINS=0; SIM_LS_FAIL_BATCH=1
                       acl_refused '/gpu' 'an allow ACL entry or an ls failure in it that no single listing named'; go acl_unnamed; }
# a path ls cannot list is not taken as clean
sc_acl_ls_fails(){     world; ALLOWINS=0; SIM_LS_FAIL="$FR/gpu/phxctl/navi31_up.sh"; acl_refused '/gpu/phxctl/navi31_up.sh' 'ls -led failed'; go acl_ls_fails; }
sc_acl_parent_ls_fails(){ world; ALLOWINS=0; SIM_LS_FAIL="$FR"; acl_refused '/fr' 'ls -led failed'; go acl_parent_ls_fails; }
# every checked path: the daemon itself ($0, run from the copy in $SCR), phxctl, a file 4 levels down in $G (the deepest
# checked), and / (the last directory above every one)
sc_acl_self(){         world; ALLOWINS=0; acl_add "$DAEMON" 'user:alice allow read,write'
                       acl_refused '/phxboot-navi31.sh' 'ACL entry 0: user:alice allow read,write'; go acl_self; }
sc_acl_phxctl(){       world; ALLOWINS=0; acl_add "$BIN/phxctl" 'group:admin allow execute,write'
                       acl_refused '/bin/phxctl' 'ACL entry 0: group:admin allow execute,write'; go acl_phxctl; }
sc_acl_depth4(){       world; ALLOWINS=0; mkdir -p "$FR/gpu/vcnup/vcn/fw"; : >"$FR/gpu/vcnup/vcn/fw/x.bin"
                       acl_add "$FR/gpu/vcnup/vcn/fw/x.bin" 'user:alice allow read,write'
                       acl_refused '/gpu/vcnup/vcn/fw/x.bin' 'ACL entry 0: user:alice allow read,write'; go acl_depth4; }
sc_acl_accel(){        world; ALLOWINS=0; acl_add "$ACCP/Contents/Info.plist" 'user:alice allow read,write'
                       acl_refused '/VermilionAccel.kext/Contents/Info.plist' 'ACL entry 0: user:alice allow read,write'; go acl_accel; }
sc_acl_root(){         world; ALLOWINS=0; acl_add / 'group:staff allow list,add_subdirectory,search'
                       acl_refused '/' 'ACL entry 0: group:staff allow list,add_subdirectory,search'; go acl_root; }
sc_acl_squat(){        world; DESK=0; SIM_SQUAT=1; AUTOF=1; ALLOWINS=0; acl_add "$FR/gpu" 'user:alice allow list,add_file'
                       expect_log 'refusing: .*/gpu \(ACL entry 0: user:alice allow list,add_file\) can be changed'; expect_log 'squat boot with an unsafe install: rebooting onto IONDRV'
                       expect_nvram '-d phxfb-squat'; expect_nolog '== bring-up \+ claim =='; expect_no_killall; expect_reboot; go acl_squat; }
sc_acl_allowed(){      world; ALLOWINS=1; acl_add "$FR/gpu/phxctl/navi31_up.sh" 'user:alice allow write'
                       expect_log 'WARNING: .*navi31_up.sh \(ACL entry 0: user:alice allow write\) can be changed by a non-root user'; expect_log 'SUCCESS'; expect_killall; go acl_allowed; }
ACL="acl_write acl_append acl_add_file acl_add_subdir acl_delete acl_writesecurity acl_chown_mb acl_tree_reads acl_tree_empty acl_parent acl_parent_mb acl_parent_empty acl_parent_flags acl_tolerated acl_newline acl_unnamed acl_ls_fails acl_parent_ls_fails acl_self acl_phxctl acl_accel acl_depth4 acl_root acl_squat acl_allowed"
AUDIT="audit_tmp_wsp audit_tmp_dispovr audit_dump_fifo audit_upfail_term audit_uclk_hang audit_upfail_noclaim audit_upfail_desk audit_upfail_hang audit_upfail_loop audit_upfail_squat audit_unsafe_symlink audit_unsafe_symlink_mb audit_unsafe_b21_leak audit_unsafe_b21_create audit_unsafe_mb_absent audit_unsafe_mb_absent_above audit_unsafe_phxctl_absent audit_unsafe_accel_absent_ok audit_unsafe_accel audit_unsafe_link_dir audit_unsafe_link_owner audit_unsafe_link_ok"
ALL="refused_warm refused_then_cold refused_desk refused_warm_failed refused_squat safe_mode safe_mode_squat nvram_stuck accel_missing accel_missing_squat lib_on lib_on_squat lib_other_bits lib_nonsense lib_more_bits lib_decimal lib_old_name lib_exception lib_exception_off lib_override lib_apps_only no_plugin no_translator no_vulkan no_reader no_reader_zstd no_reader_squat metal_elsewhere no_reader_no_desk shader_ok shader_gpu_error shader_wrong shader_hang shader_no_compile shader_no_pipeline shader_compiler_hang guard_left_alone guard_gone guard_m7 guard_m7_unlit guard_m7_phase guard_m7_late guard_m7_late_nobind guard_m7_late_fail unsafe_refused unsafe_squat unsafe_allowed squat_late fb_first squat_neither nodesk_rearm nodesk_failed nodesk_noauto fail_marks success_clears squat_happy squat_noauto squat_killswitch squat_mark squat_metal_fail squat_user squat_crash nodesk_no_boot_arm happy metal_stderr_guard metal_fail phxfb_fail nmxaccel_fail user_logged killswitch mark_recovery not_desktop crash_loop ws_norestart agdc_fail agdc_never agdc_late vcn_off vcn_up vcn_fail b15_off b15_on b15_missing b15_nodesk m7_off m7_on m7_light_fail m7_bind_fail m7_missing vram_on vram_names vram_trying vram_kept vram_shutdown vram_crash vram_after_crash vram_noflag vram_fails vram_oldkext vram_badlist vram_nodesk disp_off disp_on disp_nothing disp_stays disp_ends disp_only_boot disp_no_old disp_refused disp_fail disp_crash disp_hang disp_nodesk disp_missing disp_no_fw disp_one_head disp_gpu_present disp_gpu_present_one disp_gpu_present_off gpu_present_old disp_old_accel m7_unaligned m7_phase_ok_smu m7_light_fail_vcn aoc_off aoc_modes aoc_144flag term_in_watch squat_term_in_watch hotplug_off hotplug_on hotplug_bootarg hotplug_bootarg_like hotplug_fail hotplug_nohead1 hotplug_nom7 hotplug_nodesk gamma_off gamma_on gamma_pref_true gamma_pref_absent gamma_nocdpref gamma_busy gamma_busy_stuck gamma_fail gamma_nohead1 gamma_nodesk flags_both flags_term aocrate_off aocrate_144 aocrate_144_space aocrate_60 aocrate_last_60 aocrate_last_144 aocrate_last_none aocrate_last_bad aocrate_nolist aocrate_aoc144flag aocrate_nob15flags aocrate_nohead1 aocrate_unaligned aocrate_nom7 aocrate_old_accel aocrate_nmodes aocrate_b15_gone aocrate_set_fail aocrate_resync_bad aocrate_nodesk aocrate_user term_late_watch squat_term_late_watch term_late_restart term_late_arm squat_crash_shutdown_term ws_crash_oldkext gate_fix gate_session_race gate_cold_twice gate_bootarg gate_no_list gate_open_fails gate_resync_opens gate_late_oid gate_noresync_rate v4_race_repro v4_leftover v4_leftover_import_fail v4_leftover_moved dispovr_off dispovr_on dispovr_missing dispovr_fail dispovr_hang dispovr_real dispovr_real_twice one_aoc one_aoc_m7off one_aoc_no_solo one_aoc_refused one_aoc_noflag one_aoc_resync_bad two_unaligned_no_solo one_acer silent_crash_loop silent_crash_once late_silent late_logout dpwatch_off dpwatch_on dpwatch_empty dpwatch_l2 dpwatch_l2_old dpwatch_nooid dpwatch_badflag dpwatch_bootarg dpwatch_nodesk dpwatch_events dpwatch_fail_ev dpwatch_quiet dpwatch_unarmed_ev hp0_off hp0_on hp0_l2 hp0_badflag hp0_nooid hp0_bootarg hp0_nodesk hp0_fail b21_start b21_happy b21_user_true b21_user_false b21_gop b21_metal_fail b21_crash_loop b21_late_revert b21_shutdown b21_term_nocfp_false b21_term_nocfp_true b21_attempt_term b21_flag_off b21_flag_off_left b21_two_boots b21_off_fails $AUDIT $ACL"
make_fakes; make_world_tpl
TORUN="${*:-$ALL}"
echo "== phxboot mock harness :: daemon=$DAEMON_SRC (run from a copy in the scratch dir)"
echo "== scratch=$SCR"
# PAR=<n> (default 2): the scenarios split round-robin over n background shards (each scenario a fresh world, as serial);
# each scenario's lines go to its own file, printed in scenario order once all are done. PAR=1 = the plain serial loop.
PAR=${PAR:-2}
if [ "$PAR" -gt 1 ]; then
  k=0; while [ $k -lt "$PAR" ]; do
    ( i=0; for s in $TORUN; do i=$((i+1)); [ $(( (i-1) % PAR )) = $k ] && sc_"$s" >"$SCR/par.$i" 2>&1; done; echo "$KEEP" >"$SCR/par.keep.$k" ) &
    k=$((k+1)); done; wait
  i=0; for s in $TORUN; do i=$((i+1)); cat "$SCR/par.$i"
    case "$(grep -E '^(PASS|FAIL|SKIP)  ' "$SCR/par.$i" | head -1)" in PASS*) PASSN=$((PASSN+1));; FAIL*) FAILN=$((FAILN+1)); FAILED="$FAILED $s";;
      SKIP*) SKIPN=$((SKIPN+1));;
      *) FAILN=$((FAILN+1)); FAILED="$FAILED $s"; echo "FAIL  $s (no result line)"; KEEP=1;; esac; done
  grep -qx 1 "$SCR"/par.keep.* 2>/dev/null && KEEP=1; rm -f "$SCR"/par.*
else
  for s in $TORUN; do sc_"$s"; done
fi
echo "-----------------------------------------------------------"
echo "RESULT: $PASSN passed, $FAILN failed${FAILED:+ (failed:$FAILED)}$([ $SKIPN = 0 ] || echo ", $SKIPN skipped (not root: sudo runs them)")"
[ $FAILN = 0 ] && [ $SKIPN = 0 ] && echo "ALL GREEN — daemon logic verified without a single reboot." || true
[ $KEEP = 1 ] && echo "(work dirs kept under $SCR)" || rm -rf "$SCR"
exit $([ $FAILN = 0 ] && echo 0 || echo 1)
