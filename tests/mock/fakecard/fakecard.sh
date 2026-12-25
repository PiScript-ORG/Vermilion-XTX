# SPDX-License-Identifier: MIT
# shellcheck shell=bash disable=SC2034
# fakecard.sh: sourced by the tests of the start-up path (regguard_test.sh, tempguard_test.sh, bringup_test.sh). Builds the
# real tools/phxctl/phxctl.c on the simulated card (fakecard.cpp) and runs the real scripts of tools/phxctl on it.
#   fc_build <dir> [<src/vermilion-boot> [<tools/phxctl>]]   <dir>/phxctl and <dir>/mesboot.real; the arguments after it
#                                           are changed copies of the kext source and of phxctl's
#   fc_world                                a new cold card and a fake PHX_ROOT: sets W, exports FAKE
#   fc <script> [args]                      runs a script of tools/phxctl there: sets OUT (its output) and RC. FC_SCRIPTS=<dir>:
#                                           changed copies of the scripts, for mutations
#   fc_ctl <args>                           runs phxctl itself there: sets OUT and RC
#   fc_end                                  ends the temperature guard that a test left behind
# Nothing can reach the machine the tests run on: the scripts are copied with /sbin/shutdown and /usr/bin/killall turned
# into recorders (a copy that still names a real one stops the test), phxctl is built with recorders in place of shutdown
# and halt (a build that still names a real one is refused), sudo runs only files of the fake world, and mesboot, pgrep,
# sleep, id are stand-ins (the simulated card does not work through queues, so the real mesboot, mesboot.real, only shows
# which registers it writes, and what its lines look like). Knobs of its own: SIM_UID=<n> who runs it (default 0, root);
# SIM_NO_SHUTDOWN=1 shutdown(8) ends without doing anything; SIM_TIMER_STUCK=1 it does not end; SIM_TIMER_LOST=1 somebody
# ends it during the start; SIM_MES=<sed command> changes what mesboot prints. Needs $T, the test's own scratch directory.
FC_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); FC_REPO=$(cd "$FC_DIR/../../.." && pwd)
[ -n "${T:-}" ] && [ -d "$T" ] || { echo "fakecard.sh: no scratch directory" >&2; exit 1; }
FC_ARCH=; [ "$(uname)" = Darwin ] && FC_ARCH="-arch x86_64"   # the kext code has x86 instructions in it
FC_WORLD='-DPHX_SHUTDOWN=fc_path("../bin/shutdown") -DPHX_HALT=fc_path("../bin/halt") -DPHX_GUARD_LOCK=fc_path("guard.lock")
  -DPHX_GUARD_LOG=fc_path("guard.log") -DPHX_GUARD_TRIPPED=fc_path("guard.tripped") -DPHX_NAP=fc_nap -DPHX_NOW=fc_now'

fc_body() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}/ {exit}' "$2"; }   # <first words> <file>: one function
fc_extract() {   # fc_extract <src> <dir>: the kext functions fakecard.cpp needs -> <dir>/kext_fn.inc
  { fc_body "static IOReturn phxGuardRefuse(" "$1/phx_globals.cpp"
    fc_body "static bool shape(" "$1/phx_client.cpp"
    fc_body "IOReturn PhxBringup::writeReg(" "$1/phx_core.cpp"
    for f in pspSubmit loadIpFw pspCtl pspRaw; do fc_body "IOReturn PhxBringup::$f(" "$1/phx_psp_smu.cpp"; done
    grep "^static constexpr uint64_t kPpsmcPowerUpVcn" "$1/phx_debug.cpp"
    fc_body "IOReturn IOAccelPhxNativeClient::doDbgSmu(" "$1/phx_debug.cpp"; } > "$2/kext_fn.inc"
  [ "$(grep -c '^[a-zA-Z].*(.*{$' "$2/kext_fn.inc")" = 8 ] || { echo "fakecard.sh: the kext functions were not all found" >&2; return 1; }; }
