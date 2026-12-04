> **Provenance.** Written on 4 Dec 2026 by an audit subagent of the Claude Code session that made this fork, against
> branch `xtx-hardened` before its rebase onto PiScript-ORG `main` (the `src/` trees are identical). Paths under
> `/home/claude/audit/` were that sandbox's: the repro sources are in `docs/audit/repro/` here. The fixes marked "in the
> patch" are the commits that follow this report on `main` (one per finding group, each naming its K-number);
> the rest are open work (HANDOFF.md section 13).

# VermilionBoot.kext + VermilionAccel.kext: kernel bug audit

Tree audited: `vermilion-xtx`, branch `xtx-hardened`. The sources are identical at `63b9d5c` and `446a8ff`; the commits
since then touch only docs and `scripts/build/all.sh`. Fork base: `9f138ed`.
Scope: `src/vermilion-boot/` (one translation unit, `PhxBringup.cpp`) and `src/vermilion-accel/` (`nvrm-accel.cpp`,
`phxfb.cpp`, `phxagdc.cpp`, `phxsurfmap_k.cpp`, `phxrotate_k.cpp`).
Fixes: `/home/claude/audit/kernel-fixes.patch`. This is a single `git diff` from the audit clone. It applies cleanly
to `/home/claude/vermilion-xtx` HEAD (`git apply --check`) and compiles for x86_64-apple-macos11 with `kcheck.sh`
(both kexts, with and without `-DPHX_VKBD`, 0 errors and 0 warnings).

Line numbers below refer to the **unmodified** tree.

## Summary

| id | severity | status | file:line | title |
|---|---|---|---|---|
| K-01 | CRITICAL | CONFIRMED (trace, XNU source) | vermilion-accel/accel/nvrm-accel.cpp:211-229 | Accelerator's N48N proxy uses its inner client without a reference: closing the proxy on one thread frees the client another thread is still running in (kernel use-after-free). Any process can open the proxy, and WebKit's GPU-process sandbox allows it |
| K-02 | CRITICAL | CONFIRMED (trace) | vermilion-boot/phx_client.cpp:211-252, 306-358 | `clientClose` decides "GPU idle" before it takes the client lock, then frees every BO while a concurrent SUBMIT's work runs; selectors still run after close. Result: GPU DMA into freed kernel pages |
| K-03 | CRITICAL | CONFIRMED (trace, XNU source) | vermilion-boot/phx_client.cpp:183, 674 | Owning `task_t` is stored without a reference and later passed to `IOMemoryDescriptor::withAddressRange` (BOIMPORTHOST): a task use-after-free once the owner exits and another task still holds the port |
| K-04 | HIGH | CONFIRMED (host model, fuzzed) | vermilion-boot/phx_queue.cpp:24-55 | Lock-free `gpuRetiredMask` can be lapped by `gpuSubmit` and report submissions as retired while they still run. BOs get freed, page tables zeroed and VMIDs re-lent under running work |
| K-05 | HIGH (off in your config) | CONFIRMED (trace) | vermilion-boot/phx_scan_client.cpp:41,52; phx_scan.cpp:8-25; phx_client.cpp:715-718 | Scanout slot rebinding maps VRAM beyond the 8 MiB slot, including the GPU page-table pool. That takes root or `_windowserver` to all of physical memory (needs `debug.phxscan=1`) |
| K-06 | HIGH | CONFIRMED (trace) | vermilion-boot/phx_client.cpp:458-486, 667, 220-221 | No global limit on wired BO memory: budgets are per connection and connections are unlimited, so any process can wire all RAM. BOs of a busy close are leaked forever |
| K-07 | MEDIUM | CONFIRMED (trace) | vermilion-boot/phx_vm.cpp:113-147 (133), 227-230, 49-66 | Any process can exhaust the 96 GPU contexts or the page-table pool for the rest of the boot. `vmidAlloc` also gives up at the first context without tables |
| K-08 | MEDIUM | CONFIRMED (trace) | vermilion-boot/phx_queue.cpp:79-92; phx_vm.cpp:159-177 | Busy-waits of up to 2 s with `IODelay` while holding `gpuLock` (and the client lock): one process can stall every GPU client, WindowServer included |
| K-09 | MEDIUM | PLAUSIBLE | vermilion-accel/accel/nvrm-accel.cpp:2113-2121; vermilion-boot/phx_client.cpp:283-304 | The "only WindowServer" check for surface GPU marks is by process name. Any process named `WindowServer` can make each WindowServer swap wait 100 ms. Each call also leaks a matching dictionary |
| K-10 | MEDIUM | PLAUSIBLE | vermilion-boot/phx_client.cpp:881-899 | The `phxdebug=1` IB dump (and INSTALL.md requires phxdebug=1) reads up to 380 bytes past a BO's kernel buffer when an IB spans two maps. Any process can trigger it: a kernel out-of-bounds read into the log, or a panic |
| K-11 | MEDIUM | PLAUSIBLE | vermilion-boot/phx_vm.cpp:76, 202, 526-529; phx_client.cpp:565-585 | An unacknowledged TLB invalidation is ignored: a VMID is lent on stale translations, and BO pages are freed after an unacked unmap |
| K-12 | MEDIUM | PLAUSIBLE | vermilion-boot/phx_client.cpp:548-553, 602-606 | A deferred BO free leaves the BO's PTEs live and waits only for the client's last submission at free time. Later submissions can still use the BO, and the pages go after a PTE clear without waiting for them |
| K-13 | LOW (VCN off) | CONFIRMED (trace) | vermilion-boot/phx_queue.cpp:33-46 | VCN work older than 200 ms counts as retired, so its BOs can be freed under a slow VCN job |
| K-14 | LOW | CONFIRMED (trace) | vermilion-boot/phx_psp_smu.cpp:27-30 | `pspRing` carve offset wraps: 16 KiB of zeros written 4 KiB below the BAR0 mapping (root + phxdebug) |
| K-15 | LOW | CONFIRMED (trace) | vermilion-boot/phx_ih_irq.cpp:90-97 vs 67-88 | `debug.phxih_stat` (readable by any user) reads the IH ring after dropping its lock, racing `debug.phxih=0`: NULL or use-after-free read |
| K-16 | LOW | CONFIRMED (trace) | vermilion-boot/phx_core.cpp:103-142; phx_scan.cpp:148 | `stop()` leaves 11 sysctls registered and `gPhx` set when no client ever connected, and never cancels the scanout watchdog thread call |
| K-17 | LOW | CONFIRMED (trace) | vermilion-boot/phx_scan.cpp:147-148 | `scanLock` and `scanWatch` are allocated lazily with no synchronization |
| K-18 | LOW | PLAUSIBLE | vermilion-boot/PhxDdc.h:407-417 | The EDID source assumes the reference board's wiring (HDMI = DDC1, DP AUX = HPD index). On another board macOS gets the upstream 1080p fallback EDID for your monitor |
| K-19 | LOW | CONFIRMED (trace) | vermilion-boot/phx_ih_irq.cpp:98, 218; phx_vm.cpp:467-482 | World-readable sysctls disclose physical addresses of kernel DMA buffers |

