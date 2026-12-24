#!/bin/bash
# SPDX-License-Identifier: MIT
# RX 7900 XT (Navi 31, GC 11.0.0 / PSP 13.0.0 / SMU 13.0.0) GFX power-up, in the order the Linux 6.8 driver used on
# this card (from a log of the PSP commands Linux sent; the capture tool is not included):
# PSP ring, TOC, SMU firmware, TMR, every engine's firmware through LOAD_IP_FW, RLC autoload, wait for
# BOOTLOAD_COMPLETE, then the RS64 program-counter setup Linux wrote (gfx_v11_0_config_gfx_rs64).
# Differences from the Radeon 780M bring-up: TOC comes from inside psp_13_0_0_sos.bin; the SMU firmware is loaded by the
# driver; CP firmware is RS64 + per-pipe stacks; RLC_V is loaded; no EnableGfxImu SMU message (APU-only — on a dGPU
# AUTOLOAD_RLC starts IMU/RLC); the bootload status register is 0xee82 (0xee7e is the GC 11.0.1 variant).
# Offsets/sizes inside each firmware file follow Linux 6.8's ucode headers and match what Linux loaded, ucode by ucode.
# Firmware: linux-firmware amdgpu/ files (non-kicker: this card is 0x744c rev 0xcc) in $FW.
#
# Run navi31_up.sh, not this: a card this script started runs at full power (250 W and more, however idle) until
# navi31_up.sh has its queues up and its power saving on.
# Exit 0: started, the timer below still armed. Exit 3: refused, nothing was written to the card. Exit 1: it stopped half-way.
# The timer: 3 minutes after the start the PC switches itself off, unless navi31_up.sh cancels that once all is well. Off
# and not a reboot: a half-started card can stay as it is through a reboot, and only losing its power surely resets it.
set -u
no(){ echo "refused: $1: nothing was written to the card"; exit 3; }
die(){ echo "STOPPED: $1"; echo "the PC switches itself off within 3 minutes (do not cancel that: the card is half-started, and a killed"
       echo "shutdown can leave /etc/nologin behind, which blocks every login)"; exit 1; }
SUDO=""; [ "$(id -u)" = 0 ] || SUDO=sudo
FW=${FW:-${PHX_ROOT:-$HOME/gpu}/fw/navi31}
PHXCTL=${PHXCTL:-${PHX_SBIN:-/usr/local/sbin}/phxctl}   # root-owned copy, so a password-less sudo rule for it does not grant arbitrary root
P(){ $SUDO "$PHXCTL" "$@"; }
Q(){ local out; out=$(P "$@" 2>&1) || die "phxctl $*: $(echo "$out" | tail -1)"; }   # a step that is only heard of when it fails

# VRAM layout (PhxNativeABI.h, navi31): FB MC base 0x80_0000_0000; ring carve-out at 48 MiB; TMR at 96 MiB;
# fw_buf at 128 MiB. The TOC is staged in the last MiB of fw_buf so it never overlaps a LOAD_IP_FW slot.
RING_OFF=0x3000000
TOC_BUF=0xF00000            # fw_buf-relative
TOC_MC_LO=0x08F00000        # 0x80_0000_0000 + 128 MiB + 15 MiB
TMR_MC_LO=0x06000000        # 0x80_0000_0000 + 96 MiB
TMR_SIZE=0x1300000          # Linux SETUP_TMR size on the reference XT; the PSP's LOAD_TOC answer replaces it (toc_tmr)
TMR_CAP=0x1400000           # the TMR room the VRAM layout keeps at 96 MiB (PhxNativeABI.h PHX_VRAM_TMR_CAP)
TMR_PA_LO=0x06000000        # system_phy_addr = VRAM offset (MMMC_VM_FB_OFFSET reads 0 on this dGPU)

# The offsets and sizes below belong to exactly these files (md5, as in tools/firmware/fw.lock): from another revision of
# one the card would be sent the wrong piece of it.
md5of(){ md5 -q "$1" 2>/dev/null || md5sum "$1" 2>/dev/null | cut -d' ' -f1; }
while read -r sum f; do
  [ -f "$FW/$f" ] || no "missing $FW/$f"
  [ "$(md5of "$FW/$f")" = "$sum" ] || no "$FW/$f is not the file this script was written for (md5 $sum)"
