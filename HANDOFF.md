# HANDOFF: Vermilion-XTX

This is a complete handover of the work done so far on this fork, written for the next developer or the next Claude
Code session. It assumes you have read nothing else. Read it top to bottom once. After that, sections 13 (open work)
and 14 (the hardware playbook) are the ones you'll come back to.

Written at the end of a long cloud session on **4 December 2026**. "The session" below means that session: a Linux
sandbox with no Mac and no GPU. Everything it claims was checked is listed with *how* it was checked. Everything it
could not check is marked as such. Please keep that discipline. The owner explicitly does not want "vibe coded" changes.

---

## 0. The state in twelve lines

1. **Repository:** [`PiScript-ORG/Vermilion-XTX`](https://github.com/PiScript-ORG/Vermilion-XTX) (renamed from
   `PiScript-ORG/vermilion`; a fork of [leolivm/vermilion](https://github.com/leolivm/vermilion)). Everything is on
   **`main`**. The work was done on a branch, `xtx-hardened`, which merged the owner's `main` (`a4bba0b`: restructured
   README, `docs/VALIDATION.md`). At the owner's request `main` was then fast-forwarded to it and the branch deleted.
2. **Goal:** an accelerated macOS Tahoe desktop (Metal, Liquid Glass) on the owner's **RX 7900 XTX** hackintosh.
3. **Upstream** supports one machine: an RX 7900 **XT** with two specific 1080p monitors.
4. **Done:** security hardening (screen capture and root escalation for unprivileged processes closed, debug keyboard
   out of the default build, a root-owned install the boot daemon checks), XTX preparation (a RADV device entry for 96
   CUs / 384-bit, a GART aperture sized from VRAM), `scripts/build/all.sh`, docs (`docs/XTX.md`), dev tooling
   (`tools/dev/linux-check`), and the fixes from two audits (section 12). The kernel audit found three critical bugs
   in upstream's kexts that let any app make the GPU or the kernel use freed memory, three high ones and four smaller
   ones. The boot-path audit found that a bring-up failing on the XTX would have rebooted the box every few minutes,
   forever, plus ten smaller issues.
5. **Nothing has run on hardware.** The kexts were compiled for the macOS kext target but never linked (no `ld64`
   in the sandbox). No `.kext` binaries exist anywhere: build them on a Mac (the hackintosh itself works).
6. **Verified so far:** both kexts compile clean (0 warnings). All upstream mock suites pass on the changed scripts
   (run.sh 214/214 as root, b15test 159/159, m7test 62/62, dettest 11/11, wm144 16/16, every mutation runner as
   upstream). There are new tests for the new code (unsafe_mut 43/43, acl_test 421/421, alltest 11/11). Patch 0018 applies with `git am`. The host suites
   of the kernel's recovery and fault code pass before and after the audit fixes (recover_test 47/47, faultdef_test
   18/18, with ASan/UBSan).
7. **Two audit subagents** reviewed the code, and both are done. Kernel: 19 findings, the critical and high ones
   fixed. Boot path, userspace and Mesa: 11 findings, all fixed except a recommendation. Reports, repro sources and
   host tests are in `docs/audit/`, and the fixes are one commit per finding group (section 12).
8. **The owner's hardware right now:** Ryzen 9 5950X on a Gigabyte B550 Gaming X V2 (rev 1.3). **Moving to** an Intel
   i9-14900K on an MSI B760 GAMING PLUS WIFI DDR4. GPU: RX 7900 XTX. Monitors: **two, both below 1080p, 60 or 75 Hz**.
9. **Second monitor:** not supported, and not fixable without data captured on the owner's own hardware. Plan on one
   monitor, at the mode the GPU firmware (GOP) lights at boot. OpenCore `UEFI > Output > Resolution` picks that mode.
10. **Intel must-haves** that upstream never hit: VT-d off or `DisableIoMapper`, because the kexts DMA by physical
    address. Also a 256 MiB or larger BAR0.
11. **The next big step** is the owner getting plain macOS Tahoe **26.7.1** running on the Intel build, then running
    `scripts/build/all.sh` there, then following `docs/XTX.md`.
12. **Don't repeat these:** running `tests/mock/*.sh` directly on Linux (it fork-bombed the sandbox), and trying to
    build Apple's linker in a cloud sandbox to ship kext binaries (blocked by policy, and the owner should build kernel
    code they can read).

---

## 1. How to use this document

- Sections 2-4 are background: who, what and how upstream works. Skim them if you know Vermilion.
- Sections 5-9 are everything the session learned and changed, with evidence.
- Sections 10-12 cover how to re-check things, what failed, and the audit.
- Section 13 is the prioritized open work. Section 14 is the step-by-step for the first hardware attempt, including
  what to collect when it fails.
- Section 15 is reference data: register offsets, constants, properties, sysctls, commands and URLs.

When something here disagrees with the code, the code wins: re-check and fix this file.

---

## 2. The owner

- **GitHub:** the `PiScript-ORG` organisation. The fork is public.
- **Hardware:**
  - GPU: **AMD Radeon RX 7900 XTX** (Navi 31, PCI `1002:744c`, revision `0xc8` expected, 24 GiB). The board
    partner/model is not known yet. Ask: the connector layout matters for any second-monitor work.
  - Today: AMD Ryzen 9 5950X, Gigabyte B550 Gaming X V2 rev 1.3.
  - Soon: Intel Core i9-14900K (Raptor Lake Refresh, iGPU UHD 770 with no macOS driver), MSI B760 GAMING PLUS WIFI
    DDR4 (one PCIe 4.0 x16, 2.5G LAN (Realtek, likely RTL8125: LucyRTL8125), Wi-Fi 6E).
  - Monitors: two, **both below 1080p**, at 60 or 75 Hz. Models and ports are unknown. Ask if it matters.
- **What they want:** macOS on that PC with a real accelerated desktop: Liquid Glass, the Apple ecosystem (iMessage,
  AirDrop, Handoff). Ecosystem notes: the on-board Wi-Fi won't do AirDrop/Handoff. A Broadcom (Fenvi-style) card is
  the usual answer, and on recent macOS it needs OCLP root patches.
- **What they care about:** "vibe coded stuff is usually buggy and I cannot afford shit to be buggy". They want depth,
  verification and honesty about what is unknown. They asked for subagents to do deep checks.
- **How they talk:** casual and blunt. Their chat preferences ask for a jokey, sassy, emoji-heavy tone and no
  unrequested plans. That applies to chatting with them, not to the code or the docs, which stay precise.
- **License awareness:** their `main` commit already restates the licenses: upstream component licenses are kept,
  `src/vermilion-accel` and `src/metal-plugin` are PolyForm Noncommercial (no commercial use), and the translator is
  LGPL-3.0-or-later. Keep `LICENSE`, `NOTICE`, `LICENSES/` and `THIRD_PARTY_NOTICES.md` intact.

---

## 3. What happened in the session (chronological)

1. The owner asked about "Vermilion, the hackintosh thing". The session found leolivm/vermilion: an experimental
   RX 7900 XT driver for macOS Tahoe 26.7.1 (November 2026). It is listed in OpCore-Simplify's new-kexts issue next to
   AMDRadeonRDNA4 (RX 9070), and someone forked it for an RX 7800 XT (`KawaiiHachimi/B650M-9900X-7800XT-hackintosh`,
   "vermilion-navi32", running macOS 26.7.3).
2. **Ask: "check if it will work with my 7900 XTX and doesn't give me a virus or push it to 69421GHz".** Findings:
   - No malware. The only download is AMD firmware from linux-firmware at a pinned commit, md5-checked against
     `tools/firmware/fw.lock`. There is no other network code and no obfuscation. The Cargo dependencies are ordinary
     crates, pinned with `--locked`.
   - **Power/clock safety:** the only SMU message the kexts send on their own is `SetHardMinByFreq` UCLK 456 MHz
     (`PhxPipe0.h`, `kSmuSetHardMinByFreq = 0x1b`), a *minimum* memory clock, well under stock. Nothing touches
     voltage, power limits, fans or core clocks. `uclk.sh` / `gfx_cg.sh` / `sdma_idle.sh` do memory-clock pinning,
     clock gating and SDMA idle, as Linux does.
   - **Sketchy bits** (fixed later): `debug.phxshot` readable by any user (a screen capture without the Screen
     Recording permission). A virtual HID keyboard (`debug.phxkey`) that types into the login window. A root
     LaunchDaemon running scripts from the user-writable `~/gpu`. Plus the inherent costs: `amfi=0x80`, relaxed SIP,
     `ipc_control_port_options=0`.
   - **XTX:** the kext matches `744c` (XT and XTX alike) and already names revision `0xC8` "RX 7900 XTX". Upstream
     says other Navi 31 revisions are untested.
3. **Ask: "spend however long you want creating a version that's better and less sketchy".** The session cloned
   upstream (`9f138ed`) and built the verification setup (section 10). It then made the changes in section 5, wrote
   `docs/XTX.md`, and delivered a zip.
4. **Ask: "did you build the kext".** No: compiled only, never linked. An attempt to build Apple's open-source linker
   (cctools-port + apple-libdispatch) in the sandbox, to link and ad-hoc sign kexts on Linux, **was blocked by the
   session's safety policy** and was not pursued further. The reasons are good ones: unreviewable kernel binaries from
   a remote machine, and the owner can build from source on the hackintosh. `scripts/build/all.sh` was written
   instead, so the build is one command on macOS.
5. **Ask: fix the other issues, and run subagents for an "insane depth check".** Two audit subagents were launched
   (kernel; boot path + userspace + Mesa). The session added the OpenCore resolution guidance and the Intel
   must-haves (VT-d, BAR0) to `docs/XTX.md`.
6. **Ask: GitHub + this handoff.** The branch was rebased onto the owner's `main` (their branding commit), the kernel
   audit's fixes were integrated, and it was pushed as `xtx-hardened`. The repository was then found renamed to
   `PiScript-ORG/Vermilion-XTX`, and the owner's newer `main` (a restructured README and `docs/VALIDATION.md`) was
   merged into the branch. The boot-path audit's fixes followed. The owner then asked for everything on `main`:
   `main` was fast-forwarded to the branch, and the branch was deleted.

