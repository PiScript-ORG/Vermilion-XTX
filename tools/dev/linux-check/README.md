# Checking the fork without a Mac

The tools the fork's changes were checked with, so anyone (or any agent) can run the same checks again. They need
Linux (or macOS) with clang, python3 and bash. No GPU, nothing is installed on a Mac.

| Script | What it checks |
|---|---|
| `kcheck.sh [repo]` | Compiles every translation unit of both kexts for `x86_64-apple-macos11` against [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) headers, with the flags of the kexts' `build.sh`. Nothing is linked: that needs Apple's `ld64`. `EXTRA=-DPHX_VKBD` checks the opt-in keyboard build. Expected: every unit `ok`, `warnings=0` |
| `mock.sh [repo] [scenarios]` | Runs a `tests/mock` suite on Linux (`SUITE=run.sh`, `b15test.sh`, `m7test.sh`, `dettest.sh`, `wm144_guard_test.sh`, `unsafe_mut.sh`, the other `*_mut.sh`). Needs `sudo ./install-shims.sh` once |
| `alltest.sh [repo]` | 11 scenarios of `scripts/build/all.sh` with stand-ins for the macOS tools and for every component build script |
| `install-shims.sh` | Linux only, as root: puts `shim/PlistBuddy`, `shim/plutil` and `shim/md5` (Python / shell stand-ins with only the verbs the suites use) at `/usr/libexec/PlistBuddy`, `/usr/bin/plutil`, `/usr/bin/md5`, never over an existing file |

Results at the time of the handoff (December 2026, Linux, clang 18):

| Check | Result |
|---|---|
| `kcheck.sh` (with and without `-DPHX_VKBD`) | 6/6 units ok, 0 warnings |
| `SUITE=run.sh mock.sh` | 169/169 |
| `SUITE=b15test.sh` | 159/159 |
| `SUITE=m7test.sh` | 62/62 |
| `SUITE=dettest.sh` | 11/11 |
| `SUITE=wm144_guard_test.sh` | 16/16 |
| `SUITE=unsafe_mut.sh` | 7/7 caught |
| `b21guard`, `bootflags`, `wsprefs`, `watchsrv`, `relight`, `hotplug0` mutations | all caught |
| `bootrate_mut.sh` | 52/56: the same 4 `p0pf` misses as upstream (they need a register dump of the target) |
| `faultdef_test.sh`, `recover_test.sh`, `fd3_shader_test.sh`, `phxctl_serve_test.sh` | need `xcrun` / macOS: not run on Linux |
| `alltest.sh` | 11/11 |

**Never run `tests/mock/*.sh` directly on Linux without a scratch dir.** Upstream's `run.sh` wrote its fake `sleep`,
`sync`, `who`, `pgrep`, `killall`, `sysctl`, `shutdown`, ... into `/bin` when `mktemp -d /private/tmp/...` failed (no
`/private/tmp` on Linux). Its fake `sleep` calls `/bin/sleep`, so that was a fork bomb that took the machine down. The
fork's suites now refuse to run without a scratch dir, and `mock.sh` always gives them one.
