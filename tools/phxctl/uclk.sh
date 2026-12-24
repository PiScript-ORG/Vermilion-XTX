#!/bin/sh
# SPDX-License-Identifier: MIT
# uclk.sh levels | pin <MHz> | unpin | show  (on the box, kext >= b71; run with sudo or sudo -n inside): memory clock
# (PPCLK_UCLK = 2) DPM limits through the SMU (smu_v13_0_0_ppsmc.h). UCLK switches under GPU load underflow the
# display; Linux pins UCLK (hard min) when the display cannot take a switch. `pin` sets the hard minimum, `unpin` sets it
# back to 0 (PMFW default). `levels` prints the DPM table (GetDpmFreqByIndex; index 0xff = level count). PHXCTL overrides the
# phxctl path.
P=${PHXCTL:-${PHX_ROOT:-$HOME/gpu}/phxctl.bin}
smu() { sudo -n "$P" smu "$1" "$2"; }
case "${1:-}" in
  levels) smu 0x1f $(( (2 << 16) | 0xff )); i=0; while [ $i -lt 4 ]; do smu 0x1f $(( (2 << 16) | i )); i=$((i + 1)); done ;;
  pin) m=${2:?MHz}
       # audit fix: the argument is (PPCLK_UCLK << 16) | MHz: a value above 0xffff ran into the clock id (99999 = an FCLK
       # hard min of 34463 MHz) and a leading 0 made it octal (0456 = 302 MHz)
       case "$m" in ''|0*|*[!0-9]*) echo "uclk.sh pin: '$m' is not a MHz value" >&2; exit 2 ;; esac
       # the cards' top level is 1249 MHz; the kext (b128) refuses more than 1300 too
       [ "${#m}" -le 5 ] && [ "$m" -le 1300 ] || { echo "uclk.sh pin: $m MHz is out of range (1300 at most)" >&2; exit 2; }
       smu 0x1b $(( (2 << 16) | m )) ;;
  unpin) smu 0x1b $(( 2 << 16 )) ;;
  show) SMU_CLOCKS=1 sudo -n -E python3 "${PHX_ROOT:-$HOME/gpu}/smumetrics.py" "${2:-4}" 0.5 ;;
  *) echo "usage: uclk.sh levels | pin <MHz> | unpin | show [n]" >&2; exit 2 ;;
esac