done <<'SUMS'
cdf9da6c2212d30c04f1b56722ee9904 psp_13_0_0_sos.bin
e03d47119f712a80619a656766d9c8d8 smu_13_0_0.bin
9e2efc0c3f06932cdf15b49e6645ef09 sdma_6_0_0.bin
ae392d606697cbe8e0084a57ee720563 gc_11_0_0_pfp.bin
22a746ed47cf44836aa32fc3837fd666 gc_11_0_0_me.bin
4b358b7270818e95ce3ad36ad647173b gc_11_0_0_mec.bin
b865dc0966459d7d156e0f421d333750 gc_11_0_0_mes_2.bin
0e8a562095bcc6787a11ce564c216b69 gc_11_0_0_mes1.bin
f57b77879159d1c3f25083f501a821eb gc_11_0_0_imu.bin
281b8319edd38e1ba2a4902ee8ea6cd8 gc_11_0_0_rlc.bin
SUMS

reg(){ P regs "$1" 2>/dev/null | awk '{print $NF}'; }

# PSP bootloader stage (Linux psp_v13_0_bootloader_load_component / _load_sos, as traced on this card): after a
# cold boot through the GOP the sOS is NOT running (C2PMSG_81 = 0) and the bootloader waits with C2PMSG_35 = 0x80000000
# (exactly that, as Linux: another low bit is the error the last command ended with).
# Each component is staged at fw_buf+0 (VRAM 128 MiB, 1 MiB aligned; MC 0x80_0800_0000 >> 20 = 0x80080), its address
# goes to C2PMSG_36 and the command to C2PMSG_35. Linux used a GTT buffer; VRAM is the driver's own debug option.
FWBUF_MC_1M=0x80080
ZERO=$FW/zero-1m.bin   # clears the staging area; made here at the first start
[ -n "$(find "$ZERO" -size 1048576c 2>/dev/null)" ] || head -c 1048576 /dev/zero > "$ZERO" || no "cannot write $ZERO"
bl_wait(){
  local v
  for _ in $(seq 1 300); do v=$(reg 0x16063); [ "$v" = 0x80000000 ] && return 0; sleep 0.01; done
  echo "PSP bootloader not ready (C2PMSG_35=$v)"; return 1
}
bl_load(){   # <name> <offset in sos.bin> <size> <bootloader cmd>
  bl_wait || die "the PSP bootloader did not take the step before $1"
  Q stage "$ZERO" 0 1048576 0
  Q stage "$FW/psp_13_0_0_sos.bin" "$2" "$3" 0
  Q wreg 0x16064 $FWBUF_MC_1M
  Q wreg 0x16063 "$4"
  echo "  $1 ($3 B) cmd $4 sent"
}

echo "== cold card? (C2PMSG_81 sign of life, C2PMSG_58 version, C2PMSG_35 bootloader) =="
# A card whose secure OS runs was already started: in this boot, or before it, by Linux, Windows or macOS (a reboot is not
# always a reset for it). Linux resets such a card first, which this script cannot; loading firmware into it again is
# something Linux never does. Only reads up to here. (From the fork ownback/vermilion-xtx, MIT.)
SEEN=$(P regs 0x16091 0x1607a 0x16063 2>&1); echo "$SEEN"
SOS=$(echo "$SEEN" | grep -Ex '0x16091: 0x[0-9a-f]{8}' | head -1); SOS=${SOS#*: }
case "$SOS" in
  0x00000000) ;;
  ''|0xffffffff) no "the card does not answer (C2PMSG_81: $(echo "$SEEN" | head -1))";;
  *) no "warm card (its secure OS already runs, C2PMSG_81=$SOS); shut the PC down (off, not a restart) and start it again";;
esac
bl_wait || no "the card's bootloader does not wait for us; shut the PC down (off, not a restart) and start it again"

echo "== timer: the PC switches itself off in 3 minutes unless navi31_up.sh cancels that =="
# audit fix: navi31_up.sh cancels with `killall shutdown`, which would take a shutdown that somebody else planned with it
pgrep -x shutdown >/dev/null 2>&1 && no "a shutdown is already planned (cancel it first: sudo killall shutdown)"
( $SUDO /sbin/shutdown -h +3 >/dev/null 2>&1 & )
timer(){ for _ in $(seq 1 25); do pgrep -x shutdown >/dev/null 2>&1 && return 0; sleep 0.2; done; return 1; }
if ! { timer && sleep 1 && timer; }; then   # twice: one that ends with an error is seen for a moment too
  $SUDO /usr/bin/killall shutdown 2>/dev/null; no "the timer did not start"; fi

