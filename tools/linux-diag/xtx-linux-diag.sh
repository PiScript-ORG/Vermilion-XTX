#!/bin/bash
# SPDX-License-Identifier: MIT
# xtx-linux-diag.sh: what Linux amdgpu knows about this PC's Radeon and monitors, collected from a Linux live USB, for
# the Vermilion-XTX work that needs data from a real card and its monitors (the TMR size, the EDID fallback, any
# second-monitor work). Run it as root on a live session where amdgpu drives the card:
#
#   sudo bash xtx-linux-diag.sh [output-dir]       -> output-dir/ and output-dir.tar.gz (default ./xtx-diag-<time>)
#
# READ-ONLY. It writes nothing to sysfs or debugfs and loads nothing: it reads sysfs, a fixed list of amdgpu debugfs
# files (several other amdgpu debugfs files DO things when read, e.g. amdgpu_gpu_recover resets the GPU, amdgpu_test_ib
# runs a test, amdgpu_evict_vram evicts; they are never opened: nothing outside the lists below is read), the kernel log
# lines about the GPU and display, and `lspci -vvv` for the card. The one change it can make: it mounts debugfs at
# /sys/kernel/debug if nothing is mounted there (as most distributions already do). Its output holds the monitors'
# EDIDs (with their serial numbers) and the VBIOS image; nothing about the user, the network or other hardware.
#
# What it collects, per AMD display device (PCI vendor 0x1002, class 0x03):
#   pci/       revision, IDs (the board partner is the subsystem vendor), BARs (BAR0 size), link, lspci -vvv
#   sysfs/     VBIOS version, VRAM size and the CPU-visible part, the DPM clock tables, hwmon readings
#   conn/      every DRM connector: status, modes, EDID (raw + edid-decode when installed), amdgpu's link/PHY state
#   debugfs/   firmware versions (PSP sOS, TOC, SMC, ...), the VBIOS and IP-discovery images, the DRM atomic state
#              (which connector is on which CRTC, the modes), the DC hardware state log (OTG timings, link encoders)
#   kernel.log the kernel's lines about amdgpu / drm / the firmware framebuffer (the GOP's mode, "... for PSP TMR"), VGA
#              arbitration (it names the other graphics devices) and the card's own PCI lines
#   summary.txt the facts the macOS side needs, extracted from the above
# Testing: XTX_SYS (default /sys), XTX_DMESG (a file used instead of `dmesg`) and XTX_NO_LSPCI=1 redirect the inputs.
set -u
SYS=${XTX_SYS:-/sys}
DBG=$SYS/kernel/debug
if [ -z "${XTX_SYS:-}" ]; then
  [ "$(id -u)" = 0 ] || { echo "xtx-linux-diag: run it as root (sudo): debugfs, the VBIOS image and the kernel log need it" >&2; exit 1; }
  [ "$(uname -s)" = Linux ] || { echo "xtx-linux-diag: Linux only (a live USB with amdgpu)" >&2; exit 1; }
  if ! grep -q " $DBG debugfs " /proc/mounts 2>/dev/null; then
    mount -t debugfs debugfs "$DBG" 2>/dev/null && echo "xtx-linux-diag: mounted debugfs at $DBG"
  fi
fi
OUT=${1:-$PWD/xtx-diag-$(date +%Y%m%d-%H%M%S)}
mkdir -p "$OUT" || { echo "xtx-linux-diag: cannot create $OUT" >&2; exit 1; }
OUT=$(cd "$OUT" && pwd)
ERR=$OUT/errors.txt; : >"$ERR"
# cpf <src> <dst relative to OUT>: copy one readable regular file (text or binary); a missing one is noted
cpf(){ mkdir -p "$(dirname "$OUT/$2")"
  if [ -f "$1" ] && [ -r "$1" ]; then cat -- "$1" >"$OUT/$2" 2>>"$ERR" || echo "read failed: $1" >>"$ERR"
  else echo "missing: $1" >>"$ERR"; fi; }
# cpl <srcdir> <dstdir> <name>...: cpf for each listed name that exists in srcdir (only those names are opened)
cpl(){ local s=$1 d=$2 n; shift 2; for n in "$@"; do [ -e "$s/$n" ] && cpf "$s/$n" "$d/$n"; done; return 0; }