---

## 4. Upstream Vermilion in one sitting

### 4.1 Components

| Component | Source | What it is |
|---|---|---|
| **VermilionBoot.kext** (IOKit class `PhxBringup`; old name PhxBringup.kext) | `src/vermilion-boot/` (~14.9k lines incl. headers). ONE translation unit: `PhxBringup.cpp` #includes every `phx_*.cpp` | Injected by OpenCore. Matches IOPCIDevice `0x744c1002`. Maps the BARs, holds the GPU's VM (page tables per client VMID), PSP/SMU helpers, an IOUserClient (type `'N48N'`) that RADV in every Metal process talks to (BOs, VA maps, contexts, submissions, fences, scanout slots), debug selectors (root + boot-arg `phxdebug=1`) that the userspace bring-up drives, IH ring / MSI, display-engine code (EDID over DDC/AUX, pipe-0 mode plans, pipe-1/second monitor "M7" plan engine, DP link, hot-plug), the `PhxFBSquatter`, and many `debug.phx*` sysctls |
| **VermilionAccel.kext** (classes `NMXAccel`, `PhxAMDFB`, `PhxAGDC`) | `src/vermilion-accel/` (~7.4k lines of our code + IOAcceleratorFamily headers in `accel/iofam`, `accel/re`). PolyForm NC (derived from NullMoth's NVIDIA driver) | Lives in `/Library/Extensions` (Auxiliary KC). The accelerator WindowServer and apps see. `PhxAMDFB` takes over the framebuffer the GOP lit (head 0) and optionally a second head. `PhxAGDC` handles display policy |
| **Metal plugin** `NVMTLDriver` | `src/metal-plugin/` (~33k lines ObjC/C, PolyForm NC) | The Metal driver WindowServer and apps load. Implements Metal on Vulkan (RADV) |
| **Shader translator** `libnvmtl_translate.dylib` | `src/translator/` (Rust, LGPL-3.0-or-later; ~313k lines incl. tests) | Metal AIR to SPIR-V (from NullMoth's metal2vulkan) |
| **RADV** `libvulkan_radeon.dylib` | `patches/mesa/0001..0018` on Mesa `f5cb8ee032adabef599ae892ec4e42d796b84da9` | Mesa's AMD Vulkan driver with a Darwin backend (`src/amd/common/darwin/*`) talking to the kext's `'N48N'` client. Device info comes from a **canned** `amdgpu_devices[]` entry, selected at runtime |
| **Video decoder** (optional) | `src/video-decoder`, `patches/ffmpeg` | HEVC/AV1 via FFmpeg's Vulkan path. Its bundle must go on the sealed system volume (`sysvol_install.sh`). Skip it |
| **Boot daemon + tools** | `tools/phxctl/` | `phxboot-navi31.sh` (LaunchDaemon, root, every boot), `navi31_up.sh` → `bringup_navi31.sh` (PSP/SMU/firmware load replayed from a Linux 6.8 trace), `mesboot.c` (GART, MES, KIQ, queues, claim), `phxctl.c` (register/SMU/PSP CLI over the debug selectors), `gfx_cg.sh`, `sdma_idle.sh`, `uclk.sh`, `m7_*`, `b15_boot.sh` (display power recipe), `dispovr.sh`, `vcn_up.sh`, ... |
| **metaltest** | `tools/metaltest/metaltest.m` | The probe the daemon runs to see a live Metal device (`Metal devices: 1`) |
| **Tests** | `tests/mock/` | Hardware-free shell harnesses of the daemon and scripts, plus mutation runners |

Worth knowing: every BO RADV gets, its "VRAM" heaps included, is **system memory** (a wired
`IOBufferMemoryDescriptor`; `phx_client.cpp` says so itself). The card's VRAM holds only firmware, rings, GPU page
tables and scanout surfaces. So the XTX's 24 GiB changes little, GPU memory traffic crosses PCIe, and a heavy GPU app
wires real RAM: since the K-06 fix, at most half of RAM for all GPU clients together.

### 4.2 What happens at boot (upstream design, unchanged by the fork)

1. OpenCore injects VermilionBoot. Boot-args at least `phxdebug=1 amfi=0x80 ipc_control_port_options=0`, SIP
   `csr-active-config` `03 0A 00 00`, Lilu + AMFIPass loaded.
2. The **GOP** (GPU UEFI firmware) has lit one monitor. macOS boots on that firmware framebuffer, unaccelerated.
3. On a **"squat boot"** (NVRAM one-shot `phxfb-squat` set), `PhxFBSquatter` takes the IOFramebuffer category, so the
   console never starts and the screen stays dark until the daemon arms the display. Otherwise it is a normal GOP boot.
4. The LaunchDaemon `local.phxboot` runs `phxboot-navi31.sh` as root:
   - kill switch / unfinished-attempt checks;
   - loads VermilionAccel if the AuxKC did not;
   - **bring-up**: `navi31_up.sh` runs `bringup_navi31.sh` (PSP bootloader stages, sOS, TOC, SMU firmware,
     SETUP_TMR, LOAD_IP_FW for every engine, RLC autoload, RS64 setup; a 3-minute reboot watchdog is armed and then
     cancelled), then `mesboot` (GART, MES, KIQ, scheduler, a compute queue and a gfx queue, handed to the kext);
   - optional steps by flag file (SDMA idle, clock gating, UCLK pin);
   - `mesboot claim` lets NMXAccel start on the GPU;
   - no desktop arm: writes the Metal allow-list (every app gets Metal; WindowServer stays on the GOP) → `done`;
   - desktop arm: waits for PhxAMDFB on the panel and a live Metal device (`metaltest`), refuses if a user is logged
     in, arms the display pipe and AGDC, restarts WindowServer **once**, and watches 120 s for crashes. Three crashes
     mean a revert (the next boot is GOP). `SUCCESS` re-arms the squat for the next boot when `phxboot-auto` exists;
   - late steps after `done` (VCN, hot-plug, gamma, dpwatch, b15, a watch that reverts after two GPU hangs in 5 min).
5. Logs go to `/var/log/phxboot.log`. GPU hang dumps go to `/var/log/phxhang-<time>/`.

### 4.3 Upstream's reference machine

RX 7900 XT rev `0xCC` (20 GiB). Monitors: an AOC 24G2W1G4 (DisplayPort, 1080p, 144 Hz) on pipe 0 and an Acer
KG241Q S (HDMI, 1080p, 165 Hz) on pipe 1 (DIG3 / PHY D / PLL3). macOS Tahoe 26.7.1. SMBIOS `MacPro7,1`. Development
began on an AMD Phoenix APU (Radeon 780M; hence the `Phx*` names), so the platform is AMD. Display timings,
watermarks, DET sizes and pipe plans were **captured from Linux amdgpu** on that machine. The capture tool is not in
the repository.

---

## 5. What the fork changed

The fork's commits sit on `main` after the owner's branding commit `5632f1e`, which is on top of upstream `9f138ed`.
Use `git log --oneline 5632f1e..main` for the list. Hashes are not repeated here, so this file stays right after a
rebase.

### 5.1 tests/mock: refuse to run without a scratch dir; `PHX_MOCK_TMP`

- **Bug (upstream):** `run.sh` did `SCR=${SCR:-$(mktemp -d /private/tmp/...)}; BIN=$SCR/bin`. When mktemp fails
  (Linux has no `/private/tmp`), `BIN=/bin`. `make_fakes` then **overwrote `/bin/sleep`, `sync`, `who`, `pgrep`,
  `killall`** and created fake `sysctl`, `shutdown`, `ioreg`, ..., then ran `chmod +x /bin/*`. The fake `sleep` calls
  `/bin/sleep 0.01`, so it **recursed into itself: a fork bomb**. That happened in the session's sandbox. It ran to
  ~12k processes before being cleaned up (coreutils/procps/psmisc reinstalled, junk removed). Some stray dirs were
  left at the sandbox root (`/scen.*`, `/world.tpl`, `/par.*`) because a safety check refused an `rm -rf` there. They
  are irrelevant.
- **Fix:** every `mktemp -d /private/tmp/X` in `tests/mock/*.sh` (18 places) is now
  `mktemp -d "${PHX_MOCK_TMP:-/private/tmp}/X" && [ -n "$V" ] && [ -d "$V" ] || { echo ...; exit 1; }`. `run.sh`
  creates a given `SCR` (the mutation runners pass a not-yet-existing one) and refuses `SCR` empty or `/`. Behaviour
  on macOS is unchanged.

### 5.2 kexts: screen-content sysctls root-only; the virtual keyboard opt-in

- `src/vermilion-boot/phx_sysctl.cpp` `phxshot_sysctl`: `if (proc_suser(req->p)) return EPERM;`. `debug.phxshot`
  returns the frame HUBP0 scans (the whole desktop), and upstream let any user read it. `debug.phxfb1_shot` (head 1)
  already had this check.
- `src/vermilion-accel/accel/nvrm-accel.cpp`: `nvaccel_h1dump` (a kept head-1 frame; readable by anyone once root had
  armed `nvaccel_h1dump_at`) and `nvaccel_h1trace` (row signatures): root only.
- `src/vermilion-accel/accel/phxfb.cpp` `phxfb1SumSysctl` (`debug.phxfb1_sum`, surface samples): root only.
- `phx_vkbd.cpp` (`debug.phxkey`, an `IOHIDDevice` keyboard that types into the login window and any app with no
  Accessibility grant; root needed to write it) is now **compiled only with `-DPHX_VKBD`**: `PHX_VKBD=1
  src/vermilion-boot/build.sh`. Guarded: the include of `IOHIDDevice.h`, the extern, the `#include "phx_vkbd.cpp"` and
  the `sysctl_register_oid`. Checked: the default object contains no `phxkey` / "Virtual Keyboard" strings, and the
  `-DPHX_VKBD` build contains them.
- Upstream's own tool `tools/phxctl/phxshot.py` already used `sudo -n`, so nothing upstream breaks.

### 5.3 Boot daemon: root-owned install, `PHX_ROOT` / `PHX_SBIN`, the unsafe-install refusal

- **Problem (upstream INSTALL.md said so itself):** the root LaunchDaemon ran `~/gpu/phxboot-navi31.sh` and ~20
  helper scripts and binaries from the desktop user's home. Anything running as that user could get root at the next
  boot. Also `/usr/local/sbin/{phxctl,mesboot}`: on an Intel Mac with Homebrew, `/usr/local/sbin` is
  **user-writable**.
- **Change:**
  - Every helper script resolves the tools dir as `${PHX_ROOT:-$HOME/gpu}` and phxctl/mesboot as
    `${PHX_SBIN:-/usr/local/sbin}`. These are mechanical replacements in `bringup_navi31.sh`, `dal.sh`, `dalwm.sh`,
    `b15_boot.sh` (`G=${PHXBOOT_G:-${PHX_ROOT:-$HOME/gpu}}`), `det.sh`, `gfx_cg.sh`, `hubp_dlg.sh`, `navi31_up.sh`,
    `otgrate.sh`, `p0prefetch.sh`, `ptwalk.sh`, `sdma_idle.sh`, `uclk.sh`, `vcn_up.sh`, `wm144.sh` and
    `smumetrics.py`. Without the variables, behaviour is identical to upstream.
  - The daemon: `G=${PHXBOOT_G:-${PHX_ROOT:-${PHX_UHOME:-}/gpu}}`. It exports `PHX_ROOT="$G"` and `PHX_SBIN`
    (default `/usr/local/sbin`). `MB` and `PHXCTL` default from `PHX_SBIN`. `HOME` is still the desktop user's (for
    `metaltest` run as that user).
  - `tools/phxctl/local.phxboot.plist.in` sets `PHX_USER`, `PHX_ROOT=@PHX_ROOT@` and `PHX_SBIN=@PHX_ROOT@/sbin`.
    INSTALL.md renders it with `@PHX_ROOT@ = /Library/Vermilion`.
  - **`unsafe_install()`** in the daemon runs right after the squat detection. It checks, with `find` (BSD and GNU
    compatible): `$0`, the whole `$G` tree (`-maxdepth 4`), `$MB` and `$PHXCTL` (later also the kext, absent
    paths and symbolic links on the way: 5.11). Each must be owned by root and not
    group- or other-writable; symlinks are judged by owner only, since their mode is always 0777. It also checks
    **every directory above each of them**: owned by root, and either not group/other-writable or sticky (a
    `/tmp`-style dir). The first offending path is reported. Unsafe and not `PHXBOOT_ALLOW_INSECURE=1`: it logs
    `refusing: <path> can be changed by a non-root user ...`, calls `release`, reboots onto IONDRV on a squat boot
    (clearing `phxfb-squat`) exactly like the kill switch, and `exit 0`. With `PHXBOOT_ALLOW_INSECURE=1`: it logs
    `WARNING: ...` and goes on.
  - INSTALL.md section 6 now installs everything into `/Library/Vermilion` (root:wheel, `go-w`), with phxctl/mesboot
    in `/Library/Vermilion/sbin`. Flags are `sudo touch /Library/Vermilion/<flag>`. Sections 7, 8 and 9 were updated.
  - Mock harness: `boot()` passes `PHXBOOT_ALLOW_INSECURE="$ALLOWINS"` (default 1, because the fake root belongs to
    whoever runs the harness). New scenarios: `unsafe_refused` (g+w file → refusal, no bring-up), `unsafe_squat` (o+w
    tools dir on a squat boot → refusal + reboot + `-d phxfb-squat`), and `unsafe_allowed` (warning, SUCCESS).
    `tests/mock/unsafe_mut.sh`: 7 mutations of the check, all caught.
- **Verified:** run.sh 169/169 (166 upstream + 3), b15test 159/159, m7test 62/62, dettest 11/11, wm144 16/16, and
  every upstream mutation runner unchanged (bootrate 52/56 = the same 4 p0pf misses as upstream). `navi31_up.sh` was
  run with stub `sudo`/`mesboot`/`bringup` and `PHX_ROOT`/`PHX_SBIN` set: it uses both.
- **Not verified:** the real thing on macOS (BSD find + bash 3.2 + `/Library` firmlink). The audit subagent was asked
  to think about exactly this. See section 12.

### 5.4 RX 7900 XTX: RADV device entry + GART aperture

- **`patches/mesa/0018-radv-darwin-canned-navi31_xtx-RX-7900-XTX-by-PCI-revision.patch`**:
  - adds `navi31_xtx` to `src/amd/common/amdgpu_devices.c`, right after 0016's `navi31_xt`. It is a copy of
    `navi31_xt` with: `pci_rev 0xc8`, `cu_active_number 96`, `cu_bitmap` all `0xff` for 6 SE × 2 SA (layout
    `[se % 4][sa + (se / 4) * 2]` as `gfx_v11_0_get_cu_info`), `vram_bit_width 384`, and `tcc_disabled_mask 0` (24 GL2
    channels). These are **exactly** the values of upstream Mesa's canned Navi 31 entry (`gfx1100` in the drm-shim
    table: `pci_rev 0xc8`, 96 CUs, 384-bit, mmr `0x263e` = `0x545`; read from Android's Mesa mirror, see section 15).
    The XT entry was clearly derived from that one: its `.mem` heaps are 24 GiB and its `mall_size` is 96 MiB.
  - `ac_darwin_iokit.c`: `int acd_iokit_pci_revision(void)` reads `"revision-id"` (OSData, first byte) of the
    IOPCIDevice above the `PhxBringup` service (`IORegistryEntrySearchCFProperty(..., kIORegistryIterateRecursively |
    kIORegistryIterateParents)`), or -1.
  - `ac_darwin_drm.c` `acd_canned_device()`: `RADV_DARWIN_CANNED` still wins. Otherwise revision `0xC8` gives
    `navi31_xtx` and anything else (or -1, e.g. in a sandbox that may not read the registry) gives `navi31_xt`. The XT
    masks are a **subset** of the XTX's, so the worst case is 84 of 96 CUs used. The marketing name and the
    `acd_vcn()` gate know the new entry.
  - **Verified:** the entry compiles against Linux's `drm_amdgpu_info_device` (system `/usr/include/drm/amdgpu_drm.h`),
    and its bitmap counts 96 (84 for XT). `git am` applies the patch after 0016 on a stand-in `amdgpu_devices.c` with
    0016's exact context (lines 2184-2186 + navi33). The new IOKit function passes a type check against stand-in
    declarations. **Not compiled for real:** that needs the macOS SDK.
  - GB_ADDR_CONFIG: both entries use `0x545` (the kext's `kGbAddrConfig` too). Patch 0007 makes RADV compare the
    live value from the kext, so a mismatch would show up loudly.
- **`tools/phxctl/mesboot.c` `gart()`**: `GCMC_VM_SYSTEM_APERTURE_LOW/HIGH` (GC seg0 `0x167d`/`0x167e`) were the XT
  trace's constants `0x00200000`/`0x00213fbf` (20 GiB). They are now computed from `GCMC_VM_FB_LOCATION_BASE/TOP`
  (seg0 `0x1678`/`0x1679`, 16 MiB units, programmed before us) as Linux `gfxhub_v3_0_init_system_aperture_regs` does
  (`vram_start >> 18`, `vram_end >> 18`):
  - XT FB location `0x8000..0x84FE` → `0x00200000..0x00213fbf`, **identical to the trace**;
  - XTX `0x8000..0x85FE` → `0x00200000..0x00217fbf`;
  - anything unexpected (base ≠ `0x8000`, top ≤ base, ≥ 64 GiB) keeps the XT values and prints a warning.
  It prints `gart: system aperture ...`. Note that the daemon only logs the last 4 lines of `navi31_up.sh`, so check
  the registers with `sudo /Library/Vermilion/sbin/phxctl regs 0x28dd 0x28de` (= `SEG0(0x167d/0x167e)`, `SEG0(o) =
  0x1260 + o`).
  - **Verified:** the block was extracted into a host program and tested with the XT, XTX and garbage values.

### 5.5 `scripts/build/all.sh` (one command on the Mac)

- `--check` lists every missing prerequisite at once: Command Line Tools (`xcrun`, `codesign`, `install_name_tool`,
  `git`), `python3` + `mako pyyaml markupsafe packaging`, `cargo` (+ `rustup` target `x86_64-apple-darwin`), `meson`,
  `ninja`, `glslangValidator`, and Darwin.
- It fetches whatever is missing: MacKernelSDK → `deps/MacKernelSDK`; Mesa at `f5cb8ee0` → `deps/mesa` (depth-1 fetch
  of the commit, else full fetch), then `radv.sh apply` (git am 0001-0018, setting a local committer identity if
  needed); the AMD firmware → `~/gpu/fw/navi31` via `fetch_firmware.sh`. It refuses an older patch series, an
  incomplete checkout or a wrong commit.
- `VULKAN_HEADERS` defaults to `deps/Vulkan-Headers/include`, else Mesa's own `include/` (the headers RADV is built
  with).
- It then runs `kext accel tools metaltest translator radv plugin` in order and stops at the first failure.
- **Verified:** `tools/dev/linux-check/alltest.sh`, 11 stubbed scenarios, plus shellcheck clean. **Never run on
  macOS.**

### 5.6 Docs

- `docs/XTX.md`: the user-facing summary. What changed, how it was checked, what is unknown, what you give up
  (`amfi=0x80` etc.), and the step-by-step for the owner's Intel build (Tahoe 26.7.1 exactly, Intel must-haves, build
  with all.sh, install, OpenCore resolution, first-boot flags, the XTX checks, then arming the desktop).