All of K-01 to K-04 and K-06 to K-10 are on your path: one monitor, the accelerated desktop, and every Metal app talking
to the N48N client directly or through the NMXAccel proxy. K-05 needs GPU present
(`/Library/GPUBundles/nvmtl/ws-gpu-present`, i.e. `debug.phxscan=1`), which your flags leave off.

The patch fixes K-01 to K-06, K-07 (the `vmidAlloc` part only), K-09, K-10 and K-14. For K-08, K-11, K-12, K-13 and
K-15 to K-19 the report describes the fix and the patch does not change the code. (K-12 was fixed later, in its own
commit: see its section.)

---

## Method notes (what makes these confirmed)

- **XNU behaviour** is cited from `apple-oss-distributions/xnu` `xnu-12377.1.9` (the macOS 26 line), checked out at
  `/home/claude/refs/xnu`:
  - `bsd/kern/kern_newsysctl.c:1863-1885`: a sysctl write needs root unless the OID has `CTLFLAG_ANYBODY`. No OID
    here does, so every `debug.phx*` write is root only, but **every read handler runs for any user**.
  - `iokit/Kernel/IOUserClient.cpp:4480-4517`: a user client whose kext depends on IOSurface and sets no locking
    property gets **no** default IPC locking. VermilionAccel depends on `com.apple.iokit.IOSurface`, so the proxy's
    methods run concurrently with its `clientClose`. VermilionBoot has no such dependency, so its own client's methods
    take the read lock and `IOServiceClose` takes the write lock (`:4625-4628`, `:6587`).
  - `:1852-1893` (`iokit_task_terminate_phase2`): when the owning task dies, XNU calls `clientDied()` → `clientClose()`
    even if other tasks hold send rights ("destroying out of band connect"), **without** the IPC lock.
    `is_io_connect_method` (`:5133-5217`) never checks whether the client was closed.
  - `iokit/Kernel/IOMemoryDescriptor.cpp:2111`: an IOMemoryDescriptor stores `_task` without a reference.
    `IOBufferMemoryDescriptor.cpp:201` refuses capacity 0 and `:393` zero-fills, so BO sizes that wrap and stale BO
    contents are **not** issues.
  - `config/Mach.exports:20,50,51` export `current_task`, `task_reference` and `task_deallocate`.
    `config/Unsupported.exports:132` exports `max_mem`. VermilionBoot links both KPIs.
- **Host reproductions** are in `/home/claude/audit/repro/`. `retired_race.cpp` and `retired_fix_fuzz.cpp` are for
  K-04. `sysctl_lengths.cpp` is the worst-case check of every fixed-buffer string sysctl; all fit, so nothing is
  reported there.
- **Regression checks:** `kcheck.sh` passes on the patched clone, with and without `PHX_VKBD`. The host suites
  `recover_test.sh` and `faultdef_test.sh` give the same pass/fail as unmodified HEAD; their remaining failures are
  `xcrun` missing on Linux. One source-text check in `recover_test.sh` was updated for the new `bool vmidFree`
  signature.

---

## K-01 CRITICAL CONFIRMED: NMXAccel's N48N proxy, use-after-free of the inner client

**Where:** `nvrm-accel.cpp:211-229` (`IOAccelNMXNativeProxy`) and `:607-632` (`newNativeProxy`).

**What's wrong:**
- `externalMethod` reads `fInner` and calls into it without a reference (`:216-218`). `clientMemoryForType` does the
  same (`:221`).
- `clientClose()` → `dropInner()` swaps `fInner` to NULL, calls `in->clientClose()` (which `terminate()`s the inner
  client) and drops the proxy's reference (`:223-227`).
- Once termination detaches the inner client from PhxBringup, its last reference is gone and `free()` runs:
  `IOFree(bos)`, `IOFree(maps)`, `IOLockFree(lock)`.
- XNU does not serialize the proxy's close with its calls, because VermilionAccel depends on IOSurface (see method
  notes).

**Failure scenario:** any unprivileged process can do this. It opens NMXAccel with type `'N48N'`; no entitlement is
needed, and WebKit's GPU-process sandbox allows it, which is the stated reason the proxy exists.
1. It does HELLO, BOCREATE, GEMVA and a SUBMIT of a long compute job.
2. Thread T1 calls WAITSEQ (selector 8) with a 2 s timeout. T1 now sleeps inside `doWaitSeq` holding no lock and no
   reference.
3. Thread T2 calls `IOServiceClose` on the proxy. The inner client is closed and released, and terminated a moment
   later.
4. T1 wakes, and `phx_wait.cpp:140` does `IOLockLock(lock)` on freed memory, then touches `this`.

