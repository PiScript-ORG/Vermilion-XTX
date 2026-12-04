<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/brand/vermilion-logo-dark.svg">
    <img alt="Vermilion-XTX" src="assets/brand/vermilion-logo-light.svg" width="480">
  </picture>
</p>

# Vermilion-XTX

**An experimental macOS GPU driver fork targeting the AMD Radeon RX 7900 XTX (24 GB, Navi 31 / RDNA 3).**

Vermilion-XTX builds on [Vermilion by leolivm](https://github.com/leolivm/vermilion), a display and acceleration driver for macOS Tahoe 26.7.1. It combines two kernel extensions, a Metal plugin running on Mesa RADV, and boot-time GPU bring-up. This independent, noncommercial fork focuses on RX 7900 XTX compatibility, bug fixes and stability.

> [!NOTE]
> **Start with [docs/XTX.md](docs/XTX.md)**, and if you are picking up the development (or are a Claude Code session
> doing so), with [HANDOFF.md](HANDOFF.md). They cover the fork's changes so far: security hardening (no screen capture
> or root for unprivileged processes, a root-owned install, the debug keyboard left out) and RX 7900 XTX preparation (its
> own RADV device entry, a GART aperture sized from the VRAM). They also say how each change was checked and what is
> still unknown. None of it has run on hardware yet.

> [!IMPORTANT]
> The RX 7900 XTX is the only GPU targeted for development, builds and hardware validation in this fork. The RX 7900 XT may still function because of its shared Navi 31 architecture and upstream support, but it is not a supported or separately tested target of this fork. Other GPUs are outside the project's scope.
>
> RX 7900 XTX hardware validation is not yet documented. The inherited code was developed and verified upstream on an RX 7900 XT (PCI `1002:744c`, revision `0xcc`), with board-specific register plans, watermarks, display timings and firmware revisions. Do not assume these are safe or correct for every XTX board.

> [!WARNING]
> This is an independent, experimental fork, not affiliated with or endorsed by leolivm, NullMoth Systems, luuumi-dev (nullarc), AMD, Apple or the other projects in [CREDITS.md](CREDITS.md). Please direct fork-specific issues to this repository, not the upstream developers. Keep a bootable rollback option and do not install on a production system.

## Hardware support

| GPU | Fork status |
|---|---|
| AMD Radeon RX 7900 XTX (24 GB) | Primary and only development / validation target; hardware verification pending |
| AMD Radeon RX 7900 XT (20 GB) | May work; verified by upstream on its reference board, not supported or independently validated by this fork |
| Other GPUs | Out of scope |

## Status

The following results are inherited from upstream Vermilion's November 2026 RX 7900 XT reference machine. They are not RX 7900 XTX test results.

| Feature | Upstream status |
|---|---|
| Metal acceleration | Working on upstream reference hardware |
| 144 Hz / 165 Hz, dual monitors (DP + HDMI), hot-plug, display rotation | Working on upstream reference hardware |
| Sleep / wake, GPU HDMI / DP audio, third or fourth monitor | Not yet working |

The upstream verification used `VermilionBoot.kext` injected through OpenCore and `VermilionAccel.kext` loaded from the Auxiliary Kernel Collection. Vermilion-XTX retains these component names for compatibility.

## What is in here