# The first word to the kext's firmware buffer, still nothing for the card: it takes none when macOS' console, in the
# firmware's picture at VRAM 0, reaches the memory the start-up works in (5120x2880 does, 3840x2160 does not).
if ! out=$(P stage "$ZERO" 0 4 0 2>&1); then
  case "$out" in *0xe00002e2*) $SUDO /usr/bin/killall shutdown 2>/dev/null; no "the boot picture is too large (5120x2880?); boot with a smaller resolution";; esac
  die "the kext took no firmware ($(echo "$out" | tail -1))"; fi

# Audit fix: a PSP command that IOKit refused or whose fence never came back (status 0xffffffff, after the kext's 5 s)
# stops the bring-up there, as Linux's psp_cmd_submit_buf fails on a timeout. Before, every later command went to the hung
# PSP (5 s each) until the timer ended it mid-sequence. A nonzero PSP status alone is only logged, as Linux does.
psp_ok(){ case "$1" in *"kr 0x00000000"*) case "$1" in *"status 0xffffffff"*) return 1;; esac; return 0;; esac; return 1; }
psp_die(){ die "PSP $1 failed or timed out ($(echo "$2" | tail -1))"; }
L(){ local out; out=$(P loadfw "$@" 2>&1 | grep loadfw); echo "$out" | tee -a "${PHX_ROOT:-$HOME/gpu}/fwaddr.log"
     psp_ok "$out" || psp_die "LOAD_IP_FW (fw type $4)" "$out"; }
