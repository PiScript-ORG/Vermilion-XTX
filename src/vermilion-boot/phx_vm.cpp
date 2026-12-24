// SPDX-License-Identifier: MIT
// phx_vm.cpp: GPU VM (E8): contexts, VMIDs, TLB flush (GC + MMHUB), map/unmap through PhxVmTables.h, debug.phxpt_stat,
// plus adoptQueue (the compute/gfx ring adoption), claimAccel and the GFX hub fault default page (debug.phxfaultdef).
// Part of the PhxBringup.cpp translation unit (included there, in order); not compiled on its own.

// ---- E8: GPU execution ------------------------------------------------------------------------------------
// Everything here reproduces what tools/phxctl/mesboot.c proved on the 780M: VMID 8 with a 4-level table in
// system memory (PDE = next|VALID|SYSTEM|SNOOPED, no BFS/TF since gmc_v11 has translate_further off), system-page
// PTEs with MTYPE 4, invalidation on engine 17, and an ACQUIRE/RELEASE_MEM GL2 writeback after each IB.
static constexpr uint32_t kFirstUserVmid = 8, kNumUserVmids = 8;   // VMIDs 8..15, lent to client contexts (vmBind)
static constexpr uint64_t kPteSysFlags = 0x77ull;   // VALID SYSTEM SNOOPED EXEC READ WRITE; MTYPE from debug.phxmtype
static constexpr uint64_t kPtAddrMask = 0x0000FFFFFFFFF000ull;
// GC registers (absolute dword index, GC base 0x1260): context n = context 0 + n (CNTL) / + 2n (address pairs),
// invalidation engine 17
static constexpr uint32_t kRegCtx0Cntl = 0x28E8, kRegCtx0BaseLo = 0x2953, kRegCtx0StartLo = 0x2973, kRegCtx0EndLo = 0x2993;
static constexpr uint32_t kRegInvEng17Req = 0x291C, kRegInvEng17Ack = 0x292E;

static inline void flushLine(const volatile void *p) {
    __asm__ __volatile__("clflush (%0)" ::"r"(p) : "memory");
}

// b77: what PhxVmTables.h needs from the kext (see its header comment); built per call, under gpuLock
struct PhxVmEnv {
    PhxBringup *p;
    phxvm::Shadow *sh;
    uint64_t poolPhys;
    uint8_t *poolCpu;
    uint64_t tablePhys(phxvm::Ctx &c, uint32_t i) { return p->ptTablePhys(c, i); }
    void flush(const volatile void *a) const { flushLine(a); }
    void event(phxvm::Ev ev) const {
        OSIncrementAtomic(&gPtEv[ev]);
        if (ev == phxvm::EvCap) OSIncrementAtomic(&gVmCtxCap);          // debug.phxvm "ctx cap", as before b77
        else if (ev == phxvm::EvPoolFull) OSIncrementAtomic(&gVmPoolFull);
    }
    int mode() const { return gPtReclaim; }
    uint32_t keep() const { return gPtKeep < 0 ? 0u : static_cast<uint32_t>(gPtKeep); }
    uint64_t emitted() const { return p->gSeq; }
    uint64_t retired() const { return p->gpuRetiredMask(qm); }
    uint32_t qm{~0u};   // K-13: the queues retired() waits for (vmEnv(handle): the context's own)
};

PhxVmEnv PhxBringup::vmEnv(uint32_t handle) {
    PhxVmEnv e{this, ptShadowMem ? &ptShadow : nullptr, fbPhys + PHX_VRAM_PT_OFF, nullptr};
    if (handle && handle <= kMaxCtx)
        e.qm = ctxQmask[handle - 1];
    if (fbAper) e.poolCpu = reinterpret_cast<uint8_t *>(fbAper->getVirtualAddress() + PHX_VRAM_PT_OFF);
    if (!e.poolCpu) e.sh = nullptr;
    return e;
}

// The physical address of table i, allocating (zeroed, flushed) the chunk it lives in; 0 when that fails.
// K-07: the page-table chunks the busy contexts of process pid hold (chunks are taken in order, chunk[] is dense).
uint32_t PhxBringup::ptPidChunks(int pid) const {
    uint32_t n = 0;
    for (uint32_t i = 0; i < kMaxCtx; i++) {
        if (!vm[i].busy || ctxPid[i] != pid)
            continue;
        for (uint32_t k = 0; k < kPtChunks && vm[i].chunk[k]; k++)
            n++;
    }
    return n;
}

