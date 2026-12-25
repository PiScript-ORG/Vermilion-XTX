# Building Vermilion-XTX

The build system is inherited from Vermilion and produces x86_64 macOS binaries. Vermilion-XTX targets only the RX 7900 XTX; a successful build does not establish hardware compatibility. Before loading a driver, follow the [validation plan](VALIDATION.md).

All builds are x86_64 and run on macOS with the Command Line Tools (`xcrun clang`). The scripts in
[`../scripts/build`](../scripts/build) take every outside path from the environment and write to `build/`
(`VERMILION_OUT` to change it); none of them knows a user name, host or home directory. Every compile line carries
`-ffile-prefix-map` / `-fdebug-prefix-map` for the checkout and `$HOME`, and each script fails if a binary still names
either (`homecheck` in `scripts/build/lib.sh`).

Dependencies may sit in `deps/`, which git ignores: `deps/MacKernelSDK` (pass it as `MKSDK`), `deps/Vulkan-Headers` and `deps/ffmpeg-lib/prefix`.

**XTX fork: `scripts/build/all.sh`** checks every prerequisite (`--check` only checks), fetches what is missing
(MacKernelSDK, Mesa at f5cb8ee0 with `patches/mesa` applied, the AMD firmware) and runs `kext.sh`, `accel.sh`,
`tools.sh`, `metaltest.sh`, `translator.sh`, `radv.sh` and `plugin.sh` in that order, stopping at the first failure.
Without `VULKAN_HEADERS` and `deps/Vulkan-Headers`, the plugin builds against Mesa's own `include/` (the headers RADV
is built with).

## Prerequisites

`scripts/build/all.sh --check` lists what is missing. Homebrew no longer installs on Intel Macs, so these are the steps
without it, as used for the first build on macOS 26.7.1:

```sh
xcode-select --install
python3 -m pip install --user meson ninja cmake uv
echo 'export PATH=$HOME/.local/bin:$HOME/Library/Python/3.9/bin:$HOME/.cargo/bin:$PATH' >> ~/.zshrc && source ~/.zshrc

# Mesa needs Python 3.10 or newer; Apple's python3 is 3.9
uv python install 3.13
uv pip install --python 3.13 --system --break-system-packages mako pyyaml markupsafe packaging

# Rust
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y

# glslangValidator
git clone --depth 1 -b vulkan-sdk-1.4.363.0 https://github.com/KhronosGroup/glslang.git
cmake -S glslang -B glslang/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build glslang/build && cmake --install glslang/build
```

## The scripts

| Script | Builds | Needs |
|---|---|---|
| `kext.sh` | `VermilionBoot.kext` | `MKSDK` (https://github.com/acidanthera/MacKernelSDK), the firmware of [FIRMWARE.md](FIRMWARE.md) (`PHX_FW`, default `~/gpu/fw/navi31`) for the generated `phx_c3_image.inc`; `PHX_VKBD=1` builds the debug virtual keyboard (`debug.phxkey`) in, which this fork leaves out by default |
| `accel.sh` | `VermilionAccel.kext` (ad-hoc signed) | `MKSDK`; optional link gate with export lists from `linkgate_exports.sh` (needs `ipsw` and the target's KernelCollections) |
| `plugin.sh` | `NVMTLDriver` (Metal plugin, ad-hoc signed) | `VULKAN_HEADERS` (Vulkan-Headers include dir) |
| `translator.sh` | `libnvmtl_translate.dylib` (shader translator, x86_64, ad-hoc signed) | Rust 1.87+ (`cargo`) with the `x86_64-apple-darwin` target; network for the first crate fetch (or `CARGO_NET_OFFLINE=true` with a filled cache); `TRANSLATOR_TEST=1` runs the wrapper tests ([`../src/translator/README.md`](../src/translator/README.md)) |
| `radv.sh apply` / `radv.sh` | `libvulkan_radeon.dylib` (patches 0001-0018; 0018 = the RX 7900 XTX entry) | `MESA_DIR` = Mesa checkout at f5cb8ee0; meson, ninja, glslangValidator, a Python 3.10 or newer with mako, pyyaml, markupsafe, packaging |
| `llvm.sh` | `air-runtime/`: the shader reader (`libLLVM.dylib`, `libzstd.1.dylib`) the plugin cannot work without ([INSTALL.md 5.2](INSTALL.md#52-runtime-pieces-vermilion-xtx-does-not-ship)) | cmake 3.23 or newer, ninja, python3; about 12 GB and 30 to 90 minutes; the sources (160 MB) are downloaded and checked by SHA-256. Not part of `all.sh`; run it once |
| `phxdec.sh` | `libphxdec_hevc.dylib` | `FFMPEG_PREFIX` = FFmpeg n7.1 + `patches/ffmpeg` built as shared `libavcodec_phx` / `libavutil_phx` (LGPL, no GPL parts); `VULKAN_HEADERS` |
| `tools.sh` | `phxctl`, `mesboot`, `vcn_write_test`, `submit_test` | - |
| `metaltest.sh` | `metaltest` (the boot daemon's Metal-device probe, `tools/metaltest/metaltest.m`) | - |

Plugins, dylibs and kexts must be ad-hoc signed (`codesign -fs -`): WindowServer falls back to the firmware
framebuffer with an unsigned plugin. The scripts do it.

## Tests (no hardware)

```sh
sudo bash tests/mock/run.sh       # boot daemon (tools/phxctl/phxboot-navi31.sh); not as root, the unsafe_* / acl_*
                                  # scenarios are skipped (their fake root must be root-owned)
sudo bash tests/mock/unsafe_mut.sh  # XTX fork: the daemon's unsafe-install refusal (43 mutations)
bash tests/mock/b15test.sh        # display power recipe and watchdog (tools/phxctl/b15_boot.sh)
bash tests/mock/m7test.sh         # second monitor at boot (m7_boot.sh, m7_phase.sh)
bash tests/mock/dettest.sh        # det.sh
bash tests/mock/phxctl_serve_test.sh
bash tests/mock/faultdef_test.sh  # GFX hub fault default page sequence (src/vermilion-boot/PhxFaultDef.h)
bash tests/mock/recover_test.sh   # automatic recovery of a fault-stalled queue (src/vermilion-boot/PhxRecover.h)
bash tests/mock/airruntime_test.sh  # the shader reader: the functions llvm.sh checks for, its installer
bash tests/mock/update_test.sh      # tools/phxctl/update.sh: a new build in place of an old one, all or nothing
bash tests/mock/fd3_shader_test.sh  # submit_test fd3 shader probe encodings and IB (tools/phxctl/fd3_shader.h)
```
On Linux, set `PHX_MOCK_TMP=/tmp` and provide stand-ins for PlistBuddy, plutil, md5 and BSD `sed -i ''`.
The mutation runners (`*_mut.sh`, `hotplug0_mut.py`) check that the suites catch broken variants; see
[`../tests/mock/README.md`](../tests/mock/README.md). `p0prefetch_test.sh` needs a register dump of the target
(`P0PF_DUMP`) and is skipped without one.
