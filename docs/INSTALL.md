# Upstream installation reference

> [!CAUTION]
> This is a development reference, not an RX 7900 XTX installation guide. The procedures below were inherited from leolivm's Vermilion and describe its RX 7900 XT reference machine. Do not apply its board-specific settings to an XTX without completing the [validation plan](VALIDATION.md).

Vermilion-XTX currently has no validated installation procedure. This document preserves the upstream manual setup, diagnostic and rollback instructions so developers can understand how the stack fits together. The kernel extensions, runtime interfaces and on-disk paths retain their original names ([naming guide](NAMING.md)).

Before any future hardware testing, prepare a separate bootable recovery environment and back up the EFI configuration. The original procedures relax macOS security protections; review those implications before use.

## 1. Upstream reference prerequisites

### Reference hardware and macOS

- **macOS Tahoe 26.7.1**, installed and booting with OpenCore. Other builds are untested: the plugin uses private
  Metal interfaces of this build, and a macOS update can break it (see [Known limits](#10-known-limits)).
- **Upstream reference GPU: AMD Radeon RX 7900 XT, PCI `1002:744c`, revision `0xcc`.** `VermilionBoot.kext` matches `0x744c1002` only. Register
  plans, display timings and watermarks were measured on one reference card and its two monitors (a DisplayPort AOC
  24G2W1G4 and an HDMI Acer KG241Q S). Those values have not been validated on the RX 7900 XTX. **This fork** prepares
  the **RX 7900 XTX** (revision `0xc8`: same firmware, its own RADV device entry, a GART aperture sized from the VRAM),
  untested on hardware: see [XTX.md](XTX.md), which also says what to expect with other monitors (one monitor, at the
  firmware's mode).
- BIOS: Above 4G decoding and Resizable BAR on, CSM off, plus the usual OpenCore settings for your board
  (unverified: whether the kexts need the full BAR has not been tested). On an Intel board, VT-d off, or OpenCore
  `Kernel > Quirks > DisableIoMapper` = `true`: the kexts hand the GPU physical system-memory addresses, which an
  active `AppleVTD` does not map for it ([XTX.md](XTX.md)).
- No other driver may bind the GPU: leave WhateverGreen out or disabled (it is disabled on the upstream reference machine).

### OpenCore

| Setting | Value | Why |
|---|---|---|
| `Misc > Security > SecureBootModel` | `Disabled` | an Apple secure boot model refuses the injected and unsigned kexts |
| `NVRAM > Add > 7C436110-AB2A-4BBB-A880-FE41995C9F82 > csr-active-config` | `03 0A 00 00` (data, = `0x0A03`) | SIP relaxed: `CSR_ALLOW_UNTRUSTED_KEXTS` (0x1), `CSR_ALLOW_UNRESTRICTED_FS` (0x2), `CSR_ALLOW_UNAPPROVED_KEXTS` (0x200), `CSR_ALLOW_UNAUTHENTICATED_ROOT` (0x800). This is the upstream reference machine's value. The last bit is needed only for the optional video decoder (section 5.5), which writes to the system volume |
| `NVRAM > Add > 7C436110-... > boot-args` | at least `phxdebug=1 amfi=0x80 ipc_control_port_options=0` | see below |
| `NVRAM > Delete > 7C436110-...` | contains `boot-args` and `csr-active-config` | so a changed value takes effect |
| `Kernel > Add` | Lilu, AMFIPass, `VermilionBoot.kext` (section 3) | |

Boot-args the stack needs:

| Boot-arg | Read by | Without it |
|---|---|---|
| `phxdebug=1` | `VermilionBoot` (`PE_parse_boot_argn("phxdebug")`) | the debug selectors stay closed, and the whole bring-up (`phxctl`, `mesboot`, `vcn_up.sh`) runs through them: no GPU |
| `amfi=0x80` | AMFI, with AMFIPass | WindowServer, Finder, Safari and every hardened app refuse the ad-hoc signed Metal plugin and the libraries it loads; the boot daemon then does not start the card for a desktop. Whether the accelerator kext can be approved for the first time without it is not known |
| `ipc_control_port_options=0` | the kernel | belongs to `amfi=0x80`, which makes the kernel take every app for one of Apple's and hold it to Apple's rules for task ports; not tried without |

The upstream reference machine also has `nvaccel=1`. The current `VermilionAccel` build does not read it (the check sits in a
code path that is compiled only without `NMX_ACCEL`, and `src/vermilion-accel/build.sh` defines `NMX_ACCEL`); it is harmless to
keep. Everything else in the upstream reference machine's boot-args (`debug=0x100 keepsyms=1`, audio, Bluetooth, CPU name and
power) is debugging or board-specific and not needed by Vermilion.

Boot-args you can add later to switch parts off without uninstalling (all read from the source):

| Boot-arg | Effect |
|---|---|
| `-phxacceloff` (or `-nvoff`) | `VermilionAccel` does not start: no accelerator, no `PhxAMDFB` |
| `-phxfboff` | `PhxAMDFB` leaves the firmware framebuffer alone |
| `-phxbringupoff` | `VermilionBoot` does not start (no bring-up, no user client) and its `PhxFBSquatter` does not take the framebuffer: the firmware console keeps the display |
| `-phxhotplugoff`, `-phxdpwatchoff` | the hot-plug and DP stream watcher flags of the boot daemon are refused |
| `-phxedidstatic` | the built-in EDIDs ([EDID.md](EDID.md)) are used instead of the live read |

### What `amfi=0x80` costs

`amfi=0x80` relaxes Apple Mobile File Integrity for the whole system: library validation is off for every process,
not only for WindowServer. Side effects seen on the upstream reference machine:

- **FairPlay / DRM-protected playback does not work** (for example Apple TV+ or Netflix in Safari). That this comes from `amfi=0x80`
  is not proven.
- **Privacy prompts of third-party apps are denied without a prompt.** tccd logs
  `CS_PLATFORM_BINARY set but not AppleSigned; prompt policy is Deny` and the app never shows up in System Settings >
  Privacy & Security > Microphone or Camera. The Screen & System Audio Recording pane still has a **+** button, so apps
  can be added there by hand; Microphone and Camera have no such button.

### Kexts that make AMFI relaxation work

- **Lilu** (acidanthera) and **AMFIPass** (a Lilu plugin, distributed with OpenCore Legacy Patcher) in `EFI/OC/Kexts`
  and `Kernel > Add`, Lilu before AMFIPass. The upstream reference machine runs AMFIPass 1.4.1.

### Identity (SMBIOS)

Generate your own SMBIOS with GenSMBIOS or macserial and put it in `PlatformInfo > Generic`. Never reuse someone
else's serial, MLB, ROM or UUID. The upstream reference machine uses the `MacPro7,1` model.

## 2. Build and fetch the firmware

Build every component as described in [BUILD.md](BUILD.md). The outputs land in `build/` (or `$VERMILION_OUT`):

| Output | Script | Installed in |
|---|---|---|
| `VermilionBoot.kext` | `scripts/build/kext.sh` | `EFI/OC/Kexts` (section 3) |
| `VermilionAccel.kext` | `scripts/build/accel.sh` | `/Library/Extensions` (section 4) |
| `NVMTLDriver` (Metal plugin executable) | `scripts/build/plugin.sh` | `/Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS` (section 5) |
| `libnvmtl_translate.dylib` (shader translator, LGPL-3.0-or-later, [src/translator](../src/translator/README.md)) | `scripts/build/translator.sh` | next to `NVMTLDriver` (section 5) |
| `libvulkan_radeon.dylib` (RADV) | `scripts/build/radv.sh apply`, then `scripts/build/radv.sh` | `/Library/GPUBundles/nvmtl` (section 5) |
| `air-runtime/` (the shader reader: LLVM 21.1.8 and zstd 1.5.7) | `scripts/build/llvm.sh`, on its own: not part of `all.sh` | next to `NVMTLDriver` (sections 5.2 and 5.4) |
| `libphxdec_hevc.dylib`, `libavcodec_phx.61.dylib`, `libavutil_phx.59.dylib` (optional video decode) | `scripts/build/phxdec.sh` | next to `NVMTLDriver` (section 5.5) |
| `phxctl`, `mesboot` | `scripts/build/tools.sh` | `/Library/Vermilion/sbin` and `/Library/Vermilion` (section 6) |
| `metaltest` (Metal-device probe) | `scripts/build/metaltest.sh` | `/Library/Vermilion` (section 6) |

The bring-up loads AMD microcode that this repository does not ship ([FIRMWARE.md](FIRMWARE.md)). Download it as the
desktop user (it goes to `~/gpu/fw/navi31`, and every file is checked against `tools/firmware/fw.lock`; section 6
copies it into the root-owned `/Library/Vermilion/fw/navi31`, where the boot scripts read it). The RX 7900 XTX loads
the same files as the XT (Linux amdgpu picks no XTX-specific microcode: [XTX.md](XTX.md)):

```sh
tools/firmware/fetch_firmware.sh
```

`kext.sh` needs this firmware too (it generates one header from `dcn_3_2_0_dmcub.bin`), so fetch it before building.

## 3. Inject VermilionBoot.kext with OpenCore

`VermilionBoot` is loaded by OpenCore, so it needs no approval in macOS.

1. Mount the EFI partition OpenCore boots from (for example `sudo diskutil mount disk0s1`; check with
   `diskutil list` which one it is).
2. Copy the kext (replace `/Volumes/EFI` with the mount point):

   ```sh
   sudo cp -R build/VermilionBoot.kext /Volumes/EFI/EFI/OC/Kexts/
   ```

3. Add a `Kernel > Add` entry in `EFI/OC/config.plist`, after Lilu and the VirtualSMC kexts (on the reference
   machine it sits after `SMCSuperIO.kext`; AMFIPass comes later in the list, which works because it only depends on
   Lilu):

   | Key | Value |
   |---|---|
   | `Arch` | `x86_64` |
   | `BundlePath` | `VermilionBoot.kext` |
   | `Comment` | `Vermilion-XTX boot kext` |
   | `Enabled` | `true` |
   | `ExecutablePath` | `Contents/MacOS/VermilionBoot` |
   | `MaxKernel` | (empty) |
   | `MinKernel` | `25.0.0` |
   | `PlistPath` | `Contents/Info.plist` |

4. Reboot. Check that the kext is loaded and which build it is:

   ```sh
   ioreg -l | grep phx-build
   ```

   One line with a number is the build of the loaded kext. No line means OpenCore did not inject it (check the
   entry, `SecureBootModel` and the OpenCore log).

To update later, build with `scripts/build/all.sh`, mount the EFI volume and run these two, then switch the PC off (not:
restart). The kext and the tools of section 6 belong together:

```sh
sudo sh tools/phxctl/update.sh kext /Volumes/EFI
sudo sh tools/phxctl/update.sh tools
```

`update.sh` refuses a build that is unfinished or from another version of the checkout, refuses while the driver runs,
checks every copy before anything is replaced, keeps your flags, and keeps the version before: `update.sh undo` for the
tools, `update.sh undo /Volumes/EFI` for the kext. By hand: copy the old kext out of the EFI first (for example to
`~/vermilion-rollback/`), copy the new one as `EFI/OC/Kexts/VermilionBoot.kext.new`, remove the old folder and rename the new
one to `VermilionBoot.kext`. Make one EFI change per boot.

## 4. Install VermilionAccel.kext (Auxiliary Kernel Collection)

`VermilionAccel` holds the `PhxAMDFB` framebuffer, the `NMXAccel` accelerator and `PhxAGDC`. It lives in
`/Library/Extensions` and is linked into the Auxiliary Kernel Collection (AuxKC), which needs a one-time approval.

Before you start:

- `accel.sh` ad-hoc signs the kext. An unsigned kext is refused.
- The kext's `Info.plist` must be valid XML. In particular, never put `--` inside an XML comment: IOKit then rejects
  the kext with a misleading "unsupported architectures" error.
- AMFIPass and the boot-args of section 1 must already be active (check `nvram boot-args`).

Steps:

1. Copy the kext and give it to root:

   ```sh
   sudo cp -R build/VermilionAccel.kext /Library/Extensions/
   sudo chown -R root:wheel /Library/Extensions/VermilionAccel.kext
   sudo chmod -R go-w /Library/Extensions/VermilionAccel.kext
   sudo chmod -R -N /Library/Extensions/VermilionAccel.kext
   ```

2. Ask the kernel to load it. The first time, this stages the kext and macOS asks for approval:

   ```sh
   sudo kmutil load -p /Library/Extensions/VermilionAccel.kext
   ```

3. Open System Settings > Privacy & Security, scroll to the message about blocked system software and click **Allow**.
4. Reboot (macOS rebuilds the AuxKC in `/Library/KernelCollections` on the Data volume, not the sealed
   `/System/Library/KernelCollections`).
5. Check:

   ```sh
   kmutil showloaded | grep org.vermilion.accel
   ```

   The AuxKC does not always load the kext at boot; the boot daemon loads it with `kmutil load -p` when it is missing
   (section 7), so an empty result before the daemon ran is not an error by itself.

To update the kext, keep the old one first (`sudo cp -R /Library/Extensions/VermilionAccel.kext ~/vermilion-rollback/`),
replace it, run `kmutil load -p` again and reboot. A changed kext can bring the Allow prompt back.

## 5. Install the Metal plugin, the translator and RADV

### 5.1 What goes where

| File | Destination | Notes |
|---|---|---|
| `NVMTLDriver` | `/Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/NVMTLDriver` | the Metal driver plugin |
| `libnvmtl_translate.dylib` | `/Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/libnvmtl_translate.dylib` | the plugin opens the copy next to itself first, else `/Library/GPUBundles/nvmtl/libnvmtl_translate.dylib` |
| `libvulkan_radeon.dylib` | `/Library/GPUBundles/nvmtl/libvulkan_radeon.dylib` | opened directly by the plugin |
| `libLLVM.dylib`, `libzstd.1.dylib` | `/Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/air-runtime/` | the shader reader (5.2): without it no shader works |
| `nvrm610.conf` (optional) | `/Library/GPUBundles/nvmtl/nvrm610.conf` | runtime knobs, `KEY=VALUE`, the first occurrence of a key wins |
| `nvmtl-allow.txt` | `/Library/GPUBundles/nvmtl-allow.txt` | which processes get the Metal device; the boot daemon rewrites it at every boot |
| `aircache/`, `spvcache/` | `/Library/GPUBundles/nvmtl/` | shared shader caches |

Every file must be owned by `root:wheel`, not writable by group or others, and readable by everyone (WindowServer runs
as `_windowserver` and must read the bundle, the libraries and the allow list). Every Mach-O must be ad-hoc signed
(`codesign -fs -`; the build scripts do it). **An unsigned plugin or dylib makes WindowServer fail to create its Metal
device, and the boot falls back to the firmware framebuffer.**

### 5.2 Runtime pieces Vermilion-XTX does not ship

- **The `NVMTLDriver.bundle` skeleton** (its `Info.plist` and resources). Vermilion builds only the executable that
  goes into `Contents/MacOS`. On the upstream reference machine the bundle came from NullMoth's driver package (the bundle that
  nullarc's install script stages is NullMoth 2.4.1), and Vermilion's executable replaced the one inside it. You need
  an existing `NVMTLDriver.bundle` in `/Library/GPUBundles` before step 5.3 (unverified: a minimal hand-written
  `Info.plist` has not been tested).
- **The shader reader**: `air-runtime/libLLVM.dylib` with `libzstd.1.dylib` next to it, in the bundle's `Contents/MacOS`. The
  plugin reads every compiled shader with it (`src/metal-plugin/NVMTLLibraryLoad.m`). Without it, and without `air-opt`
  below, no shader can be translated and WindowServer dies as soon as it gets the Metal device. That happened on the
  first desktop attempt of another RX 7900 XTX (ownback/vermilion-xtx, November 2026). Build it once from the official
  sources, which the script checks by SHA-256:

  ```sh
  sh scripts/build/llvm.sh
  ```

  It needs cmake 3.23 or newer, ninja and python3, about 12 GB of disk and 30 to 90 minutes. Section 5.4 installs the result.
  The script comes from ownback/vermilion-xtx, where its output read 70,053 shaders of macOS 26.7.1 and its apps exactly
  like NullMoth's copy; this fork has not run it yet. NullMoth's bundle carries such a copy (LLVM 21.1.8 as well), which works too.
- **`spirv-val`** (SPIRV-Tools) is **not needed at run time.** The plugin calls the translator through `nvmtl_translate`
  (`src/translator/wrapper/src/lib.rs`), and that path (`translate_native_no_retry*` in
  `src/translator/translator/src/lib.rs`) never runs `spirv-val`. The upstream reference machine has no `spirv-val` in any of the
  searched paths and the accelerated desktop works. Only the translator's own library entry points, command-line
  examples and tests validate with it: install Homebrew's `spirv-tools` (or set `METAL2VULKAN_SPIRV_VAL` to an absolute
  path) if you run those.
- **`/Library/GPUBundles/nvmtl/air-opt`**, an LLVM tool from Apple's Metal toolchain. The plugin spawns it only when
  the shader reader is missing or cannot read a shader; it is an Apple binary and is not redistributed. Copy it from your own
  Xcode / Metal toolchain if you need it (unverified: how often the fallback is hit, and where the reference
  machine's copy came from).
- **The Vulkan loader** `/Library/GPUBundles/nvmtl/libvulkan.dylib` with `radeon_icd.json`. The plugin uses it only when
  it cannot open `libvulkan_radeon.dylib` directly, so it is optional.

### 5.3 Install the plugin executable

Keep the previous binary, copy the new one next to it, then move it over in one step (a process that maps the old
file keeps its copy):

```sh
sudo mkdir -p ~/vermilion-rollback
sudo cp -p /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/NVMTLDriver ~/vermilion-rollback/NVMTLDriver.prev
sudo cp build/NVMTLDriver /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/NVMTLDriver.new
sudo chown root:wheel /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/NVMTLDriver.new
sudo mv /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/NVMTLDriver.new /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/NVMTLDriver
```

### 5.4 Install the translator, RADV and the shader reader

```sh
sudo cp build/libnvmtl_translate.dylib /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/.tr.new
sudo chown root:wheel /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/.tr.new
sudo mv /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/.tr.new /Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/libnvmtl_translate.dylib
sudo mkdir -p /Library/GPUBundles/nvmtl
sudo cp build/libvulkan_radeon.dylib /Library/GPUBundles/nvmtl/libvulkan_radeon.dylib.new
sudo chown root:wheel /Library/GPUBundles/nvmtl/libvulkan_radeon.dylib.new
sudo mv /Library/GPUBundles/nvmtl/libvulkan_radeon.dylib.new /Library/GPUBundles/nvmtl/libvulkan_radeon.dylib
```

(Keep the previous copies in `~/vermilion-rollback` first, as in 5.3.)

The shader reader (5.2) has its own installer. It checks the files, copies both libraries into the bundle's `air-runtime` folder
and their licenses into `Contents/Resources/air-runtime`:

```sh
sudo sh tools/phxctl/air_runtime_install.sh build/air-runtime
```

Create the shared shader caches, owned by WindowServer's user and writable by nobody else (WindowServer loads what is
in them as compiled shaders), and a first allow list that lets every process use Metal:

```sh
sudo mkdir -p /Library/GPUBundles/nvmtl/aircache /Library/GPUBundles/nvmtl/spvcache
sudo chown _windowserver:wheel /Library/GPUBundles/nvmtl/aircache /Library/GPUBundles/nvmtl/spvcache
sudo chmod 0755 /Library/GPUBundles/nvmtl/aircache /Library/GPUBundles/nvmtl/spvcache
printf '*\n' | sudo tee /Library/GPUBundles/nvmtl-allow.txt >/dev/null
sudo chmod 644 /Library/GPUBundles/nvmtl-allow.txt
```

**When a change takes effect:** new processes load a new plugin, translator or RADV at once; WindowServer keeps the
copy it loaded until the next boot. The SPIR-V cache key carries the translator build, so old cache entries are not
reused after a translator change and nothing has to be wiped. Never delete a process's shader caches as a side effect
of an install: every first use then recompiles and clients can time out.

### 5.5 Optional: hardware video decode

1. Copy `libphxdec_hevc.dylib`, `libavcodec_phx.61.dylib` and `libavutil_phx.59.dylib` into
   `/Library/GPUBundles/NVMTLDriver.bundle/Contents/MacOS/`, with the same copy / chown / move pattern.
2. Build the VideoToolbox bundle with `src/video-decoder/vtbundle/build.sh`. It has to go into `/System/Library/Video/Plug-Ins`:
   `/Library/Video/Plug-Ins` is scanned in a mode that drops ad-hoc signed bundles.
3. That directory is on the sealed system volume. `tools/phxctl/sysvol_install.sh` installs into it the way OpenCore
   Legacy Patcher's root patches do: it mounts the live system volume read-write at `/System/Volumes/Update/mnt1`,
   copies the bundle (root:wheel, `go-w`), and blesses a new boot snapshot. It refuses to run unless
   `csrutil authenticated-root status` says disabled (the `0x800` bit of section 1). The change is live after the next
   reboot.

   ```sh
   sudo sh tools/phxctl/sysvol_install.sh src/video-decoder/build/PhxVideoDecoder.bundle /System/Library/Video/Plug-Ins
   ```

   After this the system snapshot is no longer sealed: macOS offers only full (not delta) updates, and a macOS update
   replaces the system volume and removes the bundle. `sudo sh tools/phxctl/sysvol_install.sh --remove /System/Library/Video/Plug-Ins/PhxVideoDecoder.bundle`
   removes it (again live after a reboot).
4. Decode also needs the VCN engine up: the `phxboot-vcn` flag of section 7. `touch /Library/GPUBundles/nvmtl/phxdec-off`
   turns the decoder off without uninstalling it.

### 5.6 Optional: relocating the bundles for sandboxed GPU processes

`tools/phxctl/relocate_gpubundle.sh` (from nullarc) moves `NVMTLDriver.bundle` and `nvmtl/` from `/Library/GPUBundles`
to `/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/PhxGPU` and leaves symlinks behind. The reason:
sandboxed GPU processes (WebKit's `com.apple.WebKit.GPU`, Chromium and Electron helpers) may map executables only from
system paths, and `/Library/GPUBundles` is readable but not executable for them. That `CoreTypes.bundle` directory is a
firmlink into the writable Data volume, so the sealed system volume is not touched and no `csr` bit is needed. The
originals are kept in `/Library/GPUBundles-backup`; the script is idempotent and checks the plugin's signature at the
end. Run it as root after the plugin is installed. The upstream reference machine's documented install paths are the
`/Library/GPUBundles` ones; whether it runs relocated, and whether Navi 31 needs this, is not recorded (unverified).

## 6. The tools directory `/Library/Vermilion` (root-owned)

This fork installs the boot daemon, its scripts and tools into a root-owned directory, `/Library/Vermilion`
(`PHX_ROOT`), and `phxctl` / `mesboot` into `/Library/Vermilion/sbin` (`PHX_SBIN`). Upstream kept them in `~/gpu` of
the desktop user, where anything running as that user could change what root runs at the next boot, and in
`/usr/local/sbin`, which Homebrew on Intel Macs makes writable by the user. The daemon now checks this at every boot:
if a non-root user can change anything it runs (this directory, `PHX_SBIN`, the daemon script,
`/Library/Extensions/VermilionAccel.kext` (section 4), or a directory above one), it logs `refusing: <path> can be changed by a non-root user` and behaves as if the kill switch were set (no
bring-up; a squat boot reboots onto the firmware framebuffer). `PHXBOOT_ALLOW_INSECURE=1` in the LaunchDaemon's
`EnvironmentVariables` turns the check off (it then logs a `WARNING` line instead); don't, unless you know why.

"Can be changed" covers the owner (root), the mode (no group or other write; a sticky directory above is fine),
symbolic links (none in what is checked; one on the way to it, such as a linked `PHX_SBIN`, must be owned by root
and sit in directories only root can change), paths that do not exist (`mesboot` or `phxctl` missing, or the kext:
the nearest directory that does exist must not be writable by anyone but root, sticky or not, since a user could
create the missing path there), and **ACLs** (`ls -led <path>`; the refusal quotes the entry: `refusing: <path> (ACL entry 0:
user:alice allow write) can be changed ...`):

- In `/Library/Vermilion`, the daemon script, `mesboot`, `phxctl` and the kext, any `allow` entry is refused, whatever it lists:
  `ls` does not print an entry's generic rights, so one that shows only `read` (or nothing) can still grant write. The
  install below removes every ACL there (`chmod -R -N`).
- A directory above them (`/Library`, `/`) may keep `allow` entries that list only `list`, `search`, `readattr`,
  `writeattr`, `readextattr`, `writeextattr` and `readsecurity`; any other (or an empty list) is refused.
- `deny` entries, such as the `group:everyone deny delete` macOS puts on home directories, are fine everywhere.
- A path `ls -led` fails on is refused too.

If the refusal names `/Library` (on the writable Data volume), look with `sudo ls -led /Library` and remove the entry it
shows (`sudo chmod -a# <n> /Library`) rather than turning the check off. `/` is the sealed system volume and cannot be
changed in place: if it is ever `/` that is named, report it (with the entry) instead.

Before the first boot with the daemon installed, `ls -led / /Library /Library/Extensions` should show no `allow` entry outside that list
(macOS normally puts none there). A refusal is safe (the box boots on the firmware framebuffer), but it costs a boot.

The LaunchDaemon passes `PHX_ROOT`, `PHX_SBIN` and the desktop user's short name `PHX_USER` (section 7.1); the
daemon exports `PHX_ROOT` and `PHX_SBIN` to every script it runs. Without them the scripts fall back to the upstream
paths (`~/gpu`, `/usr/local/sbin`), so the upstream layout still works with `PHXBOOT_ALLOW_INSECURE=1`.

Install, from the checkout (the firmware of section 2 is in `~/gpu/fw/navi31` until you copy it here):

```sh
V=/Library/Vermilion
sudo mkdir -p $V/phxctl $V/vcnup/vcn $V/sbin $V/fw
sudo cp tools/phxctl/phxboot-navi31.sh $V/
sudo cp tools/phxctl/navi31_up.sh tools/phxctl/bringup_navi31.sh $V/phxctl/
sudo cp tools/phxctl/gfx_cg.sh tools/phxctl/sdma_idle.sh tools/phxctl/uclk.sh tools/phxctl/smumetrics.py tools/phxctl/ptwalk.sh $V/
sudo cp tools/phxctl/m7_boot.sh tools/phxctl/m7_phase.sh tools/phxctl/dispovr.sh $V/
sudo cp tools/phxctl/b15_boot.sh tools/phxctl/wm144.sh tools/phxctl/det.sh tools/phxctl/dalwm.sh tools/phxctl/dal.sh tools/phxctl/hubp_dlg.sh tools/phxctl/p0prefetch.sh $V/
python3 tools/phxctl/vcn_m1_gen.py
sudo cp tools/phxctl/vcn_up.sh $V/vcnup/
sudo cp tools/phxctl/vcn/vcn0_area.bin tools/phxctl/vcn/vcn0_ram.bin tools/phxctl/vcn/vcn0_layout.sh $V/vcnup/vcn/
sudo cp build/phxctl $V/phxctl.bin
sudo cp build/metaltest $V/metaltest
sudo cp build/phxctl build/mesboot $V/sbin/
sudo cp build/phxdisplay $V/phxctl/          # when it was built (flag phxboot-displays, 7.3)
sudo cp -R ~/gpu/fw/navi31 $V/fw/
sudo chown -R root:wheel $V
sudo chmod -R go-w $V
sudo chmod -R -N $V          # no ACLs (an inherited entry granting write would make the daemon refuse to run)
sudo chmod 755 $V/vcnup/vcn_up.sh $V/phxboot-navi31.sh
```

`vcn_m1_gen.py` writes the VCN data files into `tools/phxctl/vcn/`; `vcn_up.sh` checks their md5s before it runs.
Anything you add later (flags, a rebuilt binary) goes in with `sudo` too, so it stays root-owned.

| Path (`V=/Library/Vermilion`) | Used by |
|---|---|
| `$V/phxboot-navi31.sh` | the LaunchDaemon |
| `$V/phxctl/navi31_up.sh`, `$V/phxctl/bringup_navi31.sh` | the bring-up (`navi31_up.sh` changes into `$V/phxctl` and runs `bringup_navi31.sh` from there, then `sdma_idle.sh` and `gfx_cg.sh`) |
| `$V/fw/navi31/` | `bringup_navi31.sh`, `vcn_up.sh` (section 2) |
| `$V/sbin/phxctl` | the daemon, `navi31_up.sh`, `bringup_navi31.sh`, `ptwalk.sh`; it is also the temperature guard (`phxctl guard`) |
| `$V/sbin/mesboot` | `navi31_up.sh` (GART, MES, KIQ, queues), `vcn_up.sh` |
| `$V/phxctl.bin` | `b15_boot.sh` and its helpers, `m7_boot.sh`, `vcn_up.sh`, and `gfx_cg.sh`, `sdma_idle.sh`, `uclk.sh` when you run them by hand |
| `$V/phxctl/phxdisplay` | every monitor on any socket (flag `phxboot-displays`, [src/display-core](../src/display-core/README.md)) |
| `$V/gfx_cg.sh`, `sdma_idle.sh` | the power saving: part of the bring-up, which refuses to start the card when one of them is missing |
| `$V/uclk.sh` (+ `smumetrics.py` for `uclk.sh show`), `ptwalk.sh` | the daemon's memory clock pin and hang dump |
| `$V/m7_boot.sh`, `m7_phase.sh` | the second monitor at boot (`m7_boot.sh` finds `phxctl.bin` and `m7_phase.sh` next to itself) |
| `$V/b15_boot.sh`, `wm144.sh`, `det.sh`, `dalwm.sh`, `dal.sh`, `hubp_dlg.sh`, `uclk.sh`, `p0prefetch.sh` | the display power recipe; `b15_boot.sh` refuses to run when one of the first six is missing |
| `$V/dispovr.sh` | the display overrides before the WindowServer restart |
| `$V/vcnup/vcn_up.sh` (executable) + `vcnup/vcn/` | the VCN bring-up |
| `$V/metaltest` | the Metal-device probe (below) |
| `$V/cgmode`, `$V/cdpref` | optional helpers, not in this repository; when missing, `b15_boot.sh` and the gamma step log it and go on |

The daemon (root) writes its state files here too (`hubp_dlg.saved`, `phxboot-rate-last`, `phxboot-b21guard.orig`,
...). Running a helper script by hand: `sudo PHX_ROOT=/Library/Vermilion PHX_SBIN=/Library/Vermilion/sbin <script>`.

After an update of an older install, copy all of the scripts and both binaries again, not just some: they belong together.
`sudo sh tools/phxctl/update.sh tools` does this whole section, also the first time (it needs a build by `scripts/build/all.sh`).

### `metaltest`

The daemon decides whether the Metal device is live by running `/Library/Vermilion/metaltest`, built from
[`tools/metaltest/metaltest.m`](../tools/metaltest/metaltest.m) by `scripts/build/metaltest.sh` (the same source the
reference machine runs). It prints `Metal devices: <n>` and the device names, then compiles and runs a small compute
kernel on the GPU and prints `COMPUTE RESULT: 4096/4096 correct` when every value is right (exit code 0; the source
lists the other exit codes). How the daemon uses it:

- It is run as the desktop user (`sudo -u <user> /Library/Vermilion/metaltest`), up to 40 times, one second apart, after `NMXAccel`
  is up and `PhxAMDFB` holds the panel.
- Its stdout and stderr are merged; the daemon looks for the text `Metal devices: 1`. Any run whose output contains it
  counts as "the Metal device is ready". No such line after 40 tries fails the desktop attempt (fallback to the firmware
  framebuffer).
- It must exit on its own each time (the daemon waits for each run).
- Its process name must be allowed by `/Library/GPUBundles/nvmtl-allow.txt` (a `*` line or a `metaltest` line), or the
  plugin gives it no device.

Once the device is there, the daemon runs it one more time and lets it finish (30 s at most). This is the first shader that goes
through the whole chain: compiled, read, translated, run on the card, checked. The log line starts with `shader check:`.

- `4096/4096 correct`: the desktop attempt goes on.
- A GPU error, a wrong result or no answer from the card: no desktop, the PC switches off (`the card does not compute right`).
- The shader did not compile: the log says `NOT PASSED` and the attempt goes on, because before a login that can also
  be macOS' own compiler service (unverified). If WindowServer then dies, look at the shader reader (5.2) and the
  translator first.

## 7. The boot daemon

### 7.1 Install the LaunchDaemon

`/Library/Vermilion/phxboot-navi31.sh` was copied in section 6. Render the LaunchDaemon from the template, as the
desktop user, replacing `@PHX_ROOT@` with `/Library/Vermilion` and `@PHX_USER@` with your short name (the template
also sets `PHX_ROOT` and `PHX_SBIN` from it):

```sh
sed -e "s|@PHX_ROOT@|/Library/Vermilion|g" -e "s|@PHX_USER@|$(id -un)|g" tools/phxctl/local.phxboot.plist.in | sudo tee /Library/LaunchDaemons/local.phxboot.plist >/dev/null
sudo chown root:wheel /Library/LaunchDaemons/local.phxboot.plist
sudo chmod 644 /Library/LaunchDaemons/local.phxboot.plist
plutil -lint /Library/LaunchDaemons/local.phxboot.plist
```

The job runs `/bin/bash <PHX_ROOT>/phxboot-navi31.sh` once per boot (`RunAtLoad`, `LaunchOnlyOnce`) and logs to
`/var/log/phxboot.log`.

launchd loads every plist in `/Library/LaunchDaemons` at boot, so the normal next step is a reboot. You can also load
it now with:

```sh
sudo launchctl bootstrap system /Library/LaunchDaemons/local.phxboot.plist
```

but that starts the daemon at once (`RunAtLoad`): it powers the GPU up in the running session. Do that only on a boot
where the daemon has not run yet (a first install). A second start in the same boot is refused (`refused: warm card`):
the bring-up loads the SMU firmware, and loading it again into a running SMU is something the Linux driver never does.

### 7.2 What it does at each boot

1. Waits up to 60 s to see whether this is a **squat boot**: when the one-shot NVRAM variable `phxfb-squat` is set,
   `VermilionBoot`'s `PhxFBSquatter` takes the IOFramebuffer category, so the firmware console never starts and the
   screen stays dark until the daemon arms the display. Otherwise the firmware framebuffer (GOP) drives the screen.
2. Stops if the kill switch `/Library/Vermilion/phxboot-off` exists (a squat boot first reboots onto the firmware framebuffer).
   In Safe Mode it starts nothing either.
3. Stops if the in-progress mark `/var/db/phxboot.pending` exists, i.e. the previous desktop attempt never finished:
   it creates the kill switch, clears the one-shots and stays on the firmware framebuffer (rebooting first on a squat
   boot). The same for the bring-up mark `/var/db/phxboot.bringup` (set from the bring-up until `NMXAccel` is up):
   the box hung or went down during the bring-up (`previous bring-up did not finish`).
4. A **desktop-arm boot** is a squat boot or one with `/Library/Vermilion/phxboot-desktop`. On it, the daemon first looks for
   the parts of section 5 (plugin, translator, RADV, shader reader). When one is missing, it does not start the card: the
   firmware framebuffer stays and `phxboot-failed` is set (a squat boot reboots onto it). Otherwise it sets `phxfb-boot` (read once by `PhxAMDFB`).
5. Waits for `phx-build` in ioreg and loads `VermilionAccel.kext` with `kmutil load -p` if the AuxKC did not (without it
   the card is not started). Then it runs the bring-up, `/Library/Vermilion/phxctl/navi31_up.sh`: PSP, SMU, RLC, GART, MES,
   KIQ, compute and gfx queues, then the power saving (both SDMA engines started idle, clock gating), a check that the
   card calms down, and the temperature guard, which stays (section 7.5). Then the memory clock pin behind its flag, and
   `mesboot claim`. The bring-up can end in three ways:
   - `navi31 up: ...`: all of that worked.
   - `refused: ...`: nothing was written to the card, most often because it is not cold (`warm card`: Linux, Windows or an
     earlier macOS session started it, and a restart does not always reset a card). The boot goes on without
     acceleration, no kill switch. Shut the PC down, wait a few seconds and switch it on again.
   - `navi31 NOT up: ...` (the daemon logs `bring-up FAILED`): the card is half-started. The kill switch goes on, so that the
     next boot does not repeat it, and the PC **switches itself off within 3 minutes**: the bring-up arms that timer before
     its first write and cancels it only when everything worked.
6. Without a desktop arm: writes an allow list that gives every app Metal (WindowServer stays on the firmware
   framebuffer), logs `no desktop arm: GOP + Metal for apps` and `done`.
7. With a desktop arm: touches the in-progress mark, waits for `PhxAMDFB` on the panel and for `metaltest`, tries one
   shader (section 6), refuses if a user is logged in, arms the display pipe and `PhxAGDC`, lights the second monitor (flag), restarts WindowServer
   **once** so it enumerates the Metal device, then watches 120 s for WindowServer crashes. Three crashes (or no
   WindowServer) = revert: the next boot is on the firmware framebuffer. Success logs `SUCCESS`, removes the mark,
   re-arms `phxfb-squat` for the next boot when `/Library/Vermilion/phxboot-auto` exists, and logs `done`.
8. After `done`: clock gating once more, then VCN, the late memory clock call, hot-plug, gamma, the DP stream watcher and
   the display power recipe, each behind its flag, then a watch that keeps the temperature guard running and reverts to the
   firmware framebuffer after two WindowServer GPU hangs within five minutes.

**Nobody may be logged in at the console or over an interactive SSH session before the WindowServer restart**: the
daemon checks `who` before arming and again right before the restart, and a logged-in user fails the attempt. Turn
automatic login off.

### 7.3 Flag files

All flags are files in `/Library/Vermilion`, created as root so the directory stays root-owned. "Present" means the
file exists (`sudo touch /Library/Vermilion/<flag>`); some take a value (`echo 2 | sudo tee /Library/Vermilion/<flag>`). Removing a flag turns its step off at the next boot. Defaults below are "absent" unless
stated.

| Flag | Read when | Effect |
|---|---|---|
| `phxboot-off` | start | **kill switch**: the daemon does nothing (a squat boot reboots onto the firmware framebuffer). Set by the daemon after an unfinished attempt and after a failed or unfinished bring-up |
| `phxboot-desktop` | start | one desktop-arm attempt on a non-squat boot; removed by the daemon (one-shot) |
| `phxboot-auto` | success / GOP boot | re-arms `phxfb-squat` for the next boot after a `SUCCESS`, and on a GOP boot unless `phxboot-failed` exists: the accelerated desktop at every boot |
| `phxboot-failed` | GOP boot | written by the daemon at every revert to the firmware framebuffer; while it exists a GOP boot does not re-arm `phxfb-squat` (no reboot loop after a real failure). A `SUCCESS` removes it; remove it by hand after fixing the cause |
| `phxboot-b21guard` | start | the login-window guard (7.4). Absent or anything but `0` = on (default); `0` = the daemon never touches `SHOWFULLNAME` |
| `phxboot-uclk` (value: MHz, e.g. `456`) | after the bring-up and after `done` | memory clock hard minimum, against a picture that glitches when the memory clock switches under GPU load. It costs power at idle and has nothing to do with heat |
| `phxboot-m7-aocmodes` or `phxboot-m7-aoc144` | before the claim | head 0 lists the DisplayPort monitor's 60 and 144 Hz modes |
| `phxboot-displays` (empty, or `boot` = only the monitor with the boot picture) | after the bring-up, desktop boots | **never run on a real card yet.** `phxdisplay` lights up to four monitors with AMD's own display code, before macOS uses the card; its output is in `phxdisplay.log`. `phxboot-uclk`, `-m7*`, `-aoc-rate`, `-hotplug*`, `-gamma`, `-dpwatch` and `-b15` are then ignored. If it fails after it changed something, the PC switches off and the flag becomes `phxboot-displays.failed`, so it is not tried again until you rename it back. Start with `boot`. Kext, accelerator and Metal plugin must come from the same build |
| `phxboot-anylib` | desktop arm | go on although neither `amfi=0x80` is set nor an exception for our files is installed. Without it the daemon leaves the card alone then: macOS would refuse the Metal plugin in WindowServer, which `metaltest` cannot notice |
| `phxboot-vram` (names of apps, separated by commas; empty = every app) | after `done`, desktop boot | **not yet run on this fork's cards** (the code it is based on runs on another RX 7900 XTX: 841 instead of 43 GB/s). Textures and render targets of apps that start from then on live in the card's own memory. The kext first tests clearing that memory (`sysctl debug.phxbo_vram_selftest`, 1 = passed); without a pass, and whenever there is no room, they stay in the PC's memory. WindowServer only when it is named. `sysctl debug.phxbo_vram_stat` shows how it goes. While it is new the flag is called `phxboot-vram.failed`; it gets its name back after five quiet minutes, so a crash is not repeated at the next boot |
| `phxboot-m7` | desktop arm | the second monitor at boot (`m7_boot.sh light` before the arm, `bind` after it); any failure = one monitor this boot |
| `phxboot-aoc-rate` (value: `144`, `60` or `last`) | desktop arm, before the restart | puts the DisplayPort monitor at 144 Hz before the WindowServer restart. Needs the head-0 mode list flag and `phxboot-b15` (plus `phxboot-b15-2pipe` with two monitors, `phxboot-m7` with one); `last` = the rate remembered in `phxboot-rate-last` |
| `phxboot-dispovr` | right before the restart | `dispovr.sh`: a CoreDisplay override per connected display so a new display set defaults to its highest refresh rate. It writes only files it created (key `phx-override`) under `/Library/Displays/Contents/Resources/Overrides` |
| `phxboot-noflip` | after the restart | keeps the copy into the scanned surface instead of the DCN A/B flip (ignored when GPU present is on) |
| `/Library/GPUBundles/nvmtl/ws-gpu-present` | before and after the restart | GPU present: the plugin flips the display itself (`debug.phxscan=1`) and the display pipe's copy is skipped. With `phxboot-displays` on every screen, each on its own: what the GPU does not show, the CPU copies (`sysctl debug.phxscan_heads debug.phxredo_stat`) |
| `phxboot-vcn` | after `done` | VCN 0 up (`vcnup/vcn_up.sh --run`, log `/Library/Vermilion/vcnup/boot.log`), then `debug.phxvcn=1` and `debug.phxmmvm=1`; needed for hardware video decode. Skipped on a boot whose second monitor came up out of phase |
| `phxboot-hotplug` | after `done`, two monitors bound | `debug.phxhotplug=2`: the HDMI monitor's unplug / plug takes head 1 offline / online |
| `phxboot-hotplug0` (value `1` observe or `2` act; empty = `1`) | after `done`, desktop boot | `debug.phxhotplug0`: the same for the DisplayPort monitor on head 0 |
| `phxboot-gamma` | after `done`, two monitors bound | `debug.phxgamma=1`: gamma tables for head 1 (only reach the kext when CoreDisplay's `useIOP_gamma_onAMD` is false) |
| `phxboot-dpwatch` (value `1` or `2`; empty = `1`) | after `done`, desktop boot | `debug.phxdpwatch`: the DP stream watcher (2 = also the stuck-stream fix); its events go to the boot log |
| `phxboot-b15` | after `done`, desktop boot | `b15_boot.sh`: the display power recipe (watermarks, DET, DAL watermark table, HUBP rate group, then memory self-refresh) with an underflow watchdog for the whole boot |
| `phxboot-wsprefs` | before the restart | no longer used; the daemon only logs that it can be removed |

Flags read by the helper scripts, not by the daemon itself:

| Flag | Read by | Effect |
|---|---|---|
| `phxboot-b15-dpm` | `b15_boot.sh` | memory and fabric clocks may drop at idle (UCLK unpinned, FCLK switch allowed) |
| `phxboot-b15-2pipe`, `-2pipe-sr`, `-2pipe-dalwm`, `-2pipe-p0pf` | `b15_boot.sh` | the two-monitor variant of the recipe and its optional steps |
| `phxboot-m7-rate` (`144`, `165` or `last`) | `m7_boot.sh` | the HDMI monitor's rate at boot (absent = 60 Hz) |
| `phxboot-m7-modes` (`1`) | `m7_boot.sh` | head 1 lists several refresh rates in System Settings |
| `phxboot-m7-head1` (`plan` or `1080`) | `m7_boot.sh` | head 1's size (absent = 1680x1050) |
| `phxboot-m7-direct165` | `m7_boot.sh` | the old direct 165 Hz light |
| `phxboot-c3-off` | `m7_boot.sh` | turns off the cold-boot PHY SRAM load (on by default) |
| `phxboot-rate-last` | `m7_boot.sh`, written by `b15_boot.sh` | state file: the last stable rates |

The upstream reference machine runs with `auto`, `uclk` (`456`), `m7`, `m7-aocmodes`, `m7-aoc144`, `m7-modes`,
`m7-head1`, `m7-rate` (`165`), `aoc-rate` (`144`), `dispovr`, `b15`, `b15-dpm`, `b15-2pipe`, `b15-2pipe-sr`,
`b15-2pipe-p0pf`, `hotplug`, `hotplug0` (`2`), `dpwatch` (`2`) and `vcn`. Most of these are tuned to its two monitors.
Start with no flag at all on one monitor; add `auto` once a desktop boot has worked (section 8), and `uclk` (`456`) only
if the picture glitches while the GPU works.

Upstream's flags `phxboot-sdma` and `phxboot-cg` (power saving) are gone: both steps always run, because without them the
idle card draws about 250 W, its hotspot at 110 °C and the fans at full.

The LaunchDaemon can also pass `PHXBOOT_NO_UCLK=1`, `PHXBOOT_NO_AOC=1`, `PHXBOOT_NO_VCN=1`, `PHXBOOT_NO_B15=1` or
`PHXBOOT_NO_WATCH=1` in its `EnvironmentVariables` to skip a step regardless of the flags. `PHXBOOT_NO_WATCH=1` also ends
the check that restarts a lost temperature guard.

### 7.4 The login-window guard

The first WindowServer of every boot runs without Metal until the daemon's one restart, and on a firmware-framebuffer
boot it is the only one. If the login window draws the Memoji lock-screen avatar in that phase, WindowServer aborts
(QuartzCore `CA::OGL::Context::push_surface`), and on a fallback boot the login loops. Showing the name and password
fields instead (`SHOWFULLNAME = true` in `/Library/Preferences/com.apple.loginwindow`) avoids the avatar.

So the daemon manages that key (unless `/Library/Vermilion/phxboot-b21guard` holds `0`):

- It sets it to true at its start, at every shutdown (launchd's TERM), and at every revert to the firmware
  framebuffer, because the login window starts about a second before the daemon and reads the value left from the
  previous session.
- It puts the user's own value back right before the Metal WindowServer restart, so the accelerated login shows the
  avatar again.
- The user's value waits in `/Library/Vermilion/phxboot-b21guard.orig` between those two points (`absent`, `0` or `1`). A user's own
  `true` is never removed.
- Each action is one `b21guard:` line in `/var/log/phxboot.log`.

With the guard on, do not set `SHOWFULLNAME` by hand during a session: the shutdown hook records the current value as
yours.

### 7.5 The temperature guard

`phxctl guard` is a small process of its own (root, logs to `/var/log/phxguard.log`). The bring-up starts it, and it reads
the card's temperatures once a second. The card's own protection stays in charge: its firmware controls the fan, lowers the
clocks at its limits (110 °C hotspot, 108 °C memory) and trips at 118 °C. The guard is a second line below that, for the
case that this driver, which is not AMD's, brings the card into a state its firmware cannot cool. It does two things.

**It brakes.** From 90 °C at the hotspot (100 °C at the memory, whose own fan target is 95 °C) it lowers the highest
clock the graphics core may use, a little every second and more the hotter the card is, down to 500 MHz, and gives it
back from 87 °C on. A healthy card stays below that under full load, so it never notices. One with a dusty cooler or a
hot room settles just under 90 °C and gets a little slower instead of running into its limit of 110 °C. It is the
message Linux sends for a lower clock level; it can make the card slower, never faster. `brake: core clock at most ...
MHz` and `brake off after ... s` in the log say when.

**It switches the PC off** when

- hotspot or memory is at or above 105 °C three times in a row (95 °C after a bring-up that failed),
- the card has not told its temperature for 20 seconds, or
- the hotspot is at 85 °C or more and the fan has stood still for 10 seconds.

```sh
sudo /Library/Vermilion/sbin/phxctl temps          # temperatures, fan, power and core clock right now
sudo /Library/Vermilion/sbin/phxctl guard status   # is it running?
```

- The bring-up has the brake on as well (`brake: ok: core clock ... -> 500 MHz`): until the power saving is on, the card
  creeps at its lowest clock instead of heating up at full power. That is also the proof on every boot that the brake works;
  if the card does not follow, the log says `WARNING: the card does not slow down when told to`. After a bring-up that
  failed, the card stays that slow until the PC is off.

- After it switched the PC off, the reason is in `/var/db/phxguard.tripped`. While that file exists, the bring-up refuses to
  start the card. Find out why first (fan, dust, the log), then remove it: `sudo rm /var/db/phxguard.tripped`.
- The daemon checks every 15 seconds that the guard still runs and starts it again if not (`the temperature guard is gone`).
- The guard pauses for the few seconds in which a second monitor is lit at boot (`phxboot-m7`). If the monitor comes up in
  a way that would keep the guard from talking to the card's power controller, the monitor is switched off again, not the
  guard: `the second monitor stays off this boot`.
- Keep the Mac from sleeping (section 10): a card that slept does not answer any more, and the guard then switches the PC
  off.

### 7.6 Off, not restart

- After Linux, Windows or a macOS session with this driver, **shut the PC down** and switch it on again before the next start
  with this driver. A card can stay as it is through a restart, and the bring-up refuses such a card (`warm card`).
- The daemon does the same by itself: once it has started the card, every way back to the firmware framebuffer switches the
  PC off instead of restarting it.
- When macOS restarts or shuts down, the boot kext (build 130 on) cuts the card off from the PC's memory, so that a card
  that keeps running cannot write into the memory of the system that starts next. That does not make a restart a
  substitute for switching off: the card itself still is as it was.
- `sudo killall shutdown` cancels every planned shutdown, also one you planned yourself. The bring-up does that at its end,
  so it refuses to start while a shutdown is already planned.

## 8. First boot and checks

### 8.1 First boot: no desktop arm

Leave `phxboot-auto` and `phxboot-desktop` out and `phxfb-squat` unset for the first boot. The daemon then powers the
GPU up and gives apps Metal, while WindowServer stays on the firmware framebuffer.

1. Shut the PC down and switch it on again (7.6).
2. Check that the boot kext is loaded and which build:

   ```sh
   ioreg -l | grep phx-build
   ```

3. Follow the log until it prints `done` (about 2.5 minutes after boot on the upstream reference machine):

   ```sh
   tail -f /var/log/phxboot.log
   ```

   Each boot starts with a `== <date> <time> phxboot(navi31, ...)` header; look at the last one. This boot should show
   `== bring-up + claim ==`, `brake: ok`, `idle: ok`, `guard: on, the card slows down from 90 C (memory 100 C), the PC goes off at 105 C`, `navi31 up: compute + gfx queues ready, power saving and
   temperature guard on`, `NMXAccel up`, `no desktop arm: GOP + Metal for apps` and `done <time>`. If `/var/log/phxboot.log` does not exist, the daemon never ran: the GPU stays unaccelerated
   until sections 6 and 7 are done. `phx-stage` = `E3` does not mean the bring-up happened.

4. Check the kernel side and Metal:

   ```sh
   sysctl debug.phxvm
   /Library/Vermilion/metaltest
   ```

   `metaltest` must print `Metal devices: 1`. `sysctl debug | grep phx` lists every Vermilion sysctl.

5. Look at the temperature: `sudo /Library/Vermilion/sbin/phxctl temps`. An idle RX 7900 XTX with the power saving on was
   measured (by another fork) at 62-70 W, a hotspot of 43-52 °C and the memory at 64-70 °C, with its fan standing still.

### 8.2 Turn on the accelerated desktop

```sh
sudo touch /Library/Vermilion/phxboot-auto
sudo nvram phxfb-squat=1
```

Shut down, switch on again, and **do not log in until the login window has come back once**: on this squat boot the screen stays dark
until the daemon arms the display, then WindowServer restarts once. After the
login, `tail /var/log/phxboot.log` should show `Metal device ready`, `AGDC up`, `restarting WindowServer once`,
`watching 120s for crashes`, `SUCCESS at <time>`, `phxfb-squat re-armed for the next boot` and `done`.
`sysctl debug.nvaccel_iop_ok` grows while the screen changes (frames drawn by the GPU).

### 8.3 Never shut down before `done`

From the moment the daemon touches the in-progress mark until `SUCCESS`, a boot that ends without the daemon's own
shutdown handling counts as a failed attempt: the next boot finds `/var/db/phxboot.pending`, logs
`previous attempt did not finish -> GOP`, turns the kill switch on and stays on the firmware framebuffer. A clean
restart or shutdown (launchd sends TERM) is handled: the daemon logs `clean shutdown (TERM)`, clears the mark and
re-arms the next boot. A hang, a power cut, a forced power-off or a job killed before its TERM handler ran is not.
After `SUCCESS` the late steps still send SMU and display commands until `done`. Waiting for `done` before any shutdown
avoids all of these; on the upstream reference machine a warm reboot in a fallback state once hung after OpenCore and needed a
power cycle.

### 8.4 What a fallback to the firmware framebuffer looks like

- The login window shows name and password fields instead of the avatar (the guard of 7.4).
- The desktop works but is composited on the CPU; apps may still get Metal.
- `/var/log/phxboot.log` says why: `kill switch present`, `previous attempt did not finish -> GOP`,
  `bring-up refused` (the line before it says why, 7.2), `bring-up FAILED`, `previous bring-up did not finish`,
  `safe mode`, `VermilionAccel is not loaded`, `no accelerated desktop: ... is missing`, or `FAIL (<reason>): reverting to GOP` (the reason names the
  step: no `phx-build`, `NMXAccel did not start`, `PhxAMDFB never took the panel`, `Metal device never came up`,
  `the card does not compute right`, `a user is logged in`, `AGDC never armed`, `WindowServer crashed/hung N times`). A GPU hang also leaves a dump in
  `/var/log/phxhang-<time>/`.

### 8.5 Recover and re-arm

1. Fix the cause the log names.
2. Clear the kill switch and the failure marker, and arm the next boot:

   ```sh
   sudo rm -f /Library/Vermilion/phxboot-off /Library/Vermilion/phxboot-failed
   sudo nvram phxfb-squat=1
   ```

   If the log says the temperature guard switched the PC off, see 7.5 first.
3. Shut the PC down, switch it on again and wait for `done`.

Do not leave `/Library/GPUBundles/nvmtl-allow.txt` restricted before a desktop boot: after a failure the daemon writes
a "test tools only" list until the next boot rewrites it, and with such a list `metaltest` gets no device and the
attempt fails again.

To turn the GPU path off by hand: `sudo touch /Library/Vermilion/phxboot-off` and reboot. If macOS does not boot at all, disable the
`VermilionBoot.kext` entry in OpenCore (or boot your EFI copy), or add `-phxacceloff` / `-phxbringupoff` to the
boot-args for one boot.

## 9. Rollback and uninstall

Roll back one component by putting its previous binary back with the same copy / chown / move pattern, then reboot and
wait for `done`. Keep every previous binary (for example in `~/vermilion-rollback`) until the new one has survived a
few boots.

To remove the inherited driver stack completely, in this order:

1. **Boot daemon** (stops the bring-up at the next boot):

   ```sh
   sudo launchctl bootout system/local.phxboot
   sudo rm -f /Library/LaunchDaemons/local.phxboot.plist /var/db/phxboot.pending /var/db/phxboot.bringup /var/db/phxguard.tripped
   sudo nvram -d phxfb-squat
   sudo nvram -d phxfb-boot
   ```

2. **Login-window value**: if `/Library/Vermilion/phxboot-b21guard.orig` exists, the guard left `SHOWFULLNAME` true; put your value
   back. When the file holds `absent`:

   ```sh
   sudo defaults delete /Library/Preferences/com.apple.loginwindow SHOWFULLNAME
   ```

   When it holds `0`:

   ```sh
   sudo defaults write /Library/Preferences/com.apple.loginwindow SHOWFULLNAME -bool false
   ```

   When it holds `1`, leave the key as it is. Then remove the file.

3. **Display overrides** written by `dispovr.sh` (only the files carrying its `phx-override` key):

   ```sh
   for f in /Library/Displays/Contents/Resources/Overrides/DisplayVendorID-*/DisplayProductID-*; do plutil -extract phx-override raw -o - "$f" >/dev/null 2>&1 && sudo rm -f "$f"; done
   ```

4. **Plugin, translator, RADV**: put back the files you replaced, or remove the bundle and the Vulkan side if nothing
   else uses them (with `relocate_gpubundle.sh` also remove `/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/PhxGPU`
   and restore `/Library/GPUBundles-backup`):

   ```sh
   sudo rm -rf /Library/GPUBundles/NVMTLDriver.bundle /Library/GPUBundles/nvmtl
   sudo rm -f /Library/GPUBundles/nvmtl-allow.txt
   ```

   The video decoder bundle, if installed: `sudo sh tools/phxctl/sysvol_install.sh --remove /System/Library/Video/Plug-Ins/PhxVideoDecoder.bundle`.

5. **VermilionAccel.kext**: remove it and rebuild the AuxKC without it:

   ```sh
   sudo rm -rf /Library/Extensions/VermilionAccel.kext
   sudo kmutil install --update-all
   sudo kmutil clear-staging
   ```

   (unverified: the exact `kmutil` invocation that drops a removed kext from the AuxKC on 26.7.1 has not been run on the
   reference machine. After the next boot, `kmutil showloaded | grep org.vermilion.accel` must print nothing; the
   boot-arg `-phxacceloff` keeps the kext from starting meanwhile.)

6. **VermilionBoot.kext**: set its `Kernel > Add` entry to `Enabled = false` (or delete the entry) and remove the
   folder from `EFI/OC/Kexts`.
7. **Tools and boot-args**: remove `/Library/Vermilion` (and `~/gpu`, `/usr/local/sbin/phxctl`, `/usr/local/sbin/mesboot` from an upstream install); remove
   `phxdebug=1`, `nvaccel=1` and, if nothing else needs them, `amfi=0x80 ipc_control_port_options=0` and AMFIPass from
   OpenCore. Reboot.

## 10. Known limits

The following limitations were observed or documented upstream; this fork's XTX behavior remains to be tested.

- **Sleep / wake does not work.** Keep the machine from sleeping; the upstream reference machine runs with:

  ```sh
  sudo pmset -a sleep 0 hibernatemode 0 disksleep 0
  sudo pmset -a powernap 0 tcpkeepalive 0 womp 0
  ```

  `sudo pmset -a disablesleep 1` also blocks Apple menu > Sleep and the power button's sleep (not tested on this stack). The
  card does not answer after a sleep, and the temperature guard then switches the PC off (7.5).
  Display sleep leaves the display links powered.
- **No HDMI / DisplayPort audio** from the GPU.
- **Two monitors at most**, and the second only on the reference setup, unless the flag `phxboot-displays` is set (up to four, on any
  socket; tested on a simulated card only). One mode per monitor; a monitor that is new appears after a log-out.
- **Board-specific values**: the watermarks, DET sizes, display timings, refresh plans and fallback EDIDs were
  measured on the upstream reference card and its two monitors.
- **The first login after a translator change is slow.** The SPIR-V cache is keyed by the translator build, so every
  WindowServer shader is translated again once: about 1.5 minutes of heavy WindowServer CPU after the login on the
  reference machine. The next logins use the cache.
- **A firmware-framebuffer boot shows the name and password login** instead of the avatar (the guard of 7.4).
- **macOS updates**: do not install them casually. A full update replaces the system volume (removing the video
  decoder bundle), the AuxKC has to be rebuilt for the new kernel (the Allow prompt may come back), and the plugin
  depends on private interfaces of 26.7.1: if they change, the boot falls back to the firmware framebuffer.
- FileVault on top of this stack has not been tested; keep it off.