# amdgpu debugfs files that only report state when read (amdgpu_debugfs.c, amdgpu_kms.c, amdgpu_dm_debugfs.c,
# drm core). Everything else in those directories is left alone.
DBG_FILES="name state amdgpu_firmware_info amdgpu_vbios amdgpu_discovery amdgpu_dm_dtn_log amdgpu_dm_capabilities amdgpu_dm_dmub_fw_state amdgpu_mst_topology"
DBG_CONN="link_settings phy_settings lttpr_status dp_dsc_fec_support is_mst_connector max_bpc odm_combine_segments internal_display"
DBG_CRTC="amdgpu_current_bpc amdgpu_current_colorspace"
SYSFS_CARD="vbios_version mem_info_vram_total mem_info_vis_vram_total mem_info_vram_vendor pp_dpm_sclk pp_dpm_mclk pp_dpm_fclk pp_dpm_socclk pp_dpm_dcefclk pp_dpm_pcie power_dpm_force_performance_level product_name product_number"
SYSFS_PCI="vendor device revision class subsystem_vendor subsystem_device current_link_speed current_link_width max_link_speed max_link_width boot_vga resource numa_node"
SYSFS_CONN="status enabled dpms modes"

{
  echo "xtx-linux-diag $(date -u '+%F %T') UTC"
  echo "kernel: $(uname -r 2>/dev/null)   cmdline: $(cat /proc/cmdline 2>/dev/null)"
  [ -r /etc/os-release ] && grep -E '^(PRETTY_NAME|VERSION_ID)=' /etc/os-release
} >"$OUT/system.txt"
devs=""
for d in "$SYS"/bus/pci/devices/*; do
  [ -r "$d/vendor" ] && [ -r "$d/class" ] || continue
  [ "$(cat "$d/vendor")" = 0x1002 ] || continue
  case "$(cat "$d/class")" in 0x03*) devs="$devs ${d##*/}";; esac
done
[ -n "$devs" ] || echo "no AMD display device (PCI vendor 0x1002, class 0x03) under $SYS/bus/pci/devices" >>"$ERR"
# the kernel log: amdgpu, DRM, the firmware framebuffer, VGA arbitration, and the card's own PCI lines (its BARs,
# Resizable BAR); other devices' PCI lines are left out
klog='amdgpu|\[drm\]|drm:|efifb|simpledrm|simple-framebuffer|fbcon|vgaarb'
for bdf in $devs; do klog="$klog|${bdf//./\\.}"; done
if [ -n "${XTX_DMESG:-}" ]; then cat "$XTX_DMESG"; else dmesg 2>/dev/null || journalctl -k -b --no-pager 2>/dev/null; fi |
  grep -aiE "$klog" >"$OUT/kernel.log"

