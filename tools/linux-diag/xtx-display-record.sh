#!/bin/bash
# SPDX-License-Identifier: MIT
# xtx-display-record.sh: how AMD's Linux driver lights YOUR monitors on YOUR card, written down step by step. For the
# second-monitor work of Vermilion-XTX: the macOS side has to do the same, and this is what its own steps are checked against.
#
#   sudo bash xtx-display-record.sh [output-dir]     (on a running Linux desktop, all monitors on; about half a minute)
#
# It has amdgpu treat one monitor after the other as unplugged and plugged in again, and lets the kernel's own tracing write
# down what the driver does meanwhile: every register its display code reads and writes, and every command it gives the
# card's display controller. Windows may move to another monitor; nothing else happens. With one monitor connected that one
# goes dark for a few seconds.
#
# Nothing is written to the card by this script. It writes to the kernel's tracing (an instance and a kprobe of its own,
# both removed at the end) and to trigger_hotplug, amdgpu's own switch for "this monitor was unplugged" (0) and "plugged in"
# (1), and leaves every monitor plugged in whatever happens. If one should stay dark: pull its cable and plug it in.
#
# The output has no serial numbers and no EDID: connector names, modes, registers, commands, amdgpu's display state log.
# Testing: XTX_SYS (default /sys), XTX_WAIT (seconds per step, default 5).
set -u
SYS=${XTX_SYS:-/sys}; WAIT=${XTX_WAIT:-5}; DBG=$SYS/kernel/debug; TR=$SYS/kernel/tracing; I=$TR/instances/xtxrec
die(){ echo "xtx-display-record: $1" >&2; exit 1; }
if [ -z "${XTX_SYS:-}" ]; then
  [ "$(id -u)" = 0 ] || die "run it as root (sudo)"
  [ "$(uname -s)" = Linux ] || die "Linux only"
  [ -d "$TR/events" ] || mount -t tracefs tracefs "$TR" 2>/dev/null
  [ -d "$DBG/dri" ] || mount -t debugfs debugfs "$DBG" 2>/dev/null
fi
[ -d "$TR/events/amdgpu_dm/amdgpu_dc_wreg" ] || die "this kernel has no amdgpu display tracing at $TR (Secure Boot's lockdown closes it, and the card has to run on amdgpu)"

# the card, its connected monitors, its debugfs directory
DEV=; for d in "$SYS"/bus/pci/devices/*; do
  [ "$(cat "$d/vendor" 2>/dev/null):$(cat "$d/device" 2>/dev/null)" = 0x1002:0x744c ] && { DEV=${d##*/}; break; }; done