That is a kernel use-after-free: a panic, or corruption of whatever reused the allocation. Any selector racing the close
works the same way, with a smaller window. Through the same close path, the inner client's `clientClose` also races its
selectors (K-02).

**Fix (in the patch):** an `IOLock` guards `fInner`. Each call takes a retained copy and releases it after the call.
`dropInner` detaches under the lock. A call still inside keeps the inner client alive, and that client's
`clientClose` now waits for it (K-02).
```diff
-    IOUserClient *fInner = nullptr;
+    IOUserClient *fInner = nullptr;   // under fInnerLock
+    IOLock *fInnerLock = nullptr;
+    bool initWithTask(task_t owningTask, void *securityID, UInt32 type) APPLE_KEXT_OVERRIDE {
+        if (!IOUserClient::initWithTask(owningTask, securityID, type)) return false;
+        fInnerLock = IOLockAlloc();
+        return fInnerLock != nullptr;
+    }
+    void setInner(IOUserClient *in) { IOLockLock(fInnerLock); fInner = in; IOLockUnlock(fInnerLock); }
+    IOUserClient *copyInner() {
+        IOUserClient *in = nullptr;
+        if (!fInnerLock) return nullptr;
+        IOLockLock(fInnerLock);
+        if ((in = fInner)) in->retain();
+        IOLockUnlock(fInnerLock);
+        return in;
+    }
     IOReturn externalMethod(uint32_t sel, IOExternalMethodArguments *a, IOExternalMethodDispatch *, OSObject *, void *) APPLE_KEXT_OVERRIDE {
-        IOUserClient *in = fInner;
+        IOUserClient *in = copyInner();
         if (!in) return kIOReturnNotAttached;
-        return in->externalMethod(sel == 15 ? 3 : sel == 16 ? 21 : sel, a, nullptr, nullptr, nullptr);
+        const IOReturn r = in->externalMethod(sel == 15 ? 3 : sel == 16 ? 21 : sel, a, nullptr, nullptr, nullptr);
+        in->release();
+        return r;
     }
     (clientMemoryForType likewise; dropInner takes fInner under fInnerLock; free() frees the lock;
      newNativeProxy uses p->setInner(inner))
```

---

## K-02 CRITICAL CONFIRMED: `clientClose` frees BOs under running GPU work; the client keeps serving after close

**Where:** `phx_client.cpp:211-234` (`clientClose`), `:236-252` (`free`) and `:306-358` (`externalMethod`; nothing
refuses after close).

**What's wrong:**
1. `:215` computes `idle = !vmid || waitGpuPastLast("close")` **before** `IOLockLock(lock)` at `:217`.
   - A SUBMIT that holds the lock at that moment queues new work and raises `lastSeq` after `idle` was decided.
   - `freeAll()` at `:219` then releases every BO's pages while that work runs.
   - Only afterwards, at `:224-227`, does `vmidFree(vmid, lastSeq)` see the new `lastSeq`. It waits at most 2 s and, if
     the job is still running, **keeps the page tables** ("NOT IDLE: tables kept", `phx_vm.cpp:219-230`).
   - So the GPU goes on reading and writing the freed pages through valid PTEs.
2. After `clientClose`, `externalMethod` still serves every selector, because `hello` stays true:
   - Another holder of the port can BOCREATE, GEMVA (which allocates a fresh context through `ensureVmid`) and SUBMIT.
   - `free()` then calls `vmidFree`, and when the GPU is not idle that keeps the tables. Yet `free()` still runs
     `freeAll()` (`:241-242`), so the result is the same DMA into freed pages.

**Reachability:**
- Through the proxy (K-01), where the inner client's `clientClose` runs concurrently with its selectors. This needs
  one process and two threads.
- Directly, when the owning task exits while another task holds the connection port. XNU's out-of-band close runs
  without the IPC lock (method notes).
- A plain `IOServiceClose` on the direct client is serialized by XNU's default locking.

T1 can hold the client lock in SUBMIT for up to 2 s by keeping the ring or the 8 VMIDs busy (`phx_queue.cpp:79-92`,
`phx_vm.cpp:159-177`), so the race is easy to win.

**Failure scenario:**
1. T1 submits a compute job that writes BO X for about a second. T2 closes.
2. X is never CPU-mapped, so nothing else holds its descriptor, and its wired kernel pages return to the VM free list
   at once.
3. The GPU keeps writing them: kernel memory corruption from an unprivileged process.

**Fix (in the patch):**
- A `closed` flag, set first under `lock`. `externalMethod`, `doWaitSeq` and `clientMemoryForType` refuse once it is
  set.
- The whole close runs under the client lock. That makes `lastSeq` final. Lock order stays client → scanLock,
  client → gpuLock.
- The tables are cleared **before** the pages are released: `vmidFree` now returns whether it released the context,
  and BOs are freed only if it did. `free()` applies the same rule.
