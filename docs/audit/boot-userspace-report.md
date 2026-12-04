> **Provenance.** Written on 4 Dec 2026 by the second audit subagent of the Claude Code session that made this fork,
> against branch `xtx-hardened` at `446a8ff` (before its rebase onto PiScript-ORG `main`; the scripts are identical).
> Paths under `/home/claude/audit/` were that sandbox's: the host tests are in `docs/audit/hosttests/` here (run
> them from anywhere; they read this checkout). Every finding's fix is in the commits that follow this report on
> `main`, F11 aside (a recommendation here; fixed later in its own commit, HANDOFF.md 5.10). One change on top of the patch: the hang dump searches `/private/tmp`, not
> `/tmp`, which is a symbolic link on macOS that `find` does not descend into.

# Vermilion XTX fork: boot-time bring-up and user-space audit

Scope: the boot daemon and the bring-up it runs (`tools/phxctl/`), the fork's own changes (`9f138ed..HEAD`), the Mesa
RADV Darwin backend with patch 0018, and the Metal plugin (XT assumptions and WindowServer start-up only). Target:
RX 7900 XTX (1002:744c rev 0xC8), i9-14900K + B760, one sub-1080p monitor at the GOP mode, flags `phxboot-sdma`,
`phxboot-cg`, `phxboot-uclk` = 456, later `phxboot-auto`.

Audited snapshot: `xtx-hardened` at 63b9d5c. While the audit ran, three commits landed (da6d247, ec2d309, 446a8ff:
`scripts/build/all.sh`, XTX.md "Intel must-haves" incl. VT-d, OpenCore resolution step). The fix patch is rebased on
446a8ff and applies cleanly to `/home/claude/vermilion-xtx` HEAD (checked with `git apply --check`; it also applies
together with `kernel-fixes.patch`, no file in common).

Deliverables:

- this report: `/home/claude/audit/boot-userspace-report.md`
- repo fixes: `/home/claude/audit/boot-userspace-fixes.patch` (10 files: the daemon, `bringup_navi31.sh`, `gfx_cg.sh`,
  `uclk.sh`, the mock harness and mutation runners, `docs/INSTALL.md`, `docs/XTX.md`)