| Component | What it does | Source |
|---|---|---|
| **Boot kext** — `VermilionBoot.kext` | Injected by OpenCore. Starts the GPU (loads AMD's firmware, power management, graphics engines, GPU memory), drives the monitor outputs (DisplayPort and HDMI, monitor detection, refresh rates, hot-plug) and gives the Vulkan driver its access to the card | [`src/vermilion-boot`](src/vermilion-boot) |
| **Accelerator kext** — `VermilionAccel.kext` | Installed in `/Library/Extensions` (Auxiliary Kernel Collection). The part macOS sees as the graphics card: one framebuffer per monitor, the accelerator WindowServer and apps draw through, and display control | [`src/vermilion-accel`](src/vermilion-accel) |
| **Metal plugin** — `NVMTLDriver` | The Metal driver WindowServer and apps load. It runs Metal on top of Vulkan (RADV) | [`src/metal-plugin`](src/metal-plugin) |
| **Shader translator** — `libnvmtl_translate.dylib` | Converts Metal shaders to Vulkan (SPIR-V) for the plugin (LGPL-3.0-or-later) | [`src/translator`](src/translator) |
| **Vulkan driver** — RADV (`libvulkan_radeon.dylib`) | Mesa's AMD Vulkan driver with a macOS backend, built from Mesa with this patch series | [`patches/mesa`](patches/mesa) |
| **Video decoder** (optional) — `libphxdec_hevc.dylib`, `PhxVideoDecoder.bundle` | Hardware HEVC / AV1 decoding for VideoToolbox, through FFmpeg's Vulkan video path | [`src/video-decoder`](src/video-decoder), [`patches/ffmpeg`](patches/ffmpeg) |
| **Video acceleration bundle** — `PhxVA.bundle` | The bundle macOS's video acceleration (AppleGVA) looks for on this card. A placeholder for now: it declines every request, so VideoToolbox falls back to its software decoders | [`src/video-accel`](src/video-accel) |
| **Boot daemon and tools** — `phxboot-navi31.sh`, `phxctl`, `mesboot` | A LaunchDaemon that runs at every boot: powers the GPU up and moves WindowServer onto it, with optional steps (second monitor, refresh rate, display power settings) switched on by flag files. If a step fails, the next boot falls back to the firmware framebuffer. Plus the command-line tools and scripts it runs | [`tools/phxctl`](tools/phxctl) |
| **Metal check** — `metaltest` | The small program the boot daemon runs to confirm that apps get a working Metal device (it also runs a compute kernel on the GPU) | [`tools/metaltest`](tools/metaltest) |
| **Firmware fetcher** | Downloads the AMD microcode from linux-firmware at a pinned commit, checks every file, and generates the one header the boot kext is built with | [`tools/firmware`](tools/firmware) |
| Build scripts | One script per component, no machine-specific paths | [`scripts/build`](scripts/build) |
| Tests | Hardware-free tests of the boot daemon and the scripts it runs | [`tests/mock`](tests/mock) |
| Documentation | [INSTALL](docs/INSTALL.md), [BUILD](docs/BUILD.md), [FIRMWARE](docs/FIRMWARE.md), [EDID](docs/EDID.md), [NAMING](docs/NAMING.md) (why classes, sysctls and tools keep their `phx` names) | [`docs/`](docs) |

## Building

See [docs/BUILD.md](docs/BUILD.md). In short, on an Intel or Apple Silicon Mac with the Command Line Tools:

```sh
tools/firmware/fetch_firmware.sh                        # AMD microcode from linux-firmware into ~/gpu/fw/navi31
MKSDK=/path/to/MacKernelSDK scripts/build/kext.sh       # VermilionBoot.kext
MKSDK=/path/to/MacKernelSDK scripts/build/accel.sh      # VermilionAccel.kext
scripts/build/translator.sh                             # libnvmtl_translate.dylib (needs Rust)
scripts/build/tools.sh && scripts/build/metaltest.sh    # phxctl, mesboot, metaltest
bash tests/mock/run.sh && bash tests/mock/b15test.sh    # boot daemon and display-power mocks (PHX_MOCK_TMP=/tmp on Linux)
```

## Installing

There is no installer and none is planned: the kexts are installed the way other macOS kexts are. The guide is
[docs/INSTALL.md](docs/INSTALL.md).

## License

**Source-available, with noncommercial parts.** Original Vermilion code is MIT; new original documentation changes in this fork are MIT. `VermilionAccel` (`src/vermilion-accel`) and the
Metal plugin (`src/metal-plugin`) are derived from NullMoth's driver and are under the **PolyForm Noncommercial License
1.0.0**: no commercial use. Files from nullarc keep nullarc's MIT-or-GPL-2.0 terms, material from Linux amdgpu keeps
AMD's MIT notice, the shader translator (`src/translator`) is LGPL-3.0-or-later, and the Mesa and FFmpeg patches
follow their projects. Details: [LICENSE](LICENSE),
[NOTICE](NOTICE), [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), [LICENSES/](LICENSES).

No AMD firmware, VBIOS or Apple software is distributed with this repository.

## Credits

Vermilion-XTX is a downstream fork of [leolivm's Vermilion](https://github.com/leolivm/vermilion). Full credit to leolivm and the original Vermilion contributors for the driver and its integration work.

The upstream project also builds on NullMoth's macOS driver, metal2vulkan, nullarc, Cobalt64, RX4Darwin, RedNavi, Linux amdgpu, Mesa, FFmpeg and Acidanthera's tools. See [CREDITS.md](CREDITS.md) for detailed attribution and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for licensing.


## Roadmap

- **RX 7900 XTX bring-up and validation.** Audit board-specific initialization, memory configuration, firmware, power management and display timings against mature driver implementations; verify on target hardware before declaring support.
- **Sleep and wake.** The upstream reference machine has to be kept awake ([INSTALL.md](docs/INSTALL.md#10-known-limits)).
- **HDMI and DisplayPort audio** from the GPU.
- **A third and fourth monitor** as macOS displays.