for bdf in $devs; do
  # the folder name has no ":" (0000-03-00.0): NTFS and exFAT refuse one, and the archive must unpack on Windows
  P=$SYS/bus/pci/devices/$bdf; D=${bdf//:/-}
  mkdir -p "$OUT/$D/pci" || { echo "xtx-linux-diag: cannot create $OUT/$D: nothing collected (try another folder, e.g. your home)" >&2; exit 1; }
  cpl "$P" "$D/pci" $SYSFS_PCI
  # resource: one "start end flags" line per BAR; the size is end - start + 1
  # (bash arithmetic, not awk: mawk, the default awk of Debian/Ubuntu live images, has no strtonum)
  n=0; while read -r s e f; do
    [ $((e)) -gt $((s)) ] && printf 'BAR%d size 0x%x (%d MiB) start %s flags %s\n' $n $((e - s + 1)) $(((e - s + 1) >> 20)) "$s" "$f"
    n=$((n + 1)); done <"$P/resource" >"$OUT/$D/pci/bars.txt" 2>>"$ERR"
  [ "${XTX_NO_LSPCI:-0}" = 1 ] || { command -v lspci >/dev/null && lspci -vvv -nn -s "$bdf" >"$OUT/$D/pci/lspci.txt" 2>>"$ERR"; }
  for c in "$P"/drm/card*; do
    [ -d "$c" ] || continue; card=${c##*/}
    cpl "$c/device" "$D/sysfs" $SYSFS_CARD
    for h in "$c"/device/hwmon/hwmon*; do
      [ -d "$h" ] || continue
      for f in "$h"/name "$h"/temp*_input "$h"/temp*_label "$h"/power1_average "$h"/power1_input "$h"/power1_cap "$h"/fan1_input "$h"/in*_input "$h"/in*_label "$h"/freq*_input "$h"/freq*_label; do
        [ -f "$f" ] && echo "${f##*/} $(cat "$f" 2>/dev/null)"; done >"$OUT/$D/sysfs/hwmon-${h##*/}.txt"
    done
    for k in "$SYS"/class/drm/"$card"-*; do
      [ -d "$k" ] || continue; cn=${k##*/}; cn=${cn#"$card"-}
      cpl "$k" "$D/conn/$cn" $SYSFS_CONN edid
      if [ -s "$OUT/$D/conn/$cn/edid" ] && command -v edid-decode >/dev/null; then
        edid-decode "$OUT/$D/conn/$cn/edid" >"$OUT/$D/conn/$cn/edid-decode.txt" 2>&1; fi
    done
  done
  # the debugfs dir of this device: dri/<minor>/name reads "amdgpu dev=<bdf> unique=<bdf>"
  for r in "$DBG"/dri/*; do
    [ -r "$r/name" ] && grep -q "dev=$bdf" "$r/name" 2>/dev/null || continue
    cpl "$r" "$D/debugfs" $DBG_FILES
    for k in "$r"/*/; do
      k=${k%/}; n=${k##*/}
      case "$n" in
        crtc-*) cpl "$k" "$D/debugfs/$n" $DBG_CRTC;;
        DP-*|HDMI-*|DVI-*|eDP-*|USB-*) cpl "$k" "$D/debugfs/$n" $DBG_CONN;;
      esac
    done
  done
done

# summary.txt: the facts the macOS side needs, each with the file it comes from
{
  echo "== Vermilion-XTX: what Linux amdgpu saw ($(date -u '+%F %T') UTC) =="
  for bdf in $devs; do
    D=$OUT/${bdf//:/-}
    echo; echo "-- $bdf: device $(cat "$D/pci/device" 2>/dev/null) revision $(cat "$D/pci/revision" 2>/dev/null)" \
         "(RX 7900 XTX = 0x744c rev 0xc8; XT = rev 0xcc), subsystem $(cat "$D/pci/subsystem_vendor" 2>/dev/null):$(cat "$D/pci/subsystem_device" 2>/dev/null)"
    echo "   VBIOS $(cat "$D/sysfs/vbios_version" 2>/dev/null); VRAM $(cat "$D/sysfs/mem_info_vram_total" 2>/dev/null) B, CPU-visible $(cat "$D/sysfs/mem_info_vis_vram_total" 2>/dev/null) B"
    grep '^BAR0 ' "$D/pci/bars.txt" 2>/dev/null | sed 's/^/   /'
    grep -aE 'Resizable BAR|BAR 0: current size' "$D/pci/lspci.txt" 2>/dev/null | sed 's/^ */   lspci: /' | head -3
    grep -aiE 'SOS|TOC|SMC|PMFW|DMCUB|MES|RLC |IMU' "$D/debugfs/amdgpu_firmware_info" 2>/dev/null | sed 's/^/   fw: /'
    for k in "$D"/conn/*; do
      [ -d "$k" ] || continue
      st=$(cat "$k/status" 2>/dev/null); m=$(head -1 "$k/modes" 2>/dev/null)
      id=""; [ -s "$k/edid" ] && command -v python3 >/dev/null && id=$(python3 - "$k/edid" <<'PY'
import sys
e = open(sys.argv[1], 'rb').read()
if len(e) >= 128 and e[:8] == b'\x00\xff\xff\xff\xff\xff\xff\x00':
    v = (e[8] << 8) | e[9]
    mfg = ''.join(chr(((v >> s) & 31) + 64) for s in (10, 5, 0))
    name = ''
    for o in (54, 72, 90, 108):
        if e[o:o + 3] == b'\x00\x00\x00' and e[o + 3] == 0xfc:
            name = e[o + 5:o + 18].split(b'\n')[0].decode('ascii', 'replace').strip()
    print('EDID %s %04x "%s"' % (mfg, e[10] | (e[11] << 8), name))
else:
    print('EDID not a base block (%d bytes)' % len(e))
PY
)
      echo "   ${k##*/}: $st${m:+, first mode $m}${id:+, $id}"
    done
  done
  echo; echo "-- kernel log"
  grep -aE 'for PSP TMR' "$OUT/kernel.log" | sed 's/^/   /'
  grep -aiE 'efifb: mode|simple-framebuffer|simpledrm' "$OUT/kernel.log" | head -4 | sed 's/^/   /'
  echo; echo "-- not collected (see errors.txt for each): $(wc -l <"$ERR") item(s)"
} >"$OUT/summary.txt"
cat "$OUT/summary.txt"
tar -C "$(dirname "$OUT")" -czf "$OUT.tar.gz" "$(basename "$OUT")" && echo && echo "xtx-linux-diag: $OUT.tar.gz"