uint64_t PhxBringup::ptTablePhys(VmCtx &c, uint32_t i) {
    const uint32_t k = i / kPtChunkPages;
    if (k >= kPtChunks)
        return 0;
    if (!c.chunk[k]) {
        // K-07: a busy context's further chunks count against its process; chunk 0 (the root) is bounded by kCtxPerPid
        const size_t ci = static_cast<size_t>(&c - vm);
        if (k && ci < kMaxCtx && c.busy && ptPidChunks(ctxPid[ci]) >= kPtChunksPerPid) {
            OSIncrementAtomic(&gPtPidRefused);
            return 0;   // as a full pool: the map fails (EvPoolFull), nothing is written
        }
        // navi31: chunks come from the VRAM pool, written through BAR0 (the HDP is flushed before TLB invalidation)
        const uint64_t off = PHX_VRAM_PT_OFF + static_cast<uint64_t>(ptPoolNext) * kPtChunkBytes;
        if (!fbAper || off + kPtChunkBytes > PHX_VRAM_PT_OFF + PHX_VRAM_PT_SIZE || off + kPtChunkBytes > fbAperLen)
            return 0;
        ptPoolNext++;
        uint8_t *p = reinterpret_cast<uint8_t *>(fbAper->getVirtualAddress() + off);
        for (uint32_t o = 0; o < kPtChunkBytes; o += 8)
            *reinterpret_cast<volatile uint64_t *>(p + o) = 0;
        c.chunk[k] = p;
        c.chunkPhys[k] = fbPhys + off;   // VRAM physical address (MMMC_VM_FB_OFFSET is 0 on this dGPU)
    }
    return c.chunkPhys[k] + static_cast<uint64_t>(i % kPtChunkPages) * 4096;
}

bool PhxBringup::vmFlushTlb(uint32_t vmid) const {
    const uint32_t mmTimeouts = gMmvmFlushTimeouts;
    bool acked = true;
    __asm__ __volatile__("mfence" ::: "memory");
    hdpFlush();   // navi31: page-table writes went through BAR0 and sit in the HDP until flushed
    wreg(kRegInvEng17Req, 0x00F80000u | (1u << vmid) | 1u);
    // b48: up to 100 ms (was 1 ms, and a missing ack went unnoticed): a submission must not run on stale translations
    // after 16 timeouts the ack is taken as unreliable and the old 1 ms bound applies again (still counted)
    const uint32_t cap = gVmInvTimeouts > 16 ? 1000u : 100000u;
    uint32_t us = 0;
    while (!(rreg(kRegInvEng17Ack) & (1u << vmid))) {
        if (us >= cap) { OSIncrementAtomic(&gVmInvTimeouts); acked = false; break; }
        IODelay(us < 1000 ? 1 : 10);
        us += us < 1000 ? 1 : 10;
    }
    if (us > gVmInvMaxUs)
        gVmInvMaxUs = us;
    if (gMmvmOn)
        mmhubFlush(vmid);
    return acked && gMmvmFlushTimeouts == mmTimeouts;
}

// K-11: a lent VMID whose invalidation was not acknowledged may still hold translations to pages already unmapped (and,
// once the work submitted before the unmap retired, released: K-12). Nothing may run on it until an invalidation is
// acknowledged: vmBind retries it before every submission and refuses the submission while it fails. The flag belongs
// to the hardware VMID, so a new owner of it retries too. Linux treats a missed ack as a failed flush the same way.
bool PhxBringup::vmFlushUser(uint32_t vmid) {
    const bool ok = vmFlushTlb(vmid);
    if (vmid >= kFirstUserVmid && vmid < kFirstUserVmid + kNumUserVmids)
        hwv[vmid - kFirstUserVmid].flushPending = !ok;
    return ok;
}

// gmc_v11_0_flush_gpu_tlb on MMHUB (engine 17, with its semaphore: a read that returns 1 takes it), as Linux before KIQ
void PhxBringup::mmhubFlush(uint32_t vmid) const {
    uint32_t us = 0;
    while (!(rreg(kMmEng17Sem) & 1)) {
        if (++us > 100000) { gMmvmFlushTimeouts++; return; }
        IODelay(1);
    }
    wreg(kMmEng17Req, 0x00F80000u | (1u << vmid));
    uint32_t t = 0;
    while (!(rreg(kMmEng17Ack) & (1u << vmid))) {
        if (++t > 100000) { gMmvmFlushTimeouts++; break; }
        IODelay(1);
    }
    wreg(kMmEng17Sem, 0);
    wreg(kMmBankSel, rreg(kMmBankSel) | 1u << 25);
    (void)rreg(kMmBankSel);
    gMmvmFlushes++;
    if (t > gMmvmFlushMaxUs)
        gMmvmFlushMaxUs = t;
}

