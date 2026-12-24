#!/bin/bash
# SPDX-License-Identifier: MIT
# test.sh: xtx-linux-diag.sh against a fake sysfs + debugfs tree (XTX_SYS), no GPU or root needed. The amdgpu debugfs
# files that act when read (amdgpu_gpu_recover resets the GPU, amdgpu_test_ib, amdgpu_evict_vram, a connector's
# trigger_hotplug / test_pattern / hdcp_sink_capability) carry a marker here that must never reach the output, and
# FIFOs sit next to them (opening one blocks: a reader of whatever is there hangs and fails on the time limit). Checks what it collects, the summary, that it
# changes nothing in the tree, and that it skips non-AMD and non-display devices.
#   bash tools/linux-diag/test.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
S=$T/sys; pass=0; fail=0
ok(){ if eval "$2"; then pass=$((pass + 1)); else fail=$((fail + 1)); echo "FAIL $1: $2"; fi; }
w(){ mkdir -p "$(dirname "$1")"; printf '%s\n' "$2" >"$1"; }

# the XTX at 0000:03:00.0 (DRM card1), its HDMI audio function, an Intel iGPU
G=$S/bus/pci/devices/0000:03:00.0
for kv in vendor=0x1002 device=0x744c revision=0xc8 class=0x030000 subsystem_vendor=0x1da2 subsystem_device=0xe471 \
          current_link_speed="16.0 GT/s PCIe" current_link_width=16 max_link_speed="16.0 GT/s PCIe" max_link_width=16 boot_vga=1; do
  w "$G/${kv%%=*}" "${kv#*=}"; done
printf '0x0000007800000000 0x000000780fffffff 0x000000000014220c\n0x0000000000000000 0x0000000000000000 0x0000000000000000\n0x0000007810000000 0x00000078101fffff 0x000000000014220c\n' >"$G/resource"
mkdir -p "$G/drm/card1"; ln -s ../.. "$G/drm/card1/device"
w "$G/vbios_version" "113-D7020100-102"; w "$G/mem_info_vram_total" 25753026560; w "$G/mem_info_vis_vram_total" 268435456
w "$G/pp_dpm_mclk" "0: 96Mhz *"; w "$G/hwmon/hwmon3/name" amdgpu; w "$G/hwmon/hwmon3/temp1_input" 41000; w "$G/hwmon/hwmon3/temp1_label" edge
w "$S/bus/pci/devices/0000:03:00.1/vendor" 0x1002; w "$S/bus/pci/devices/0000:03:00.1/class" 0x040300
w "$S/bus/pci/devices/0000:00:02.0/vendor" 0x8086; w "$S/bus/pci/devices/0000:00:02.0/class" 0x030000
# connectors: DP-1 lit with an EDID (manufacturer "ACR" = 0x0472, product 0x0123, name "TESTMON"), HDMI-A-1 empty
K=$S/class/drm/card1-DP-1; w "$K/status" connected; w "$K/enabled" enabled; w "$K/dpms" On; printf '1600x900\n1280x1024\n' >"$K/modes"
python3 - "$K/edid" <<'PY'
import sys
e = bytearray(128); e[0:8] = b'\x00\xff\xff\xff\xff\xff\xff\x00'; e[8:10] = b'\x04\x72'; e[10:12] = b'\x23\x01'
e[54 + 18 * 1:54 + 18 * 1 + 18] = b'\x00\x00\x00\xfc\x00' + b'TESTMON\n     '
e[127] = (256 - sum(e[:127]) % 256) % 256
open(sys.argv[1], 'wb').write(e)
PY
K=$S/class/drm/card1-HDMI-A-1; w "$K/status" disconnected; w "$K/enabled" disabled; : >"$K/modes"; : >"$K/edid"
w "$S/class/drm/card0-eDP-1/status" connected   # another card's connector: not this device's
# debugfs of card1 (dri/1) and of another device (dri/0)
R=$S/kernel/debug/dri/1
w "$R/name" "amdgpu dev=0000:03:00.0 unique=0000:03:00.0"; w "$R/amdgpu_firmware_info" "SOS feature version: 0, firmware version: 0x00310035"
w "$R/state" "crtc[0]: crtc-0"; w "$R/amdgpu_dm_dtn_log" "OTG:  v_bs ..."; printf 'VBIOSIMAGE' >"$R/amdgpu_vbios"
w "$R/DP-1/link_settings" "Current: 4  0x14  0"; w "$R/crtc-0/amdgpu_current_bpc" 8
w "$S/kernel/debug/dri/0/name" "i915 dev=0000:00:02.0 unique=0000:00:02.0"; w "$S/kernel/debug/dri/0/state" "not this one"
# debugfs files are regular files: the ones that act when read carry a marker that must never reach the output; the
# FIFOs catch a reader that would open whatever is there (opening one blocks: the time limit then fails the run)
for f in "$R/amdgpu_gpu_recover" "$R/amdgpu_test_ib" "$R/amdgpu_evict_vram" "$R/amdgpu_evict_gtt" "$R/amdgpu_regs" \
         "$R/DP-1/trigger_hotplug" "$R/DP-1/test_pattern" "$R/DP-1/hdcp_sink_capability" "$R/DP-1/sdp_message"; do
  w "$f" "DANGER-READ ${f##*/}"; done