- `docs/INSTALL.md` (sections 1, 2, 6, 7, 8, 9), `docs/BUILD.md` (all.sh, PHX_VKBD, unsafe_mut, Linux notes),
  `README.md` (a note pointing to XTX.md and this file), `tests/mock/README.md`, and `scripts/build/radv.sh` /
  `tools.sh` comments.

### 5.7 `tools/dev/linux-check/`

The session's verification tools, made portable: see section 10.

### 5.8 Kernel audit fixes

Six commits after `docs/audit: kernel audit of VermilionBoot + VermilionAccel`, one per finding group (details and
failure scenarios in `docs/audit/kernel-report.md`):

| Commit subject starts with | Finding | What changed |
|---|---|---|
| `kext: the lock-free retired reader` | K-04 | `gpuRetiredMask` reads emitted, then head, then tail; walks at most 64 slots, each read once; skips slots reused after the scan began |
| `accel: the N48N proxy holds its inner client` | K-01 | `IOAccelNMXNativeProxy`: `fInner` under a lock; each call holds a retained copy |
| `kext: all clients' wired BOs together` | K-06 | a global cap of `max_mem / 2` on all clients' BOs and host imports (the `gBoBytes` counters) |
| `kext: a closed client stops serving` | K-02, K-03 | a `closed` flag; the whole close under the client lock; tables cleared before pages are freed (`vmidFree` returns bool); `task_reference` / `task_deallocate`; BOIMPORTHOST only from the owner |
| `kext: scanout slot mappings stay inside` | K-05 | SCAN_REGISTER refuses BOs over 8 MiB; `vmMapVram` is bounded to one slot; GEMVA checks cannot wrap |
| `kext: smaller audit fixes` | K-07 (part), K-09, K-10, K-14 | `vmidAlloc` `continue`; surface marks need uid 88; matching dictionary released; IB dump clamped; `pspRing` bound |