// Takes a free context: empty tables (root only), no hardware VMID until its first submission. Returns its handle,
// 0 when all kMaxCtx are in use.
uint32_t PhxBringup::vmidAlloc(int pid, const char *name) {
    if (!gpuReady())
        return 0;
    IOLockLock(gpuLock);
    {   // K-07: contexts of this process, retired ones (closed busy, kept for the boot) included
        uint32_t mine = 0;
        for (uint32_t i = 0; i < kMaxCtx; i++)
            if (vm[i].busy && ctxPid[i] == pid)
                mine++;
        if (mine >= kCtxPerPid) {
            IOLockUnlock(gpuLock);
            OSIncrementAtomic(&gCtxPerPidRefused);
            return 0;
        }
    }
    if (!ptShadowTried) {   // b77: before the first table of the first context, so the shadow sees every table
        ptShadowTried = true;
        const uint32_t n = static_cast<uint32_t>(PHX_VRAM_PT_SIZE / 4096);
        static_assert(PHX_VRAM_PT_SIZE / 4096 < phxvm::kNil, "pool table numbers must fit the 16-bit FIFO links");
        if ((ptShadowMem = IOMalloc(phxvm::Shadow::bytes(n)))) {
            bzero(ptShadowMem, phxvm::Shadow::bytes(n));
            ptShadow.carve(ptShadowMem, n);
        }
    }
    for (uint32_t i = 0; i < kMaxCtx; i++) {
        VmCtx &c = vm[i];
        if (c.busy)
            continue;
        if (!c.chunk[0]) {
            c.phys = ptTablePhys(c, 0);
            if (!c.phys)
                continue;   // pool exhausted: a free context that already owns tables may still be further on
            c.pages = kPtChunks * kPtChunkPages;
        }
        c.used = 1;
        c.busy = true;
        c.hw = 0;
        lost[i] = 0;   // b127: a context handed out again starts innocent
        vmTag(i + 1, pid, name);   // under gpuLock, so the count above sees it
        ctxQmask[i] = 0;
        PhxVmEnv e = vmEnv();
        phxvm::reset(e, c);   // b77: root only, nothing parked
        IOLockUnlock(gpuLock);
        return i + 1;
    }
    IOLockUnlock(gpuLock);
    return 0;
}

// Points a hardware VMID at the context's tables for a submission (gpuLock held): the one it already has, a free one,
// or the least recently used one whose submissions the GPU has all finished. 0 when there is none right now (or its
// invalidation is not acknowledged, K-11): it does not wait. K-08: the submit loops wait, without gpuLock, and retry.
uint32_t PhxBringup::vmBind(uint32_t handle) {
    VmCtx &c = vm[handle - 1];
    const uint64_t now = ++hwTick;
    if (c.hw) {
        hwv[c.hw - kFirstUserVmid].lastUse = now;
        if (hwv[c.hw - kFirstUserVmid].flushPending && !vmFlushUser(c.hw)) {
            OSIncrementAtomic(&gVmInvRefused);
            return 0;   // K-11: stale translations may remain: no submission until an invalidation is acknowledged
        }
        return c.hw;
    }
    int pick = -1;
    {
        uint64_t oldest = ~0ull;
        for (uint32_t i = 0; i < kNumUserVmids; i++) {
            if (!hwv[i].ctx) {
                pick = static_cast<int>(i);
                break;
            }
            // K-13: past its last submission on the queues it ran on (a stuck VCN holds only the VMIDs VCN used)
            if (hwv[i].lastSeq <= gpuRetiredMask(hwv[i].qmask) && hwv[i].lastUse < oldest) {
                oldest = hwv[i].lastUse;
                pick = static_cast<int>(i);
            }
        }
        if (pick < 0)
            return 0;
    }
    HwVmid &h = hwv[pick];
    if (h.ctx)
        vm[h.ctx - 1].hw = 0;
    h.ctx = handle;
    h.lastSeq = 0;
    h.qmask = 0;
    h.lastUse = now;
    const uint32_t vmid = kFirstUserVmid + static_cast<uint32_t>(pick);
    c.hw = vmid;
    wreg(kRegCtx0BaseLo + 2 * vmid, static_cast<uint32_t>(c.phys | 1));   // navi31: root in VRAM (local)
    wreg(kRegCtx0BaseLo + 2 * vmid + 1, static_cast<uint32_t>(c.phys >> 32));
    wreg(kRegCtx0Cntl + vmid, 0x01fffe07);
    wreg(kRegCtx0StartLo + 2 * vmid, 0);
    wreg(kRegCtx0StartLo + 2 * vmid + 1, 0);
    wreg(kRegCtx0EndLo + 2 * vmid, 0xffffffff);
    wreg(kRegCtx0EndLo + 2 * vmid + 1, 0xf);
    if (gMmvmOn) {   // b67: the same tables for VCN on MMHUB
        wreg(kMmCtx0BaseLo + 2 * vmid, static_cast<uint32_t>(c.phys | 1));
        wreg(kMmCtx0BaseLo + 2 * vmid + 1, static_cast<uint32_t>(c.phys >> 32));
        wreg(kMmCtx0StartLo + 2 * vmid, 0);
        wreg(kMmCtx0StartLo + 2 * vmid + 1, 0);
        wreg(kMmCtx0EndLo + 2 * vmid, 0xffffffff);
        wreg(kMmCtx0EndLo + 2 * vmid + 1, 0xf);
        wreg(kMmCtx0Cntl + vmid, 0x01fffe07);
    }
    if (!vmFlushUser(vmid)) {   // K-11: bound (c.hw), but nothing runs on it until a flush is acknowledged
        OSIncrementAtomic(&gVmInvRefused);
        return 0;
    }
    return vmid;
}