mkfifo "$R/amdgpu_fifo_trap" "$R/DP-1/fifo_trap" "$S/class/drm/card1-DP-1/fifo_trap"
printf '%s\n' "[    0.512] efifb: mode is 1600x900x32, linelength=6400, pages=1" "[    4.100] amdgpu 0000:03:00.0: amdgpu: reserve 0x1300000 from 0x8000000000 for PSP TMR" \
              "[    4.200] usb 1-1: new high-speed USB device" "[    0.300] pci 0000:03:00.0: BAR 0 [mem 0x7800000000-0x780fffffff 64bit pref]" \
              "[    0.301] pci 0000:00:1f.3: BAR 0 [mem 0x6000000000-0x6000003fff 64bit]" "[    0.302] pci 0000:03:00.1: BAR 0 [mem 0xfcd20000-0xfcd23fff]" >"$T/dmesg"
# shellcheck disable=SC2034  # before / after / out2 are read through eval (ok) or on failure
before=$(cd "$S" && find . -type f -o -type p | sort | while read -r f; do [ -p "$f" ] && echo "$f fifo" || echo "$f $(md5sum <"$f")"; done)

out=$(XTX_SYS=$S XTX_DMESG=$T/dmesg XTX_NO_LSPCI=1 timeout 30 bash "$HERE/xtx-linux-diag.sh" "$T/out" 2>&1); rc=$?
O=$T/out/0000-03-00.0
ok finishes "[ $rc = 0 ]"   # 124 = a FIFO was opened
ok tarball "[ -s '$T/out.tar.gz' ] && tar -tzf '$T/out.tar.gz' | grep -q 'out/summary.txt'"
ok revision "grep -q 'device 0x744c revision 0xc8 ' '$T/out/summary.txt'"
ok bar0 "grep -q 'BAR0 size 0x10000000 (256 MiB)' '$T/out/summary.txt'"
ok bar2 "grep -q '^BAR2 size 0x200000 (2 MiB)' '$O/pci/bars.txt' && ! grep -q '^BAR1' '$O/pci/bars.txt'"
ok fw "grep -q 'fw: SOS feature version: 0, firmware version: 0x00310035' '$T/out/summary.txt'"
ok tmr "grep -q 'reserve 0x1300000 from 0x8000000000 for PSP TMR' '$T/out/summary.txt'"
ok gop "grep -q 'efifb: mode is 1600x900x32' '$T/out/summary.txt'"
ok dp1 "grep -q 'DP-1: connected, first mode 1600x900, EDID ACR 0123 \"TESTMON\"' '$T/out/summary.txt'"
ok hdmi "grep -q 'HDMI-A-1: disconnected$' '$T/out/summary.txt'"
ok edid_copy "cmp -s '$S/class/drm/card1-DP-1/edid' '$O/conn/DP-1/edid'"
ok other_card_conn "[ ! -e '$O/conn/eDP-1' ]"
ok debugfs "[ -s '$O/debugfs/amdgpu_vbios' ] && grep -q crtc-0 '$O/debugfs/state' && [ -s '$O/debugfs/DP-1/link_settings' ] && [ -s '$O/debugfs/crtc-0/amdgpu_current_bpc' ]"
ok not_other_debugfs "! grep -rq 'not this one' '$T/out'"
ok no_danger "! grep -rqa DANGER-READ '$T/out' && ! tar -xzOf '$T/out.tar.gz' | grep -qa DANGER-READ"
ok hwmon "grep -q 'temp1_input 41000' '$O/sysfs/hwmon-hwmon3.txt'"
ok skips "[ ! -e '$T/out/0000-03-00.1' ] && [ ! -e '$T/out/0000-00-02.0' ]"
# NTFS / exFAT refuse these characters in a name
ok windows_names "[ -d '$O' ] && ! tar -tzf '$T/out.tar.gz' | grep -q '[<>:\"|?*\\\\]'"
# the device's folder cannot be created: it stops with one message, and leaves no archive that looks complete
mkdir -p "$T/out3"; : >"$T/out3/0000-03-00.0"
# shellcheck disable=SC2034
out3=$(XTX_SYS=$S XTX_DMESG=$T/dmesg XTX_NO_LSPCI=1 timeout 30 bash "$HERE/xtx-linux-diag.sh" "$T/out3" 2>&1); rc3=$?
ok cannot_create "[ $rc3 = 1 ] && echo \"\$out3\" | grep -q 'nothing collected' && [ ! -e '$T/out3.tar.gz' ]"
ok kernel_log_filter "! grep -q 'usb 1-1' '$T/out/kernel.log' && ! grep -q '00:1f.3' '$T/out/kernel.log' && ! grep -q '03:00.1' '$T/out/kernel.log'"
ok kernel_log_bar "grep -q 'pci 0000:03:00.0: BAR 0' '$T/out/kernel.log'"
# shellcheck disable=SC2034
after=$(cd "$S" && find . -type f -o -type p | sort | while read -r f; do [ -p "$f" ] && echo "$f fifo" || echo "$f $(md5sum <"$f")"; done)
ok unchanged "[ \"\$before\" = \"\$after\" ]"
# no AMD display device: it says so and still writes a summary
rm -rf "$G" "$S/bus/pci/devices/0000:03:00.1"
# shellcheck disable=SC2034
out2=$(XTX_SYS=$S XTX_DMESG=$T/dmesg XTX_NO_LSPCI=1 timeout 30 bash "$HERE/xtx-linux-diag.sh" "$T/out2" 2>&1); rc=$?
ok none_rc "[ $rc = 0 ]"
ok none_said "grep -q 'no AMD display device' '$T/out2/errors.txt' && [ -s '$T/out2/summary.txt' ]"