```diff
 IOReturn IOAccelPhxNativeClient::clientClose() {
-    if (owner && owner->scanHeldBy(this))   // the panel back on the console before this client's BOs go
-        owner->scanRelease(this, nullptr);
-    // the GPU must be past this client's work before its pages go back to the system: wait first, free after
-    const bool idle = !vmid || waitGpuPastLast("close");
     if (lock)
         IOLockLock(lock);
-    if (idle)
+    closed = true;
+    if (owner && owner->scanHeldBy(this))   // the panel back on the console before this client's BOs go
+        owner->scanRelease(this, nullptr);
+    bool released = true;
+    if (vmid && owner) {
+        released = owner->vmidFree(vmid, lastSeq);
+        vmid = 0;
+    }
+    if (released)
         freeAll();
     else
         leaked = true;   // BOs stay wired and mapped for the rest of the boot
     if (lock)
         IOLockUnlock(lock);
-    if (vmid && owner) {
-        owner->vmidFree(vmid, lastSeq);
-        vmid = 0;
-    }
 ...
 void IOAccelPhxNativeClient::free() {
+    bool released = true;
     if (vmid && owner) {
-        owner->vmidFree(vmid, lastSeq);
+        released = owner->vmidFree(vmid, lastSeq);
         vmid = 0;
     }
-    if (!leaked)
+    if (!leaked && released)   // a context still running keeps its tables, so its pages stay too
         freeAll();
 ...
 IOReturn IOAccelPhxNativeClient::externalMethod(...) {
+    if (closed) return kIOReturnNotAttached;   // rechecked under `lock` below; WAITSEQ rechecks in doWaitSeq
 ...
-    reap();
+    if (!closed)
+        reap();
     IOReturn r;
-    if (selector != PHXN_SEL_HELLO && !hello) {
+    if (closed) {
+        r = kIOReturnNotAttached;
+    } else if (selector != PHXN_SEL_HELLO && !hello) {
-void PhxBringup::vmidFree(uint32_t handle, uint64_t lastSeq) {      (phx_vm.cpp)
+bool PhxBringup::vmidFree(uint32_t handle, uint64_t lastSeq) {      /* false = tables kept: keep the pages */
```
Also in the patch: `volatile bool closed` in `phx_classes.cpp`; `doWaitSeq` returns `kIOReturnNotAttached` if closed,
and skips reap, flush and the fence write when close happened during its wait; `clientMemoryForType` refuses when
closed.

---

## K-03 CRITICAL CONFIRMED: the owning task is not referenced, and BOIMPORTHOST uses it

**Where:** `phx_client.cpp:183` (`task = owningTask;`, no `task_reference`) and `:674`
(`IOMemoryDescriptor::withAddressRange(va, size, kIODirectionInOut, task)`).

**What's wrong:** the client keeps a raw `task_t`. The connection can outlive its owner:
- XNU registers only the opener as owner (`IOUserClient.cpp:4589`).
- When the opener exits, XNU closes the client (`:1852-1893`), but other tasks holding the port can still call
  `externalMethod`, since `is_io_connect_method` has no closed check.
- BOIMPORTHOST then hands the freed `task_t` to `withAddressRange`, and `prepare()` walks that task's map.
- Separately, while the owner is alive, any task holding the port imports the **owner's** memory, not its own.

**Failure scenario:**
1. Process A opens the client, does HELLO, sends the connect port to its child B over Mach IPC, and exits. A's task
   structure is freed.
2. B calls BOIMPORTHOST(va, size).
3. The descriptor is built on the freed task: a use-after-free. If the task slot has been reused by a new process, B
   wires that process's pages at `va` and maps them to the GPU (GEMVA) and to itself (`clientMemoryForType`). That is
   cross-process memory access.

**Fix (in the patch):**
```diff
     task = owningTask;
+    if (task)
+        task_reference(task);
 ...                                   (free())
+    if (task) {
+        task_deallocate(task);
+        task = nullptr;
+    }
 ...                                   (doBoImportHost)
+    if (current_task() != task)
+        return kIOReturnNotPermitted;
```
K-02's `closed` flag also stops every selector, BOIMPORTHOST included, once XNU closes the connection.

---

## K-04 HIGH CONFIRMED: `gpuRetiredMask` over-reports retirement when a writer laps it

**Where:** `phx_queue.cpp:24-55`. The writer side is `gpuSubmit` at `:79-125`.

**What's wrong:** the reader runs without `gpuLock`.
- It reads `tail`, then `head` (`:31-32`), and walks `fseq[i & 63]`.
- While it is preempted, `gpuSubmit` (under `gpuLock`) retires entries and reuses their slots (64 of them) for new
  submissions.
- The reader then meets a reused slot whose sequence is newer than `done`, breaks, and returns `min(gSeq_at_start,
  seq - 1)`. That is usually **everything emitted** (and beyond what is actually retired), while older entries are
  still running.
- Reading `tail` before `head` can also start the loop with `head > tail` (about 2^32 iterations).

**Evidence:** `repro/retired_race.cpp` runs the kext's loop verbatim:
- With 62 submissions outstanding, fence at 12, and 14 more submitted while the reader is preempted, it returns
  `retired=62` against a true value of `15`.
- `repro/retired_fix_fuzz.cpp` fuzzes randomized interleavings with preemption bursts. The original loop over-reports
  in 1386 of 2,000,000 reads, by up to 42 submissions. The fixed loop does so in 0 of 2,000,000.

**Impact:** every user of the retired value acts too early:
- `reap()` and `doBoFree` free BO pages under running work, so the GPU does DMA into freed memory.
- `waitGpuPastLast` and `vmidFree` zero page tables under running work.
- `vmBind` (`phx_vm.cpp:167`) re-points a VMID whose last job is still running at another process's tables. The
  running job of process X then translates through process Y's page tables: cross-process memory access.

Any GPU-using process can drive the writer side by submitting at a high rate.

**Fix (in the patch):**
- Take the emitted sequence first, then `head`, then `tail` (with compiler barriers; x86 keeps loads in order).
- Walk at most `tail - head` slots, capped at 64, reading each slot once.
- **Skip any slot whose sequence is newer than the emitted value taken at the start.** Such a slot was reused after
  the scan began, which means `head` had passed and its original entry had retired. The fuzz test above is the check
  of this.
