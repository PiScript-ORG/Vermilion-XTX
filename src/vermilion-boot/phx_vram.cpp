// SPDX-License-Identifier: MIT
// phx_vram.cpp (b137): buffers of apps in the card's own memory instead of the PC's: the pool, the clear, the self-test, sysctls.
// Part of the PhxBringup.cpp translation unit (included there, in order); not compiled on its own.
//
// After ownback's phx_vram.cpp (github.com/ownback/vermilion-xtx, MIT; measured there on an RX 7900 XTX: 43 GB/s from the PC's
// memory, 841 GB/s from the card's). Rules: PhxVramFill.h. A buffer the app promised never to touch with the CPU (RADV:
// textures, render targets) gets a range of the pool. The GPU fills it with zeroes before the app learns of it: CP DMA packets
// in a command buffer of the kext's own, at VMID 0, then the fence every submission ends with. No register is written and no
// message sent. When anything does not work the buffer is made in the PC's memory, as before.
// Off until debug.phxbo_vram=1, which is refused until debug.phxbo_vram_selftest passed in this boot.

static int gBoVram = 0;                 // 0 off, 1 the processes in gBoVramProc
static char gBoVramProc[128] = "*";     // phxvram::wanted
static int gBoVramSelftest = 0;         // 0 never run, 1 passed, < 0 the step that failed
static volatile bool gVramStuck = false;   // a clear that did not end: no more of this until the next boot
static volatile SInt64 gVramClears, gVramClearBytes, gVramClearNs, gVramClearMaxNs, gVramFallbacks, gVramLeaked;
static phxvram::Pool *gVPool;           // gVramLock
static const char *gVramWhy = "not looked at yet";
static unsigned gVramTurn;              // gClearLock

// GC 11.0.0 GCMC_VM_SYSTEM_APERTURE_LOW_ADDR / _HIGH_ADDR (mesboot SEG0(0x167d) / SEG0(0x167e)); read only
static constexpr uint32_t kGcSysApertureLow = 0x28DD, kGcSysApertureHigh = 0x28DE;

bool PhxBringup::vramPoolLocked() {
    if (gVPool && gVPool->end) return true;
    if (!mmio || !fbAper || fbAperLen < PHX_VRAM_CLEARIB_OFF + PHX_VRAM_CLEARIB_SIZE + PHX_VRAM_SELFTEST_SIZE) return false;
    const uint32_t mem = rreg(PHX_NBIO_CONFIG_MEMSIZE);
    const phxvram::Limits l{rreg(kGcSysApertureLow), rreg(kGcSysApertureHigh), fbMcBase, static_cast<uint64_t>(mem) << 20, phxguard::tmrOffset(mem),
                            tmrSetUp ? tmrOff : 0, biosClaims()};
    uint64_t lo = 0, hi = 0;
    if ((gVramWhy = phxvram::range(l, &lo, &hi))) {
        IOLog("PhxBringup: no buffers in video memory: %s\n", gVramWhy);
        return false;
    }
    if (hi > fbSize) { gVramWhy = "the size of the video memory does not read right"; return false; }
    if (!gVPool) gVPool = static_cast<phxvram::Pool *>(IOMallocZero(sizeof(phxvram::Pool)));
    if (!gVPool || !phxvram::init(*gVPool, lo, hi)) return false;
    IOLog("PhxBringup: buffers in video memory: 0x%llx to 0x%llx\n", gVPool->base, gVPool->end);
    return true;
}

uint64_t PhxBringup::vramAlloc(uint64_t bytes) {   // 0 = none
    if (!gVramLock || gVramStuck) return 0;
    IOLockLock(gVramLock);
    const uint64_t off = vramPoolLocked() ? phxvram::alloc(*gVPool, bytes) : 0;
    IOLockUnlock(gVramLock);
    return off;
}
void PhxBringup::vramFree(uint64_t off, uint64_t bytes) {   // the GPU is past every use of it
    if (!gVramLock || !gVPool) return;
    IOLockLock(gVramLock);
    phxvram::release(*gVPool, off, bytes);
    IOLockUnlock(gVramLock);
}
uint64_t PhxBringup::vramTotal() {
    if (!gVramLock || gVramStuck) return 0;
    IOLockLock(gVramLock);
    const uint64_t t = vramPoolLocked() ? gVPool->end - gVPool->base : 0;
    IOLockUnlock(gVramLock);
    return t;
}
bool PhxBringup::vramInPool(uint64_t off, uint64_t size) const {   // the pool never changes once it is there
    const phxvram::Pool *p = gVPool;
    return p && p->end && size && off >= p->base && off < p->end && size <= p->end - off;
}

