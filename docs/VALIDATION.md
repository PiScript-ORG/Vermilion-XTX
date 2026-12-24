# RX 7900 XTX validation plan

## Scope and current status

The RX 7900 XTX is the only hardware target for Vermilion-XTX. The RX 7900 XT may continue to work, but testing it is not part of the fork's current scope.

The first XTX hardware results are [at the end of this document](#first-hardware-test). Everything else here describes acceptance criteria, not completed tests.

## 1. Static review and offline tests

- Identify the exact target PCI and subsystem IDs, revision, VBIOS/board configuration and firmware compatibility.
- Review the inherited RX 7900 XT register plans against Linux amdgpu/DC and the relevant Mesa RADV code. Record the source and purpose of each board-dependent value before changing it.
- Review VRAM discovery, address bounds, memory-controller configuration, BAR mappings, firmware messages, clock and voltage handling, power limits, reset sequencing and thermal/fault handling. Prefer validated firmware-managed limits over copied board-specific settings.
- Reject unsupported configurations rather than silently applying reference-board values. Ensure failed initialization does not proceed into acceleration.
- Build all required components, run the existing mock suites, and review changes and failure paths. Record toolchain versions and the exact commit.

## 2. Hardware bring-up (after review)

Use a recoverable test system with an independent boot path and a way to observe or collect logs. A passthrough VM still exposes the physical GPU to the driver; snapshots do not undo hardware-level writes.

Progress one subsystem at a time. Check device discovery and firmware initialization, memory bounds and GPU health before enabling display output or acceleration. Record the expected and observed behavior. Stop on unexpected clock, voltage, temperature, power, memory or firmware errors; investigate rather than continuing to the next stage.

## 3. Functional and stability checks

| Area | Evidence required |
|---|---|
| Initialization | Repeatable cold boots, clean logs, predictable failure and rollback behavior |
| Memory | Correct detected VRAM capacity and bounded allocations/access; no unexplained faults |
| Display | Correct EDID, modes and output on the actual monitors; validate hot-plug and multiple displays separately |
| Metal | Device enumeration, compute smoke test and graphics workloads |
| Power and thermals | Observed behavior consistent with the target board's supported limits during idle and progressively increased load |
| Reliability | Repeated boots and sustained workloads without unexplained hangs, faults, corruption or resets |
| Additional features | Separate results for sleep/wake, GPU display audio and additional monitors |

## Test record

For every run, record the commit, macOS build, exact board model/revision, firmware versions, test environment, monitor configuration, observed results and logs. Mark each feature as not tested, failed or passed. Do not promote a feature to working merely because it worked upstream or compiled successfully.

Passing a test on one XTX board does not establish compatibility with every XTX variant.

## First hardware test

24 December 2026, commit `914ba93`, macOS Tahoe 26.7.1 (25G241), one RX 7900 XTX (PCI `1002:744c`, revision `0xc8`). SIP was fully on and no boot argument weakened AMFI. Only `VermilionBoot.kext` was loaded (`phxdebug=1`). After a cold boot, the normal start-up was run by hand, one stage at a time.

| Step | Result |
|---|---|
| Boot kext | passed: build 127, BAR0 256 MiB |
| PSP ring, `LOAD_TOC`, `SETUP_TMR` | passed: the PSP asks for a TMR of `0x1300000`, as on the reference XT |
| SMU firmware | passed: version `0x004e8200`, driver interface `0x40` |
| The card's own protection | on: feature words `0x0003ebb8` / `0x71ffffff`, with throttling, voltage regulator, over-temperature and fan control bits set, the same as another fork read from its RX 7900 XTX under macOS and Linux |
| Every `LOAD_IP_FW`, RLC autoload, GFX power-up | passed, the 3-minute timer cancelled |
| `mesboot gart` | passed: system aperture `0x00200000`..`0x00217fff` (FB location `0x8000`..`0x85ff`) |
| MES and its KIQ | passed |
| One compute queue and one graphics queue, added through MES | passed: both ran their test packets |
| Power saving (SDMA engines idle, clock gating) | not tested |
| Temperatures, clocks, power | not measured |
| `VermilionAccel.kext`, RADV, Metal (with its shader reader), the accelerated desktop | not tested |

The power-saving steps were left out of this test and the fans sped up: without them the card idles at about 250 W with a 110 °C hotspot. Since then they are part of the start-up, which also refuses a card that is not cold, checks the card's own protection, reads the temperature after every step and leaves [the temperature guard](INSTALL.md#75-the-temperature-guard) behind. **None of that has run on a real card yet**, only on a simulated one (`tests/mock/bringup_test.sh`, `tempguard_test.sh`, `regguard_test.sh`). Do not run single stages by hand any more; run `navi31_up.sh`.