```diff
 uint64_t PhxBringup::gpuRetiredMask(uint32_t qmask) const {
-    uint64_t r = gSeq;
+    const uint64_t emitted = gSeq;
+    __asm__ __volatile__("" ::: "memory");
+    uint64_t r = emitted;
 ...
         const uint64_t done = queueFence(q);
+        const uint32_t head = q.head;
+        __asm__ __volatile__("" ::: "memory");
         const uint32_t tail = q.tail;
-        for (uint32_t i = q.head; i != tail; i++) {
-            if (q.fseq[i & 63] > done && q.vcn) {
+        __asm__ __volatile__("" ::: "memory");
+        const uint32_t pending = tail - head;
+        for (uint32_t k = 0; k < pending && k < 64; k++) {
+            const uint32_t i = head + k;
+            const uint64_t s = q.fseq[i & 63];
+            if (s > emitted)
+                continue;   // slot reused after this scan began
+            if (s > done && q.vcn) {
 ...
-            if (q.fseq[i & 63] > done) {
-                if (q.fseq[i & 63] - 1 < r)
-                    r = q.fseq[i & 63] - 1;
+            if (s > done) {
+                if (s - 1 < r)
+                    r = s - 1;
```
The same lap affects `recoverOwned` and `phxrec::stalledHeads` (`phx_recover.cpp:49-63`). That only matters with
`debug.phxrecover=1`, which is off by default; the same skip rule would fix it.

---

## K-05 HIGH CONFIRMED (off in your config): the scanout slot maps VRAM outside the slot, page tables included

**Where:**
- `phx_scan_client.cpp:41`: SCAN_REGISTER checks only that the BO is big enough, never that it fits the 8 MiB slot.
- `:52`: every existing map of the BO is rebound with `vmMapVram(vmid, va, vramOff + off, size)`.
- `phx_scan.cpp:8-25`: `vmMapVram` has no bounds at all.
- `phx_client.cpp:715-718`: the GEMVA checks `va + map_size` and `offset_in_bo + map_size` wrap around.
- `phx_client.cpp:740`: later maps of a scan BO go to `vmMapVram(b->scanVram + offset_in_bo, map_size)`.

**Failure scenario:** a scan client (root, or uid 88 `_windowserver`), with `debug.phxscan=1`:
1. It does SCAN_ACQUIRE, a 256 MiB visible BOCREATE (the visible budget allows it), a GEMVA of the whole BO, then
   SCAN_REGISTER.
2. The BO's map now points read/write at VRAM `[24 MiB, 280 MiB)`. That covers the PSP ring (48 MiB), the TMR (96),
   fw_buf (128), the SMU tables (144), mesboot's GART table and rings (160) and the **user page-table pool
   (164-240 MiB)**.
3. One shader store into a PTE with the SYSTEM bit set gives read/write of any physical page.

The wrapping GEMVA checks also reach VRAM *below* the slot with a small BO, for example the console surface A at
VRAM 0, which is what is on screen. For example: `offset_in_bo = 2^64 - 0x1800000`, with `map_size` large enough that
the sum wraps to at most `b->size`.

**Impact:** a WindowServer compromise turns into kernel compromise.

**Your config:** GPU present is off, so `debug.phxscan` stays 0 and every scan selector refuses. Turning on
`ws-gpu-present` would make this reachable.

**Fix (in the patch):**
```diff
-        if (!b || b->host || b->scanSlot || reg.offset + static_cast<uint64_t>(reg.pitch_bytes) * reg.height > b->size)
+        if (!b || b->host || b->scanSlot || b->size > PHXN_SCAN_SLOT_BYTES ||
+            reg.offset + static_cast<uint64_t>(reg.pitch_bytes) * reg.height > b->size)
 ...                                   (vmMapVram)
+    {
+        const uint64_t lo = PHXN_SCAN_SLOT_VRAM(0), span = PHXN_SCAN_SLOT_BYTES * PHXN_SCAN_MAX_SLOTS;
+        if (!size || vramOff < lo || vramOff - lo >= span || size > span - (vramOff - lo) ||
+            (vramOff - lo) / PHXN_SCAN_SLOT_BYTES != (vramOff - lo + size - 1) / PHXN_SCAN_SLOT_BYTES)
+            return kIOReturnBadArgument;
+    }
 ...                                   (doGemVa)
-    if (va < 0x10000 || va + v->map_size > (1ull << 48))
+    if (va < 0x10000 || v->map_size > (1ull << 48) - va)
         return kIOReturnBadArgument;
-    if (v->offset_in_bo + v->map_size > b->size)
+    if (v->offset_in_bo > b->size || v->map_size > b->size - v->offset_in_bo)
         return kIOReturnBadArgument;
```
For ordinary BOs the wrapping checks were harmless: `vmMap` stops at the descriptor's end because
`getPhysicalSegment` returns 0 there, and then undoes what it wrote. The only effect was that a wrapped map could clear
the client's own overlapping PTEs.

---

## K-06 HIGH CONFIRMED: unbounded wired memory, so any process can hang the machine

**Where:** the per-connection budgets at `phx_client.cpp:458-486` (BOCREATE) and `:667` (BOIMPORTHOST). The leak on a
busy close is at `:220-221`.

**What's wrong:**
- Each connection may hold 256 MiB visible + 6 GiB hi + 2 GiB GTT of wired kernel memory (`IOBufferMemoryDescriptor`)
  plus 4 GiB of wired user pages (host imports, `prepare()`d).
- Nothing limits connections per process or the total across clients.
- A connection closed while its GPU work runs keeps all its BOs wired for the rest of the boot (`leaked = true`).

**Failure scenario:** any process opens three or four connections (on a 32 GB machine) and fills each budget. Wired
memory exhausts physical RAM, and the system hangs or panics. A buggy app can get there too, and so can repeated
crashes during GPU work, through the leaked BOs.