# The TMR size the PSP asks for: Linux takes it from the LOAD_TOC response (psp_load_toc: resp.tmr_size, psp_gfx_if.h
# struct psp_gfx_resp +16, the response being at +864 of the 1 KiB command buffer) and SETUP_TMR reserves that much
# (psp_tmr_init; the buffer is page-sized, amdgpu_bo_create_kernel). The kext keeps the command buffer in VRAM at
# ring + 0x4000 (PHX_PSP_CMD_REL) and clears it only when the next command is written, so it is read right after
# LOAD_TOC. A size the layout's TMR room holds is used, as Linux would; a bigger one stops the bring-up (it would
# reach towards fw_buf). An unreadable or zero answer keeps the reference XT's 0x1300000, which is what ran before.
# The line also goes to fwaddr.log: on a good bring-up the boot log keeps only the last lines of this script's output.
tmr_log(){ echo "$1" | tee -a "${PHX_ROOT:-$HOME/gpu}/fwaddr.log"; }
toc_tmr(){ local out v
  out=$(P vram "$(printf '0x%x' $((RING_OFF + 0x4000 + 864 + 16)))" 1 2>&1)
  v=$(echo "$out" | sed -n 's/^vram+0x[0-9a-fA-F]\{8\}: \([0-9a-fA-F]\{8\}\)$/\1/p' | head -1)
  if [ -z "$v" ] || [ $((16#$v)) -eq 0 ]; then
    tmr_log "TMR: no size in the LOAD_TOC response ($(echo "$out" | tail -1)); keeping $TMR_SIZE, the reference XT's"; return 0
  fi
  v=$(( (16#$v + 0xfff) & ~0xfff ))
  if [ $v -eq $((TMR_SIZE)) ]; then
    tmr_log "TMR: the PSP asks for $(printf '0x%x' $v) bytes (LOAD_TOC response), as on the reference XT"
  elif [ $v -le $((TMR_CAP)) ]; then
    tmr_log "TMR: the PSP asks for $(printf '0x%x' $v) bytes (LOAD_TOC response), not the reference XT's $TMR_SIZE: using the PSP's size, as Linux does"
    TMR_SIZE=$(printf '0x%x' $v)
  else
    tmr_log "TMR: the PSP asks for $(printf '0x%x' $v) bytes (LOAD_TOC response), more than the $TMR_CAP the VRAM layout keeps for it at 96 MiB"
    return 1
  fi; }

: > "${PHX_ROOT:-$HOME/gpu}/fwaddr.log"
echo "== PSP bootloader: KDB, SPL, SYS_DRV, SOS (offsets of the psp_v2 firmware layout) =="
# SPL: Linux sends the KDB once more under this command (psp_v13_0_bootloader_load_spl hands over psp->kdb), at every cold
# start of this chip, never the file's own SPL table (672 bytes at 265232), which this script used to send. As Linux now.
bl_load KDB     259344   5888 0x00080000
bl_load SPL     259344   5888 0x10000000
bl_load SYS_DRV    256 157584 0x00010000
bl_load SOS     157840  99200 0x00020000
for _ in $(seq 1 200); do case "$(reg 0x16091)" in 0x00000000|0xffffffff) ;; 0x*) SOS=up; break;; esac; sleep 0.01; done
P regs 0x16091 0x1607a 0x16080
[ "$SOS" = up ] || die "the sOS did not start"
echo "sOS up (Linux saw version 0x00310035)"
out=$(P psp create $RING_OFF 2>&1); echo "$out"; psp_ok "$out" || psp_die "ring create" "$out"
echo "== LOAD_TOC (from psp_13_0_0_sos.bin) =="
Q stage "$FW/psp_13_0_0_sos.bin" 257040 2304 $TOC_BUF
out=$(P raw 0x20 $TOC_MC_LO 0x80 0x900 0 0 0 2>&1); echo "$out"; psp_ok "$out" || psp_die LOAD_TOC "$out"
toc_tmr || die "the TMR does not fit"

echo "== load firmware =="
L "$FW/smu_13_0_0.bin" 256 261632 18 0x000000            # SMC (before SETUP_TMR, as Linux)
echo "== SETUP_TMR =="
out=$(P raw 0x5 $TMR_MC_LO 0x80 $TMR_SIZE 0x2 $TMR_PA_LO 0x0 2>&1); echo "$out"; psp_ok "$out" || psp_die SETUP_TMR "$out"
L "$FW/sdma_6_0_0.bin" 256 17408 71 0x040000              # SDMA_UCODE_TH0
L "$FW/sdma_6_0_0.bin" 17664 16896 72 0x050000            # SDMA_UCODE_TH1
L "$FW/gc_11_0_0_pfp.bin" 256 91488 87 0x060000           # CP_RS64_PFP
L "$FW/gc_11_0_0_me.bin" 256 174992 88 0x080000           # CP_RS64_ME
L "$FW/gc_11_0_0_mec.bin" 256 267008 89 0x0b0000          # CP_RS64_MEC
L "$FW/gc_11_0_0_pfp.bin" 91744 139264 90 0x100000        # CP_RS64_PFP_P0_STACK
L "$FW/gc_11_0_0_pfp.bin" 91744 139264 91 0x130000        # CP_RS64_PFP_P1_STACK
L "$FW/gc_11_0_0_me.bin" 175248 139264 92 0x160000        # CP_RS64_ME_P0_STACK
L "$FW/gc_11_0_0_me.bin" 175248 139264 93 0x190000        # CP_RS64_ME_P1_STACK
L "$FW/gc_11_0_0_mec.bin" 267264 139264 94 0x1c0000       # CP_RS64_MEC_P0_STACK
L "$FW/gc_11_0_0_mec.bin" 267264 139264 95 0x1f0000       # CP_RS64_MEC_P1_STACK
L "$FW/gc_11_0_0_mec.bin" 267264 139264 96 0x220000       # CP_RS64_MEC_P2_STACK
L "$FW/gc_11_0_0_mec.bin" 267264 139264 97 0x250000       # CP_RS64_MEC_P3_STACK
L "$FW/gc_11_0_0_mes_2.bin" 256 126016 33 0x280000        # CP_MES
L "$FW/gc_11_0_0_mes_2.bin" 126272 131072 34 0x2a0000     # CP_MES_DATA
L "$FW/gc_11_0_0_mes1.bin" 256 86912 81 0x2c0000          # CP_MES1 (KIQ)
L "$FW/gc_11_0_0_mes1.bin" 87168 131072 82 0x2e0000       # CP_MES1_DATA
L "$FW/gc_11_0_0_imu.bin" 256 66048 68 0x300000           # IMU_I
L "$FW/gc_11_0_0_imu.bin" 66304 66048 69 0x320000         # IMU_D
L "$FW/gc_11_0_0_rlc.bin" 25344 2560 20 0x340000          # RLC_RESTORE_LIST_GPM_MEM
L "$FW/gc_11_0_0_rlc.bin" 27904 36640 21 0x350000         # RLC_RESTORE_LIST_SRM_MEM
L "$FW/gc_11_0_0_rlc.bin" 64544 66048 26 0x360000         # RLC_IRAM
L "$FW/gc_11_0_0_rlc.bin" 130592 33280 48 0x380000        # RLC_DRAM
L "$FW/gc_11_0_0_rlc.bin" 163872 8704 25 0x390000         # RLC_P
L "$FW/gc_11_0_0_rlc.bin" 172576 12800 7 0x3a0000         # RLC_V
L "$FW/gc_11_0_0_rlc.bin" 256 25088 8 0x3b0000            # RLC_G

echo "== AUTOLOAD_RLC =="
out=$(P autoload 2>&1); echo "$out"; psp_ok "$out" || psp_die AUTOLOAD_RLC "$out"

# On a dGPU the SMU powers GFX up: Linux sent this right after AUTOLOAD_RLC (+745 ms), and the RLC autoload only
# completed afterwards. Tables go to our VRAM (+144 MiB driver table, +145 MiB tools table, MC 0x80_09xx_xxxx);
# the kext refuses DRAM addresses outside that window. `phxctl limits` = TransferTableSmu2Dram(1): the combo PPTable from PMFW.
S(){ SMU=$(P smu "$@" 2>&1); echo "$SMU"; echo "$SMU" | grep -q "(OK)" || die "SMU message $1 failed"; }
echo "== SMU init (Linux order) =="
S 0x03 0              # GetDriverIfVersion
S 0x02 0              # GetSmuVersion
S 0x0E 0x80           # SetDriverDramAddrHigh
S 0x0F 0x09000000     # SetDriverDramAddrLow
S 0x10 0x80           # SetToolsDramAddrHigh
S 0x11 0x09100000     # SetToolsDramAddrLow
out=$(P limits 2>&1) || die "the card's power table cannot be read: $(echo "$out" | tail -1)"; echo "$out"
case "$out" in *"NOT AS EXPECTED"*) echo "WARNING: the heat limits in this card's power table are not where an RX 7900 XTX has them";; esac
S 0x36 0              # RunDcBtc
S 0x06 0              # EnableAllSmuFeatures (Linux: ~135 ms)
S 0x0D 0; S 0x0C 0    # GetRunningSmuFeaturesHigh / Low
# The card's own protection has to be on before anything runs on it: THROTTLERS (bit 24), VR0HOT (28), FW_CTF (29, off at
# too much heat) and FAN_CONTROL (30), smu13_driver_if_v13_0_0.h. Low word on two RX 7900 XTX: 0x71ffffff.
low=${SMU##* }; case "$low" in 0x????????) ;; *) low=0;; esac
[ $(( low & 0x71000000 )) -eq $((0x71000000)) ] || die "the card's heat protection or fan control is not on (features low $low)"
echo "== wait for CP_STAT == 0 and RLC_RLCS_BOOTLOAD_STATUS bit 31 (Linux saw 0xc000001f) =="
ok=0
for i in $(seq 1 50); do
  out=$(P regs 0x21a0 0xee82)
  cp=$(echo "$out" | awk '/0x021a0/{print $2}'); bl=$(echo "$out" | awk '/0x0ee82/{print $2}')
  case "$cp $bl" in "0x00000000 0x"[89a-f]???????) ok=1; break;; esac
  sleep 0.1
done
echo "$out"
[ $ok = 1 ] || die "the RLC autoload did not complete"

echo "== RS64 program-counter setup (Linux gfx_v11_0_config_gfx_rs64, 33 writes from the trace) =="
Q wreg 0x0a900 0x00000000   # GRBM_GFX_CNTL pipe 0
Q wreg 0x030a4 0x00000c00   # CP_PFP_PRGRM_CNTR_START
Q wreg 0x030b9 0x0001c000   # CP_PFP_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000001   # GRBM_GFX_CNTL pipe 1
Q wreg 0x030a4 0x00000c00   # CP_PFP_PRGRM_CNTR_START
Q wreg 0x030b9 0x0001c000   # CP_PFP_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000000   # GRBM_GFX_CNTL
Q wreg 0x0a803 0x153c0000   # CP_ME_CNTL
Q wreg 0x0a803 0x15300000   # CP_ME_CNTL
Q wreg 0x0a900 0x00000000   # GRBM_GFX_CNTL pipe 0
Q wreg 0x030a5 0x00000c00   # CP_ME_PRGRM_CNTR_START
Q wreg 0x030d9 0x0001c000   # CP_ME_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000001   # GRBM_GFX_CNTL pipe 1
Q wreg 0x030a5 0x00000c00   # CP_ME_PRGRM_CNTR_START
Q wreg 0x030d9 0x0001c000   # CP_ME_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000000   # GRBM_GFX_CNTL
Q wreg 0x0a803 0x15300000   # CP_ME_CNTL
Q wreg 0x0a803 0x15000000   # CP_ME_CNTL
Q wreg 0x0a900 0x00000004   # GRBM_GFX_CNTL MEC pipe 0
Q wreg 0x0c900 0x00000c00   # CP_MEC_RS64_PRGRM_CNTR_START
Q wreg 0x0c938 0x0001c000   # CP_MEC_RS64_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000005   # GRBM_GFX_CNTL MEC pipe 1
Q wreg 0x0c900 0x00000c00   # CP_MEC_RS64_PRGRM_CNTR_START
Q wreg 0x0c938 0x0001c000   # CP_MEC_RS64_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000006   # GRBM_GFX_CNTL MEC pipe 2
Q wreg 0x0c900 0x00000c00   # CP_MEC_RS64_PRGRM_CNTR_START
Q wreg 0x0c938 0x0001c000   # CP_MEC_RS64_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000007   # GRBM_GFX_CNTL MEC pipe 3
Q wreg 0x0c900 0x00000c00   # CP_MEC_RS64_PRGRM_CNTR_START
Q wreg 0x0c938 0x0001c000   # CP_MEC_RS64_PRGRM_CNTR_START_HI
Q wreg 0x0a900 0x00000000   # GRBM_GFX_CNTL
Q wreg 0x0c904 0x400f0000   # CP_MEC_RS64_CNTL
Q wreg 0x0c904 0x40000000   # CP_MEC_RS64_CNTL

echo "== doorbells (Linux values; the GOP boot leaves them off) =="
# NBIO doorbell aperture, S2A doorbell routing (above the 1 MiB BAR5 window: indirect through
# BIF_BX0_PCIE_INDEX2/DATA2 = 0xe/0xf, as amdgpu_device_indirect_wreg), CP MEC/RB doorbell ranges.
IW(){ Q wreg 0xe "$(printf 0x%x $(( $1 * 4 )))"; Q wreg 0xf "$2"; }
Q wreg 0xde0 0x1                       # RCC DOORBELL_APER_EN
IW 0x507a40 0x30000007; IW 0x507a41 0x00057801; IW 0x507a42 0x3051001d
IW 0x507a43 0x3000000d; IW 0x507a44 0x40118809; IW 0x507a45 0x70118c0f
Q wreg 0x305c 0x0; Q wreg 0x305d 0x450     # CP_MEC_DOORBELL_RANGE_LOWER/UPPER
Q wreg 0x305a 0x458; Q wreg 0x305b 0x7f8   # CP_RB_DOORBELL_RANGE_LOWER/UPPER
P regs 0xde0 0x305c 0x305d 0x305a 0x305b

echo "== unhalt MEC (4 pipes) and ME, as Linux's last CP writes before MES start =="
Q wreg 0xc904 0x3c000000   # CP_MEC_RS64_CNTL: pipes 0-3 active, MEC_HALT clear
Q wreg 0xa803 0x01000000   # CP_ME_CNTL
P regs 0xc904 0xa803

echo "== state: CP_STAT, GRBM_STATUS, CP_ME_CNTL, CP_MEC_RS64_CNTL, IMU fw (expect 0x0b1f4b00) =="
P regs 0x21a0 0x2004 0xa803 0xc904 0xe068
echo "gfx up: the card runs at full power, the timer is armed"