// Returns a context once the GPU is past the client's last submission (bounded wait): the tables used so far are
// cleared, so nothing the client mapped stays reachable, and its hardware VMID (if any) is freed.
bool PhxBringup::vmidFree(uint32_t handle, uint64_t lastSeq, uint32_t qmask) {
    if (!vmCtx(handle))
        return true;
    int waited = 0;
    for (; waited < 2000 && gpuRetiredMask(qmask) < lastSeq; waited++) {   // K-13: the client's own queues
        recoverPoll();   // b127: never under gpuLock (clientClose holds the client lock: order client -> gpuLock)
        IOSleep(1);
    }
    const uint64_t done = gpuRetiredMask(qmask);
    {
        const VmCtx &cc = vm[handle - 1];
        IOLog("PhxBringup: context %u (pid %d %s) closed: hw VMID %u, last submission %llu, GPU at %llu after %d ms%s\n", handle,
              ctxPid[handle - 1], ctxName[handle - 1], cc.hw, lastSeq, done, waited,
              done < lastSeq ? " - NOT IDLE: tables kept, context retired for this boot" : "");
    }
    // A context whose work may still be running keeps its tables: clearing them turned a slow or stuck submission into a
    // VM fault on a root with nothing mapped (GCVM fault, VMID 11/12, 2026-10-24). It stays busy, so it is never reused;
    // its hardware VMID is lent again only once the GPU passes that VMID's last submission (vmBind).
    OSIncrementAtomic(&gVmCtxCloses);
    if (done < lastSeq) {
        OSIncrementAtomic(&gVmCtxRetired);
        return false;   // the caller must keep the pages these tables still map
    }
    IOLockLock(gpuLock);
    VmCtx &c = vm[handle - 1];
    for (uint32_t k = 0; k < kPtChunks && c.chunk[k] && k * kPtChunkPages < c.used; k++) {
        const uint32_t n = c.used - k * kPtChunkPages < kPtChunkPages ? c.used - k * kPtChunkPages : kPtChunkPages;
        uint8_t *p = c.chunk[k];
        for (uint32_t o = 0; o < n * 4096u; o += 8)
            *reinterpret_cast<volatile uint64_t *>(p + o) = 0;
    }
    if (c.hw) {
        vmFlushUser(c.hw);   // unacknowledged: the VMID's next owner retries it before running anything (K-11)
        hwv[c.hw - kFirstUserVmid].ctx = 0;
        c.hw = 0;
    }
    {
        PhxVmEnv e = vmEnv();
        phxvm::reset(e, c);   // b77: the shadow of the tables just zeroed (parked ones included)
    }
    c.used = 1;
    c.busy = false;
    IOLockUnlock(gpuLock);
    return true;
}