**Fix (in the patch):** a global cap of half of physical memory (`max_mem / 2`) on all clients' BOs and host imports
together, using the existing `gBoBytes[]` counters. With it, an allocation fails instead of the machine hanging.
```diff
+static bool phxWiredRoom(uint64_t size) {
+    const uint64_t cap = max_mem / 2;
+    const SInt64 used = gBoBytes[0] + gBoBytes[1] + gBoBytes[2] + gBoBytes[3];
+    return size <= cap && (used < 0 || static_cast<uint64_t>(used) <= cap - size);
+}
 ...                                   (doBoCreate, after the handle search)
+    if (!phxWiredRoom(size))   // all clients' wired BOs: half of RAM at most
+        return boRefused(4, size, d, f, kIOReturnNoMemory);
 ...                                   (doBoImportHost)
-    if (size > kHostMaxBo || hostUsed + size > kHostCap)
+    if (size > kHostMaxBo || hostUsed + size > kHostCap || !phxWiredRoom(size))
```
Not in the patch, and worth adding: a per-process cap, so one app cannot take the whole global share. That needs
per-pid accounting.

---

## K-07 MEDIUM CONFIRMED: GPU contexts and the page-table pool can be exhausted for the rest of the boot

**Where:** `phx_vm.cpp:113-147`, `:227-230` and `:49-66`.

**What's wrong:**
- There are 96 contexts, and every connection takes one on its first map. A context closed with work still pending is
  retired **forever** (it stays busy and its tables stay).
- Page-table chunks are taken from the 76 MiB VRAM pool and never return to it (`ptPoolNext` only grows). Each context
  may hold up to 256 chunks.
- With `debug.phxpt_reclaim=0`, the default, empty leaves are never reclaimed.

**Failure scenario:**
- An unprivileged process opens 96 connections and maps one page in each, or about five connections that each map a
  4 KiB BO at 4096 VAs 2 MiB apart (a new leaf table each). Every later GPU process gets no context, and that includes a
  restarted WindowServer.
- `vmidAlloc` also `break`s at the first free context that has no tables (`:133`). Once the pool is exhausted, free
  contexts that already own tables are never handed out.

This is also a functional limit, not only an attack: Chrome/Electron-style apps use several GPU processes. A busy
desktop can approach 96 contexts, and every busy close (a GPU job still running when an app quits or crashes) retires
one more for good.

**Fix:**
- In the patch: `break` → `continue` at `:133`.
- Not in the patch, and recommended: cap connections per process, give chunks of freed contexts back to the pool, and
  keep `debug.phxpt_reclaim=1` on.

---

## K-08 MEDIUM CONFIRMED: two-second busy-waits under `gpuLock`

**Where:**
- `gpuSubmit` spins up to 40000 × `IODelay(50)` for ring space with `gpuLock` held (`phx_queue.cpp:79-92`).
- `vmBind` spins the same way for a free VMID (`phx_vm.cpp:159-177`).
- `faultDefCtl` (`phx_vm.cpp:375-378`) does the same, but it is root only.
- The submitter also holds its client lock.

**Failure scenario:** a process fills the 64-entry queue history behind one long job, or keeps all eight VMIDs busy
from eight contexts. The next submitter burns a core for 2 s holding `gpuLock`, and every other GPU client sleeps on
that lock, WindowServer's frames included. The process can repeat this.

All processes share the one gfx queue, so a long job already delays WindowServer. The lock hold makes it worse: it also
blocks maps, unmaps, frees and binds.

**Fix (not in the patch):** wait for ring space and for a VMID **without** `gpuLock`. Drop the lock, `IOSleep`, retry.
Give up sooner for a client that is not WindowServer.

---

## K-09 MEDIUM PLAUSIBLE: the "only WindowServer" gate on surface GPU marks is by process name

**Where:** `nvrm-accel.cpp:2113-2121`, reached from any N48N client through selector 30 (`phx_client.cpp:283-304`).

**What's wrong:** `proc_selfname` returns the executable's file name, so any user can run a binary named
`WindowServer`.
- Such a process marks surface IDs as pending (`nvSurfMark`, at most 32 slots). IOSurface IDs are small integers and
  easy to guess.
- WindowServer's swap path then waits up to 100 ms per frame (`nvSurfWaitReady`, `:1754-1777`, `kSurfGpuWaitMs`). Kept
  up, that is a display stall.
- Each SURFGPUMARK made before NMXAccel exists also leaks the dictionary from `serviceMatching("NMXAccel")`
  (`phx_client.cpp:291`). That is unbounded per call with `-phxfboff`, or before the claim.

It is PLAUSIBLE because the name spoof is standard macOS behaviour but was not run on the box.

**Fix (in the patch):** also require `kauth_getuid() == 88` (`_windowserver`), as `scanAllowed()` already does, and
release the matching dictionary.

---

## K-10 MEDIUM PLAUSIBLE: the phxdebug IB dump reads past a BO's kernel buffer

**Where:** `phx_client.cpp:881-899`.

**What's wrong:**
- With `phxdebug=1` (INSTALL.md requires it), each client's first submission is dumped. The dump uses the map that
  contains the IB start and reads `min(ib_dw, 96)` dwords from `bo->kva`.
- `ibCovered` accepts an IB that runs on into an *adjacent* map of another BO. So the read continues past this BO's
  kernel buffer, up to 95 dwords.
- That leaks adjacent kernel memory into the kernel log, or panics if the next page is not mapped.

**Failure scenario:** any process maps a 4 KiB executable BO at X and another at X+4096, then submits an IB at
X+4092 of 8 bytes or more as its first submission on a new connection.

It is PLAUSIBLE because whether the next page is mapped depends on the allocator.

**Fix (in the patch):** limit the dump to what lies inside this map:
`cnt = min(cnt, (maps[m].va + maps[m].size - va[i]) / 4)`.

---

## K-11 MEDIUM PLAUSIBLE: unacknowledged TLB invalidations are ignored

**Where:** `phx_vm.cpp:202`, `:526-529` and `:76`; `phx_client.cpp:565-585`.

**What's wrong:**
- `vmBind` re-points a VMID at another context's root and calls `vmFlushTlb`, but ignores the result. A submission can
  then run on the previous owner's cached translations, which may point at pages that are already freed.
- `vmUnmap` uses the ack only to cancel reclaim. `finishFree` releases the pages either way, so stale TLB entries can
  keep reaching freed pages.
