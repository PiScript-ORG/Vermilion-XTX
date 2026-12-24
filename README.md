<p align="center">
  <img src="assets/brand/vermilion-xtx.svg" alt="Vermilion-XTX logo" width="200">
</p>

<h1 align="center">Vermilion-XTX</h1>

<p align="center">Experimental macOS graphics acceleration for the AMD Radeon RX 7900 XTX.</p>

Vermilion-XTX is an independent, noncommercial fork of [Vermilion](https://github.com/leolivm/vermilion) by leolivm. The project focuses on bringing the RX 7900 XTX to macOS, improving driver stability and addressing issues inherited from upstream.

## Compatibility

| GPU | Status |
|---|---|
| Radeon RX 7900 XTX (24 GB) | Exclusive development and testing target |
| Radeon RX 7900 XT (20 GB) | May still function, but not actively supported |
| Other GPUs | Not supported |

Target operating system: macOS Tahoe 26.7.1 (x86_64).

## Current progress

- RX 7900 XTX-specific GPU configuration and support for its 24 GB VRAM layout.
- Security hardening and fixes for kernel memory-management issues.
- Improved GPU initialization failure handling and boot recovery.
- Driver changes reviewed against Linux amdgpu and Mesa RADV.

The project has undergone offline compilation checks and regression testing. In the [first hardware test](docs/VALIDATION.md#first-hardware-test) (24 December 2026), one RX 7900 XTX got through GPU start-up, a compute queue and a graphics queue. Desktop acceleration, Metal and power saving have not been tested on hardware yet. The goal is reliable hardware acceleration and Metal support, not just GPU detection.

## Availability

Vermilion-XTX is under active development. There is no validated end-user build or installation procedure yet.

## Credits

Full credit to **[leolivm](https://github.com/leolivm/vermilion)** and the original Vermilion contributors for the driver that made this fork possible. Thanks also to NullMoth, nullarc, Mesa, AMD's Linux driver developers and all other contributors listed in [CREDITS.md](CREDITS.md).

## Licensing

Source-available for noncommercial use. The original component licenses and copyright notices remain intact, including the PolyForm Noncommercial restrictions on the accelerator and Metal plugin. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