// debug.phxpt_stat (b77): reclaim counters, then per busy context its tables by kind and its leaves by valid PTEs
// (from the CPU shadow, no BAR0 reads). "empty" leaves are attached with no valid PTE: what reclaim can give back.
int PhxBringup::ptStat(char *b, size_t n) {
    int o = snprintf(b, n, "reclaim mode %d keep %d shadow %s; leaves fresh %d reclaimed %d reused %d cancelled %d; dirty %d drift %d no-pde %d; cap %d pool-full %d\n",
                     gPtReclaim, gPtKeep, ptShadowMem ? "on" : "off", gPtEv[phxvm::EvFresh], gPtEv[phxvm::EvReclaim], gPtEv[phxvm::EvReuse],
                     gPtEv[phxvm::EvCancel], gPtEv[phxvm::EvDirty], gPtEv[phxvm::EvDrift], gPtEv[phxvm::EvNoPde],
                     gPtEv[phxvm::EvCap], gPtEv[phxvm::EvPoolFull]);
    if (!gpuLock || o < 0)
        return o;
    IOLockLock(gpuLock);
    PhxVmEnv e = vmEnv();
    const uint64_t r = gpuRetired();
    for (uint32_t i = 0; i < kMaxCtx && static_cast<size_t>(o) + 320 < n; i++) {
        const VmCtx &c = vm[i];
        if (!c.busy)
            continue;
        const phxvm::Census z = phxvm::census(e, c, r);
        o += snprintf(b + o, n - static_cast<size_t>(o), "ctx %u pid %d %s vmid %u: tables %u/%u dirs %u leaves %u (empty %u, 1-16 %u, 17-255 %u, 256-512 %u) parked %u (ready %u) lost %u; mapped %llu MiB\n",
                      i + 1, ctxPid[i], ctxName[i], c.hw, z.tables, c.pages, z.dirs, z.leaves, z.empty, z.sparse, z.mid, z.dense,
                      z.parked, z.ready, z.lost, (z.livePtes * 4096) >> 20);
    }
    IOLockUnlock(gpuLock);
    return o;
}

IOReturn PhxBringup::adoptQueue(const uint64_t in[6]) {
    if (!fbAper || !doorbellMap || !mmio || !fbMcBase || !gpuLock)
        return kIOReturnNotReady;
    // in[5] = fence offset | queue index (0 compute, 1 gfx): the fence is 8-byte aligned, so bit 0 is free
    const uint64_t ringOff = in[0], ringDw = in[1], wbOff = in[2], dbByte = in[3], wptr = in[4], fenceOff = in[5] & ~1ull;
    const uint32_t qi = static_cast<uint32_t>(in[5] & 1);
    if (ringDw < 256 || ringDw > 65536 || (ringDw & (ringDw - 1)) || (ringOff & 0xFF) ||
        ringOff + ringDw * 4 > fbAperLen || (wbOff & 7) || wbOff + 32 > fbAperLen || (fenceOff & 7) ||
        fenceOff + 8 > fbAperLen || (dbByte & 7) || dbByte + 8 > doorbellMap->getLength())
        return kIOReturnBadArgument;
    IOLockLock(gpuLock);
    GpuQueue &q = gq[qi];
    bzero(&q, sizeof(q));
    q.gfx = qi == 1;
    q.ringOff = static_cast<uint32_t>(ringOff);
    q.ringDw = static_cast<uint32_t>(ringDw);
    q.wbOff = static_cast<uint32_t>(wbOff);
    q.fenceOff = static_cast<uint32_t>(fenceOff);
    q.dbByte = dbByte;
    q.wptr = q.doneEnd = wptr;
    volatile uint32_t *fence = reinterpret_cast<volatile uint32_t *>(fbAper->getVirtualAddress() + fenceOff);
    fence[0] = static_cast<uint32_t>(gSeq);
    fence[1] = static_cast<uint32_t>(gSeq >> 32);
    hdpFlush();
    q.ready = true;
    IOLockUnlock(gpuLock);
    IOLog("PhxBringup: adopted %s queue ring=+0x%llx (%llu dw) wptr=%llu doorbell=+0x%llx\n",
          qi ? "gfx" : "compute", ringOff, ringDw, wptr, dbByte);
    return kIOReturnSuccess;
}