struct PhxFillEnv {
    PhxBringup *p;
    volatile uint8_t *bar;
    uint64_t mc;
    uint32_t *ib(unsigned slot) { return const_cast<uint32_t *>(reinterpret_cast<volatile uint32_t *>(bar + PHX_VRAM_CLEARIB_OFF + slot * 4ull * phxvram::kIbDwords)); }
    uint64_t ibMc(unsigned slot) const { return mc + PHX_VRAM_CLEARIB_OFF + slot * 4ull * phxvram::kIbDwords; }
    unsigned idle() const {   // the compute queue first, as on the card this was measured on: apps leave it alone most of the time
        for (unsigned i = 0; i < 2; i++) {
            const PhxBringup::GpuQueue &q = p->gq[i];
            const uint32_t tail = q.tail;
            if (q.ready && (q.head == tail || p->queueFence(q) >= q.fseq[(tail - 1) & 63])) return i;
        }
        return phxvram::kNoQueue;
    }
    bool gfx(unsigned q) const { return p->gq[q].gfx; }
    bool send(unsigned q, unsigned slot, uint32_t dw, uint64_t *seq) {
        __asm__ __volatile__("sfence" ::: "memory");   // BAR0 is write-combined, as for gpuSubmit's ring
        (void)*reinterpret_cast<volatile uint32_t *>(ib(slot) + dw - 1);
        p->hdpFlush();
        return p->gpuSubmitKernelIb(p->gq[q], ibMc(slot), dw, seq) == kIOReturnSuccess;
    }
    bool passed(unsigned q, uint64_t seq) const { return p->gq[q].ready && p->queueFence(p->gq[q]) >= seq; }
    uint64_t ns() const { return phxNowNs(); }
    void rest(uint64_t waited) {
        if (waited < 200000ull) { IODelay(10); return; }
        p->recoverPoll();   // b127: an app that hangs both queues is dealt with here too (gpuLock is not held)
        IOSleep(1);
    }
};

phxvram::Fill PhxBringup::vramFill(uint64_t off, uint64_t bytes, uint32_t value, uint64_t momentNs) {
    if (!gClearLock || !fbAper || !gpuReady() || gVramStuck) return phxvram::kFillBusy;
    phxvram::Fill r = phxvram::kFillBusy;
    IOLockLock(gClearLock);
    if (!gVramStuck) {
        PhxFillEnv e{this, reinterpret_cast<volatile uint8_t *>(fbAper->getVirtualAddress()), fbMcBase};
        r = phxvram::fill(e, &gVramTurn, fbMcBase, fbSize, off, bytes, value, momentNs);
        if (r == phxvram::kFillStuck) {
            gVramStuck = true;
            IOLog("PhxBringup: clearing %llu KiB of video memory at 0x%llx did not end in 2 s: buffers in video memory are off until the next boot\n", bytes >> 10, off);
        }
    }
    IOLockUnlock(gClearLock);
    return r;
}

// One command buffer of the kext's own at VMID 0, then the fence, as gpuSubmit writes them. VMID 0 is how amdgpu runs its own
// (the ring's IB test). Only on a queue with nothing to do (PhxVramFill.h): kIOReturnBusy otherwise, nothing is written then.
IOReturn PhxBringup::gpuSubmitKernelIb(GpuQueue &q, uint64_t ibMc, uint32_t ibDw, uint64_t *seqOut) {
    if (!ibDw || ibDw > 0xFFFFFu || (ibMc & 3)) return kIOReturnBadArgument;
    IOLockLock(gpuLock);
    if (!q.ready) { IOLockUnlock(gpuLock); return kIOReturnNotReady; }
    const uint64_t done = queueFence(q);
    while (q.head != q.tail && q.fseq[q.head & 63] <= done) { q.doneEnd = q.fend[q.head & 63]; q.head++; }
    if (q.head != q.tail) { IOLockUnlock(gpuLock); return kIOReturnBusy; }
    uint32_t k = 0;
    ringPut(q, k++, 0xC0023F00);                                   // INDIRECT_BUFFER
    ringPut(q, k++, static_cast<uint32_t>(ibMc) & ~3u);
    ringPut(q, k++, static_cast<uint32_t>(ibMc >> 32));
    ringPut(q, k++, ibDw | (q.gfx ? 0u : (1u << 23)));             // size, VALID on compute, VMID 0
    const uint64_t seq = ++gSeq, fenceMc = fbMcBase + q.fenceOff;
    ringPut(q, k++, 0xC0064900);                                   // RELEASE_MEM, as gpuSubmit
    ringPut(q, k++, 0x06603514);
    ringPut(q, k++, gEopIrq ? 0x42000000u : 0x40000000u);
    ringPut(q, k++, static_cast<uint32_t>(fenceMc));
    ringPut(q, k++, static_cast<uint32_t>(fenceMc >> 32));
    ringPut(q, k++, static_cast<uint32_t>(seq));
    ringPut(q, k++, static_cast<uint32_t>(seq >> 32));
    ringPut(q, k++, gEopIrq ? static_cast<uint32_t>(seq) : 0u);
    q.wptr += k;
    q.fseq[q.tail & 63] = seq;
    q.fend[q.tail & 63] = q.wptr;
    q.fvmid[q.tail & 63] = 0;                                      // no app's: debug.phxrecover leaves it alone
    __asm__ __volatile__("" ::: "memory");
    q.tail = q.tail + 1;
    __asm__ __volatile__("sfence" ::: "memory");
    (void)*reinterpret_cast<volatile uint32_t *>(fbAper->getVirtualAddress() + q.ringOff);
    hdpFlush();
    volatile uint32_t *wb = reinterpret_cast<volatile uint32_t *>(fbAper->getVirtualAddress() + q.wbOff + 16);
    wb[0] = static_cast<uint32_t>(q.wptr);
    wb[1] = static_cast<uint32_t>(q.wptr >> 32);
    __asm__ __volatile__("sfence" ::: "memory");
    (void)wb[0];
    hdpFlush();
    __asm__ __volatile__("mfence" ::: "memory");
    *reinterpret_cast<volatile uint64_t *>(doorbellMap->getVirtualAddress() + q.dbByte) = q.wptr;
    IOLockUnlock(gpuLock);
    *seqOut = seq;
    return kIOReturnSuccess;
}

