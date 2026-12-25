# Checking the fork without a Mac

The tools the fork's changes were checked with, so anyone can run the same checks again. They need
Linux (or macOS) with clang, python3 and bash. No GPU, nothing is installed on a Mac.

| Script | What it checks |
|---|---|
| `kcheck.sh [repo]` | Compiles every translation unit of both kexts for `x86_64-apple-macos11` against [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) headers, with the flags of the kexts' `build.sh`. Nothing is linked: that needs Apple's `ld64`. `EXTRA=-DPHX_VKBD` checks the opt-in keyboard build. Expected: every unit `ok`, `warnings=0` |
| `mock.sh [repo] [scenarios]` | Runs a `tests/mock` suite on Linux (`SUITE=run.sh`, `b15test.sh`, `m7test.sh`, `dettest.sh`, `wm144_guard_test.sh`, `unsafe_mut.sh`, the other `*_mut.sh`). Needs `sudo ./install-shims.sh` once |
| `alltest.sh [repo]` | 14 scenarios of `scripts/build/all.sh` with stand-ins for the macOS tools and for every component build script |
| `hostsuite.sh [repo]` | Runs the suites that build host C++ with `xcrun clang++` and ASan/UBSan (`SUITE=recover_test.sh`, `faultdef_test.sh`), with `xcrun` as a pass-through. Needs the sanitizer runtimes (Ubuntu 24.04: `sudo apt-get install -y libclang-rt-18-dev`) |
| `install-shims.sh` | Linux only, as root: puts `shim/PlistBuddy`, `shim/plutil` and `shim/md5` (Python / shell stand-ins with only the verbs the suites use) at `/usr/libexec/PlistBuddy`, `/usr/bin/plutil`, `/usr/bin/md5`, never over an existing file |

Results (December 2026, Linux, clang 18):