# --- xtx-display-record.sh: two monitors on the fake card, tracefs as plain files. The switches are FIFOs with a reader
# behind each, so that every value written to them is kept, in order.
S=$T/sys2; G=$S/bus/pci/devices/0000:03:00.0; R=$S/kernel/debug/dri/1; I=$S/kernel/tracing/instances/xtxrec
w "$G/vendor" 0x1002; w "$G/device" 0x744c; w "$G/revision" 0xc8; w "$G/subsystem_vendor" 0x1da2; mkdir -p "$G/drm/card1" "$G/drm/renderD128"
w "$S/bus/pci/devices/0000:00:02.0/vendor" 0x8086; w "$S/bus/pci/devices/0000:00:02.0/device" 0x744c
w "$R/name" "amdgpu dev=0000:03:00.0 unique=0000:03:00.0"; w "$R/state" "crtc[0]: crtc-0"; w "$R/amdgpu_dm_dtn_log" "OTG:  v_bs ..."
w "$R/amdgpu_firmware_info" "DMCUB feature version: 0, firmware version: 0x07002f00"
for m in DP-1 HDMI-A-1; do w "$S/class/drm/card1-$m/status" connected; w "$S/class/drm/card1-$m/modes" 1600x900; w "$S/class/drm/card1-$m/edid" SERIALNUMBER
  mkdir -p "$R/$m"; mkfifo "$R/$m/trigger_hotplug"; ( while :; do sed "s/^/$m /" "$R/$m/trigger_hotplug" >>"$T/switched"; done ) & done