// PhxAccel (the NullMoth accelerator in its AMD configuration) starts only on a GPU marked as driven; matching is
// re-run so the accelerator personality, refused at boot, is offered the device again.
IOReturn PhxBringup::claimAccel() {
    if (!pci || !gpuReady())
        return kIOReturnNotReady;
    // b127: boot-arg phxfaultdef=1 = debug.phxfaultdef on from the claim, before PhxAccel (and WindowServer) can submit;
    // a failure is logged (debug.phxfaultdef_stat keeps the error) and the claim goes on
    if (gFdBoot == 1 && !gFdOn) {
        const int fe = faultDefCtl(1);
        IOLog("PhxBringup: boot-arg phxfaultdef=1: debug.phxfaultdef=1 at the claim -> %d\n", fe);
    }
    pci->setProperty("nmxgpu-claimed", kOSBooleanTrue);
    pci->registerService();
    IOLog("PhxBringup: GPU claimed for PhxAccel, matching re-run\n");
    return kIOReturnSuccess;
}

// ---- b126 H-FAULTDEF: the GFX hub's protection-fault default page (debug.phxfaultdef) ---------------------------
// The register sequence is PhxFaultDef.h (host-tested). Here: the page, the idle wait and the bookkeeping. The page is
// derived as gMmDummy and the system PTEs are (wired, physically contiguous, getPhysicalSegment with
// kIOMemoryMapperNone), because GCVM_L2_CNTL pages defaults out to system memory. Live, or from the claim with the
// boot-arg phxfaultdef=1 (b127, claimAccel).
namespace {
struct PhxFdEnv {
    const PhxBringup *p;
    uint32_t (PhxBringup::*r)(uint32_t) const;
    void (PhxBringup::*w)(uint32_t, uint32_t) const;
    uint32_t rd(uint32_t reg) { return (p->*r)(reg); }
    void wr(uint32_t reg, uint32_t v) { (p->*w)(reg, v); }
    void delayUs(uint32_t us) { IODelay(us); }
};

void phxFdFill(IOBufferMemoryDescriptor *pg, uint32_t fill) {
    volatile uint32_t *d = static_cast<volatile uint32_t *>(pg->getBytesNoCopy());
    for (uint32_t i = 0; i < 1024; i++)
        d[i] = fill;
    for (uint32_t o = 0; o < 4096; o += 64)
        flushLine(reinterpret_cast<const volatile uint8_t *>(d) + o);
    __asm__ __volatile__("mfence" ::: "memory");
}

void phxFdNoteAck(bool acked, uint32_t us) {
    if (!acked)
        gFdAckTimeouts++;
    if (us > gFdAckMaxUs)
        gFdAckMaxUs = us;
}
}  // namespace

// 1: the page (allocated outside the lock, filled with debug.phxfaultdef_fill), then under gpuLock with every queue
// idle: DEFAULT_ADDR, CNTL 0x2 -> 0x1FFE, the GC engine 17 flush. 0: under gpuLock, CNTL 0x2, DEFAULT_ADDR 0xA3FF, the
// flush; the page is freed only when CNTL read back without the bits and the GPU was idle, and kept (EBUSY) otherwise.
int PhxBringup::faultDefCtl(int v) {
    if (v != 0 && v != 1)
        return EINVAL;
    if (!mmio || !gpuLock || (v == 1 && !gpuReady()))
        return ENXIO;
    IOBufferMemoryDescriptor *fresh = nullptr, *drop = nullptr;
    if (v == 1 && !gFdPage) {
        fresh = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous,
                                                                 4096, phxfd::kPageMask);
        if (fresh && fresh->prepare() != kIOReturnSuccess)
            OSSafeReleaseNULL(fresh);   // an unprepared descriptor: plain release
    }
    IOLockLock(gpuLock);
    bool idle = false;
    for (int spin = 0; spin <= 40000; spin++) {   // ~2 s, as vmBind: nothing new is submitted while gpuLock is held
        if (gpuRetiredMask(gcQueueMask()) >= gSeq) { idle = true; break; }   // K-13: the GC queues (VCN is on MMHUB)
        IODelay(50);
    }
    PhxFdEnv e{this, &PhxBringup::rreg, &PhxBringup::wreg};
    uint32_t us = 0;
    bool acked = true;
    int r = phxfd::kOk;
    if (v == 1 && !gFdOn) {
        if (!gFdPage) { gFdPage = fresh; fresh = nullptr; }
        const uint64_t pa = gFdPage ? gFdPage->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone) : 0;
        if (gFdPage)
            phxFdFill(gFdPage, gFdFill);
        r = idle ? phxfd::enable(e, pa, &us, &acked) : phxfd::kBusy;
        if (r == phxfd::kOk) {
            gFdOn = 1;
            gFdPa = pa;
            gFdFillUsed = gFdFill;
            gFdOns++;
            phxFdNoteAck(acked, us);
        }
    } else if (v == 0) {
        if (gFdOn) {
            r = phxfd::disable(e, &us, &acked);
            phxFdNoteAck(acked, us);
            if (r == phxfd::kOk) {
                gFdOn = 0;
                gFdOffs++;
            }
        }
        if (!gFdOn && gFdPage) {
            if (idle) {
                drop = gFdPage;
                gFdPage = nullptr;
                gFdPa = 0;
            } else {
                gFdKept++;   // a redirected access may still be in flight: freed at the next 0 or at stop
                if (r == phxfd::kOk) r = phxfd::kBusy;
            }
        }
    }
    if (r != phxfd::kOk)
        gFdLastErr = r;
    IOLockUnlock(gpuLock);
    if (drop) { drop->complete(); drop->release(); }
    if (fresh) { fresh->complete(); fresh->release(); }
    IOLog("PhxBringup: faultdef %d -> %s (CNTL 0x%08x, page 0x%llx)\n", v, phxfd::resultName(r), rreg(phxfd::kRegCntl), gFdPa);
    return r == phxfd::kOk ? 0 : r == phxfd::kNoPage ? ENOMEM : r == phxfd::kBusy ? EBUSY : EIO;
}