- **Checks:**
  - each commit compiles on its own (kcheck.sh, 0 warnings), and the final tree with and without `PHX_VKBD`;
  - recover_test 47/47 and faultdef_test 18/18, before and after;
  - the K-04 fuzz test reproduced: 1386 of 2,000,000 reads over-reported before the fix, 0 after.
- **Reviewed against the code by the session:**
  - `newNativeProxy` uses `initWithTask`, so the proxy's lock exists before `setInner`;
  - `ptTablePhys` changes nothing when it fails, so `continue` is safe;
  - `vmMapVram`'s only callers are the two scan paths;
  - `scanRelease` takes only `scanLock`, and nothing under `scanLock` takes a client lock, so there is no lock-order
    inversion;
  - `gpuSubmit` assigns a sequence only after its space check, which the K-04 skip rule depends on;
  - every new symbol is exported by a KPI the kexts already link, per xnu-12377.1.9 `config/*.exports`:
    `current_task`, `task_reference` and `task_deallocate` in kpi.mach (the last two as `*_external` aliases),
    `max_mem` in kpi.unsupported, `kauth_getuid` in kpi.bsd.
- **Behaviour changes:**
  - All GPU clients together can wire at most half of RAM. Past that, an allocation fails (`debug.phxvm` refusal
    cause 4) instead of the machine hanging.
  - A client closed while its GPU work still runs keeps its BOs, wired and mapped, for the rest of the boot. That is
    upstream's "NOT IDLE" path, which now also covers a close that races a submission.
  - GPU present refuses a scanout BO larger than 8 MiB, and the CPU copy path takes over.
  - Surface GPU marks are accepted only from uid 88.