[ -n "$DEV" ] || die "no Radeon RX 7900 XT / XTX (1002:744c) here"
CARD=$(cd "$SYS/bus/pci/devices/$DEV/drm" 2>/dev/null && ls -d card* 2>/dev/null | head -1); [ -n "$CARD" ] || die "amdgpu does not drive the card"
MON=(); for k in "$SYS/class/drm/$CARD"-*; do [ "$(cat "$k/status" 2>/dev/null)" = connected ] && MON+=("$k"); done
[ ${#MON[@]} -gt 0 ] || die "no monitor is connected to the card"
DRI=; for r in "$DBG"/dri/*; do grep -q "dev=$DEV" "$r/name" 2>/dev/null && { DRI=$r; break; }; done
[ -n "$DRI" ] || die "amdgpu's debug directory is not at $DBG/dri (Secure Boot's lockdown closes it)"

OUT=${1:-$PWD/xtx-display-$(date +%Y%m%d-%H%M%S)}; mkdir -p "$OUT" && OUT=$(cd "$OUT" && pwd) || die "cannot create the output directory"
KP=$TR/kprobe_events; OFF=   # OFF: the monitor that is unplugged right now
plug(){ echo "$2" > "$DRI/$1/trigger_hotplug" 2>/dev/null; }
end(){ trap - EXIT INT TERM HUP
  [ -z "$OFF" ] || plug "$OFF" 1
  echo 0 > "$I/tracing_on" 2>/dev/null; echo 0 > "$I/events/enable" 2>/dev/null
  rmdir "$I" 2>/dev/null; grep -q ':xtxrec/' "$KP" 2>/dev/null && echo '-:xtxrec/dmub' >> "$KP" 2>/dev/null; true; }
trap 'end; exit 1' INT TERM HUP; trap end EXIT

mkdir "$I" 2>/dev/null; [ -d "$I" ] || die "cannot create a tracing instance"
echo 0 > "$I/tracing_on"; echo 8192 > "$I/buffer_size_kb"; echo > "$I/trace"
# The commands to the display controller (DMCUB): 16 dwords each, all through one function, whose name changed in 6.15
CMD=none; for f in dmub_srv_fb_cmd_queue dmub_srv_cmd_queue; do
  a=; for n in 0 1 2 3 4 5 6 7; do a="$a c$n=+$((8 * n))(%si):x64"; done
  if echo "p:xtxrec/dmub $f$a" >> "$KP" 2>/dev/null; then CMD=$f; break; fi; done
[ $CMD = none ] || echo 1 > "$I/events/xtxrec/dmub/enable" 2>/dev/null || CMD=none
echo 1 > "$I/events/amdgpu_dm/amdgpu_dc_wreg/enable" && echo 1 > "$I/events/amdgpu_dm/amdgpu_dc_rreg/enable" || die "cannot switch the display tracing on"

mark(){ echo "xtxrec: $1" > "$I/trace_marker" 2>/dev/null; echo "$1"; }
look(){ # look <name>: amdgpu's own view: which connector runs which mode on which pipe, and its display state log
  cat "$DRI/state" > "$OUT/$1-state.txt" 2>/dev/null; cat "$DRI/amdgpu_dm_dtn_log" > "$OUT/$1-dtn.txt" 2>/dev/null; true; }
{ echo "kernel $(uname -r), card $(cat "$SYS/bus/pci/devices/$DEV/revision" 2>/dev/null) of $(cat "$SYS/bus/pci/devices/$DEV/subsystem_vendor" 2>/dev/null), video BIOS $(cat "$SYS/bus/pci/devices/$DEV/vbios_version" 2>/dev/null)"
  echo "commands traced at: $CMD"
  for k in "${MON[@]}"; do echo "monitor on ${k##*/"$CARD"-}: first mode $(head -1 "$k/modes" 2>/dev/null)"; done
  grep -iE 'DMCUB|SMC|SOS' "$DRI/amdgpu_firmware_info" 2>/dev/null; } | tee "$OUT/info.txt"

look all; echo 1 > "$I/tracing_on"
for k in "${MON[@]}"; do c=${k##*/"$CARD"-}
  [ -e "$DRI/$c/trigger_hotplug" ] || { echo "xtx-display-record: amdgpu has no switch for $c" >&2; continue; }
  mark "$c off"; OFF=$c; plug "$c" 0; sleep "$WAIT"; look "without-$c"
  mark "$c on"; plug "$c" 1; OFF=; sleep "$WAIT"; look "again-$c"; done
mark end; echo 0 > "$I/tracing_on"
cat "$I/trace" > "$OUT/trace.txt" || die "the recording cannot be read"
cat "$I"/per_cpu/cpu*/stats 2>/dev/null | awk '/^(overrun|dropped events):/ {n += $NF} END {print "events lost: " n + 0}' | tee -a "$OUT/info.txt"
echo "register writes: $(grep -c 'amdgpu_dc_wreg:' "$OUT/trace.txt"), reads: $(grep -c 'amdgpu_dc_rreg:' "$OUT/trace.txt"), display commands: $(grep -c ' dmub: ' "$OUT/trace.txt")" | tee -a "$OUT/info.txt"
end
tar -C "$(dirname "$OUT")" -czf "$OUT.tar.gz" "$(basename "$OUT")" && echo "xtx-display-record: $OUT.tar.gz"
