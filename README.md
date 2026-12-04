<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/brand/vermilion-logo-dark.svg">
    <img alt="Vermilion-XTX" src="assets/brand/vermilion-logo-light.svg" width="480">
  </picture>
</p>

# Vermilion-XTX

**Experimental Radeon RX 7900 XTX graphics acceleration for macOS.**

Vermilion-XTX is a noncommercial fork of [Vermilion](https://github.com/leolivm/vermilion) by leolivm. Its purpose is to adapt the existing Navi 31 driver to the RX 7900 XTX, fix inherited issues and improve stability rather than attempt to support every RDNA 3 graphics card.

## Compatibility

| Graphics card | Support |
|---|---|
| Radeon RX 7900 XTX (24 GB) | Sole development, build and testing target |
| Radeon RX 7900 XT (20 GB) | May still function; no ongoing compatibility commitment |
| Other GPUs | Not supported |

The initial OS target is macOS Tahoe 26.7.1 on x86_64, inherited from upstream. Other OS versions are outside the initial validation scope.

> [!NOTE]
> **Start with [docs/XTX.md](docs/XTX.md)**, and if you are picking up the development (or are a Claude Code session
> doing so), with [HANDOFF.md](HANDOFF.md). They cover the fork's changes so far: security hardening (no screen capture
> or root for unprivileged processes, a root-owned install, the debug keyboard left out), fixes for the kernel bugs a
> deep audit found ([docs/audit](docs/audit)), and RX 7900 XTX preparation (its own RADV device entry, a GART aperture
> sized from the VRAM). They also say how each change was checked and what is still unknown. None of it has run on
> hardware yet.

> [!IMPORTANT]
> This fork is in development. RX 7900 XTX hardware validation is pending. Upstream demonstrated acceleration on a specific RX 7900 XT, not an XTX. Sharing the same GPU architecture does not make the board-specific initialization, VRAM configuration or display programming interchangeable. There is no validated XTX installation procedure yet.

## How it works

The driver consists of a boot-time kernel extension that initializes the GPU, an accelerator kernel extension that exposes it to macOS, and a userspace Metal-to-Vulkan stack using Mesa RADV.

| Component | Responsibility |
|---|---|
| [Boot kext](src/vermilion-boot) | Firmware loading, GPU initialization, memory and power management, display output and the interface used by RADV |
| [Accelerator kext](src/vermilion-accel) | macOS framebuffers, graphics acceleration and display control |
| [Metal plugin](src/metal-plugin) | Metal API implementation over Vulkan |
| [Shader translator](src/translator) | Metal AIR to Vulkan SPIR-V translation |
| [Mesa patches](patches/mesa) | Darwin backend for the AMD RADV Vulkan driver |
| [Video components](src/video-decoder) | Optional HEVC/AV1 hardware-decoding path via patched FFmpeg; the separate [AppleGVA bundle](src/video-accel) remains a placeholder |
| [Boot tools](tools/phxctl) | Boot orchestration, GPU control and diagnostic utilities |
| [Firmware tools](tools/firmware) | Fetch and verify pinned AMD firmware locally |
| [Metal test](tools/metaltest) and [mock tests](tests/mock) | Compute-device smoke test and hardware-free regression checks |

The upstream executable names and kernel interfaces are retained for compatibility; see [naming and ABI](docs/NAMING.md).

## Development status

Upstream Vermilion demonstrated GPU-accelerated WindowServer compositing, Metal device exposure, two displays at 144/165 Hz, hot-plug and rotation on its RX 7900 XT reference system. Sleep/wake, GPU display audio and additional monitors were not working there. These are historical upstream results, not verified features of Vermilion-XTX.

The fork's priorities, in order:

1. Review the XTX-specific hardware differences and audit register writes, firmware, VRAM, clock and power configuration against Linux amdgpu and Mesa RADV.
2. Establish reliable initialization, safe failure handling and reproducible builds.
3. Validate display output, Metal compute and graphics acceleration on XTX hardware.
4. Improve stability under load, reset and repeated boots; then address sleep/wake, display audio and multi-monitor limitations.

See the [validation plan](docs/VALIDATION.md) for the criteria used to evaluate progress.

## Build and testing

The existing build system produces x86_64 macOS binaries using the macOS Command Line Tools. Building and running host-side tests does not require enabling the driver on a physical GPU.

- [Build guide](docs/BUILD.md): dependencies, component builds and regression tests.
- [Firmware guide](docs/FIRMWARE.md): pinned firmware downloads and local build inputs.
- [Upstream installation reference](docs/INSTALL.md): useful for development and recovery planning, not a validated XTX installation guide.
- [Validation plan](docs/VALIDATION.md): hardware safety review, test stages and evidence requirements.

Do not load an unvalidated build on hardware. A VM without GPU passthrough can help test software and mock behavior, but cannot establish physical GPU safety; with passthrough, the driver controls the real GPU.

## Credits and licensing

This project would not exist without **[leolivm and the original Vermilion project](https://github.com/leolivm/vermilion)**. The driver, architecture and original RX 7900 XT work are theirs; this fork focuses on the XTX.

Thanks also to NullMoth, luuumi-dev (nullarc), metal2vulkan, Cobalt64, RX4Darwin, RedNavi, Linux amdgpu, Mesa, FFmpeg, Acidanthera and the other contributors documented in [CREDITS.md](CREDITS.md).

Vermilion-XTX is source-available and noncommercial as a combined driver. Original upstream and fork code is generally MIT where identified; the accelerator and Metal plugin retain PolyForm Noncommercial 1.0.0, and other inherited components retain their own MIT, BSD, GPL-option or LGPL terms. See [LICENSE](LICENSE), [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the authoritative component-specific terms. AMD firmware, VBIOS and Apple software are not distributed here.

This is an independent fork and is not affiliated with or endorsed by upstream projects, AMD or Apple. Report fork-specific problems here, not to upstream maintainers.