// A buffer for an app, cleared. 0 = make it in the PC's memory.
uint64_t PhxBringup::vramBuffer(uint64_t bytes) {
    const uint64_t off = vramAlloc(bytes), t0 = phxNowNs();
    if (!off) { OSIncrementAtomic64(&gVramFallbacks); return 0; }
    const uint64_t size = phxvram::sizeFor(bytes);
    const phxvram::Fill r = vramFill(off, size, 0);
    if (r != phxvram::kFilled) {
        // stuck: the GPU may still write there, so nobody gets the range again. Busy: the pieces that were sent are done with
        if (r == phxvram::kFillStuck) OSIncrementAtomic64(&gVramLeaked);
        else vramFree(off, bytes);
        OSIncrementAtomic64(&gVramFallbacks);
        return 0;
    }
    const SInt64 ns = static_cast<SInt64>(phxNowNs() - t0);
    OSIncrementAtomic64(&gVramClears);
    OSAddAtomic64(static_cast<SInt64>(size), &gVramClearBytes);
    OSAddAtomic64(ns, &gVramClearNs);
    if (ns > gVramClearMaxNs) gVramClearMaxNs = ns;
    return off;
}

// 1. inside what the CPU sees: it writes a pattern, the GPU clears the middle, the CPU looks at every dword, the borders
// included. 2. The first and the last MiB of the pool: the GPU fills in a pattern, then zeroes; 64 dwords of each are read
// back through MM_INDEX. Returns 1, or the step that failed.
int PhxBringup::vramSelftest() {
    if (!fbAper || !gpuReady() || !gVramLock || gBoVram) return -1;
    if (!vramTotal()) return -5;
    const uint64_t wait = 2000000000ull;   // for a free queue: no app waits here
    volatile uint32_t *t = reinterpret_cast<volatile uint32_t *>(fbAper->getVirtualAddress() + PHX_VRAM_SELFTEST_OFF);
    const uint32_t n = PHX_VRAM_SELFTEST_SIZE / 4, edge = 1024;
    for (uint32_t i = 0; i < n; i++) t[i] = 0xA5000000u | i;
    __asm__ __volatile__("sfence" ::: "memory");
    (void)t[n - 1];
    hdpFlush();
    if (vramFill(PHX_VRAM_SELFTEST_OFF + 4 * edge, 4ull * (n - 2 * edge), 0, wait) != phxvram::kFilled) return -2;
    hdpFlush();
    for (uint32_t i = 0; i < n; i++) {
        const bool mid = i >= edge && i < n - edge;
        if (t[i] != (mid ? 0u : (0xA5000000u | i))) return mid ? -3 : -4;
    }
    const uint64_t at[2] = {vramAlloc(1ull << 20), gVPool->end - (1ull << 20)};   // the first is ours; nothing else is handed out while the switch is off
    int r = 1;
    if (at[0] != gVPool->base || gVPool->used != 1ull << 20) r = -6;
    for (int k = 0; k < 2 && r == 1; k++)
        for (int z = 0; z < 2; z++) {
            const uint32_t v = z ? 0u : 0x5A5AA5A5u;
            if (r == 1 && vramFill(at[k], 1ull << 20, v, wait) != phxvram::kFilled) r = -7 - 10 * k;
            for (uint32_t i = 0; r == 1 && i < 64; i++)
                if (mmIdxRead(at[k] + i * 16384ull + (i & 3) * 4) != v) r = -8 - 10 * k;
        }
    if (at[0] && !gVramStuck) vramFree(at[0], 1ull << 20);
    return r;
}

