# Lighting the monitors with AMD's own display code

`phxdisplay` lights every monitor on an RX 7900 XTX / XT, on any of its sockets, up to four. It is not a display driver of our
own: it is **Display Core**, the display part of Linux' amdgpu driver, as it is in Linux 6.8, built as a normal program. Not one
line of it is changed. What is ours sits around it.

**Never run on a real card yet.** Everything below ran on a simulated one.

| File | What it is |
|---|---|
| `fetch_linux.sh`, `sources.txt` | gets AMD's 383 files from kernel.org (check sum in the script). They are MIT licensed and not in this repository |
| `shim/` | as much of the Linux kernel's environment as that code needs, written for this purpose |
| `dcx_core.c`, `dcx_dm.c`, `dcx_env.c`, `dcx_regs.c` | what `amdgpu_dm` does around Display Core, without DRM: start-up, EDID, streams, commit |
| `monitor.h` | what a monitor can show (EDID, CTA-861, DisplayID) and which mode to take |
| `phxdisplay.c` | the program: finds the boot picture, looks at every connector, picks modes, lights, reports |
| `card.c`, `card_iokit.c` | the way to the card, through the boot kext |
| `vbios.h` | the card's own video BIOS from the ACPI table VFCT, as amdgpu reads it |
| `dcx_main.c`, `dcx_fake.c`, `dcx_sink.c`, `dcx_vbios.c`, `dcx_case.c` | the harness: a simulated card with monitors, and a log of every access |
| `test/` | the program on that card, behind the kext's real code |

## What keeps the card safe

The program runs outside the kernel and cannot touch the card itself. Every write goes through the boot kext
(`src/vermilion-boot/PhxDisplayGuard.h`), which lets through

- the 1105 registers Display Core writes on this chip (and 11 more that switch metadata packets off, for the value 0 only), and nothing else: no power, fan, clock generator or BIOS chip register is
  among them;
- commands to the display processor only of the kinds Display Core sends, with clocks these outputs can do;
- messages to the power controller only from the list of `PhxRegGuard.h`, with Linux' own limits (display clock 1950 MHz).

A monitor's EDID chip is only ever read. When anything is refused, the program ends with an error instead of guessing.

## Differences from Linux

- One pipe per picture: a single very fast monitor does not get two (`enable_single_display_2to1_odm_policy` off).
- No SubVP (`force_disable_subvp`): macOS swaps its pictures without Display Core, which SubVP cannot take. With fast monitors
  (1440p144 next to another one, for example) the memory then stays at full speed, which costs some power.
- The boot monitor keeps the timing the PC's firmware gave it.
- The boot daemon runs it when the flag `phxboot-displays` exists (docs/INSTALL.md 7.3).
- The accelerator kext makes a framebuffer for every monitor of the table: `sysctl debug.phxheads=1` after head 0 is up and
  before WindowServer is restarted; `sysctl debug.phxfb_heads` shows them. One mode per monitor, no gamma. The CPU
  copies the frames, or, with the flag `ws-gpu-present`, the GPU on every monitor (PhxScanHead.h in src/vermilion-boot).
- Monitors that come and go (`--stay`, which the boot daemon uses): one that was unplugged, switched off or lost its DisplayPort link
  gets its signal again within a few seconds (one that does not take it is tried six times, then once a minute), with amdgpu's own repair of a lost link. Its pipe runs on meanwhile, so macOS does
  not notice and windows stay where they are. Another monitor in its place works when it can show the same mode. One that was not
  there at the start is lit too, next to the others, and macOS uses it after the next log-out.
- Once macOS draws on a pipe, the boot kext lets nobody else choose which picture it shows.

## Building and testing

```sh
sh src/display-core/fetch_linux.sh deps
make -C src/display-core LINUX=$PWD/deps/linux-6.8 OUT=$PWD/build/display            # Linux or macOS: harness and tests
python3 -I src/display-core/test/run.py $PWD/build/display 250                       # about half a minute
sh scripts/build/display.sh                                                          # macOS: build/phxdisplay
```

`dcoracle CASE` prints every register access of a set-up: `dcx_case.c` describes the case files.