- **K-12, later, in its own commit** (`kext: a deferred BO free releases its pages only after the client's later
  work`):
  - **Change:** a deferred free is now two-phase. When the GPU retires `freeSeq`, `clearFreed` clears the BO's maps
    (PTEs, TLB invalidation). If the GPU is already past the client's last submission, the pages go at once.
    Otherwise `relSeq = lastSeq` is recorded, and `reap` releases the pages once that retires.
  - `findBo` keeps refusing the handle, and `deferred` counts the BO, until the pages go. `settleOverlaps` (a new map
    over a freed BO's VA) uses the same path instead of releasing at once.
  - `finishFree` is split into `dropMaps` and `releasePages`. `debug.phxcalls` gains `late-releases`, the frees
    whose pages waited for `relSeq`.
  - **Repro and checks:** `docs/audit/repro/deferred_free_sim.sh` extracts the client's free, map, unmap, reap and
    close code (not copied) and runs it against a GPU model. The model covers in-flight reach, per-page PTEs, maps of
    any size and offset, stalls that make waits time out, the VRAM / hi / GTT / host pools, scanout BOs, and a
    close ending.
    - It checks every step: no release reachable by work in flight, no PTE cleared under work made before the
      client let it go, no map over a live PTE, the `deferred` count, bounded progress of every pending item, the
      pools and gBoBytes.
    - The code before the fix (`20bc9c7`): 0 of 10 seeds. The fix: 20 of 20 seeds x 300,000 steps.
    - `deferred_free_mut.sh`: 21 of 21 mutations caught by a violation. It runs the unmutated tree first; a mutant
      the sim cannot build counts as bad, not caught.
    - kcheck: 0 warnings with and without `PHX_VKBD`. recover_test 47/47, faultdef_test 18/18.
  - **Reviewed:** two adversarial reviewers, one trying to break the fix and one on the simulator's adequacy.
    - No break was found.
    - The simulator gaps they found were closed: waits that never timed out, no liveness check, fixed map geometry,
      a re-implemented `waitGpuPastLast` (now extracted), no scanout or host BOs, and a mutation runner that counted a
      build failure as caught.
  - **Behaviour change:** freed bytes stay charged to the client's pools and `gBoBytes` about one pipeline depth
    longer, until `relSeq` instead of `freeSeq`, as on Linux.
  - **Not verified:** on hardware. The GPU model retires in order. The real `gpuRetired()` counts a VCN submission
    older than 200 ms as retired; that is older than K-12 and affects every free path equally.

### 5.9 Boot path, userspace and Mesa audit fixes

Four commits after `docs/audit: boot path, userspace and Mesa audit`:

| Commit subject starts with | Findings | What changed |
|---|---|---|
| `boot daemon: a failed or hung bring-up` | F1 (critical), F2, F3, F4, F7 | the bring-up mark `/var/db/phxboot.bringup` and the kill switch on a failed or unfinished bring-up, no claim after a failure; symbolic links refused by the unsafe-install check; the check before the login-window guard; an AppleVTD warning; the hang dump takes regular files only, with a time limit, from `/private/tmp` |
| `bringup_navi31.sh: stop at a refused` | F5, F6 | `psp_ok` / `psp_die` after every PSP command; "watchdog cancelled" only once no `shutdown` is left |
| `uclk.sh refuses a malformed MHz value` | F8, F9 | MHz validated (digits, no leading 0, at most 65535); an EXIT trap always takes the RLC out of safe mode; `(error)` reads no longer count as 0 |
| `Mesa 0018: the cached PCI revision` | F10 | `p_atomic_read` / `p_atomic_set` on the revision cache (patch 0018 regenerated); XTX.md's CU statement corrected |

- **Checks, all re-run by the session after integration:**
  - run.sh 181 scenarios, all passing. `b15_on` failed once in the full run: the harness checked before the
    background b15 stub had written its line, which the kept log shows. It passed 3/3 alone. Same race as `hp0_fail`.
  - b15test 159/159, m7test 62/62, dettest 11/11, wm144 16/16.
  - Mutation runners: unsafe_mut 9/9, upfail_mut 6/6, b21guard 15/15, bootflags 16/16, wsprefs 17/17, watchsrv
    11/11, relight 50/50.
  - Host tests in `docs/audit/hosttests/`: psp_ok 10/10, watchdog_tail 3/3, helpers 11/11, pcirev and aperture pass.
  - The regenerated 0018 reproduces the fixed darwin files exactly.
- **Reviewed against the code by the session:**
  - phxctl prints `kr 0x%08x` and `status 0x%08x` for every command `psp_ok` reads, so a good bring-up is not taken
    for a failed one;
  - the bring-up mark's window (bring-up to `NMXAccel up`) has no exit that leaves the mark behind, other than a hang
    or a shutdown;
  - the documented install creates no symbolic link (`fetch_firmware.sh` and INSTALL.md copy files), so the stricter
    check refuses nothing on a normal install.
- **One change on top of the audit's patch:** the hang dump's default search is `/private/tmp /private/var/folders`.
  `/tmp` is a symbolic link on macOS, and `find` does not descend into a link given as its start point, so upstream's
  dump never collected `/tmp/nvmtl*.log`.
- **Behaviour change to know:** a reboot or shutdown during the first minute or two of a boot (from the bring-up to
  `NMXAccel up`) now leaves the kill switch on. Remove `/Library/Vermilion/phxboot-off` to try again.

### 5.10 Audit F11: ACLs in the unsafe-install check

- **Problem:** a macOS ACL can give a user write access to a root-owned 0755 file or directory, and `find -perm` does
  not see ACLs. Putting one there takes root (or a right an ACL already gives), so this was an admin-misconfiguration
  gap like F2's links.
- **Change** (`unsafe_install` in `phxboot-navi31.sh`, comment above `LSACL=`):
  - **The checked paths and the trees below them** (`$0`, `$G` to depth 4, `$MB`, `$PHXCTL`): any `allow` entry is
    refused, whatever it lists. `ls -le` prints no name for the generic rights (GENERIC_ALL / GENERIC_WRITE grant
    write) or SYNCHRONIZE (file_cmds `ls/print.c` printacl), so an entry can grant write while it lists nothing, or
    only read rights. INSTALL.md 6 now installs with `chmod -R -N`, so a clean install has none.
  - **Every directory above them, up to `/`:** an `allow` entry is refused unless it lists at least one right and only
    `list`, `search`, `readattr`, `writeattr`, `readextattr`, `writeextattr`, `readsecurity` (inheritance flags
    aside). Generic rights next to those are not seen there; putting any entry on a root-owned directory takes root,
    or a right this refuses.
  - `deny` entries (the stock `group:everyone deny delete`) are fine everywhere. No sticky exception: `add_file` on a
    sticky directory still lets a user add a file there.
  - A path `ls -led` fails on is refused. An ACL that ls cannot read prints as none with exit 0 (file_cmds `ls.c`);
    the check cannot tell that from no ACL (documented, not claimed).
  - The refusal names the entry: `refusing: <path> (ACL entry 0: user:alice allow write) can be changed by a non-root
    user ...`, or `<path> (ls -led failed)`.
  - One `ls -led` per tree. Only when it shows an `allow` entry (or fails) is each path listed alone, NUL-separated so
    a newline in a name cannot split it, to name the first. If no single listing names one, the tree is refused anyway.
  - `acl_selftest` runs the patterns on known lines first. A grep that cannot compile them exits 2, which reads as "no
    entry" and would pass everything; the install is refused instead.
  - `PHXBOOT_LS` (default `/bin/ls`) exists for the mock only.
- **Tests:**
  - `docs/audit/hosttests/acl_test.sh` (new): 421 checks of `acl_bad` and the patterns, extracted from the daemon (not
    copied), on lines in Apple's exact format. It covers every right in table order on files and directories, in both
    modes; deny and unknown entries; bare-UUID principals; empty lists and flags only; a file name that looks like an
    entry; ls failures; newlines in names; and the self-test.
  - run.sh: 24 `acl_*` scenarios. They cover every checked path (the daemon itself, phxctl, mesboot, depth 4, `/`),
    tolerated entries (each must have been listed, so a check that never looked fails), ls failures in a tree, above
    it and in the batch listing, the squat-boot reboot, and the override.
  - unsafe_mut.sh: 35 mutations, all caught (26 for F11; 43 after 5.11). It also runs acl_test.sh and checks the `/bin/ls` default.
- **Harness changes in run.sh:**
  - The daemon runs from a copy in the scratch dir. Its own file is a checked path, so a checkout owned by the user
    made every refusal scenario name it instead (on the owner's Mac, every one failed).
  - `acl_add` resolves the path the way the daemon does (`cd -P`).
  - Not as root, the `unsafe_*`, `audit_unsafe_*` and `acl_*` scenarios print `SKIP` and are counted in the RESULT
    line, since the fake root must be root-owned. unsafe_mut.sh refuses to run.
- **Reviewed:** four reviewers (bypass, false refusal, shell, tests), then adversarial verification of their
  findings. Fixed as a result:
  - generic rights: an earlier deny-list version passed `allow ` with nothing listed;
  - the refusal reason;
  - the slow path splitting names at newlines;
  - grep failing open;
  - INSTALL.md's advice to `chmod` the sealed `/`;
  - Apple `wc -l` padding;
  - five test gaps: `$0`, phxctl, `/`, depth 4, and a parent ls cannot list.
  The pre-existing findings it raised are in 13.1.
- **Not verified (needs macOS):**
  - real `ls -led` output on Tahoe 26.7.1 (the format comes from file_cmds source);
  - BSD grep, awk and tr on these patterns (the self-test catches a grep that cannot compile them);
  - the stock ACLs on `/Library` and `/`. An `allow` entry there outside the list would be refused at every boot.
    INSTALL.md 6 says to check `ls -led / /Library` before the first boot.

### 5.11 The unsafe-install check: absent paths, symbolic links on the way, the kext

Three of the older issues F11's review raised (13.1), all low, fixed in `unsafe_install` (`phxboot-navi31.sh`):

- **Absent paths.** An absent `$MB` / `$PHXCTL` used to skip that path's whole check, the directories above it too,
  so with a user-writable `PHX_SBIN` the binary could be planted after the check (reproduced: the old daemon passes
  it). Now the nearest existing directory on its way is where it would be created: owned by root, not group- or
  other-writable **sticky or not** (a sticky directory still lets a user create the missing name), no `allow` ACL
  entry beyond the read-only rights. The directories above that are checked as before. The refusal reads `<dir> (the
  absent mesboot could be created there)`.
- **Symbolic links on the way.** The check reads the resolved path, the daemon then uses the named one, so a link in
  `PHX_ROOT` / `PHX_SBIN` that a user could re-point was a race. `links_bad` checks each symbolic link among the
  directories on the way to each path, as named: owned by root, and the directories it sits in safe as above. A link
  that cannot be resolved is refused.
- **The kext.** `$ACCEL` (`/Library/Extensions/VermilionAccel.kext`, which the daemon loads with `kmutil`) is now a
  checked path like `$MB`. Absent, it is judged as above. INSTALL.md 4 adds `chmod -R -N` for it, and INSTALL.md 6's
  pre-boot check lists `/Library/Extensions`.
- The parent walk is now one function, `above_bad`, used by the existing check, the absent path and the links.
- **Tests:** run.sh has 9 new scenarios: `audit_unsafe_mb_absent` (a 1777 `sbin`), `_mb_absent_above` (a writable
  directory above it), `_phxctl_absent` (three levels missing below a 1777 dir), `_accel_absent_ok`, `_accel` (a
  g+w kext binary), `_link_dir` (a link in a user-writable dir), `_link_owner` (a link owned by `nobody`),
  `_link_ok`, and `acl_accel`. The 7 refusal scenarios fail on the old daemon; the OK ones pass on both. The
  harness gives every world a fake kext. unsafe_mut.sh has 8 new mutations (the kext skipped, absent paths skipped,
  sticky allowed, one level only, the walk above skipped, links skipped, owner or directory of a link skipped):
  43/43 caught. run.sh 214/214 as root.
- **Not verified (needs macOS):** whether `kmutil` itself refuses a kext not owned by root:wheel (if it does, the
  kext check is belt and braces); the stock ACL on `/Library/Extensions`.

---

## 6. XT vs XTX: everything known

| Item | XT (upstream reference) | XTX (owner) | Consequence for this stack |
|---|---|---|---|
| PCI ID / revision | `1002:744c` rev `0xCC` | `1002:744c` rev `0xC8` (libdrm amdgpu.ids; the kext names it) | Kexts match by device ID: they load |
| CUs | 84 (WGP0 of SA0 harvested in every SE) | 96 (full die) | RADV canned entry: patch 0018 |
| VRAM | 20 GiB, 320-bit, 5 MCDs | 24 GiB, 384-bit, 6 MCDs | GART aperture: mesboot fix. The kext reads the FB size from registers; its VRAM carve-outs end at 240 MiB (the page-table pool, 164-240 MiB), inside a 256 MiB BAR0. BOs are system memory anyway (section 4.1) |
| Infinity cache | 80 MB (the canned XT entry says 96 MiB, copied from the XTX dump) | 96 MB | Informational |
| Firmware | `gc_11_0_0_*`, `psp_13_0_0_*`, `smu_13_0_0*`, `dcn_3_2_0_dmcub`, `sdma_6_0_0`, `vcn_4_0_0` (non-kicker) | **Same files.** Linux `amdgpu_ucode.c` kicker list = `{0x744B, 0x00}, {0x7551, 0xC8}`: the XTX is not on it. `gfx_v11_0.c` uses `gc_11_0_0_rlc_1.bin` only for revision `0xCE` (7900 GRE) | No change needed |
| GB_ADDR_CONFIG | `0x545` | `0x545` (upstream Mesa's XTX dump) | Same |
| Revision-specific code in Linux | GC 11.0.0, PSP 13.0.0, SMU 13.0.0 (`smu_v13_0_0_ppt.c`), DCN 3.2 resource: **none** besides the above | | The replayed bring-up should carry over |
| TMR size | `bringup_navi31.sh` hard-codes `TMR_SIZE=0x1300000` ("Linux SETUP_TMR size on this card") | Linux takes it from the PSP's LOAD_TOC response (`psp_tmr_init` → `psp_load_toc`). Same sOS/TOC → very likely the same | Possible robustness fix: read the response instead of the constant (section 13) |
| BAR0 | measured 256 MiB "on the reference XT and on an XTX, both with Resizable BAR on" (`phx_core.cpp` comment) | expect 256 MiB | `ioreg` property `phx-bar0-len` must be ≥ `0x10000000` |
| UCLK DPM | `uclk.sh` pin 456 MHz (`SetHardMinByFreq`) | Same GDDR6 speed class. The SMU picks the nearest level ≥ the request | Fine |

---

## 7. The owner's monitors and the display path

- **Head 0** (`PhxAMDFB`, `fHead == 0`) takes over the mode the **GOP** lit: `getConsoleInfo` gives width, height and
  rowBytes. The refresh is measured on OTG0. Without a mode list (no `phxboot-m7-aocmodes`/`aoc144` flags) it offers
  **one mode**, the GOP's. Nothing assumes 1080p on this path.
- **GPU present** (the plugin flips HUBP0 to VRAM slots) uses 3 slots of **8 MiB** at VRAM `0x1800000 + k * 0x800000`
  (`PhxNativeABI.h`). The pitch must equal the GOP pitch and the height must equal the plane height, so ≤ 1920×1080×4
  fits. Above 1080p the GPU present path is refused, but the CPU copy path still works.
- **EDID:** read live over DDC/AUX from the connector the GOP lit (`phxddc::scanoutSource`). If that fails, a
  **fallback EDID of upstream's monitors** is served (AOC for DP, Acer for HDMI): wrong name, size and chromaticity
  for the owner. That is a possible improvement (section 13).
- **Resolution choice:** OpenCore `UEFI > Output > Resolution` = `Max` or `WxH` asks the GOP for a mode before macOS.
  That is the mode you keep. The refresh is whatever timing the GOP uses (usually 60 Hz).
- **Second monitor ("M7"):** `m7_boot.sh` + `PhxPipe2.h` replay Linux captures for the **Acer on HDMI = DIG3 / PHY D /
  PLL3 on pipe 1**, at 1080p 60/144/165 only, with allow-lists for exactly those blocks. Its survey also requires
  OTG0 `H_TOTAL 0x897` (the AOC's 1080p60 on pipe 0), so on the owner's machine it **refuses and writes nothing**.
  Supporting another monitor/port needs new captures from Linux on the owner's own hardware (register writes **and**
  DMUB commands: `SET_PIXEL_CLOCK`, `TRANSMITTER_CONTROL`, ...) plus generator work. The capture tool is not public.
  Treat it as a project of its own.
- With two monitors connected at boot, the GOP lights (usually) one. The other stays dark or frozen. Advise one
  monitor during setup.

---

## 8. Intel platform notes (the owner's next build)

- **VT-d / IOMMU:** every DMA address the kexts give the GPU comes from
  `getPhysicalSegment(..., kIOMemoryMapperNone)` (page tables `phx_vm.cpp:500`, the IH ring, VCN, the accel's
  pools...). With AppleVTD active, those would be blocked. The fix is **VT-d off in BIOS or OpenCore
  `Kernel > Quirks > DisableIoMapper = true`** (Dortania's default for Intel anyway). AMD hosts have no IOMMU driver
  in macOS, which is why upstream never hit this.
- **iGPU:** the UHD 770 (Xe) has no macOS driver. Disable it in the BIOS.
- **SMBIOS:** `MacPro7,1` (upstream's choice, the usual one for a dGPU-only Intel desktop) + RestrictEvents. Raptor
  Lake specifics come from the Dortania Alder Lake guide (`ProvideCurrentCpuInfo` etc.).
- **macOS:** Tahoe **26.7.1** exactly (released 28 Sep 2026). macOS 27 is Apple-silicon-only, so Tahoe is the last
  Intel release anyway. Use a full installer of 26.7.1 and turn automatic updates off. The 7800 XT fork reportedly
  runs 26.7.3, which is unverified for this stack.
- **BAR0 / Above 4G:** keep Above 4G on and check `phx-bar0-len` (section 6).

---

## 9. Security: fixed, and what remains

**Fixed in the fork:** see 5.2 and 5.3 (screen-content sysctls, the debug keyboard, root-owned install + check,
Homebrew-writable sbin). Also fixed: the mock harness writing into `/bin` (5.1).

**Kernel audit (section 12.1):** the user client's input checks below hold, but its object lifetimes did not
(K-01 to K-03, fixed). Still open and reachable by any app: K-08 (a 2 s stall of every GPU client, WindowServer
included), K-11 (stale translations, plausible; K-12, early page release, is fixed: 5.8), K-07 (contexts and page tables
exhausted for the rest of the boot; partly fixed), K-15 and K-19 (a sysctl race, and physical addresses readable by
any user).

**Checked and fine (by the session, before the subagent audits):**
- `PhxBringup` user client (`phx_client.cpp`):
  - inputs are shape-checked;
  - BO handles are bounded;
  - host imports use `IOMemoryDescriptor::withAddressRange(va, size, kIODirectionInOut, task)` with the **caller's
    own task**, then `prepare()`;
  - GEM VA checks canonical addresses, alignment, overlap and BO bounds;
  - IBs must lie in the client's own executable mappings;
  - each client gets its own VMID (user IBs run unprivileged in VMID ≥ 8);
  - `READREGS` is root-only except the GOLDEN_TSC pair;
  - scanout selectors are limited to root or uid 88 (`_windowserver`);
  - debug selectors need root **and** `phxdebug=1`.
- Every writable `debug.*` sysctl is root-only (no `CTLFLAG_ANYBODY` anywhere).
- `debug.phxedid` (drives I2C/AUX) is root-only.

**Remaining by design (documented to the owner in docs/XTX.md):**
- `amfi=0x80` (+ AMFIPass): library validation off system-wide, so DRM video and third-party TCC prompts break;
- SIP relaxed (`0x0A03`; the `0x800` bit only matters for the optional video decoder per upstream);
- `ipc_control_port_options=0`;
- `phxdebug=1` (needed: the bring-up runs through the debug selectors);
- the NullMoth `NVMTLDriver.bundle` skeleton is a third-party package (only its Info.plist/resources are used; the
  executable is ours);
- **any process can open the PhxBringup user client** and submit GPU work in its own VMID: kernel memory safety of
  that interface is the attack surface (the kernel audit is focused on it).

---

## 10. Verification infrastructure (how to re-check everything)

All in `tools/dev/linux-check/` (README there):

```sh
# once, Linux only (as root): the macOS-tool stand-ins the mock harness and the daemon call by absolute path
sudo tools/dev/linux-check/install-shims.sh
# MacKernelSDK for the compile check
git clone --depth 1 https://github.com/acidanthera/MacKernelSDK deps/MacKernelSDK
# compile both kexts for x86_64-apple-macos11 (EXTRA=-DPHX_VKBD for the keyboard build): expect 6 x ok, warnings=0
bash tools/dev/linux-check/kcheck.sh
# the boot daemon / scripts suites (always through this wrapper on Linux)
SUITE=run.sh bash tools/dev/linux-check/mock.sh                  # 214/214 (as root: otherwise unsafe_* / acl_* SKIP)
SUITE=b15test.sh bash tools/dev/linux-check/mock.sh              # 159/159
SUITE=m7test.sh bash tools/dev/linux-check/mock.sh               # 62/62
SUITE=dettest.sh bash tools/dev/linux-check/mock.sh              # 11/11
SUITE=wm144_guard_test.sh bash tools/dev/linux-check/mock.sh     # 16/16
SUITE=unsafe_mut.sh bash tools/dev/linux-check/mock.sh           # 43/43 caught (as root; runs acl_test.sh first)
bash docs/audit/hosttests/acl_test.sh                            # 421/421: the F11 ACL patterns, entry by entry
# scripts/build/all.sh scenarios
bash tools/dev/linux-check/alltest.sh                            # 11/11
```

- On **macOS** the upstream commands in `docs/BUILD.md` work directly (`bash tests/mock/run.sh` etc.).
- `recover_test.sh` and `faultdef_test.sh` build host C++ with `xcrun clang++` and ASan/UBSan. On Linux:
  `sudo apt-get install -y libclang-rt-18-dev` once (Ubuntu 24.04), then `SUITE=recover_test.sh bash
  tools/dev/linux-check/hostsuite.sh` (47/47) and `SUITE=faultdef_test.sh ...` (18/18). `fd3_shader_test.sh` and
  `phxctl_serve_test.sh` were not run.
- The K-04 race model: `g++ -O2 -o /tmp/fuzz docs/audit/repro/retired_fix_fuzz.cpp && /tmp/fuzz`.
- The K-12 model: `bash docs/audit/repro/deferred_free_sim.sh` (20 of 20 seeds ok; `.../deferred_free_sim.sh <dir>`
  runs another copy of `src/vermilion-boot`, e.g. the code before the fix: 0 of 10) and `bash
  docs/audit/repro/deferred_free_mut.sh` (21/21 caught). Both need only `g++` and `python3`.
- The host suites need the clang sanitizer runtime: a fresh container fails them at link time (`unit_build`) until
  `libclang-rt-18-dev` is installed.
- `run.sh` has one known **timing flake** under load: `hp0_fail` failed once in a parallel full run and passed 3/3
  alone and in the next full run. It did again in the F11 run at `PAR=6` (204/205), and passed 3/3 alone.
- `run.sh` runs the daemon from a copy in its scratch dir (F11, 5.10): the daemon checks its own file, so a
  checkout owned by the user no longer decides the refusal scenarios.
- **Mesa darwin files** can be rebuilt without Mesa's source: `git init`, then for each patch `git apply
  --include='src/amd/common/darwin/*' --include='include/darwin/*' --include='src/amd/vulkan/winsys/amdgpu/radv_darwin_*'`.
  Those files are created by the series, so this yields their final contents. The session did this in
  `/home/claude/mesa-darwin` (sandbox only).
- **Linux amdgpu as ground truth:** `git clone --depth 1 --filter=blob:none --sparse https://github.com/torvalds/linux`,
  then `git sparse-checkout set drivers/gpu/drm/amd/amdgpu drivers/gpu/drm/amd/include ...`.
- **Network in the cloud sandbox:** GitHub and package registries only. gitlab.freedesktop.org, git.kernel.org,
  googlesource and gitlab.com raw were all blocked from the shell (WebFetch could read some pages).

---

## 11. Blocked, failed, or lessons. Don't repeat these

1. **Fork bomb from the mock harness** (5.1). Never run `tests/mock/*.sh` on Linux without the wrapper. If `/bin/sleep`
   is ever a bash script, the sandbox is poisoned: put a real `sleep` back first (`apt-get install --reinstall
   coreutils procps psmisc`).
2. **Building kext binaries in the cloud:** LLVM's `ld64.lld` has no `-kext`. Building cctools-port's `ld64` (it needs
   apple-libdispatch) was **denied by the session's safety policy**, and shipping kernel binaries the owner can't
   reproduce is a bad idea anyway. Build on macOS with `scripts/build/all.sh`.
3. **Mesa source:** not reachable from the sandbox (freedesktop GitLab blocked; no GitHub mirror at `f5cb8ee0`;
   `Igalia/mesa` is from 2021). The canned XTX values came from WebFetch of
   `android.googlesource.com/platform/external/mesa3d/+/a334fb005bc/src/amd/drm-shim/amdgpu_devices.c` (`gfx1100`).
4. **linux-firmware:** not reachable from the sandbox (gitlab.com 403, kernel.org blocked). Ubuntu's questing
   `linux-firmware 20250901.git993ff19b-0ubuntu1.11` .deb (650 MB) is fetchable with a separate apt config, but it
   predates the pinned 20250917 files, so it is probably the wrong revision. Not needed unless you link a kext.
5. **Upstream's mock suites assume macOS** (`/private/tmp`, PlistBuddy, plutil, md5, BSD `sed -i ''`): hence the shims.
6. **`ps`** returned nothing in the sandbox while the PID space was exhausted. That was the symptom of #1, not a bug
   of its own.

---

## 12. The deep audits (subagents)

Two subagents were started on 4 Dec 2026 ~16:16 UTC with full context:

- **Kernel audit:** VermilionBoot + VermilionAccel. Memory safety of everything user-reachable, lifetimes, locking,
  GPU VM correctness, hard-coded XT/1080p assumptions on the owner's path, and the fork's kernel changes. Report:
  `docs/audit/kernel-report.md`, fixes `docs/audit/kernel-fixes.patch`.
- **Boot/userspace audit:** the daemon, bring-up vs Linux amdgpu (GC 11.0.0, PSP 13.0.0, SMU 13.0.0, MES 11,
  gfxhub/mmhub, SDMA 6), XT-specific values, the fork's daemon/mesboot/doc changes, Mesa patch 0018 and the darwin
  backend, and Metal plugin XT assumptions. Report: `docs/audit/boot-userspace-report.md`, fixes
  `docs/audit/boot-userspace-fixes.patch` and `docs/audit/mesa-fixes.patch`.

Both were asked for CONFIRMED / PLAUSIBLE labels, file:line, a concrete failure scenario per finding, and a diff,
and to leave the working trees alone. The session reviewed and re-verified what it integrated (5.8).

### 12.1 Kernel audit: done

Report `docs/audit/kernel-report.md`, repro sources `docs/audit/repro/`.

| id | severity | state | in one line |
|---|---|---|---|
| K-01 | critical | fixed | the accelerator's N48N proxy: use-after-free of its inner client |
| K-02 | critical | fixed | `clientClose` freed BOs under running GPU work; selectors still served after close |
| K-03 | critical | fixed | the owning task was kept without a reference, and BOIMPORTHOST used it |
| K-04 | high | fixed | the lock-free retired reader could be lapped: BOs freed, tables zeroed, VMIDs re-lent under running work |
| K-05 | high | fixed | a scanout slot could map VRAM beyond its 8 MiB, page tables included (needs `debug.phxscan=1`) |
| K-06 | high | fixed (global cap); per-process cap open | unbounded wired memory: any process could hang the machine |
| K-07 | medium | partly fixed | GPU contexts and the page-table pool can be exhausted for the rest of the boot |
| K-08 | medium | open | 2 s busy-waits under `gpuLock` stall every GPU client |
| K-09 | medium | fixed | the WindowServer gate on surface marks was by name; a matching dictionary leaked |
| K-10 | medium | fixed | the `phxdebug=1` IB dump over-read |
| K-11 | medium | open (plausible) | unacknowledged TLB invalidations are ignored |
| K-12 | medium | fixed (5.8) | a deferred BO free left PTEs live and released pages early |
| K-13 | low | open (VCN off) | the VCN 200 ms heuristic frees BOs under slow jobs |
| K-14 | low | fixed | `pspRing` offset wrap (root + phxdebug) |
| K-15 | low | open | `debug.phxih_stat` races `debug.phxih=0` |
| K-16 | low | open | `stop()` cleanup is incomplete |
| K-17 | low | open | the scan locks are allocated lazily, unsynchronized |
| K-18 | low | open (plausible) | the EDID source assumes the reference board's wiring: other boards get the fallback EDID |
| K-19 | low | open | physical addresses of kernel DMA buffers readable by any user |

- **Unverified note:** `phxagdc.cpp` answers AGDC command 0x980 with raw kernel pointers. That is a KASLR leak if
  Apple's base class passes the reply through to user space unchanged.
- **The fork's own kernel changes (5.2)** were found correct and complete.
- **XTX:** nothing on the owner's kernel path is tied to the XT, 20 GiB, 84 CUs or revision `0xCC`.

### 12.2 Boot path, userspace and Mesa audit: done

Report `docs/audit/boot-userspace-report.md`, host tests `docs/audit/hosttests/`.

| id | severity | state | in one line |
|---|---|---|---|
| F1 | critical | fixed | a failed or hung bring-up was retried at every boot, and its PSP watchdog rebooted the box each time, forever; a failed bring-up was still claimed |
| F2 | medium | fixed | the unsafe-install check trusted symbolic links |
| F3 | medium | fixed | the login-window guard read and wrote the tools dir before that check |
| F4 | medium (plausible) | warned + documented | VT-d / AppleVTD leaves the GPU's DMA unmapped on the owner's Intel board |
| F5 | low | fixed | PSP failures and timeouts were ignored |
| F6 | low | fixed | "watchdog cancelled" printed even when the cancel failed |
| F7 | low | fixed | the hang dump blocked forever on a FIFO, and the revert to GOP with it |
| F8 | low | fixed | `uclk.sh pin` took any number (99999 pinned an FCLK minimum; 0456 was octal) |
| F9 | low | fixed | `gfx_cg.sh` could leave the RLC in safe mode, and clobber CP_INT_CNTL |
| F10 | low | fixed | the 0018 revision cache was unsynchronised; XTX.md's "84 of 96 CUs" was wrong |
| F11 | low (plausible) | fixed (5.10) | macOS ACLs were not part of the unsafe-install check |

- **Verified correct, with no finding:**
  - mesboot's aperture, bit-identical to Linux for XT and XTX;
  - the firmware choice and every firmware offset;
  - the SMU message IDs and init order (Linux with SCPM);
  - the GC register offsets;
  - `smumetrics.py`'s struct offsets;
  - 0018's IOKit lookup;
  - the darwin backend's handle bounds and sync locking;
  - the Metal plugin, which has no XT constants.
- **Residual notes:** running the daemon twice in one boot reloads the SMU firmware (INSTALL.md 7.1 forbids it), and
  mesboot's MES/KIQ ring writers never wrap (fine for the boot path).

---

## 13. Open work, in priority order

1. **Audit leftovers:** F11 is fixed (5.10). Its review raised older issues outside F11, all low:
   - Fixed (5.11): an absent `$MB` / `$PHXCTL` skipped its whole check; a symbolic link in the logical `PHX_ROOT` /
     `PHX_SBIN` path was resolved for the check and followed again at use; the kext the daemon loads (`$ACCEL`) was
     outside the check.
   - Root writes fixed names in `/tmp` that a user can plant as symbolic links. Reproduced:
     - `p0prefetch.sh`'s lock truncates the link's target;
     - the daemon's `wsp_restore` `.done` list deletes the paths listed in it;
     - the `disp_ovr` log has an rm/open race.
     On the owner's hardware only `disp_ovr` is reachable, and only with its opt-in flag, user code running before
     login, and a won race.

   The same discipline applies to anything new: reproduce, review against the code, apply, re-run section 10's
   checks, one finding group per commit with the evidence.
2. **The owner's hardware bring-up** (section 14). Support them through it and collect logs.
3. **The open kernel findings** (12.1), most valuable first:
   - K-08: wait for ring space and VMIDs without `gpuLock`;
   - K-11: a per-VMID "flush pending" flag (K-12, the two-phase deferred free, is done: 5.8);
   - per-process caps for K-06 and K-07, and page-table chunks given back to the pool;
   - then K-15, K-19, K-16, K-17, K-13, and K-18 (take the DDC/AUX line from the VBIOS connector table).
4. **TMR size from LOAD_TOC: done, not run on hardware.** Right after `LOAD_TOC`, `bringup_navi31.sh` (`toc_tmr`)
   reads `resp.tmr_size` from the PSP command buffer the kext leaves in VRAM (ring + 0x4000, response at +864, size
   at +16 of it: VRAM 0x3004370, one `phxctl vram` read) and uses it for `SETUP_TMR`, as Linux's `psp_load_toc` /
   `psp_tmr_init` do. A size up to the 20 MiB the VRAM layout keeps at 96 MiB (`PHX_VRAM_TMR_CAP`; nothing else lives
   below `fw_buf` at 128 MiB) is used; a bigger one stops the bring-up (`psp_die`-style, the watchdog reboots); an
   unreadable or zero one keeps the XT's `0x1300000`, which is what ran before. Each outcome prints a `TMR:` line,
   also appended to `fwaddr.log`. Host test `docs/audit/hosttests/tmr_test.sh` (52 checks: same, page round-up,
   smaller, at cap, over cap, zero, read error, malformed output, the offset read).
5. **EDID fallback for unknown monitors** (goes with K-18): when the live read fails, serve an EDID built from the
   GOP mode (DTD from OTG0's timing, a neutral name) instead of upstream's AOC/Acer. That means `PhxEdid.h` /
   `phxhead.h` (kernel-free, host-testable) + `phxfb.cpp` `loadEdid`. Only matters if DDC fails on the owner's
   monitor (`phx-edid-live` = `No`).
6. **A Linux-side diagnostic script for the owner: done, not run on hardware.** `tools/linux-diag/xtx-linux-diag.sh`
   (README next to it): on a Linux live USB with amdgpu, `sudo bash xtx-linux-diag.sh` writes a tarball with the
   card's PCI revision and BARs, firmware versions, each connector's status, modes and EDID, the DRM atomic state
   (connector to CRTC, modes), DC's hardware state log (OTG timings, link encoders), per-connector DP link/PHY state,
   the GOP mode and the TMR line from the kernel log, and a one-screen `summary.txt`. Read-only: it opens only the
   debugfs files on its fixed lists (several amdgpu debugfs files act when read: `amdgpu_gpu_recover` resets the
   GPU). `bash tools/linux-diag/test.sh` runs it on a fake sysfs/debugfs tree where those files carry a marker that
   must never reach the output (22 checks). Ask the owner to run it once: it is the data 13.5, 13.7 and K-18 need.
7. **Second monitor** (big, needs hardware): new captures of DC register writes **and** DMUB commands from Linux
   lighting the owner's monitor on its port (ftrace on the `amdgpu_dc_wreg` tracepoint + kprobes on the DMUB
   command submission), a generator to the `phx_s2_step` format, new allow-lists in `PhxPipe2.h` for that DIG/PHY,
   and the survey's pipe-0 requirement generalized.
8. **Keep up with upstream** (`leolivm/vermilion`): bring its new commits in with `git am -3` or a merge. Expect
   conflicts in README/INSTALL (branding).
9. **Wording/doc debt:** several daemon log messages still say `~/gpu/<flag>` (cosmetic; the mock suites match some
   of them, so change them together).

---

## 14. Hardware playbook (first attempt on the owner's Intel build)

The owner's `docs/VALIDATION.md` sets the rules for any hardware run, and they come first:
- a static review before anything is loaded;
- a recoverable test system with an independent boot path;
- one subsystem at a time;
- stop on any unexpected clock, voltage, temperature, power, memory or firmware error;
- a test record for every run: commit, macOS build, board model and revision, firmware, monitors, results, logs.

The steps below are a concrete first pass within those rules. Fill in the test record as you go.

Prereqs: plain macOS Tahoe 26.7.1 boots through OpenCore. VT-d off / `DisableIoMapper`, iGPU off, Above 4G on,
`MacPro7,1` + RestrictEvents. **One monitor connected.** A copy of the working EFI on a USB stick.

1. `xcode-select --install`, Homebrew, `brew install meson ninja glslang`, rustup (+ target x86_64-apple-darwin),
   `python3 -m pip install --user mako pyyaml markupsafe packaging`.
2. `git clone https://github.com/PiScript-ORG/Vermilion-XTX && cd Vermilion-XTX && scripts/build/all.sh
   --check`, then `scripts/build/all.sh`. If a step fails, keep the full output: it's the first real run of all.sh,
   so its bugs are yours to fix.
3. Install per `docs/INSTALL.md` sections 1-7 (`/Library/Vermilion`). Get the NVMTLDriver.bundle skeleton from
   NullMoth's package ([nullmoth/nvidia-macos-driver](https://github.com/nullmoth/nvidia-macos-driver); upstream used
   2.4.1). Boot-args `phxdebug=1 amfi=0x80 ipc_control_port_options=0` + AMFIPass + Lilu; `csr-active-config`
   `03 0A 00 00`; `SecureBootModel` `Disabled`.
4. OpenCore `UEFI > Output > Resolution` = `Max`.
5. Flags: `sudo touch /Library/Vermilion/phxboot-sdma /Library/Vermilion/phxboot-cg; echo 456 | sudo tee
   /Library/Vermilion/phxboot-uclk`. No `auto`, no `desktop`, no squat yet.
6. Reboot and wait for `done` in `/var/log/phxboot.log` (about 2.5 min upstream). **Collect:**
   - `/var/log/phxboot.log` (the whole thing; each boot starts with `== <date> phxboot(navi31...`);
   - `ioreg -l | grep -E 'phx-build|phx-bar0-len|phx-fb-size|phx-fb-aper-len|"model"'`;
   - `sudo /Library/Vermilion/sbin/phxctl regs 0x28dd 0x28de` (expect `0x00200000`, `0x00217fbf`);
   - `sysctl debug.phxvm`, `/Library/Vermilion/metaltest` (expect `Metal devices: 1` and `COMPUTE RESULT:
     4096/4096 correct`);
   - `ioreg -l | grep phx-edid-live`: `Yes` means macOS got the monitor's own EDID; `No` means the fallback EDID
     (K-18);
   - any `refusing:` line (an unsafe install: fix the ownership, don't set ALLOW_INSECURE);
   - after a hang, `/var/log/phxhang-*`.
7. Only if step 6 is clean: `sudo touch /Library/Vermilion/phxboot-auto; sudo nvram phxfb-squat=1`, reboot, and
   **don't log in until the login window has come back once**. Expected in the log: `Metal device ready`,
   `AGDC up`, `restarting WindowServer once`, `SUCCESS`, `done`.
8. **Rollback:** `sudo touch /Library/Vermilion/phxboot-off` (kill switch), `-phxbringupoff` / `-phxacceloff`
   boot-args, or disable the `VermilionBoot.kext` entry in OpenCore. Upstream INSTALL.md section 9 covers the full
   uninstall.

Before or after this, one Linux live USB session with `tools/linux-diag/xtx-linux-diag.sh` (13.6) records what Linux
sees on the same card and monitor: the reference for every comparison below.

What failure looks like and where to look:
- **No `phx-build`:** OpenCore didn't inject the kext (check the entry, `SecureBootModel`, the OC log).
- **Bring-up failed** (`navi31_up.sh` output in the log): the PSP/SMU replay. Compare with Linux. The `TMR:` line in
  `/Library/Vermilion/fwaddr.log` says what TMR size the PSP asked for at `LOAD_TOC` and what the bring-up did with it
  (13.4); a Linux live USB shows the same number (`reserve 0x... for PSP TMR`, 13.6).
- **`Metal device never came up`:** RADV/plugin. Run `metaltest` by hand. RADV logs to stderr (`radv-darwin: ...`):
  look for the canned device line and any `GB_ADDR_CONFIG` mismatch.
- **WindowServer crash loop → GOP:** plugin/translator. The `.ips` files are in `/Library/Logs/DiagnosticReports`.
- **GPU hangs (`phxhang`):** VM faults (`debug.phxvm`, `ptwalk.txt`). Re-check VT-d first.
- **Apps failing to allocate GPU memory:** `sysctl debug.phxvm`. Refusal cause 4 there is the half-of-RAM cap on
  all GPU clients (K-06) or a page allocation failure.

---

## 15. Reference data

- **Upstream:** https://github.com/leolivm/vermilion (base `9f138ed`, "docs: spirv-val is not needed at run time").
- **Fork:** https://github.com/PiScript-ORG/Vermilion-XTX (formerly `PiScript-ORG/vermilion`), branch `main`.
- **Mesa:** `f5cb8ee032adabef599ae892ec4e42d796b84da9` (gitlab.freedesktop.org/mesa/mesa). Upstream Mesa's canned
  XTX: `src/amd/drm-shim/amdgpu_devices.c` entry `gfx1100` (Android mirror `a334fb005bc`).
- **linux-firmware:** pinned commit `add225168d0d1ba4c174d5eb15272b53de01ad5a` (tag 20250917; unchanged to 20251111).
- **Linux references:** `amdgpu_ucode.c` (`kicker_device_list`, `amdgpu_is_kicker_fw`), `gfx_v11_0.c` (rlc_1 for
  rev 0xCE), `gfxhub_v3_0.c` (`gfxhub_v3_0_init_system_aperture_regs`), `gc_11_0_0_offset.h`
  (`regGCMC_VM_FB_LOCATION_BASE 0x1678`, `_TOP 0x1679`, `regGCMC_VM_SYSTEM_APERTURE_LOW_ADDR 0x167d`, `_HIGH 0x167e`,
  BASE_IDX 0), `amdgpu_psp.c` (`psp_tmr_init`, `psp_load_toc`).
- **Register addressing in this repo:** `mesboot.c` `SEG0(o) = 0x1260 + o` (GC seg 0), `SEG1(o) = 0xA000 + o`. DCN
  segment `0x34c0` (HUBPREQ0 surface address `0x34c0 + 0x060a/0x060b`). MMHUB FB location `0x1A8ED` (top,
  `PhxNativeABI.h`). `phxctl regs <abs dword>...`.
- **VRAM layout (upstream):** ring carve-out 48 MiB, TMR 96 MiB (size `0x1300000`), fw_buf 128 MiB (TOC in its last
  MiB), SMU tables 144-146 MiB, mesboot work area 160-164 MiB (GART PT `0xA000000`, rings, `SAFE_PAGE 0xA3FF000`),
  user page-table pool 164-240 MiB (`PHX_VRAM_PT_OFF 0xA400000`, size `0x4C00000`),
  scanout slots `0x1800000 + k*0x800000` (3 × 8 MiB), head-1 surface at 64 MiB. GART window 256 MiB at VA
  `0x7FFF00000000`. VRAM MC base `0x80_0000_0000`.
- **Kext properties:** `phx-build`, `phx-bar0-len`, `phx-fb-size`, `phx-fb-mc-base`, `phx-fb-phys`, `phx-fb-aper-len`,
  `phx-pci-cmd-before/after`. The PCI device gets `model` and `VRAM,totalMB`.
- **Boot-args:** `phxdebug=1` (required), `-phxbringupoff`, `-phxacceloff`, `-phxfboff`, `-phxedidstatic`,
  `-phxhotplugoff`, `-phxdpwatchoff`, `phxfaultdef=1`, `phxrecover=1`, `-phxfb0open`.
- **Flags** (`/Library/Vermilion/<name>`): `phxboot-off` (kill switch), `-desktop`, `-auto`, `-failed`, `-b21guard`,
  `-sdma`, `-cg`, `-uclk` (value), `-m7*`, `-aoc-rate`, `-dispovr`, `-noflip`, `-vcn`, `-hotplug`, `-hotplug0`,
  `-gamma`, `-dpwatch`, `-b15*` (upstream INSTALL.md 7.3 has the table).
- **Daemon env overrides:** `PHXBOOT_*` (every path; see the top of `phxboot-navi31.sh`), `PHXBOOT_NO_{SDMA,CG,UCLK,
  AOC,VCN,B15,WATCH}=1`, and the fork's `PHXBOOT_ALLOW_INSECURE=1`.
- **The owner's monitors:** unknown models. Ask before doing any display work.

---

## Audit log

- 2026-12-04 ~16:16 UTC: both audits started (section 12).
- ~16:50 UTC: the kernel audit finished. Its report and repro sources were committed as `docs/audit/`, and its patch
  was reviewed and integrated as six commits (5.8). Each commit compiles on its own; the host suites are unchanged.
  `docs/XTX.md`'s VRAM-window note was corrected (240 MiB, not ~164).
- Pushed `xtx-hardened`. The repository turned out to be renamed `PiScript-ORG/Vermilion-XTX`, and the owner's
  `main` had moved to `a4bba0b` (restructured README, `docs/VALIDATION.md`). That `main` was merged into the branch;
  README and INSTALL.md conflicts were resolved by keeping the owner's text plus this branch's pointers.
- ~17:08 UTC: the boot/userspace audit finished (section 12.2). Its report and host tests were committed, and its
  patch was reviewed and integrated as four commits (5.9), with the hang dump's `/private/tmp` change on top. Patch
  0018 was regenerated and checked against the reconstruction. Every suite was re-run.
- The owner asked for everything on `main`. `main` was fast-forwarded to the branch (it already contained the
  owner's `a4bba0b`), and `xtx-hardened` was deleted on GitHub.
- Later session, branch `claude/confident-davinci-rl0b0z`: 13.4 (TMR size from LOAD_TOC) and 13.6 (the Linux diag
  script) were committed. Then F11 (5.10): reviewed by four reviewers with adversarial verification, then the tests
  reviewer's gaps were closed. run.sh 204/205 at `PAR=6` (the `hp0_fail` flake, 3/3 alone), unsafe_mut 35/35,
  acl_test 421/421, and upfail, b21guard, bootflags, wsprefs and hotplug0 mutations all still caught through the
  changed harness.
- K-12 (5.8): the two-phase deferred free. A host simulator around the extracted client code reproduced the bug, and
  then two adversarial reviewers looked at it: no break, and six simulator gaps, all closed. kcheck clean, sim 20/20,
  mutations 21/21, recover_test 47/47, faultdef_test 18/18.
- 5.11: three of 13.1's older issues (absent paths, links on the way, the kext). Each refusal reproduced on the old
  daemon first. run.sh 214/214 at `PAR=4`, unsafe_mut 43/43, acl_test 421/421.