// System restart / power-off with the bits on: back to mesboot's values so the hub never redirects into a page the
// next boot may own. The page stays (stop frees it).
void PhxBringup::faultDefQuiesce() {
    if (!mmio || !gpuLock)
        return;
    // b130: at most 1 s for the lock, which a hung card can keep busy. On a PC macOS waits 30 s for us and then goes down
    // without the rest of leaveMemory (xnu, IOShutdownNotificationsTimedOut): the card would never be cut off.
    for (int ms = 0; !IOLockTryLock(gpuLock); ms++) {
        if (ms >= 1000)
            return;
        IOSleep(1);
    }
    if (gFdOn) {
        PhxFdEnv e{this, &PhxBringup::rreg, &PhxBringup::wreg};
        uint32_t us = 0;
        bool acked = true;
        if (phxfd::disable(e, &us, &acked) == phxfd::kOk) {
            gFdOn = 0;
            gFdOffs++;
        }
    }
    IOLockUnlock(gpuLock);
}

int PhxBringup::faultDefStat(char *b, size_t n) {
    if (!mmio)
        return snprintf(b, n, "no mmio");
    const uint32_t cntl = rreg(phxfd::kRegCntl), dlo = rreg(phxfd::kRegDefLo), dhi = rreg(phxfd::kRegDefHi);
    const uint32_t st = rreg(phxfd::kRegStatus), alo = rreg(phxfd::kRegAddrLo), ahi = rreg(phxfd::kRegAddrHi);
    const uint32_t grbm = rreg(phxfd::kRegGrbmStatus);
    bool have = false;
    uint32_t nd = 0, off = 0xFFFFFFFFu, val = 0;
    uint64_t pa = 0;
    if (gpuLock) {
        IOLockLock(gpuLock);
        if (gFdPage) {
            have = true;
            pa = gFdPage->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
            const volatile uint32_t *p = static_cast<const volatile uint32_t *>(gFdPage->getBytesNoCopy());
            for (uint32_t o = 0; o < 4096; o += 64)   // drop the CPU's lines: the GPU may have written the page
                flushLine(reinterpret_cast<const volatile uint8_t *>(p) + o);
            __asm__ __volatile__("mfence" ::: "memory");
            nd = phxfd::scanPage(p, gFdFillUsed, &off, &val);
        }
        IOLockUnlock(gpuLock);
    }
    int o = snprintf(b, n, "faultdef %d last err %d (%s); on %u off %u kept %u; CNTL 0x%08x DEFAULT_ADDR 0x%x_%08x (pa 0x%llx); "
                     "fault STATUS 0x%08x (VMID %u CID %u RW %u mapping %u perm 0x%x walker %u more %u) ADDR 0x%x_%08x (VA 0x%llx); "
                     "GRBM_STATUS 0x%08x (GUI_ACTIVE %u); flush ack timeouts %u max %u us; ",
                     gFdOn, gFdLastErr, phxfd::resultName(gFdLastErr), gFdOns, gFdOffs, gFdKept, cntl, dhi, dlo,
                     ((static_cast<uint64_t>(dhi & 0xF) << 32) | dlo) << 12,
                     st, (st >> 20) & 0xF, (st >> 9) & 0x1FF, (st >> 18) & 1, (st >> 8) & 1, (st >> 4) & 0xF, (st >> 1) & 7, st & 1,
                     ahi, alo, ((static_cast<uint64_t>(ahi & 0xF) << 32) | alo) << 12, grbm, grbm >> 31, gFdAckTimeouts, gFdAckMaxUs);
    if (o < 0 || static_cast<size_t>(o) >= n)
        return o;
    if (!have)
        o += snprintf(b + o, n - static_cast<size_t>(o), "page none");
    else if (!nd)
        o += snprintf(b + o, n - static_cast<size_t>(o), "page pa 0x%llx fill 0x%08x: all 1024 dwords = fill", pa, gFdFillUsed);
    else
        o += snprintf(b + o, n - static_cast<size_t>(o), "page pa 0x%llx fill 0x%08x: %u dwords != fill, first at +0x%x = 0x%08x",
                      pa, gFdFillUsed, nd, off, val);
    return o;
}