int PhxBringup::vramStat(char *b, size_t cap) {
    uint64_t base = 0, end = 0, used = 0, peak = 0, big = 0, allocs = 0, frees = 0, fails = 0;
    if (gVramLock) {
        IOLockLock(gVramLock);
        if (gVPool && gVPool->end) { base = gVPool->base; end = gVPool->end; used = gVPool->used; peak = gVPool->peak; big = phxvram::largest(*gVPool); allocs = gVPool->allocs; frees = gVPool->frees; fails = gVPool->fails; }
        IOLockUnlock(gVramLock);
    }
    const uint64_t c = static_cast<uint64_t>(gVramClears);
    snprintf(b, cap, "on=%d for=%s selftest=%d stuck=%d %s\npool %llu to %llu MiB: used %llu MiB (at most %llu), largest free piece %llu MiB, buffers made %llu, freed %llu, no room %llu\n"
             "cleared %llu MiB in %llu buffers, on average %llu us, at most %llu us; made in the PC's memory instead %lld; lost %lld",
             gBoVram, gBoVramProc, gBoVramSelftest, gVramStuck, gVramWhy ? gVramWhy : "", base >> 20, end >> 20, used >> 20, peak >> 20, big >> 20, allocs, frees, fails,
             static_cast<uint64_t>(gVramClearBytes) >> 20, c, c ? static_cast<uint64_t>(gVramClearNs) / c / 1000 : 0, static_cast<uint64_t>(gVramClearMaxNs) / 1000,
             (long long)gVramFallbacks, (long long)gVramLeaked);
    return static_cast<int>(strlen(b));
}

// Whether the calling process gets its buffers in video memory. Asked once per connection (IOAccelPhxNativeClient::start), so
// the size of the memory an app was told stays true.
static bool phxBoVramForMe() {
    if (gBoVram != 1 || gBoVramSelftest != 1 || gVramStuck) return false;
    char me[32] = {0};
    proc_selfname(me, sizeof me);
    return phxvram::wanted(gBoVramProc, me);
}

static int phxBoVramSysctl SYSCTL_HANDLER_ARGS {
    int v = gBoVram;
    const int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || !req->newptr) return err;
    if (proc_suser(req->p)) return EPERM;
    if (v != 0 && v != 1) return EINVAL;
    if (v == 1 && (gBoVramSelftest != 1 || gVramStuck)) return EPERM;
    gBoVram = v;
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, phxbo_vram, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, phxBoVramSysctl, "I",
            "b137: 1 (root) = apps that start from now on get buffers the CPU never touches in the card's memory; after debug.phxbo_vram_selftest");
SYSCTL_STRING(_debug, OID_AUTO, phxbo_vram_proc, CTLFLAG_RW | CTLFLAG_LOCKED, gBoVramProc, sizeof gBoVramProc,
              "b137: which: process names, separated by commas; * = all except WindowServer");
static int phxBoVramSelftestSysctl SYSCTL_HANDLER_ARGS {
    int v = gBoVramSelftest;
    const int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || !req->newptr) return err;
    if (proc_suser(req->p)) return EPERM;
    if (v != 1) return EINVAL;
    if (!gPhx) return ENXIO;
    static volatile UInt32 busy = 0;
    if (!OSCompareAndSwap(0, 1, &busy)) return EBUSY;
    gBoVramSelftest = gPhx->vramSelftest();
    OSCompareAndSwap(1, 0, &busy);
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, phxbo_vram_selftest, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, phxBoVramSelftestSysctl, "I",
            "b137: write 1 (root) to test clearing video memory; reads 1 = passed, 0 = not run, < 0 the step that failed");
static int phxBoVramStatSysctl SYSCTL_HANDLER_ARGS {
    char b[900];
    if (gPhx) gPhx->vramStat(b, sizeof b);
    else snprintf(b, sizeof b, "no PhxBringup");
    return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, phxbo_vram_stat, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, phxBoVramStatSysctl, "A",
            "b137: buffers of apps in video memory: the pool, clears, how many had to go to the PC's memory");