| Check | Result |
|---|---|
| `kcheck.sh` (with and without `-DPHX_VKBD`) | 6/6 units ok, 0 warnings |
| `SUITE=run.sh mock.sh` | 291/291 (as root; otherwise the `unsafe_*` / `acl_*` scenarios are skipped) |
| `SUITE=b15test.sh` | 159/159 |
| `SUITE=m7test.sh` | 66/66 |
| `SUITE=dettest.sh` | 11/11 |
| `SUITE=wm144_guard_test.sh` | 16/16 |
| `SUITE=unsafe_mut.sh` | 43/43 caught |
| `b21guard`, `bootflags`, `wsprefs`, `watchsrv`, `relight`, `hotplug0` mutations | all caught |
| `bootrate_mut.sh` | 53/57: the same 4 `p0pf` misses as upstream (they need a register dump of the target) |
| `SUITE=recover_test.sh hostsuite.sh` | 47/47, before and after the kernel audit fixes |
| `SUITE=faultdef_test.sh hostsuite.sh` | 18/18, before and after the kernel audit fixes |
| `bash tests/mock/kaudit_low_test.sh` | 17/17: source checks of the low kernel fixes (K-15, K-16, K-17, K-19) and of the cut-off at a restart or power-off (kext b130) |
| `SUITE=pidcap_test.sh hostsuite.sh` | 19/19: K-06 / K-07 per-process caps (the table extracted + model, source checks, 7 mutations) |
| `SUITE=ptcap_test.sh hostsuite.sh` | 10/10: K-07, one process holds at most half the page-table pool (allocator extracted + model with the real pool, source checks, 5 mutations) |
| `SUITE=vmflush_test.sh hostsuite.sh` | 19/19: K-11, no submission on a VMID with an unacknowledged TLB invalidation (model + 5 mutations); K-08, no busy-wait under `gpuLock` (source checks) |
| `SUITE=vcnstuck_test.sh hostsuite.sh` | 19/19: K-13, a slow VCN job's memory is not released under it; GC work and fence waits do not wait for a stuck VCN (retirement extracted + model, source checks, 4 mutations) |
| `SUITE=edidsrc_test.sh hostsuite.sh` | 10/10: K-18, the pipe-0 EDID source follows the board connector table, also for a DVI/HDMI monitor on a DP port; the VBIOS connector parser on a synthesized image + 300k corrupted ones under ASan; 4 mutations |
| `SUITE=edidgen_test.sh hostsuite.sh` | 28/28: the EDID made from the scanned-out timing, and the refresh measurement (known timings, random register files, the driver glue on simulated registers); 19 mutations |
| `SUITE=scanheads_test.sh hostsuite.sh` | 100/100, about a minute: GPU present on up to four monitors, the kernel's rules and the plugin's engines together; 69 mutations. The second half needs `libvulkan-dev` (headers only) |
| `SUITE=heads_test.sh hostsuite.sh` | 72/72: up to four heads from the table of lit monitors, the plugin's head gate, the older display engines asking first; 54 mutations |
| `SUITE=regguard_test.sh hostsuite.sh` | 120/120: the card guard of kext b128 / b129 / b131 (raw register writes, PSP commands, firmware types, power controller messages) on a simulated card, with the real start-up scripts and `phxctl` / `mesboot`; 66 mutations; about 60 s |
| `SUITE=tempguard_test.sh hostsuite.sh` | 172/172: the temperature guard with its brake (`phxctl guard`) and the readings behind it on the same simulated card; it can switch nothing off here; 93 mutations; about 90 s |
| `SUITE=bringup_test.sh hostsuite.sh` | 335/335: the whole start-up on the same simulated card: the order, 18 refusals, each of its 181 steps failing once, wrong answers and heat; 84 mutations; about 70 s |
| `SUITE=airruntime_test.sh hostsuite.sh` | 19/19: the shader reader: the functions `llvm.sh` checks for against the ones the plugin looks up, the installer in a fake root; 7 mutations |
| `SUITE=update_test.sh hostsuite.sh` | 58/58: the updater in a fake root: whole or not at all, back again, failing copies and renames; 24 mutations |
| `SUITE=monitor_test.sh hostsuite.sh` | 35/35: what a monitor says it can show, and the mode taken (`src/display-core/monitor.h`), damaged EDIDs included |
| `SUITE=displays_test.sh hostsuite.sh` | 57/57: the table of lit monitors that display program, boot kext and accelerator share: places for the pictures, impossible tables, a card that does something else |
| `MOCK_BASH=<bash 3.2> SUITE=run.sh mock.sh` | 291/291: the same boots with everything under bash 3.2.57, which is /bin/bash and /bin/sh of macOS |
| `maccheck.sh` | 5/5: `phxctl`, `mesboot`, `vcn_write_test`, `submit_test` and `phxdisplay` compile and link for x86_64 macOS with macOS' own C headers (needs `pip install ziglang`; the frameworks are declared by stand-ins) |
| `SUITE=loadable_test.sh hostsuite.sh` | 6/6: a program's environment does not decide which code the plugin and the video decoder load into it; 12 mutations |
| `SUITE=vram_test.sh hostsuite.sh` | 3/3: buffers of apps in the card's memory: the pool (647 checks), where it may lie, the clear against a model of the GPU's queue, the places in the kext that keep such a buffer from the CPU and the screen; 51 mutations |
| `SUITE=dispguard_test.sh hostsuite.sh` | 8/8: what the boot kext lets the display program do (its own code run against made-up requests, 59 mutations) |
| `python3 -I src/display-core/test/run.py <build> 250` | 287/287: that program, AMD's Display Core in it, on a simulated card behind the kext's own code: 250 random set-ups of one to four monitors, half of them with monitors unplugged and plugged in at random (needs the Linux sources, `src/display-core/README.md`) |
| `fd3_shader_test.sh`, `phxctl_serve_test.sh` | need macOS: not run |
| `alltest.sh` | 16/16 |

**Never run `tests/mock/*.sh` directly on Linux without a scratch dir.** Upstream's `run.sh` wrote its fake `sleep`,
`sync`, `who`, `pgrep`, `killall`, `sysctl`, `shutdown`, ... into `/bin` when `mktemp -d /private/tmp/...` failed (no
`/private/tmp` on Linux). Its fake `sleep` calls `/bin/sleep`, so that was a fork bomb that took the machine down. The
fork's suites now refuse to run without a scratch dir, and `mock.sh` always gives them one.