- After 16 timeouts the wait shrinks to 1 ms (`:76`). The code counts these timeouts (`gVmInvTimeouts`), so they
  happen in practice.

**Fix (not in the patch):**
- Keep a per-VMID "flush pending" flag. Retry the flush before any submission on that VMID, and refuse the submission
  while it is unacknowledged.
- In `finishFree`, keep the BO as leaked when the invalidation was not acknowledged, instead of releasing it.

---

## K-12 MEDIUM PLAUSIBLE: a deferred free leaves live PTEs and releases the pages early

**Where:** `phx_client.cpp:548-553` (deferral) and `:602-606` (`reap`).

**What's wrong:**
- BOFREE records `freeSeq = lastSeq` and leaves the BO's PTEs valid.
- The client's **later** submissions can still read and write the BO through its VA.
- `reap()` frees the BO as soon as `freeSeq` retires: it clears the PTEs, invalidates the TLB, and releases the pages
  at once. It does not wait for the submissions made after the free, which were running while the PTEs were cleared.
- Memory requests translated before the invalidation can still land on the released pages.
- Linux releases BO memory only after every fence on the VM has signaled.

**Fix (not in the patch):**
1. Make it two-phase. When `retired >= freeSeq`, clear the PTEs and record `relSeq = lastSeq` (current).
2. Release the pages only once `retired >= relSeq`. Until then, keep `findBo` refusing the handle.

> **Fixed later, as described (HANDOFF.md 5.8).** `clearFreed` clears the maps once `freeSeq` retires. It releases
> the pages then only if the GPU is already past the client's last submission; otherwise it records `relSeq`, and
> `reap` releases them once that retires. `settleOverlaps` takes the same path. Reproduced and checked with
> `repro/deferred_free_sim.sh`, which extracts the client code and runs it against a GPU model. The code before the
> fix fails on every seed ("BO N released while submission M can reach it"); the fix passes 20 seeds x 300,000
> steps. `repro/deferred_free_mut.sh` catches all 21 of its mutations.

---

## K-13 LOW (VCN off for you) CONFIRMED: a hung-VCN heuristic frees BOs under slow VCN work

**Where:** `phx_queue.cpp:33-46`.

Once a VCN entry is older than 200 ms, `gVcnStuck` is set and every pending VCN entry counts as retired, until VCN is
turned off. A legitimately slow decode then has its BOs reaped under it. This only matters with `phxboot-vcn`.

**Fix (not in the patch):** stop accepting VCN submissions when stuck, but keep their BOs; never let the gfx
retirement depend on VCN.

---

## K-14 LOW CONFIRMED: `pspRing` carve offset wraps

**Where:** `phx_psp_smu.cpp:27-30`.

`carveOffset + 0x9000 > PHX_VRAM_TMR_OFF` wraps for `carveOffset >= 2^64 - 0x9000`. For example
`0xFFFFFFFFFFFFF000` passes every check. The function then zeroes 16 KiB at `fbAper VA + carveOffset`, which is 4 KiB
*below* the BAR0 mapping: kernel memory. It needs root and phxdebug.

**Fix (in the patch):** add `carveOffset > PHX_VRAM_TMR_OFF` to the check.

---

## K-15 LOW CONFIRMED: the `debug.phxih_stat` read races `debug.phxih=0`

**Where:** `phx_ih_irq.cpp:90-97` and `:67-88`.

`ihStat` checks `gIhOn`/`gIhRing` without the lock, drains under `gIhSpin`, and then reads `gIhRing + kIhRingBytes`
**after** unlocking. Meanwhile `ihDisable` sets `gIhRing = nullptr` and frees `gIhBuf` without that lock, so the read
can be a NULL+256 KiB or use-after-free read. Reads are open to any user; a root write must coincide.

**Fix (not in the patch):** hold `gIhSpin` across the whole of `ihStat`'s ring access. In `ihDisable`, clear
`gIhRing` under `gIhSpin` before freeing the buffer.

---

## K-16 LOW CONFIRMED: `stop()` cleanup is incomplete

**Where:** `phx_core.cpp:103-142`.

- Registered in `newUserClient` but never unregistered: `phxbos_flush_host`, `phxmtype`, `phxshot`, `phxedid`,
  `phxedid_src`, `phxedid_auto`, `phxedid_auto_src`, `phxedid_other_src`, `phxedid_other_info`, `phxscan`, and
  `phxkey` with `PHX_VKBD`.
- `gPhx` is cleared only inside `if (gSysctlUp)`.
- The scanout watchdog thread call (`scanWatch`) is never cancelled or freed. The VRAM pool in `phxfb.cpp`
  (`poolFree`, `:1826`) is freed while accelerator resources may still point into it.

This kext lives in the boot kernel collection and is not unloaded, so all of this matters only if the IOPCIDevice
terminates.

**Fix (not in the patch):** unregister the missing OIDs, clear `gPhx` unconditionally, and add
`thread_call_cancel` / `thread_call_free(scanWatch)`.

---

## K-17 LOW CONFIRMED: scanout locks are created lazily without synchronization

**Where:** `phx_scan.cpp:147-148`.

`if (!scanLock) scanLock = IOLockAlloc();` runs under each caller's *own* client lock. Two first callers on different
clients can create two locks and then guard `scan` with different ones.

**Fix (not in the patch):** allocate both in `start()`.

---

## K-18 LOW PLAUSIBLE: the EDID source follows the reference board's wiring

**Where:** `PhxDdc.h:407-417`.

`scanoutSource` maps HDMI to DDC1 (`0x10`) and DP to AUX engine = HPD index. On a board wired differently (many AIB
XTX boards), the live EDID read fails. `phxfb.cpp loadEdid` then serves upstream's fallback EDID: the Acer, or for a DP
source the AOC, both 1080p.

