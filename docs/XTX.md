# Vermilion, XTX fork: what changed, what was checked, and how to try it

This is a fork of [leolivm/vermilion](https://github.com/leolivm/vermilion) at `9f138ed`. Upstream supports one board,
an RX 7900 XT with its two 1080p monitors. This fork does two things:

1. **It makes the stack less risky to install.** Upstream left several ways for an ordinary user process to read your
   screen or run code as root. Those are fixed here.
2. **It prepares it for the RX 7900 XTX.** The XTX is the same Navi 31 chip as the XT with nothing disabled.

**Nobody has run this fork on real hardware yet, including the person who made it.** Every change below was checked as
far as it can be checked without a Mac and a 7900 XTX. That covers compiling, the upstream test suites, and new tests.
It does not prove the stack runs on your machine. Read [What is still unknown](#what-is-still-unknown) before you start.

## What changed

### Security

| Upstream | This fork |
|---|---|
| `sysctl debug.phxshot` (the frame on your main monitor) was readable by **any** local user: a screen capture without the Screen Recording permission | root only, like `debug.phxfb1_shot` already was |
| `debug.nvaccel_h1dump`, `nvaccel_h1trace`, `phxfb1_sum` (frame dumps and samples of the second head) readable by anyone | root only |
| `debug.phxkey`: a virtual HID keyboard in the boot kext that types into the login window and any app | not built unless you ask for it (`PHX_VKBD=1 src/vermilion-boot/build.sh`) |
| The boot daemon (root) ran scripts out of `~/gpu`, which your user can write. Any program running as you could get root at the next boot (upstream's INSTALL.md said so) | Everything it runs lives in `/Library/Vermilion` (root-owned). The daemon checks this at every boot and refuses, like the kill switch, if a non-root user can change anything it runs |
| `phxctl` / `mesboot` in `/usr/local/sbin`, which Homebrew on an Intel Mac makes writable by your user | `/Library/Vermilion/sbin` |
| The mock test harness: if `mktemp` failed, it wrote its fake tools (a fake `sleep` that calls `/bin/sleep`, fake `sync`, `who`, `pgrep`, `killall`, ...) into `/bin` | every test suite refuses to run without a scratch directory |

### Kernel bugs found by the audit

A deep audit of upstream's two kexts found bugs that **any app using the GPU** could hit, by accident or on purpose:
the GPU or the kernel using memory that had already been freed (memory corruption or a kernel panic), and one app
wiring all of your RAM until the machine hangs. The critical and high ones are fixed here, each in its own commit.
The full report, with the ones still open, is kept in the project's private development notes.

| Finding | Upstream | This fork |
|---|---|---|
| K-01 | closing a GPU connection on one thread freed it while another thread was still using it | each call keeps the connection alive until it returns |
| K-02 | closing a connection could free buffers the GPU was still writing to | buffers are freed only after the GPU's page tables stop pointing at them, and a closed connection refuses every request |
| K-03 | a connection kept a pointer to its process without holding it, and used it after the process exited | the process is held until the connection goes away, and only it can share its own memory with the GPU |
| K-04 | a race could report GPU work as finished while it was still running, so its memory was freed under it | the check can no longer run ahead of the GPU (a randomized test of the race went from 1386 bad answers in 2 million to 0) |
| K-05 | with GPU present on, WindowServer's scanout buffers could be stretched over the GPU's own page tables | each scanout buffer stays inside its 8 MiB slot |
| K-06 | no limit on the RAM all GPU apps together could wire | at most half of your RAM for all apps, and at most 3/8 for any one app, so one app cannot starve the rest (WindowServer included); past that an allocation fails instead of the machine hanging |
| K-08 | an app that kept the GPU queue or all eight VMIDs busy made the next submission spin for 2 s holding the GPU lock, freezing every other GPU client (WindowServer included) | the wait sleeps with the lock released, so other apps keep working; the waiting submission still gives up after 2 s |
| K-11 | a TLB invalidation the GPU never acknowledged was ignored, so a submission could run on stale translations to memory already freed | a VMID whose invalidation was not acknowledged runs nothing until a retry is acknowledged; the submission is refused meanwhile |
| K-12 | a freed buffer's pages were released while the app's later GPU work could still reach them | the pages go only once that later work has finished, as Linux does |
| K-13 | with VCN on, a video job slower than 200 ms counted as finished, so its buffers could be freed under it | its buffers, page tables and VMID wait for the job; only fence waits stop waiting (a stuck VCN takes no new work), and graphics never waits for VCN |
| K-18 | the live EDID was read from the line the reference board wires to each connector; on a board wired differently macOS gets a 1080p fallback EDID for your monitor | in part: the line now comes from the board's connector table, so only that table needs another board's values; filling it from the card's VBIOS is not done (no tested way to read the VBIOS in the kext yet). Check: `ioreg -l \| grep phx-edid-live` should read `Yes` |
| K-07 | one app could take all 96 GPU contexts, or the whole page-table pool, leaving none for others (a restarted WindowServer included) | at most 16 contexts and half the page-table pool per app; past that its new mappings fail, not the others' |
| K-15, K-16, K-17, K-19 | low ones: an interrupt-ring stat read racing the ring being freed, unloading the kext leaving sysctls and a timer pointing at freed code, a lock made lazily without a lock, stat sysctls showing physical addresses to any user | fixed; the stats are root only |
| K-09, K-10, K-14 | smaller ones: running out of GPU contexts, a WindowServer check by name only, two out-of-bounds reads/writes in debug paths | fixed |

### Boot-path bugs found by the second audit

The second audit covered the boot daemon, the GPU start-up scripts and the Mesa patch. Its report is kept in the
project's private development notes.

| Finding | Upstream | This fork |
|---|---|---|
| F1 (critical) | if the GPU start-up failed or hung (the likeliest failure on a card it has never run on), its 3-minute safety reboot fired at every boot: the machine rebooted every few minutes, forever | a failed or unfinished start-up turns the GPU path off (`phxboot-off`), so the next boot is a normal one; delete that file to try again |
| F2, F3 | the "only root can change what root runs" check could be fooled by a symbolic link, and one step ran before it | links are refused, and the check runs first |
| F4 | nothing warned you when VT-d would block the GPU's memory access | a `WARNING: AppleVTD` line in the boot log |
| F5, F6 | PSP errors were ignored, and the 3-minute reboot could stay armed after a start-up that looked fine | the start-up stops at the first PSP error, and a reboot still armed counts as a failure |
| F7 | a file anyone can create in a temp folder could freeze the crash handler, so the fallback never happened | fixed |
| F8, F9 | the memory-clock pin took any number; the clock-gating script could leave part of the GPU in safe mode | values checked; safe mode always exited |
| F10 | a thread-safety slip in how the XTX's device entry is picked | fixed |

One behaviour change: if the machine reboots or shuts down during the first minute or two after boot (while the GPU
starts up), the next boot treats that as a failed start-up and turns the GPU path off. Wait for `done` in
`/var/log/phxboot.log` before rebooting, as INSTALL.md already says.

### RX 7900 XTX

| Piece | Upstream | This fork |
|---|---|---|
| Boot kext | matches PCI `1002:744c` (XT and XTX alike) and already names the XTX (revision `0xc8`) | unchanged |
| AMD firmware | the non-"kicker" Navi 31 files | unchanged: Linux amdgpu loads the same files for an XTX. Only device `0x744b` rev `0x00` and `0x7551` rev `0xc8` get kicker firmware, and only the 7900 GRE (rev `0xce`) gets `gc_11_0_0_rlc_1.bin` |
| RADV (Vulkan, under Metal) | one canned device: `navi31_xt` (84 CUs, 320-bit, 20 of 24 GL2 channels) | `patches/mesa/0018`: a `navi31_xtx` entry (96 CUs, 384-bit, 24 channels). Its values match upstream Mesa's own canned Navi 31 entry (`gfx1100`), a dump from a card with PCI revision `0xc8` and 96 CUs, i.e. an XTX. RADV picks it from the GPU's PCI revision in the IORegistry. Any other answer keeps `navi31_xt`, whose CU masks are a subset of the XTX's, so the worst case is an XTX described as an XT: RADV still enables every CU (`spi_cu_en` is all ones unless `AMD_CU_MASK` is set), but it reports 84 CUs and 20 GL2 channels, which makes it treat the L2 as not coherent with the render backends (extra cache flushes) |
| `mesboot` GART setup | the GC system aperture hard-coded from the XT's trace (20 GiB) | computed from the VRAM the GPU reports, like Linux does. On an XT it gives exactly the trace's value. On an XTX it covers all 24 GiB |

## How it was checked

All of this ran on Linux. No Mac, no GPU.

- **Both kexts compile** for `x86_64-apple-macos11` against [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK)
  with the same flags as `build.sh`. That's every translation unit, with and without `PHX_VKBD`, with no errors and no
  warnings. Nothing was linked: `ld64` only exists on macOS.
- **Upstream's mock suites pass on the changed scripts.** The macOS tools they call (PlistBuddy, plutil, md5, BSD
  sed) were shimmed:

  | Suite | Result |
  |---|---|
  | `run.sh` | 216/216 (166 upstream + 3 new `unsafe_*` + 22 `audit_*` scenarios: bring-up failure / hang / TERM, symlinks, the guard before the check, the hang dump, absent paths, links on the way, the kext, private temp dirs; + 25 `acl_*`: ACLs, audit F11) |
  | `b15test.sh` | 159/159 |
  | `m7test.sh` | 62/62 |
  | `dettest.sh` | 11/11 |
  | `wm144_guard_test.sh` | 16/16 |
  | Mutation runners: `b21guard`, `bootflags`, `wsprefs`, `watchsrv`, `relight`, `hotplug0` | every mutation caught |
  | Mutation runner: `bootrate` | 52/56, the same 4 misses as upstream (they need a register dump of the target) |
  | New `unsafe_mut.sh` | 43/43 (and `acl_test.sh`, where present, 421/421) |
  | New `upfail_mut.sh` (the bring-up mark) | 6/6 |
- **Patch 0018 applies with `git am`.** It was tested after 0016 on a stand-in `amdgpu_devices.c` with 0016's exact
  context. The darwin files it touches were rebuilt from patches 0001-0017. The new device entry compiles against
  Linux's `amdgpu_drm.h` structs, and its CU bitmap counts 96.
  **The Darwin code itself could not be compiled here:** that needs the macOS SDK. Its new IOKit call was checked only
  against stand-in declarations.
- **The `mesboot` aperture math was tested by itself.** It gives the XT's FB location exactly the XT trace's value
  (`0x00213fbf`) and gives a 24 GiB FB location `0x00217fbf`.
- **The XTX claims were checked against Linux's `amdgpu` source** (December 2026): the kicker firmware list, the
  per-revision firmware choices, and the absence of any XT/XTX difference in the GC 11.0.0, PSP 13.0.0, SMU 13.0.0 and
  DCN 3.2 code paths this stack replays.

## What is still unknown

- **Whether anything works on an XTX.** The bring-up replays a sequence Linux sent to *one* XT. The firmware and the IP
  blocks are the same on the XTX, and the VBIOS, memory dies and fuses do the rest. That is a well-founded guess, not a
  test.
- **The second monitor.** Upstream lights its second monitor (`phxboot-m7`) with register and DMUB command tables
  captured from Linux for *its* Acer, on *its* HDMI port, at 1080p. The capture tool isn't in the repository. Another
  monitor, resolution, port or board needs new captures, and nothing in this fork can make them for you.
  **Plan on one monitor.**
- **Your monitor's resolution and refresh rate.** The main monitor runs at the mode the GPU's firmware (GOP) picked at
  boot, and stays there. Upstream can only change head 0's refresh rate with tables made for its AOC monitor. A
  sub-1080p 60 or 75 Hz monitor fits easily in every buffer the driver uses (the GPU present slots are 8 MiB, enough
  for 1920x1080). Higher than 1080p would lose the GPU present path.
- **The things upstream already lists**: no sleep/wake, no audio over HDMI/DP, macOS Tahoe 26.7.1 only (the Metal
  plugin uses private interfaces of that build), FileVault untested.

## Licenses

Unchanged from upstream: code written for Vermilion is MIT. `src/vermilion-accel` and `src/metal-plugin` are under the
PolyForm Noncommercial License 1.0.0 (no commercial use), and the translator is LGPL-3.0-or-later. See `LICENSE`,
`NOTICE` and `LICENSES/`. Keep those files with any copy you pass on.

## What you give up to run it (unchanged from upstream)

- `amfi=0x80` (with AMFIPass) turns off library validation for every process. DRM video (Apple TV+, Netflix in
  Safari) stops working, and third-party apps never get a Microphone or Camera prompt.
- SIP is relaxed. `csr-active-config` `03 0A 00 00` is the reference machine's value. Upstream says its `0x800` bit
  (unauthenticated root) is only needed for the optional video decoder. Skip that decoder and you can leave the bit off.
- `ipc_control_port_options=0` weakens a kernel protection of task ports.
- The Metal plugin needs the `NVMTLDriver.bundle` skeleton (its `Info.plist` and resources) from NullMoth's NVIDIA
  driver package ([nullmoth/nvidia-macos-driver](https://github.com/nullmoth/nvidia-macos-driver); upstream used the
  bundle of NullMoth 2.4.1, INSTALL.md 5.2). Only the skeleton is used: the executable inside is replaced by the one
  you build. It isn't in this repository.

## Trying it on an Intel Core i9-14900K + B760 + RX 7900 XTX

1. **Get a plain macOS working first**, without Vermilion, following the Dortania OpenCore guide for Alder/Raptor Lake.
   Turn the iGPU off in the BIOS: the UHD 770 has no macOS driver. Use SMBIOS `MacPro7,1` with RestrictEvents, a
   generated serial, and Above 4G decoding + Resizable BAR on, CSM off. Install **macOS Tahoe 26.7.1** from a full
   installer of that exact version, and turn automatic updates off. macOS 27 needs Apple silicon, so Tahoe is the last
   macOS for this machine anyway. It boots on the firmware framebuffer: slow, no Liquid Glass. That's expected.

   **Two Intel-specific must-haves.** Upstream's development began on an AMD Phoenix machine, and macOS has no IOMMU
   driver for AMD, so the first one never came up there:
   - **VT-d off in the BIOS, or `Kernel > Quirks > DisableIoMapper = true`.** The kexts hand the GPU raw physical
     addresses of system memory (`getPhysicalSegment(..., kIOMemoryMapperNone)` everywhere: page tables, the IH ring,
     every buffer). With an active Intel IOMMU in macOS, those DMAs would be blocked: GPU faults or a hang.
     `ioreg -l | grep -c AppleVTD` must print 0 (the boot daemon logs a `WARNING: AppleVTD` line otherwise).
   - **A 256 MiB (or larger) VRAM window.** Keep Above 4G decoding on. After the first boot with the kexts,
     `ioreg -l | grep phx-bar0-len` must show `0x10000000` or more: the kexts use VRAM up to 240 MiB through it
     (firmware, rings, then the GPU page tables at 164-240 MiB), and RADV's CPU-visible VRAM budget is 256 MiB.
     Upstream measured 256 MiB on an XT and an XTX with Resizable BAR on.
     If yours is smaller, don't arm the desktop: check Resizable BAR and OpenCore's `ResizeAppleGpuBars` (leave it -1).
2. **Build on that machine.** Install the Command Line Tools, Homebrew (`brew install meson ninja glslang`), Rust
   (rustup) and `python3 -m pip install --user mako pyyaml markupsafe packaging`. Then, in the repository:

   ```sh
   scripts/build/all.sh --check   # lists anything still missing, changes nothing
   scripts/build/all.sh           # fetches MacKernelSDK, Mesa f5cb8ee0 (+ patches 0001-0018) and the AMD firmware, builds everything
   ```

   Everything lands in `build/`. The single scripts in [BUILD.md](BUILD.md) still work one by one. `all.sh` was
   tested here only with stand-ins for the macOS tools and for each component build (the order, the checks, what it
   fetches and when it stops). Its first real run will be yours.
3. **Install** following [INSTALL.md](INSTALL.md). Sections 6 and 7 now use `/Library/Vermilion`.
4. **Pick the monitor and its resolution in OpenCore.** Connect only the monitor you want macOS on while you set this
   up: the GPU firmware (GOP) lights one display at boot, and that is the one Vermilion drives. In `config.plist`, set
   `UEFI > Output > Resolution` to `Max` (or your monitor's native size, e.g. `1600x900`). OpenCore then asks the GOP
   for that resolution before macOS starts, and that is the mode you keep: there is no mode switching on this path,
   and the refresh rate is whatever timing the GOP uses for it (usually 60 Hz, even on a 75 Hz monitor).
5. **First boot: one monitor connected.** Set only the flags `phxboot-sdma`, `phxboot-cg` and `phxboot-uclk` (`456`),
   as root. Leave the `m7`, `aoc`, `b15`, `dispovr`, `hotplug` and `dpwatch` flags off: they are tuned to upstream's
   monitors.

   ```sh
   sudo touch /Library/Vermilion/phxboot-sdma /Library/Vermilion/phxboot-cg
   echo 456 | sudo tee /Library/Vermilion/phxboot-uclk
   ```
6. **Check the XTX-specific parts** after `done` shows up in `/var/log/phxboot.log`:
   - `ioreg -l | grep '"model"'` names an `AMD Radeon RX 7900 XTX`.
   - `sudo /Library/Vermilion/sbin/phxctl regs 0x28dd 0x28de` (the GC system aperture, read-only) shows
     `0x00200000` and `0x00217fbf`. An XT would show `0x00213fbf`.
   - `/Library/Vermilion/metaltest` prints `Metal devices: 1` and `COMPUTE RESULT: 4096/4096 correct`.
7. **Turn on the accelerated desktop** (INSTALL.md 8.2) only after step 6 looks right. If the desktop attempt fails,
   the daemon falls back to the firmware framebuffer on the next boot. If the **bring-up** itself fails (or the box
   hangs or goes down during it), `bringup_navi31.sh` may still reboot the box once (its 3-minute PSP watchdog), and
   the daemon sets the kill switch `/Library/Vermilion/phxboot-off`, so the next boot does not try again: the log
   says `bring-up FAILED` or `previous bring-up did not finish`; remove the kill switch to retry.
   `sudo touch /Library/Vermilion/phxboot-off` (or `-phxbringupoff` in boot-args) turns the GPU path off.

Keep a copy of your working EFI on a USB stick through all of this.