fc_build() {
  local src=${2:-$FC_REPO/src/vermilion-boot} ctl=${3:-$FC_REPO/tools/phxctl}
  mkdir -p "$1" && fc_extract "$src" "$1" || return 1
  { xcrun clang++ $FC_ARCH -std=c++17 -O1 -Wall -Wextra -I"$1" -I"$FC_DIR" -I"$src" -c -o "$1/fakecard.o" "$FC_DIR/fakecard.cpp" &&
    xcrun clang $FC_ARCH -O1 -Wall -Wextra $FC_WORLD -I"$FC_DIR" -c -o "$1/phxctl.o" "$ctl/phxctl.c" &&
    xcrun clang $FC_ARCH -O1 -Wall -Wno-unused-function -I"$FC_DIR" -c -o "$1/mesboot.o" "$FC_REPO/tools/phxctl/mesboot.c" &&
    xcrun clang++ $FC_ARCH -o "$1/phxctl" "$1/fakecard.o" "$1/phxctl.o" &&
    xcrun clang++ $FC_ARCH -o "$1/mesboot.real" "$1/fakecard.o" "$1/mesboot.o"; } 2> "$1/cc.log" || { cat "$1/cc.log"; return 1; }
  [ ! -s "$1/cc.log" ] || { cat "$1/cc.log"; return 1; }   # a warning is a failure too
  if grep -qaE '/sbin/|/var/' "$1/phxctl"; then
    rm -f "$1/phxctl"; echo "fakecard.sh: this phxctl names a real system command or file: refusing to run it"; return 1; fi; }

room() { while [ "$(jobs -rp | wc -l)" -ge "$1" ]; do /bin/sleep 0.05; done; }   # room <n>: waits until fewer than n background jobs run
fc_md5() { md5 -q "$1" 2>/dev/null || md5sum "$1" | cut -d' ' -f1; }
fc_copy() {   # fc_copy <script> <dir>: into the fake world, with the two absolute commands redirected and the fake firmware's md5
  local d=$W/root/$2/$1
  sed -E -e "s#/sbin/shutdown#$W/bin/shutdown#g" -e "s#/usr/bin/killall#$W/bin/killall#g" -e "s/^[0-9a-f]{32} ([a-z0-9_]+\\.bin)\$/$FC_SUM \\1/" "${FC_SCRIPTS:-$FC_REPO/tools/phxctl}/$1" > "$d"
  if grep -v '^[[:space:]]*#' "$d" | sed "s#$W/bin/##g" | grep -nE '/(shutdown|reboot|halt|killall|launchctl|nvram|kmutil|kextload|kextunload)([^[:alnum:]_]|$)'; then
    echo "fakecard.sh: $1 names a real system command: refusing to run it" >&2; exit 1; fi; }
fc_world() {
  W=$(mktemp -d "$T/w.XXXXXX") && [ -d "$W" ] || exit 1
  export FAKE=$W/card; mkdir -p "$FAKE" "$W/bin" "$W/sbin" "$W/root/phxctl" "$W/root/fw/navi31"; : > "$FAKE/log"
  # every dword of the firmware file is its own offset, so the log shows which piece was sent
  # (whole at once: the worlds share it, and the first ones are made at the same time)
  [ -s "$T/fw.bin" ] || { python3 -I -c 'import struct,sys; sys.stdout.buffer.write(struct.pack("<175000I", *range(0, 700000, 4)))' > "$W/fw.bin" && mv -f "$W/fw.bin" "$T/fw.bin"; }
  FC_SUM=$(fc_md5 "$T/fw.bin")
  local s; for s in bringup_navi31.sh navi31_up.sh; do fc_copy "$s" phxctl; done
  for s in gfx_cg.sh sdma_idle.sh uclk.sh; do fc_copy "$s" .; done
  for s in psp_13_0_0_sos smu_13_0_0 sdma_6_0_0 gc_11_0_0_pfp gc_11_0_0_me gc_11_0_0_mec gc_11_0_0_mes_2 gc_11_0_0_mes1 gc_11_0_0_imu gc_11_0_0_rlc; do
    ln -s "$T/fw.bin" "$W/root/fw/navi31/$s.bin"; done
  ln -s "$T/phxctl" "$W/sbin/phxctl"; ln -s "$T/phxctl" "$W/root/phxctl.bin"
  cat > "$W/bin/shutdown" <<EOS
#!/bin/sh
echo "shutdown \$*" >> "$FAKE/log"
[ -z "\${SIM_NO_SHUTDOWN:-}" ] || exit 0
case " \$* " in *" now "*) : > "$FAKE/off";; *) : > "$FAKE/timer";; esac
EOS
  printf '#!/bin/sh\necho "halt $*" >> "%s/log"\n: > "%s/off"\n' "$FAKE" "$FAKE" > "$W/bin/halt"
  cat > "$W/bin/killall" <<EOS