- Mesa fix: `/home/claude/audit/mesa-fixes.patch` (against `/home/claude/mesa-darwin`'s working tree, i.e. after 0018)
- host tests: `/home/claude/audit/hosttests/` (`aperture_test.c`, `pcirev_test.c`, `psp_ok_test.sh`,
  `helpers_test.sh`, `watchdog_tail_test.sh`); suite logs in `/home/claude/audit/logs/`

## Summary

| ID | Severity | Status | Where (63b9d5c / 446a8ff, same lines) | Title |
|---|---|---|---|---|
| F1 | CRITICAL | CONFIRMED (mock, 7 scenarios) | `tools/phxctl/phxboot-navi31.sh:223-247, 405, 513`; `tools/phxctl/bringup_navi31.sh:57, 75, 135, 157` | A bring-up that fails or hangs is retried at every boot, and its PSP watchdog (`shutdown -r +3`) reboots the box each time: an endless reboot loop; a failed bring-up is also claimed and offered to every app |
| F2 | MEDIUM | CONFIRMED (mock) | `phxboot-navi31.sh:198-211` | `unsafe_install` trusts symbolic links: a root-owned link to a user-writable script or binary passes the check |
| F3 | MEDIUM | CONFIRMED (mock) | `phxboot-navi31.sh:135-162` before `:212` | The login-window guard reads and writes the tools dir before the unsafe-install check: on a refused install a user can make root create files anywhere and copy root-only files into the readable boot log |
| F4 | MEDIUM | PLAUSIBLE | kexts (`phx_vm.cpp:500`, `phx_ih_irq.cpp:32`, ...); `docs/XTX.md` at 63b9d5c | GPU DMA uses physical addresses (`kIOMemoryMapperNone`); with VT-d + AppleVTD on the user's Intel board every buffer access is unmapped. Docs fixed upstream at ec2d309; the patch adds a boot-log warning |
| F5 | LOW | CONFIRMED (code vs Linux, host test) | `bringup_navi31.sh:59, 83, 86, 91, 130` | PSP command failures and fence timeouts are ignored; the script keeps submitting to a hung PSP until the watchdog fires |
| F6 | LOW | CONFIRMED (host test) | `bringup_navi31.sh:214` | "watchdog cancelled" (navi31_up.sh's success test) is printed even when `killall shutdown` failed |
| F7 | LOW | CONFIRMED (mock, reproduced hang) | `phxboot-navi31.sh:183` | The hang dump `cp`s user-controlled `/tmp/nvmtl*.log` as root: a FIFO blocks it forever, and with it the automatic revert to GOP |
| F8 | LOW | CONFIRMED (host test) | `tools/phxctl/uclk.sh:12` | `uclk.sh pin` does not validate the MHz: values over 0xffff pin a different clock (99999 = FCLK hard min 34463 MHz), a leading 0 is octal |
| F9 | LOW | CONFIRMED (host test) | `tools/phxctl/gfx_cg.sh:9, 12` | A failed register read leaves the RLC in safe mode (set -e), and an `(error)` read is used as 0 in the read-modify-writes |
| F10 | LOW | CONFIRMED (code) | Mesa 0018, `ac_darwin_drm.c:115-118` | Unsynchronised static cache in `acd_canned_device()`; XTX.md's "worst case: 84 of 96 CUs" is not what happens |
| F11 | LOW | PLAUSIBLE | `phxboot-navi31.sh` `unsafe_install` | ACLs are not checked (macOS ACLs can grant write on a root-owned 0755 file) |

Verified and found correct (details at the end): the mesboot GC system-aperture computation (matches Linux bit for
bit for XT and XTX), the firmware choice for 744C/C8 (no kicker, no `rlc_1`), every firmware offset/size against the
pinned files, the SMU message IDs and the SMU init order (Linux with SCPM), the GC/SDMA/RLC register offsets the
scripts write, `smumetrics.py`'s struct offsets, the 0018 IOKit code (correct API use, releases, fallbacks), the
darwin backend's BO-handle bounds and sync-provider locking, and the Metal plugin (no XT constants).

Test results after the patch (all through `/home/claude/check/mock.sh`): `run.sh` 181/181 (169 + 12 new `audit_*`),
`b15test.sh` 159/159, `m7test.sh` 62/62, `dettest.sh` 11/11, `wm144_guard_test.sh` 16/16, `unsafe_mut.sh` 9/9 (7 + 2
new), new `upfail_mut.sh` 6/6, `b21guard_mut.sh` 15/15, `bootflags_mut.sh` 16/16, `wsprefs_mut.sh` 17/17,
`watchsrv_mut.sh` 11/11, `hotplug0_mut.py` 8/8, `bootrate_mut.sh` 52/56 (the same 4 `p0pf` misses as the baseline,
they need a register dump of the target). One full `run.sh` run showed `hp0_fail` failing once ("b15: stub ran" missing,
a background-output race of the upstream harness under load); it passed 3/3 alone and in the next full run.

---

## F1 (CRITICAL, CONFIRMED): a failed or hung bring-up reboot-loops the box

### What is wrong

`bringup_navi31.sh` arms a reboot before it touches the PSP (line 57, `shutdown -r +3`) and deliberately leaves it
armed on every failure path (line 75 "sOS did not start; leaving the watchdog armed", line 135 "SMU message failed; the
watchdog reboots in a few minutes", line 157 "autoload did not complete; the watchdog reboots"), and when the PSP hangs.
The daemon (`phxboot-navi31.sh:247`) runs the bring-up on every boot and keeps no record of a bring-up that failed or
never finished: the in-progress mark `MARK` only exists from "NMXAccel up" on, on desktop boots. So a failure that
repeats (a value or step the XTX's VBIOS/PMFW does not accept; a PSP that hangs on it) gives:

boot → daemon → bring-up fails → 3 minutes later `shutdown -r` → boot → the same → ...

forever. On a squat (desktop) boot it is the same loop with one extra hop: the claim is refused (no adopted queue),
`m2_fail "NMXAccel did not start"` reboots to a GOP boot, which runs the bring-up again and arms the watchdog again
(`phxboot-failed` only stops re-arming `phxfb-squat`, not the bring-up).

Consequences: the box reboots every ~3-4 minutes; unsaved work is lost at each reboot; BSD `shutdown` creates
`/etc/nologin` once less than 5 minutes remain, and the script's own comment (lines 157-158) records that this blocks
every login, so the user has about a minute after the bring-up starts to log in and `sudo touch
/Library/Vermilion/phxboot-off`; otherwise only OpenCore (`-phxbringupoff`) or Recovery breaks the loop. (The
`/etc/nologin` timing is BSD `shutdown`'s `NOLOG_TIME` rule, not observed here.) XTX.md step 6/7
promised "If anything fails, the daemon falls back to the firmware framebuffer on the next boot", which is false for this
case. The XTX bring-up has never run on hardware, so this is the most likely way for the fork to fail, and it fails in the
worst way.

Two related defects on the same path:

- A failed bring-up was still claimed: `"$MB" claim` (line 405) runs whatever `navi31_up.sh` reported. `mesboot cs mc
  ADOPT` hands the compute queue to the kext even when its own test failed (`mesboot.c:399`: the adopt runs after the
  test, unconditionally), and the kext's `claimAccel()` only needs an adopted queue, so on a GOP boot every app was
  then given a Metal device (`all_apps`, line 513) on a queue that had just failed its WRITE_DATA test; on a desktop
  boot WindowServer was restarted onto it (mock: `killall` issued).
- A hang after a good bring-up, in the early SDMA idle / clock gating / UCLK steps (register pokes into the RLC and the
  SMU) or the claim, had no record either (hard reset → the same steps → the same hang).

### Evidence

New mock scenarios (`tests/mock/run.sh`, `audit_*`), all FAIL against the original daemon
(`DAEMON=/home/claude/vermilion-xtx/tools/phxctl/phxboot-navi31.sh`) and PASS with the fix:

| Scenario | Models | Original daemon |
|---|---|---|
| `audit_upfail_loop` | GOP boot, bring-up fails (stub arms `shutdown -r +3`, prints "bring-up failed"), then the next boot | boot 2 runs `== bring-up + claim ==` again and arms another `shutdown -r +3`; no kill switch |
| `audit_upfail_squat` | the same on a squat boot (claim refused) | boot 1 `FAIL (NMXAccel did not start)` → boot 2 (GOP) runs the bring-up again and re-arms the watchdog |
| `audit_upfail_hang` | the daemon dies mid-bring-up (SIGKILL: hang + watchdog / reset) | boot 2 runs it again (and dies again, rc 137) |
| `audit_upfail_term` | the watchdog's own clean reboot (launchd TERM) mid-bring-up | boot 2 runs it again (rc 143) |
| `audit_cg_hang` | the box dies in `gfx_cg.sh` right after a good bring-up | boot 2 runs it again |
| `audit_upfail_noclaim` | GOP boot, failed bring-up | `NMXAccel up`, allow list `*` (every app) |
| `audit_upfail_desk` | desktop boot, failed bring-up | WindowServer restarted (`killall` issued) |

`upfail_mut.sh` (new): 6/6 mutations of the fix caught (no kill switch on failure, claim after failure, no mark check,
mark never set, mark cleared before the clock-gating step, a TERM handler that clears the mark).

### Fix (in `boot-userspace-fixes.patch`)

A bring-up mark `/var/db/phxboot.bringup` (`PHXBOOT_BMARK`), set before the bring-up and cleared once `NMXAccel` is up
(from there `MARK` takes over on desktop boots); a failed bring-up sets the kill switch, claims nothing, and reverts a
desktop boot; a boot that finds the mark sets the kill switch without a second try. No TERM handler clears it on
purpose: the watchdog's reboot is itself a clean shutdown. The kill-switch branch removes a stale mark. Docs updated
(XTX.md step 7, INSTALL.md 7.2 / 7.3 / 8.4 / 9).

```diff
@@ (phxboot-navi31.sh, after the MARK check)
+BMARK=${PHXBOOT_BMARK:-/var/db/phxboot.bringup}   # (defined next to MARK)
+if [ -e "$BMARK" ]; then
+  echo "previous bring-up did not finish (it hung, or the box went down during it) -> GOP (kill switch on, one-shots cleared; rm $OFF to try again)"
+  touch "$OFF"; rm -f "$BMARK" "$DESKTOP"; nvram -d phxfb-boot; nvram -d phxfb-squat; release; sync
+  [ $SQUAT = 1 ] && { echo "squat boot: rebooting onto IONDRV"; shutdown -r now; }
+  exit 0
+fi
@@ (the bring-up)
 echo "== bring-up + claim =="
+touch "$BMARK"; sync
 UPOUT=$(bash "$G/phxctl/navi31_up.sh" 2>&1); echo "$UPOUT" | tail -4
+if ! echo "$UPOUT" | grep -q "navi31 up:"; then
+  # no claim on a GPU whose queues did not pass their tests (a GOP boot would hand it to every app)
+  touch "$OFF"; rm -f "$BMARK"; sync
+  echo "bring-up FAILED: kill switch on ($OFF) so the next boot does not repeat it (its PSP watchdog may still reboot this one); no claim this boot"
+  [ $DESK = 1 ] && m2_fail "bring-up failed"
+  release; exit 0
+fi
@@ (after the claim)
 if ! ioreg -rc NMXAccel -d0 | grep -q NMXAccel; then
+  rm -f "$BMARK"; sync
   [ $DESK = 1 ] && m2_fail "NMXAccel did not start"
   echo "NMXAccel did not start (apps-only this boot)"; release; exit 0
 fi
+rm -f "$BMARK"; sync
 echo "NMXAccel up"
@@ (kill switch)
-  echo "kill switch present"; release
+  echo "kill switch present"; rm -f "$BMARK"; release   # a bring-up mark left with it would set it again after rm phxboot-off
```

The mock's fake `navi31_up.sh` now prints the real script's success line (`navi31 up: compute + gfx queues ready`); it
printed a different line before, so no mock scenario ever exercised the early SDMA / CG / UCLK calls.

Behaviour change to know: a reboot or shutdown during the first ~1-2 minutes of a boot (between the start of the
bring-up and `NMXAccel up`) now leaves the kill switch on. INSTALL.md 8.3 already says not to reboot before `done`.

---

## F2 (MEDIUM, CONFIRMED): `unsafe_install` trusts symbolic links

### What is wrong

```sh
for p in "$0" "$G" "$MB" "$PHXCTL"; do
  [ -e "$p" ] || continue
  find "$p" -maxdepth 4 \( ! -user root -o \( ! -type l \( -perm -0020 -o -perm -0002 \) \) \) -print ...
  d=$(dirname "$p"); while :; do find "$d" -maxdepth 0 ...; done
```

`find` without `-L` (BSD and GNU alike) reports a symbolic link's own owner and mode and never descends into it. A link
created by root passes `! -user root`, and `! -type l` exempts it from the mode test, so the target is never examined,
and the parent walk follows the link's path, not the target's. A dangling link fails `[ -e ]` and is skipped outright.
So `/Library/Vermilion/gfx_cg.sh -> ~/gpu/gfx_cg.sh`, `/Library/Vermilion/fw -> ~/gpu/fw`, `/Library/Vermilion/sbin/mesboot
-> /usr/local/sbin/mesboot` (Homebrew-writable) or `/Library/Vermilion -> ~/gpu` all pass, and the daemon then runs the
user-writable file as root at every boot. Linking instead of copying is the natural shortcut when moving from the
upstream `~/gpu` layout (INSTALL.md 6 itself starts from `~/gpu/fw/navi31`), and the check is there precisely to catch
such installs. (The comment "a symlink's own mode is 0777" is Linux; macOS links are 0755, irrelevant either way.)

Checked and fine: BSD `find` supports every primary used; bash 3.2 has everything used; `/Library` is a firmlink but
`stat`s as a root:wheel 0755 directory; `/` is root:wheel 0755; sticky `/tmp`-style parents are correctly exempted; paths
with spaces are quoted throughout; the documented install creates no group/other-writable file and no link (the daemon's
own files are made under launchd's 022 umask), so the stricter check gives no false refusal on a normal install.

### Evidence

`audit_unsafe_symlink` (navi31_up.sh replaced by a root-owned link to a 0777 file in a 0777 directory) and
`audit_unsafe_symlink_mb` (the same for `mesboot`): with `PHXBOOT_ALLOW_INSECURE=0` the original daemon logs no
`refusing:`, runs the bring-up and, in the first, restarts WindowServer. Both pass with the fix; the mutation
`symlink_trusted` (restoring the old expression) is caught.

### Fix

```diff
-    [ -e "$p" ] || continue
-    # the path and what is below it: owned by root, never group- or other-writable (a symlink's own mode is 0777: skipped)
-    find "$p" -maxdepth 4 \( ! -user root -o \( ! -type l \( -perm -0020 -o -perm -0002 \) \) \) -print 2>/dev/null | head -1
-    # every directory above it (whoever can write one can swap what is below; a sticky /tmp-style directory cannot)
-    d=$(dirname "$p")
+    [ -e "$p" ] || [ -L "$p" ] || continue
+    while [ "$p" != / ] && [ "${p%/}" != "$p" ]; do p=${p%/}; done
+    d=$(cd -P "$(dirname "$p")" 2>/dev/null && pwd -P) || { echo "$p"; continue; }
+    p=${d%/}/${p##*/}
+    # the path and what is below it: owned by root, never group- or other-writable, no symbolic link
+    find "$p" -maxdepth 4 \( -type l -o ! -user root -o -perm -0020 -o -perm -0002 \) -print 2>/dev/null | head -1
+    # every directory above it (whoever can write one can swap what is below; a sticky /tmp-style directory cannot)
     while :; do
       find "$d" -maxdepth 0 \( ! -user root -o \( \( -perm -0020 -o -perm -0002 \) ! -perm -1000 \) \) -print 2>/dev/null
-      { [ "$d" = / ] || [ "$d" = . ]; } && break
+      [ "$d" = / ] && break
```

Parent directories are resolved physically (`cd -P`, so `/var -> private/var` style parents are walked as the real
directories and a relative `$0` gets its full parent chain instead of stopping at `.`). `unsafe_mut.sh` updated (9/9).

---

## F3 (MEDIUM, CONFIRMED): the login-window guard touches the tools dir before the unsafe-install check

### What is wrong

`b21_on "daemon start"` (line 161) runs before `UNSAFE=$(unsafe_install)` (line 212). It reads `$G/phxboot-b21guard`
(`b21_ok`, line 135), then either reads `$G/phxboot-b21guard.orig` (`o=$(cat "$B21ORIG")`, line 141) and logs it, or,
when it does not exist, writes it (`echo "$o" >"$B21ORIG"`, line 143). The `off` branch (line 162) also logs
`$(cat "$B21ORIG")`. On an install the check is about to refuse (for example an upgraded daemon still on the upstream
`~/gpu` layout), a user who owns `$G` can:

- point `phxboot-b21guard.orig` at a root-only file: its whole content goes into `/var/log/phxboot.log` ("the user's
  value '<content>' recorded earlier"), which is created under launchd's 022 umask and which INSTALL.md 8.1 tells the
  user to `tail` without sudo;
- make it a dangling link: root creates the target (any path) with "absent"/"0"/"1" in it at every boot (e.g. a
  `/etc/sudoers.d/` entry that breaks sudo);
- make `phxboot-b21guard` or the `.orig` a FIFO: `tr`/`cat` block, the daemon hangs before the squat detection (on a
  squat boot: no display at all until a hard reset). Not run (it hangs the harness); follows from the same code.

### Evidence

`audit_unsafe_b21_leak` (the `.orig` linked to a 0600 file holding `TOPSECRET-0123`, `$G` o+w): the original daemon logs
`refusing: ...` and also `the user's value 'TOPSECRET-0123' recorded earlier`. `audit_unsafe_b21_create` (dangling link):
the original creates `$W/created-by-root`. Both pass with the fix; mutation `guard_before_check` caught.

### Fix

The check (now defined before the guard) runs first; a refused install skips the guard, and the refusal itself still
waits for the squat detection so a squat boot reboots onto IONDRV as before.

```diff
-if b21_ok; then b21_on "daemon start"
+unsafe_install(){ ... }          # moved here (F2's version)
+UNSAFE=$(unsafe_install); REFUSE=0
+if [ -n "$UNSAFE" ]; then
+  if [ "${PHXBOOT_ALLOW_INSECURE:-0}" = 1 ]; then
+    echo "WARNING: $UNSAFE can be changed by a non-root user (who can write it runs code as root here); going on: PHXBOOT_ALLOW_INSECURE=1"
+  else
+    REFUSE=1   # refused below, once the squat detection says whether to reboot; until then nothing touches $G
+  fi
+fi
+if [ $REFUSE = 1 ]; then echo "b21guard: not run (unsafe install, refused below)"
+elif b21_ok; then b21_on "daemon start"
 ...
-UNSAFE=$(unsafe_install)
-if [ -n "$UNSAFE" ]; then ...
+if [ $REFUSE = 1 ]; then
     echo "refusing: $UNSAFE can be changed by a non-root user, ..."; release
     [ $SQUAT = 1 ] && { echo "squat boot with an unsafe install: rebooting onto IONDRV"; nvram -d phxfb-squat; sync; shutdown -r now; }
     exit 0
 fi
```

---

## F4 (MEDIUM, PLAUSIBLE): VT-d / AppleVTD on the user's Intel board

The kexts give the GPU raw physical system-memory addresses: every BO page in the user page tables
(`phx_vm.cpp:500`, `getPhysicalSegment(..., kIOMemoryMapperNone)`), the IH ring (`phx_ih_irq.cpp:32-35`), the fault
pages (`phx_vm.cpp:385, 458`), PhxAccel's pools (`phxfb.cpp:372, 417`, `nvrm-accel.cpp:2260, 2293`). On an Intel board
with VT-d on and `DisableIoMapper` off, macOS runs `AppleVTD` and those DMA addresses are not mapped for the GPU: every
GPU access to a buffer faults or is dropped, i.e. every Metal app and WindowServer (B760 boards with an Intel I225/I226
NIC are often set up exactly so, because Apple's driver for that NIC wants AppleVTD). The bring-up itself (all in VRAM)
would still pass, so the failure shows up as crashes/hangs later. The audited XTX.md (63b9d5c) did not mention it;
commit ec2d309 (landed during the audit) added it to XTX.md. Not testable here (no macOS IOMMU); the class name
`AppleVTD` and its effect on unmapped DMA are from macOS behaviour, not from this repository.

Fix in the patch: a boot-log warning when `ioreg -rc AppleVTD` finds the remapper (non-fatal), the
`ioreg -l | grep -c AppleVTD` check line in XTX.md's VT-d bullet, and the requirement in INSTALL.md section 1.

```diff
 echo "== bring-up + claim =="
+# audit: the kexts give the GPU physical system-memory addresses (kIOMemoryMapperNone); an active VT-d remapper does not map them
+ioreg -rc AppleVTD -d0 2>/dev/null | grep -q AppleVTD && echo "WARNING: AppleVTD (VT-d DMA remapping) is active: the GPU's system-memory accesses are not mapped for it (docs/XTX.md: VT-d off or OpenCore DisableIoMapper)"
```

---

## F5 (LOW, CONFIRMED): PSP failures and timeouts are ignored in `bringup_navi31.sh`

`P psp create` (line 83), LOAD_TOC (`P raw 0x20`, 86), SETUP_TMR (`P raw 0x5`, 91), every LOAD_IP_FW (`L`, line 59,
which also hid a failed firmware staging) and AUTOLOAD_RLC (130) are never checked. The kext returns `status
0xffffffff` when the fence never came back (`phx_psp_smu.cpp:150`) and a non-zero `kr` when it refused (no ring). Linux's
`psp_cmd_submit_buf` only warns on a non-zero PSP status but fails on a timeout. Here a hung PSP got ~25 more commands
(5 s each in the kext) and the SMU messages after them, until the watchdog rebooted mid-sequence, with the real error
buried. Fix: `psp_ok` / `psp_die` stop at an IOKit error or a fence timeout (watchdog left armed, as the script does
for its other failures); a non-zero status is still only logged. Host test `hosttests/psp_ok_test.sh`: 10/10 (extracts
only the functions; nothing of the script runs).

```diff
-L(){ P loadfw "$@" 2>&1 | grep loadfw | tee -a "${PHX_ROOT:-$HOME/gpu}/fwaddr.log"; }
+psp_ok(){ case "$1" in *"kr 0x00000000"*) case "$1" in *"status 0xffffffff"*) return 1;; esac; return 0;; esac; return 1; }
+psp_die(){ echo "PSP $1 failed or timed out ($(echo "$2" | tail -1)); stopping, the watchdog reboots in a few minutes"; exit 1; }
+L(){ local out; out=$(P loadfw "$@" 2>&1 | grep loadfw); echo "$out" | tee -a "${PHX_ROOT:-$HOME/gpu}/fwaddr.log"
+     psp_ok "$out" || psp_die "LOAD_IP_FW (fw type $4)" "$out"; }
-  P psp create $RING_OFF
+  out=$(P psp create $RING_OFF 2>&1); echo "$out"; psp_ok "$out" || psp_die "ring create" "$out"
   (the same for LOAD_TOC, SETUP_TMR, AUTOLOAD_RLC)
```

## F6 (LOW, CONFIRMED): "watchdog cancelled" is printed unconditionally

Line 214: `killall shutdown 2>/dev/null; echo "watchdog cancelled rc=$?"`. `navi31_up.sh` takes that line as the
bring-up's success. If the kill did not take, the 3-minute reboot stays pending while the boot goes on as successful: a
reboot mid-session on every boot (and, with F1's mark already cleared, no kill switch). Fix: wait up to 5 s for the
`shutdown` process to go (its TERM handler removes `/etc/nologin` first), and fail if one is still there. Host test
`hosttests/watchdog_tail_test.sh` (stubbed `killall`/`pgrep`, never the real ones): 3/3.

## F7 (LOW, CONFIRMED): the hang dump blocks on a FIFO and the revert never happens

`gpu_dump` (line 183) runs `find /tmp /private/var/folders -name 'nvmtl*.log' | ... cp` as root before `m2_fail` (3
WindowServer crashes in the 120 s watch) and before the `watch_hangs` revert. `cp` opens a FIFO for reading and waits
for a writer forever; any process can create `/tmp/nvmtl-x.log` as a FIFO (huge files also went into `/var/log`
uncapped). Reproduced: with a FIFO `/tmp/nvmtl-audit-fifo.log`, the upstream `crash_loop` scenario never finishes on the
original daemon (`timeout 60` → 124); the fixed daemon passes. Fix: regular files only, under 20 MiB, copy given at most
5 s in the background; `PHXBOOT_DUMPSRC` makes it testable; new scenario `audit_dump_fifo`.

## F8 (LOW, CONFIRMED): `uclk.sh pin` takes any number

`smu 0x1b $(( (2 << 16) | ${2:?MHz} ))` with the content of the root-owned flag file. `99999` sends `0x3869f` =
SetHardMinByFreq(PPCLK_FCLK = 3, 34463 MHz); `0456` is octal (302 MHz). The PMFW clamps, so this is a wrong clock floor
(power/thermals), not damage. Host test `hosttests/helpers_test.sh` (stub phxctl/sudo; dash and bash --posix): original
sends 231071 and 131374; fixed refuses both with exit 2.

```diff
-  pin) smu 0x1b $(( (2 << 16) | ${2:?MHz} )) ;;
+  pin) m=${2:?MHz}
+       case "$m" in ''|0*|*[!0-9]*) echo "uclk.sh pin: '$m' is not a MHz value" >&2; exit 2 ;; esac
+       [ "${#m}" -le 5 ] && [ "$m" -le 65535 ] || { echo "uclk.sh pin: $m MHz is out of range" >&2; exit 2; }
+       smu 0x1b $(( (2 << 16) | m )) ;;
```

## F9 (LOW, CONFIRMED): `gfx_cg.sh` can leave the RLC in safe mode, and clobber CP_INT_CNTL

Under `set -eu`, a read that fails (phxctl prints nothing) aborts the script between `safe_enter` and `safe_exit`: the
RLC stays in safe mode (GFX held out of gating) until the next run; the "not acknowledged" exit did the same. A read the
kext refuses prints `0x...: (error) 0x00000000`; `r()` took `$2` = `(error)`, which shell arithmetic evaluates as 0, so
`w 0x3049 $(( $(r 0x3049) | 0x3c0000 ))` cleared every other bit of the register. (The comments also swap the two
registers: 0x3049 is CP_INT_CNTL, 0x306a is CP_INT_CNTL_RING0, `gc_11_0_0_offset.h`.) Fix: an EXIT trap set by
`safe_enter` writes the exit request on every exit; `r()` prints only `0x` values. Host test: the original's last
RLC_SAFE_MODE write after a failed read is 3 (enter) and it writes 0x3049; fixed: 1 (exit), no write.

## F10 (LOW, CONFIRMED): Mesa 0018 cache and the "84 of 96 CUs" statement

`acd_canned_device()` caches the PCI revision in a plain `static int` read and written from whatever thread creates a
device first (a data race in C11 terms; harmless on x86-64 in practice). `mesa-fixes.patch` reads and writes it with
`p_atomic_read`/`p_atomic_set` through a local copy (`util/u_atomic.h` is already included). Host test
`hosttests/pcirev_test.c` (stand-in IOKit/CF): lookup, releases, type/length checks, fallback and caching all pass
before and after.

XTX.md said the fallback makes "an XTX running on 84 of its 96 CUs". RADV enables CUs from `spi_cu_en`, which is all
ones unless `AMD_CU_MASK` is set (`ac_gpu_info.c` `set_custom_cu_en_mask`, `ac_cmdbuf.c`), never from the canned
bitmap; the XT entry on an XTX reports 84 CUs (`activeComputeUnitCount`, the plugin's `gpuCoreCount`) and 20 GL2
channels, which sets `tcc_rb_non_coherent` (20 is not a power of two and differs from the 24 RBs) and adds L2 flushes.
Safe, but not what the doc said; wording corrected in the patch.

Behaviour of the lookup itself (verified): `IORegistryEntrySearchCFProperty(svc, kIOServicePlane, "revision-id",
kCFAllocatorDefault, kIORegistryIterateRecursively | kIORegistryIterateParents)` starts at PhxBringup and finds the
GPU's own IOPCIDevice first (the switch ports above it are never reached); IOPCIFamily stores `revision-id` as 4
little-endian bytes, so byte 0 is right. A sandbox that denies the property read (WebKit's GPU process) or a process
without PhxBringup gets -1 and the XT entry, which is safe on an XTX; WindowServer is not restricted that way. The only
cross-process effect is that two processes may describe the same GPU differently (flush policy, reported CUs); nothing
shared depends on it (RADV's cache UUID hashes family, not CU counts; GB_ADDR_CONFIG and the VA ranges are the same in
both entries). The XTX entry equals upstream Mesa's own `navi31` dump (Mesa 26.0.3 `amdgpu_devices.c`) except
`ids_flags` 0x8 (taken from the measured XT; it only matters with DRM minor >= 52).

## F11 (LOW, PLAUSIBLE): ACLs are not part of the unsafe-install check

macOS ACLs can give a user write access to a root-owned 0755 file or directory (`chmod +a "alice allow write"`);
`find -perm` does not see them. Setting one needs root, so this is an admin-misconfiguration gap like F2's links. No
patch (a reliable check needs `ls -led` parsing that tolerates the stock `group:everyone deny delete` entries);
recommendation: refuse any path whose `ls -led` shows an `allow` entry granting `write`, `append`, `add_file`,
`add_subdirectory`, `delete_child` or `writesecurity` to anyone.

> **Fixed later (HANDOFF.md 5.10), stricter than this recommendation.** A deny-list of right names is not enough:
> `ls -le` prints no name for the generic rights (GENERIC_ALL / GENERIC_WRITE grant write) or SYNCHRONIZE, so an
> entry can grant write while it lists nothing, or only read rights. In the checked trees any `allow` entry is
> refused. In the directories above them, an `allow` entry is refused unless it lists only `list`, `search`,
> `readattr`, `writeattr`, `readextattr`, `writeextattr` or `readsecurity`. Deny entries are fine everywhere, and a
> path `ls` fails on is refused. Tests: `hosttests/acl_test.sh` (421 checks), run.sh `acl_*` (24 scenarios),
> unsafe_mut.sh (35 mutations).

---

## Checked and correct (no finding)

- **mesboot system aperture** (`mesboot.c:135-146`): register offsets 0x1678/0x1679/0x167a-e, 0x15a8/9, 0x15cb/c,
  0x15c4/5 match `gc_11_0_0_offset.h` (BASE_IDX 0 → +0x1260). Linux `gfxhub_v3_0_init_system_aperture_regs` writes
  `min(fb_start, agp_start) >> 18` / `max(fb_end, agp_end) >> 18` with AGP off (`agp_start` 0xffffffffffff, `agp_end`
  0), `fb_end = base + mc_vram_size - 1`, `mc_vram_size` = RCC_CONFIG_MEMSIZE. Host test `hosttests/aperture_test.c`:
  XT (20464 MiB, TOP 0x84FE) → 0x00213fbf, XTX (24560 MiB, TOP 0x85FE) → 0x00217fbf, identical to Linux; 24560 MiB is
  what upstream Mesa's XTX dump reports (`total_heap_size` 25753026560). A TOP of 0x85FF would give 0x00217fff (16 MiB
  more aperture, harmless); a failed read falls back to the XT values. XTX.md's expected `0x00217fbf` is consistent.
- **Firmware**: Linux picks kicker firmware only for 744B/00 and 7551/C8 (`amdgpu_ucode.c:33-36`, also PSP, IMU, SMU)
  and `gc_11_0_0_rlc_1.bin` only for rev 0xCE (`gfx_v11_0.c:803-807`): the fork's claim holds. The offsets in
  `bringup_navi31.sh` tile each pinned file exactly (sOS: SYS_DRV 256+157584 = SOS 157840, +99200 = TOC 257040, +2304 =
  KDB 259344, +5888 = SPL 265232; pfp/me/mec/mes_2/mes1/imu/rlc/sdma: ucode + stacks/data end exactly at the fw.lock
  sizes). TMR size comes from the same TOC.
- **SMU**: IDs 0x01-0x12, 0x1B, 0x1F, 0x36 match `smu_v13_0_0_ppsmc.h`; PPCLK_UCLK = 2. The bring-up's order
  (driver/tools table, TransferTableSmu2Dram(COMBO_PPTABLE), RunDcBtc, EnableAllSmuFeatures) is Linux's
  `smu_smc_hw_setup` with SCPM enabled, where TransferTableDram2Smu(PPTABLE) and SetAllowedFeaturesMask are "not needed
  and not permitted" (RDNA3 retail boards run SCPM). Not SKU specific: the XTX's power/clock limits come from its own
  PPTable inside the PMFW.
- **PSP bootloader**: the stage sequence matches `psp_v13_0_bootloader_load_component`/`_load_sos` (1 MiB zero +
  component at fw_buf, C2PMSG_36 = MC >> 20, command in C2PMSG_35, sOS sign of life in C2PMSG_81). The script tests only
  bit 31 of C2PMSG_35 where Linux waits for exactly 0x80000000 (error bits 7:0 are a 13.0.6+ feature): not reported.
- **Register offsets** written by `sdma_idle.sh`, `gfx_cg.sh`, `ptwalk.sh`, `mesboot.c gart()` and the RLC/CP status
  reads: all match `gc_11_0_0_offset.h`. The SDMA work area 0xA1E0000-0xA1EA010 overlaps neither mesboot's areas nor the
  kext's PT area (0xA400000+). The MES/KIQ/SDMA HQD masks and IP bases in `SET_HW_RESOURCES` are Linux 6.8's and the
  die's (identical on XT and XTX).
- **smumetrics.py**: offsets 0/56/104/116/118/120/150 match `SmuMetrics_t` (smu13_driver_if_v13_0_0.h, SVI_PLANE_COUNT 5,
  TEMP_COUNT 13).
- **PHX_ROOT/PHX_SBIN plumbing**: every script on the user's path uses `${PHX_ROOT:-...}`/`${PHX_SBIN:-...}`, quoted;
  the daemon exports both; `cg/uclk/sdma` get `PHXCTL=$G/phxctl.bin`, which INSTALL.md 6 installs; no leftover `~/gpu`
  or `/usr/local/sbin` on the user's path. No bash-4-only syntax in any script the daemon runs.
- **Darwin backend** (`ac_darwin_kext.c`, `ac_darwin_drm.c`, `ac_darwin_sync.c`, `amdgpu_vamgr.c`,
  `radv_darwin_scanout.c`): kext BO handles are bounds-checked before indexing `bos[]` (`ac_darwin_kext.c:312, 340`);
  the sync provider touches its realloc'ed `objs[]` only under its mutex and re-looks objects up after every condvar
  wait; seqnos are the kext's global monotonic `gSeq`, so `fold()` is sound; CS splitting stays within
  `N48N_MAX_IBS`; metadata is capped at 256 B; the VA manager is libdrm's. Nothing found that every Metal app would hit.
- **Metal plugin**: device name, VRAM and working set come from the Vulkan device (no XT constants); the allow-list and
  `nvrm610.conf` parsers are bounded (`fgets` into fixed buffers, `snprintf` with truncation checks).
- **Off paths** (m7, b15, aoc, dispovr, hotplug/hotplug0, dpwatch, gamma, vcn, wsprefs v4 restore): each daemon step
  returns at its flag/state test before doing anything; none can fire with the flags off.

## Residual notes (not changed)

- Running the daemon twice in one boot (`launchctl bootstrap`/`kickstart`) still reloads the SMU firmware, and a second
  instance during a desktop attempt sees `MARK` and sets the kill switch; INSTALL.md 7.1 already forbids it.
- `mesboot`'s MES/KIQ ring writers never wrap (`mes_submit`, `kiq_submit`): the boot path uses 512 of the 1024 MES
  dwords, so only a manual re-run of `cs`/`gfxq` would write past the ring into the WB/MQD pages.
- `phxctl vram` truncates the offset to 32 bits (fine for everything below the 256 MiB window it can reach).
- Upstream's mock harness has a timing race in `hp0_fail` under load (seen once, not reproducible alone).