w "$S/class/drm/card1-DP-2/status" disconnected; mkdir -p "$R/DP-2"
mkdir -p "$S/kernel/tracing/events/amdgpu_dm/amdgpu_dc_wreg" "$I/events/amdgpu_dm/amdgpu_dc_wreg" "$I/events/amdgpu_dm/amdgpu_dc_rreg" "$I/events/xtxrec/dmub" "$I/per_cpu/cpu0"
: >"$S/kernel/tracing/kprobe_events"; w "$I/per_cpu/cpu0/stats" "overrun: 7"
rec(){ : >"$T/switched"; rm -rf "$T/rec" "$T/rec.tar.gz"; XTX_SYS=$S XTX_WAIT=$1 bash "$HERE/xtx-display-record.sh" "$T/rec" >"$T/rec.log" 2>&1 & recpid=$!; }
rec 0.3; wait $recpid; rc=$?; sleep 0.3
ok rec_finishes "[ $rc = 0 ] && [ -s '$T/rec.tar.gz' ]"
ok rec_one_after_the_other "[ \"\$(tr '\n' , <'$T/switched')\" = 'DP-1 0,DP-1 1,HDMI-A-1 0,HDMI-A-1 1,' ]"
ok rec_events "[ \"\$(cat '$I/events/amdgpu_dm/amdgpu_dc_wreg/enable')\$(cat '$I/events/amdgpu_dm/amdgpu_dc_rreg/enable')\" = 11 ]"
ok rec_commands "head -1 '$S/kernel/tracing/kprobe_events' | grep -q '^p:xtxrec/dmub dmub_srv_fb_cmd_queue c0=+0(%si):x64 c1=+8(%si):x64 .* c7=+56(%si):x64$'"
ok rec_cleans_up "[ \"\$(cat '$I/tracing_on')\" = 0 ] && [ \"\$(tail -1 '$S/kernel/tracing/kprobe_events')\" = '-:xtxrec/dmub' ]"
ok rec_views "[ -s '$T/rec/all-state.txt' ] && [ -s '$T/rec/without-DP-1-dtn.txt' ] && [ -s '$T/rec/again-HDMI-A-1-state.txt' ]"
ok rec_info "grep -q 'monitor on DP-1: first mode 1600x900' '$T/rec/info.txt' && grep -q '0x07002f00' '$T/rec/info.txt' && grep -q 'events lost: 7' '$T/rec/info.txt'"
ok rec_no_serials "! grep -rq SERIALNUMBER '$T/rec'"
for sig in TERM INT; do   # stopped while a monitor is off: it is plugged in again (INT does not reach a background job: then TERM)
  rec 30; for _ in $(seq 1 100); do grep -q 'DP-1 0' "$T/switched" && break; sleep 0.05; done
  kill -$sig $recpid; [ $sig = TERM ] || kill -TERM $recpid; pkill -P $recpid sleep; wait $recpid; rc=$?; sleep 0.3
  ok "rec_stopped_$sig" "[ $rc = 1 ] && [ \"\$(tr '\n' , <'$T/switched')\" = 'DP-1 0,DP-1 1,' ] && [ \"\$(cat '$I/tracing_on')\" = 0 ]"; done
rm -rf "$S/kernel/tracing/events/amdgpu_dm"; rec 0; wait $recpid; rc=$?
ok rec_no_tracing "[ $rc = 1 ] && grep -q 'no amdgpu display tracing' '$T/rec.log' && [ ! -s '$T/switched' ]"
# the readers: each waits in a sed that opens its FIFO, so end the loop first, then let the sed go
# shellcheck disable=SC2046
kill $(jobs -p) 2>/dev/null; for m in DP-1 HDMI-A-1; do timeout 1 sh -c ": >'$R/$m/trigger_hotplug'"; done; wait 2>/dev/null

[ $fail = 0 ] || printf '%s\n--- no-device run:\n%s\n--- record:\n%s\n' "$out" "$out2" "$(cat "$T/rec.log")"
echo "linux-diag test: $pass passed, $fail failed"; [ $fail = 0 ]