#!/bin/sh
echo "killall \$*" >> "$FAKE/log"
[ -e "$FAKE/timer" ] || exit 1
[ -n "\${SIM_TIMER_STUCK:-}" ] || rm -f "$FAKE/timer"
EOS
  printf '#!/bin/sh\n[ -e "%s/timer" ]\n' "$FAKE" > "$W/bin/pgrep"
  printf '#!/bin/sh\nexit 0\n' > "$W/bin/sleep"
  printf '#!/bin/sh\necho "${SIM_UID:-0}"\n' > "$W/bin/id"
  cat > "$W/bin/sudo" <<EOS
#!/bin/sh
while [ "\${1:-}" = -n ] || [ "\${1:-}" = -E ]; do shift; done
case "\${1:-}" in "$W"/*) exec "\$@";; esac
echo "sudo refused: \$*" >> "$FAKE/log"; echo "fake sudo: \$1 is not part of the fake world" >&2; exit 97
EOS
  cat > "$W/sbin/mesboot" <<EOS
#!/bin/sh
l="mesboot \$*"; echo "\$l" >> "$FAKE/log"
[ -z "\${SIM_TIMER_LOST:-}" ] || rm -f "$FAKE/timer"
if [ -n "\${SIM_FAIL:-}" ]; then case "\$l\$" in "\$SIM_FAIL"*) echo "STOP"; exit 1;; esac; fi
{ case "\$*" in   # the lines a real RX 7900 XTX gave
  "gart mc") echo "gart: ack17=0x1 ctx0=0x1fffe01";;
  mes) echo "mes: CP_MES_CNTL=0xc000000";;
  "kiqres mc") echo "kiqres: doorbell kr=0x0 rptr=13/13 active=1 scratch0=0xdeadbeef (want deadbeef) rptr_report=0x0000000d";;
  "schedkiq mc") echo "mes SET_HW_RESOURCES: fence=1 (want 1) status=1 -> OK"; echo "mes QUERY_SCHED_STATUS: fence=2 (want 2) status=1 -> OK";;
  "cs mc ADOPT") echo "compute: scratch0=0xdeadbeef (want deadbeef) testbuf=0xfeedf00d (want feedf00d) hqd_active=1 rptr=8"; echo "adopt queue -> kr 0x0";;
  "gfxq mc") echo "gfx: scratch1=0xdeadbeef (want deadbeef) testbuf=0x6f7a6f7a (want 6f7a6f7a) rptr=512 rptr_wb=512 grbm=0x00003028 cp_stat=0x00000000"
             echo "adopt gfx queue -> kr 0x0";;
  *) echo "fake mesboot: \$l?"; exit 1;; esac; } | sed "\${SIM_MES:-}"
EOS
  chmod +x "$W"/bin/* "$W/sbin/mesboot"; }
fc() {
  local s=$W/root/phxctl/$1; [ -e "$s" ] || s=$W/root/$1; shift
  OUT=$(cd "$W/root" && HOME=$W PATH="$W/bin:$PATH" PHX_ROOT=$W/root PHX_SBIN=$W/sbin PHX_TRIPPED=$FAKE/guard.tripped bash "$s" "$@" 2>&1); RC=$?; }
fc_ctl() { OUT=$(HOME=$W "$T/phxctl" "$@" 2>&1); RC=$?; }
fc_end() {   # it may be on its way to switch the PC off, and then it ignores the polite signal
  local p; p=$("$T/phxctl" guard status 2>/dev/null | sed -n 's/^guard: running, pid \([0-9]*\)$/\1/p'); [ -z "$p" ] || kill -9 "$p"; }