IOReturn PhxBringup::vmMap(uint32_t handle, uint64_t va, IOMemoryDescriptor *md, uint64_t off, uint64_t size) {
    if (!vmCtx(handle))
        return kIOReturnNotReady;
    VmCtx &c = vm[handle - 1];
    IOReturn r = kIOReturnSuccess;
    IOLockLock(gpuLock);
    // b53: the leaf table is walked once per 2 MiB and its entries written in a row; the walk reads each level's entry
    // from the tables in VRAM over BAR0, uncached, and doing it for every 4 KiB page cost ~1-2.5 ms per GEM_VA (the Wallpaper-pane lag).
    // b77: the walk and the b48 undo are phxvm::map (PhxVmTables.h)
    PhxVmEnv e = vmEnv(handle);
    const uint64_t flags = kPteSysFlags | (static_cast<uint64_t>(gPteMtype & 7) << 48);
    bool noPage = false;
    const uint64_t done = phxvm::map(e, c, va, size, [&](uint64_t p) -> uint64_t {
        IOByteCount segLen = 0;
        const addr64_t pa = md->getPhysicalSegment(off + p, &segLen, kIOMemoryMapperNone);
        return pa ? (pa & kPtAddrMask) | flags : 0;
    }, &noPage);
    if (done < size) {
        r = noPage ? kIOReturnVMError : kIOReturnNoMemory;
        OSIncrementAtomic(&gVmMapFails);
        snprintf(gVmLastFail, sizeof gVmLastFail, "ctx %u pid %d %s: map va 0x%llx+0x%llx failed at +0x%llx (%s; ctx tables %u/%u, pool chunks %u/%u)",
                 handle, ctxPid[handle - 1], ctxName[handle - 1], va, size, done,
                 noPage ? "no physical page" : c.used >= c.pages ? "context table cap" : "page-table pool exhausted",
                 c.used, c.pages, ptPoolNext, static_cast<uint32_t>(PHX_VRAM_PT_SIZE / kPtChunkBytes));
    }
    if (c.hw)   // an unbound context is flushed when it is next bound
        vmFlushUser(c.hw);
    IOLockUnlock(gpuLock);
    return r;
}

IOReturn PhxBringup::vmUnmap(uint32_t handle, uint64_t va, uint64_t size) {
    if (!vmCtx(handle))
        return kIOReturnNotReady;
    VmCtx &c = vm[handle - 1];
    IOLockLock(gpuLock);
    PhxVmEnv e = vmEnv(handle);
    // b53: one walk per 2 MiB, as in vmMap. b77: with debug.phxpt_reclaim, emptied leaves are detached and parked; they
    // are reused only if this invalidation is acknowledged. Without a hardware VMID nothing is cached for the context:
    // the VMID was invalidated when it was taken away (vmBind), and again when one is next bound.
    const phxvm::Park mk = phxvm::unmap(e, c, va, size);
    if (c.hw && !vmFlushUser(c.hw))   // K-11: and the VMID runs nothing until a flush is acknowledged (vmBind)
        phxvm::cancel(e, c, mk);
    IOLockUnlock(gpuLock);
    return kIOReturnSuccess;
}

