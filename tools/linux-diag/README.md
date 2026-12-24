# What Linux sees and does on your card

Two scripts for a Linux session on the PC with the Radeon: `xtx-linux-diag.sh` collects what the driver knows (read-only),
`xtx-display-record.sh` records how it lights your monitors.

## What Linux sees: `xtx-linux-diag.sh`

Some of the open work on this fork needs facts only your own hardware has: which connector your monitor is on and what
its EDID says, the mode the GPU firmware (GOP) lights, the size of the PSP's trusted memory region (TMR) on an RX 7900
XTX, the firmware versions the card runs. Linux's `amdgpu` driver knows all of that. This script writes it down.

### Running it

1. Boot a Linux live USB (Ubuntu 24.04 or newer works: it ships `amdgpu`, the AMD firmware, `lspci` and `python3`) on
   the PC with the RX 7900 XTX. Connect the monitors the way you use them.
2. Get this file onto the live session (a USB stick, or download it from the repository) and run:

   ```sh
   sudo bash xtx-linux-diag.sh
   ```

3. It prints a summary and writes `xtx-diag-<date>.tar.gz` next to it. Keep that file: it's what to attach when you
   report results.

Optional: `sudo apt install edid-decode` before running it adds a decoded copy of each EDID.

### What it does and does not do

It only reads. Nothing is written to sysfs or debugfs and nothing is loaded. Some `amdgpu` debugfs files *act* when they
are read (`amdgpu_gpu_recover` resets the GPU, `amdgpu_test_ib` runs a test, `amdgpu_evict_vram` evicts memory), so the
script reads only the files on its fixed lists, never a whole directory. The one change it can make: if debugfs is not
mounted at `/sys/kernel/debug`, it mounts it there, as most distributions already do.

The archive contains, for each AMD display device (`<pci>` is its PCI address with `-` for `:`, e.g. `0000-03-00.0`, so
it can be written to and unpacked on a Windows drive):

| Where | What |
|---|---|
| `summary.txt` | the facts below, one screen |
| `<pci>/pci/` | PCI revision (XTX = `0xc8`), IDs (the subsystem vendor is the board partner), BAR sizes, `lspci -vvv` |
| `<pci>/sysfs/` | VBIOS version, VRAM size and its CPU-visible part, the DPM clock tables, temperatures and power |
| `<pci>/conn/<connector>/` | status, the mode list, the EDID (raw, and decoded with `edid-decode`) |
| `<pci>/debugfs/` | firmware versions (`amdgpu_firmware_info`), the VBIOS and IP-discovery images, the DRM atomic state (which connector is on which CRTC, at which mode), the display hardware state log (OTG timings, link encoders), per-connector DP link and PHY settings |
| `kernel.log` | the kernel's lines about `amdgpu`, DRM, the firmware framebuffer (the GOP's mode: `efifb: mode is ...`; the TMR: `reserve 0x... for PSP TMR`), VGA arbitration and the card's own PCI lines (its BARs) |
| `errors.txt` | everything it looked for and could not read |

Privacy: the EDIDs include your monitors' serial numbers, and the VBIOS image is your card's. The VGA-arbitration
lines of the kernel log name your other graphics devices (an iGPU, if it is on). Nothing else about you, your network
or other hardware is collected.

With Secure Boot on, the live kernel runs in lockdown mode and may refuse some debugfs files: `errors.txt` lists what
could not be read. The rest is still worth sending; turning Secure Boot off for the live session gets the remainder.

## How Linux lights your monitors: `xtx-display-record.sh`

Lighting a second monitor on macOS means doing what Linux does, for exactly your monitors on exactly your connectors.
This script writes that down: every register AMD's driver writes and every command it gives the card's display controller
while a monitor comes on. It needs a running Linux desktop on the card (installed or live), with all monitors on:

```sh
sudo bash xtx-display-record.sh
```

It takes about half a minute. One monitor after the other goes dark for a few seconds and comes back, as if you had pulled
its cable; windows may move. The result is `xtx-display-<date>.tar.gz`.

It writes nothing to the card. It uses the kernel's own tracing and `trigger_hotplug`, amdgpu's own switch for "this monitor
was unplugged", and cleans up behind itself, also when you stop it half-way. The archive holds connector names, modes,
register numbers and values, and amdgpu's display state log. It has no EDID and no serial numbers.

## Testing the scripts

`bash tools/linux-diag/test.sh` runs both against fake sysfs, debugfs and tracing trees (no GPU, no root). The files that act
when read are planted there with a marker that must never reach the output, next to FIFOs that would hang a careless reader.
