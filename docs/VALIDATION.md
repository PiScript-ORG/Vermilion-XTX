# RX 7900 XTX validation plan

## Scope and current status

The RX 7900 XTX is the only hardware target for Vermilion-XTX. The RX 7900 XT may continue to work, but testing it is not part of the fork's current scope.

No XTX hardware results have been recorded in this repository. This document describes acceptance criteria, not completed tests.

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