For your sub-1080p monitor, macOS would then get the wrong name, physical size and preferred mode. The framebuffer
still offers only the GOP mode, so the desktop comes up.

**How to check:** `ioreg -l | grep phx-edid-live` should read `Yes`.

**Fix (not in the patch):** take the DDC/AUX line from the VBIOS connector table instead of fixed rules.

---

## K-19 LOW CONFIRMED: world-readable physical addresses

**Where:** `debug.phxih_stat` (`phx_ih_irq.cpp:98`: the IH ring PA), `debug.phxirq_stat` (`:218`: `IH_RB_CNTL` etc.)
and `debug.phxfaultdef_stat` (`phx_vm.cpp:467-482`: the fault-page PA and `DEFAULT_ADDR`).

Any user can read the physical addresses of kernel DMA buffers. That is not the KASLR slide, but it helps DMA and
Rowhammer-style attacks.

**Fix (not in the patch):** `proc_suser` on these reads, or print the addresses only for root, as
`debug.phxpipe2_stat` already does for its register section.

---

## The fork's own kernel changes (`9f138ed..HEAD -- src/`)

- **`proc_suser` checks are correct.** The five sysctls are `debug.phxshot`, `debug.nvaccel_h1trace`,
  `debug.nvaccel_h1dump` and `debug.phxfb1_sum`, plus `debug.phxfb1_shot`, which was already root only.
  - `proc_suser` returns 0 for root. Each check comes before any output, size queries included.
  - None of these OIDs is writable by non-root anyway (no `CTLFLAG_ANYBODY`).
- **The `PHX_VKBD` opt-in is complete.** The header include, the `extern`, the `#include "phx_vkbd.cpp"` and the
  registration are all under `#ifdef`, and `build.sh` adds `-DPHX_VKBD` only when `PHX_VKBD=1`. Both variants compile.
  `debug.phxkey` was never unregistered at `stop()`, upstream either (K-16).
- **No other screen-content leak to non-root was found.**
  - Every other frame or VRAM reader is root or uid 88 only: `debug.phxdmub_*`, `phxpipe2_plan`, `phxscdc` and
    `phxedid` are root; DBG_VRAM_READ needs root + phxdebug; the scan selectors need root or `_windowserver` plus
    `debug.phxscan=1`.
  - BOs are zero-filled by XNU.
  - `debug.phxsurfmap` (any user) shows only IOSurface IDs and heads.
  - The real cross-process exposures are through the GPU and kernel memory safety: K-01 to K-04, K-11 and K-12.
- **KASLR:** no kernel pointer reaches an unprivileged user through these sysctls or selectors. The accelerator's
  `ALOG` prints pointers to the kernel log, which only admins can read.

## RX 7900 XTX / sub-1080p monitor review (kernel side)

Nothing on your path is tied to the XT, to 20 GiB, to 84 CUs or to revision `0xCC`:
- **VRAM size:** read from `FB_LOCATION_BASE/TOP`, so 24 GiB is handled. `VRAM,totalMB` follows it, and the
  MM_INDEX window is bounded by the real size.
- **GB_ADDR_CONFIG:** the hard-coded `0x545` matches both canned RADV entries, `navi31_xt` and patch 0018's
  `navi31_xtx`.
- **Model name:** the revision switch names `0xC8` as XTX.
- **VRAM layout fits a 256 MiB BAR0:**

  | region | VRAM range |
  |---|---|
  | head-0 B buffer | 16-24 MiB for ≤ 8 MiB frames |
  | scan slots | 24-48 MiB |
  | PSP ring | 48 MiB |
  | TMR | 96 MiB |
  | fw_buf | 128-144 MiB |
  | SMU tables | 144 MiB |
  | page-table pool | 164-240 MiB |

  The new XTX.md note says "VRAM up to ~164 MiB". The pool actually runs to 240 MiB through BAR0. The ≥ 256 MiB
  requirement it states is right; `ptTablePhys` refuses gracefully below that.
- **Sub-1080p mode:** head 0 serves exactly the GOP mode (`getConsoleInfo`). `copyKind` requires the source and the
  scanout to be the same size. `measureRefresh` snaps 75 Hz correctly. The A/B flip buffer and the 8 MiB scanout
  slots both fit frames below 1920x1080.
- **The one monitor-specific risk** is the EDID source (K-18).

## Unverified note (not in the table)

`phxagdc.cpp:92-109` answers AGDC command 0x980 with raw kernel `IOService *` pointers (`pciDevice`, `framebuffer[]`),
as NullMoth's reverse-engineered `AGDCGPUCapability_t` lays them out. If Apple's AGDC base class copies that reply
verbatim to the user client, it is a KASLR disclosure to whoever may open AppleGraphicsDeviceControl. Whether the base
class turns them into registry IDs, and who may open that user client, cannot be checked without the macOS binary.

## Checked and found OK (not reported)

- **Sysctl writes:** all root only (`kern_newsysctl.c`).
- **String sysctls:** every fixed-buffer handler clamps its length, or fits by worst-case computation
  (`repro/sysctl_lengths.cpp`).
- **BOCREATE size rounding:** a size that wraps to 0 is refused by IOBMD. Contents are zero-filled.
- **GEMVA on system BOs:** bounded by the descriptor's length, and undone on failure.
- **PhxVmTables walk:** levels masked to 9 bits, `table()` stays inside the context's own chunks, the shadow is
  bounded by `kNil`.
- **Display copy:** `copyKind` gives exact geometry, source reads stay within `H*P`, destination writes stay within
  `q.height * q.pitch`.
- **Accelerator VRAM:** it is a system-memory pool with a 1 GiB cap; nothing there aliases GPU VRAM.
- **Rotation:** the timing table is bounded.
- **AGDC reply sizes:** checked exactly.
- **Lock order:** client → (scanLock | gRecLock-try →) gpuLock holds everywhere, after the patch too.
