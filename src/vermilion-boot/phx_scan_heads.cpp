// SPDX-License-Identifier: MIT
// phx_scan_heads.cpp (b136): GPU present for every monitor of the table of lit monitors: selectors 22..26, one state, one lock and
// one watchdog per head, and PhxAccel's door to the same pipes ("phxPlane"). The rules are PhxScanHead.h, the memory
// PhxScanMap.h; here are the locks, the table and the card.
// Part of the PhxBringup.cpp translation unit (included there, after phx_display.cpp); not compiled on its own.

struct HeadScan {
    IOLock *lock;
    thread_call_t watch;
    bool armed;
    phxscan::Head s;
};
static HeadScan gHeadScan[phxscan::kHeads];
static const char *gSlotsWhy = "not looked at yet";   // NULL = the slots' memory is free (the last look)

// The head's entry in the table now. false = no table, or no such head.
static bool headPic(unsigned head, phxscan::Pic *p, uint64_t *generation) {
    if (!gDispLock) return false;
    IOLockLock(gDispLock);
    const bool have = gDisp.taken && head < gDisp.lit.n;
    if (have) {
        const struct phx_display &d = gDisp.lit.d[head];
        *p = phxscan::Pic{d.pipe, d.width, d.height, d.pitch, d.a, d.b};
        if (generation) *generation = gDisp.taken;
    }
    IOLockUnlock(gDispLock);
    return have;
}
// Whether the pipe is still the one this head was told about: also while the program that sets up monitors is at work, which
// may use every pipe that is in no entry.
static bool stillMine(const phxscan::Head &h) {
    phxscan::Pic p;
    return headPic(h.head, &p, nullptr) && phxscan::same(p, h.pic);
}

// What the card's BIOS keeps for itself, out of the copy the PC's firmware left in the ACPI table VFCT. Read once.
static phxscan::Claims biosClaims() {
    static phxscan::Claims c;
    static bool looked;
    if (looked) return c;
    phxscan::Claims found{};
    OSDictionary *match = IOService::serviceMatching("AppleACPIPlatformExpert");
    IOService *acpi = match ? IOService::copyMatchingService(match) : nullptr;
    OSSafeReleaseNULL(match);
    if (acpi) {
        OSObject *all = acpi->copyProperty("ACPI Tables");
        if (OSDictionary *tables = OSDynamicCast(OSDictionary, all))
            if (OSData *t = OSDynamicCast(OSData, tables->getObject("VFCT"))) {
                size_t n = 0;
                if (const uint8_t *b = vfct_image(static_cast<const uint8_t *>(t->getBytesNoCopy()), t->getLength(), &n))
                    found = phxscan::claims(b, n);
            }
        OSSafeReleaseNULL(all);
        acpi->release();
    }
    if (found.known)
        IOLog("PhxBringup: the card's BIOS keeps 0x%llx-0x%llx, 0x%llx-0x%llx and 0x%llx bytes at the end of video memory\n", found.r[0].lo, found.r[0].hi,
              found.r[1].lo, found.r[1].hi, found.atEnd);
    c = found;
    __atomic_store_n(&looked, true, __ATOMIC_RELEASE);
    return c;
}

bool PhxBringup::slotsFree() {
    const uint32_t mem = rreg(PHX_NBIO_CONFIG_MEMSIZE);
    const phxscan::Facts f{rreg(kDcnVmFbLocationBase), rreg(kDcnVmFbLocationTop), fbMcBase, static_cast<uint64_t>(mem) << 20, phxguard::tmrOffset(mem),
                           tmrSetUp ? tmrOff : 0, biosClaims()};
    const char *why = phxscan::notFree(f);
    if (why != gSlotsWhy) {
        if (why) IOLog("PhxBringup: no memory for GPU present (%s): frames are copied by the CPU\n", why);
        else IOLog("PhxBringup: GPU present may use video memory from 0x%llx to 0x%llx (display window 0x%x-0x%x, protected memory at 0x%llx)\n",
                   phxscan::kSlotsLo, phxscan::kSlotsEnd, f.fbBase, f.fbTop, f.tmrNow);
        gSlotsWhy = why;
    }
    return !why;
}

void PhxBringup::headsStart() {   // K-17: once, before anybody can call
    for (unsigned h = 0; h < phxscan::kHeads; h++) {
        if (!gHeadScan[h].lock) gHeadScan[h].lock = IOLockAlloc();
        if (!gHeadScan[h].watch) gHeadScan[h].watch = thread_call_allocate(headWatchFire, reinterpret_cast<void *>(static_cast<uintptr_t>(h)));
    }
}
void PhxBringup::headsStop() {   // the CPU's pictures back up, then no watchdog left (as scanWatch)
    for (HeadScan &x : gHeadScan) {
        if (x.lock) {
            IOLockLock(x.lock);
            if (mmio && x.s.own != phxscan::kCpu && stillMine(x.s)) x.s.home(headIo(), true);
            IOLockUnlock(x.lock);
        }
        if (!x.watch) continue;
        while (thread_call_cancel_wait(x.watch) || thread_call_isactive(x.watch)) IOSleep(1);
        if (thread_call_free(x.watch)) x.watch = nullptr;
    }
}

static void headWatchArm(HeadScan &x) {   // lock held
    if (x.armed || !x.watch) return;
    x.armed = true;
    uint64_t d; clock_interval_to_deadline(50, kMillisecondScale, &d);
    thread_call_enter_delayed(x.watch, d);
}
void PhxBringup::headWatchFire(thread_call_param_t p0, thread_call_param_t) {
    const unsigned h = static_cast<unsigned>(reinterpret_cast<uintptr_t>(p0));
    HeadScan &x = gHeadScan[h];
    PhxBringup *me = gPhx;
    IOLockLock(x.lock);
    x.armed = false;
    if (me && me->mmio) {
        const phxscan::Owner was = x.s.own;
        const bool again = x.s.watch(me->headIo(), gScanOn != 0, stillMine(x.s));
        if (was == phxscan::kGpu && x.s.own != was)
            IOLog("PhxBringup: head %u: GPU present ended (%s)\n", h, x.s.why ? x.s.why : "?");
        if (again) headWatchArm(x);
    }
    IOLockUnlock(x.lock);
}

static IOReturn scanCode(phxscan::Result r) {
    switch (r) {
    case phxscan::kOk: return kIOReturnSuccess;
    case phxscan::kRefused: return kIOReturnUnsupported;
    case phxscan::kBusy: return kIOReturnBusy;
    case phxscan::kNotYours: return kIOReturnNotPermitted;
    case phxscan::kNotReady: return kIOReturnNotReady;
    case phxscan::kFull: return kIOReturnNoResources;
    default: return kIOReturnBadArgument;
    }
}

bool PhxBringup::headHeldBy(const void *who, unsigned h) const { return h < phxscan::kHeads && gHeadScan[h].s.holds(who); }

IOReturn PhxBringup::headAcquire(const void *who, unsigned h, uint64_t out[3]) {
    phxscan::Pic p;
    uint64_t gen = 0;
    if (h >= phxscan::kHeads || !mmio || !fbMcBase || !gScanOn || !headPic(h, &p, &gen)) return kIOReturnUnsupported;
    HeadScan &x = gHeadScan[h];
    if (!x.lock || !x.watch) return kIOReturnNoMemory;
    const bool free = slotsFree();
    const phxscan::Io io = headIo();
    IOLockLock(x.lock);
    const phxscan::Result r = x.s.acquire(io, who, h, p, fbMcBase, free);
    if (r == phxscan::kOk) {
        out[0] = fbMcBase + p.a;
        out[1] = x.s.frames(io);
        out[2] = gen;
        headWatchArm(x);
        IOLog("PhxBringup: head %u: GPU present on pipe %u, %ux%u\n", h, p.pipe, p.width, p.height);
    }
    IOLockUnlock(x.lock);
    return scanCode(r);
}

IOReturn PhxBringup::headSlot(const void *who, unsigned h, const phxn_scan_reg *r, unsigned *slot, uint64_t *mc) {
    if (h >= phxscan::kHeads || !gHeadScan[h].lock || !gScanOn || r->reserved0) return kIOReturnUnsupported;
    HeadScan &x = gHeadScan[h];
    IOLockLock(x.lock);
    const phxscan::Result q = x.s.allocSlot(headIo(), who, r->width, r->height, r->pitch_bytes, r->format, r->offset, slot);
    if (q == phxscan::kOk) *mc = x.s.slotMc(*slot);
    IOLockUnlock(x.lock);
    return scanCode(q);
}

IOReturn PhxBringup::headPresent(const void *who, unsigned h, uint32_t tag, uint32_t surface, uint64_t out[3]) {
    if (h >= phxscan::kHeads || !gHeadScan[h].lock || !gScanOn) return kIOReturnUnsupported;
    HeadScan &x = gHeadScan[h];
    const phxscan::Io io = headIo();
    IOLockLock(x.lock);
    const phxscan::Result r = x.s.present(io, who, tag, surface, stillMine(x.s));
    if (r == phxscan::kOk) {
        out[0] = x.s.presents;
        out[1] = x.s.frames(io) + 1;
    }
    IOLockUnlock(x.lock);
    return scanCode(r);
}

// Also without holding the head: what it looks like (geo) and whether GPU present is allowed there.
// geo[0] width | height << 32, [1] bytes per line, [2] the table's generation, [3] 1 = allowed
IOReturn PhxBringup::headStatus(const void *who, unsigned h, phxn_scan_status *st, uint64_t geo[4]) {
    bzero(st, sizeof(*st));
    phxscan::Pic p;
    uint64_t gen = 0;
    if (h >= phxscan::kHeads || !mmio || !gHeadScan[h].lock || !headPic(h, &p, &gen)) return kIOReturnUnsupported;
    geo[0] = p.width | static_cast<uint64_t>(p.height) << 32;
    geo[1] = p.pitch;
    geo[2] = gen;
    geo[3] = gScanOn != 0;
    HeadScan &x = gHeadScan[h];
    const phxscan::Io io = headIo();
    IOLockLock(x.lock);
    phxscan::Head &s = x.s;
    st->acquired = s.holds(who);
    st->flags = s.own == phxscan::kBack ? PHXN_SCANST_RESTORING : 0;
    st->front_slot = st->pending_slot = PHXN_SCAN_NO_SLOT;
    if (st->acquired) {
        s.lastCall = io.ns(io.ctx);
        s.poll(io);
        st->front_slot = s.front;
        st->pending_slot = s.pending;
        st->frame_count = s.frames(io);
        st->console_mc = s.fb + s.pic.a;
        st->plane_mc = s.plane(io);
        st->earliest_mc = s.inuse(io);
        st->presents = s.presents; st->latched = st->latch_poll = s.latched; st->replaced = s.replaced; st->refused = s.refused;
        st->first_latch_ns = s.firstLatch; st->last_latch_ns = s.lastLatch;
        for (unsigned k = 0; k < phxscan::kSlots; k++) {
            phxn_scan_slot &o = st->slot[k];
            o.used = s.used[k];
            if (!o.used) continue;
            o.mc = s.slotMc(k);
            o.presents = s.slotPresents[k]; o.latches = s.slotLatches[k]; o.latched_frame = s.slotFrame[k];
            o.flags = (k == s.pending ? PHXN_SCANSLOT_PENDING : 0) | (st->earliest_mc == o.mc ? PHXN_SCANSLOT_INUSE : 0) | (s.reusable(io, k) ? PHXN_SCANSLOT_REUSABLE : 0);
        }
    }
    st->watchdog_restores = s.watchdog + s.taken;
    IOLockUnlock(x.lock);
    return kIOReturnSuccess;
}

void PhxBringup::headRelease(const void *who, unsigned h) {
    if (h >= phxscan::kHeads || !gHeadScan[h].lock || !mmio) return;
    HeadScan &x = gHeadScan[h];
    IOLockLock(x.lock);
    if (x.s.holds(who)) {
        x.s.release(headIo(), who);
        headWatchArm(x);
        IOLog("PhxBringup: head %u: GPU present ended (released), %llu frames\n", h, x.s.presents);
    }
    IOLockUnlock(x.lock);
}

// PhxAccel's side ("phxPlane", PhxPlane.h)
IOReturn PhxBringup::planeCall(struct phx_plane *c) {
    phxscan::Pic p;
    if (!c || c->head >= phxscan::kHeads || !mmio || !fbMcBase || !gHeadScan[c->head].lock || !headPic(c->head, &p, nullptr)) return kIOReturnNotReady;
    HeadScan &x = gHeadScan[c->head];
    const phxscan::Io io = headIo();
    phxscan::Result r = phxscan::kOk;
    IOLockLock(x.lock);
    phxscan::Head &s = x.s;
    if (s.own == phxscan::kCpu) { s.head = c->head; s.pic = p; s.fb = fbMcBase; }
    switch (c->op) {
    case PHX_PLANE_ASK: break;
    case PHX_PLANE_FLIP: case PHX_PLANE_FLIP_NOW: r = s.cpuFlip(io, c->mc, c->op == PHX_PLANE_FLIP_NOW); break;
    case PHX_PLANE_TAKE:
        if (s.take(io)) IOLog("PhxBringup: head %u: GPU present ended (a frame did not come up within the limit), %llu frames\n", c->head, s.presents);
        break;
    default: r = phxscan::kBad;
    }
    c->mc = s.plane(io);
    c->gpu = s.own == phxscan::kGpu;
    c->frames = s.presents;
    c->surface = !c->gpu ? 0 : s.pending != phxscan::kNone ? s.wanted : s.shown;
    IOLockUnlock(x.lock);
    return scanCode(r);
}

// ---- selectors 22..26, user-client side
void IOAccelPhxNativeClient::headUnbind(unsigned h) {   // this head's BOs back on their own pages
    for (uint32_t i = 1; i < PHXN_MAX_BOS; i++) {
        if (bos[i].scanHead != h + 1) continue;
        for (int m = 0; m < kMaxMaps; m++)
            if (maps[m].used && maps[m].handle == i && vmid)
                owner->vmMap(vmid, maps[m].va, bos[i].md, maps[m].off, maps[m].size);
        bos[i].scanHead = bos[i].scanSlot = 0;
        bos[i].scanVram = 0;
    }
}

IOReturn IOAccelPhxNativeClient::doScanHead(uint32_t selector, IOExternalMethodArguments *a) {
    if (!scanAllowed()) return kIOReturnNotPrivileged;
    if (!a->scalarInputCount || a->scalarInput[0] >= phxscan::kHeads) return kIOReturnBadArgument;
    const unsigned h = static_cast<unsigned>(a->scalarInput[0]);
    switch (selector) {
    case PHXN_SEL_HEAD_ACQUIRE: {
        if (!shape(a, 2, 3, 0, 0) || a->scalarInput[1]) return kIOReturnBadArgument;
        if (!owner->headHeldBy(this, h)) headUnbind(h);   // left over from a watchdog
        uint64_t out[3] = {0, 0, 0};
        const IOReturn r = owner->headAcquire(this, h, out);
        for (int i = 0; i < 3; i++) a->scalarOutput[i] = out[i];
        return r;
    }
    case PHXN_SEL_HEAD_REGISTER: {
        if (!shape(a, 1, 2, sizeof(phxn_scan_reg), 0)) return kIOReturnBadArgument;
        phxn_scan_reg reg;
        bcopy(a->structureInput, &reg, sizeof(reg));
        Bo *b = findBo(reg.handle);
        if (!b || b->host || b->vram || b->scanSlot || b->size > phxscan::kSlotBytes || static_cast<uint64_t>(reg.pitch_bytes) * reg.height > b->size) return kIOReturnBadArgument;
        unsigned slot = 0;
        uint64_t mc = 0;
        IOReturn r = owner->headSlot(this, h, &reg, &slot, &mc);
        if (r != kIOReturnSuccess) return r;
        b->scanHead = h + 1;
        b->scanSlot = slot + 1;
        b->scanVram = phxscan::slotOffset(h, slot);
        for (int i = 0; i < kMaxMaps && r == kIOReturnSuccess; i++)
            if (maps[i].used && maps[i].handle == reg.handle && vmid)
                r = owner->vmMapVram(vmid, maps[i].va, b->scanVram + maps[i].off, maps[i].size);
        IOLog("PhxBringup: head %u: slot %u = BO %u (%llu bytes) at VRAM 0x%llx%s\n", h, slot, reg.handle, b->size, b->scanVram, r == kIOReturnSuccess ? "" : " - REMAP FAILED");
        a->scalarOutput[0] = phxscan::tagOf(h, slot);
        a->scalarOutput[1] = mc;
        return r;
    }
    case PHXN_SEL_HEAD_PRESENT: {
        if (!shape(a, 3, 3, 0, 0) || a->scalarInput[1] > 0xFFu || a->scalarInput[2] > 0xFFFFFFFFull) return kIOReturnBadArgument;
        uint64_t out[3] = {0, 0, 0};
        const IOReturn r = owner->headPresent(this, h, static_cast<uint32_t>(a->scalarInput[1]), static_cast<uint32_t>(a->scalarInput[2]), out);
        for (int i = 0; i < 3; i++) a->scalarOutput[i] = out[i];
        return r;
    }
    case PHXN_SEL_HEAD_STATUS: {
        if (!shape(a, 1, 4, 0, sizeof(phxn_scan_status))) return kIOReturnBadArgument;
        uint64_t geo[4] = {0, 0, 0, 0};
        const IOReturn r = owner->headStatus(this, h, static_cast<phxn_scan_status *>(a->structureOutput), geo);
        for (int i = 0; i < 4; i++) a->scalarOutput[i] = geo[i];
        return r;
    }
    case PHXN_SEL_HEAD_RELEASE:
        if (!shape(a, 1, 0, 0, 0)) return kIOReturnBadArgument;
        owner->headRelease(this, h);
        headUnbind(h);
        return kIOReturnSuccess;
    }
    return kIOReturnUnsupported;
}

static int phxScanHeadsSysctl SYSCTL_HANDLER_ARGS {
    char b[900];
    snprintf(b, sizeof b, "slots: %s\n", gSlotsWhy ? gSlotsWhy : "free");
    size_t n = strlen(b);
    for (unsigned h = 0; h < phxscan::kHeads; h++) {
        phxscan::Pic p;
        if (!gHeadScan[h].lock || !headPic(h, &p, nullptr)) continue;
        IOLockLock(gHeadScan[h].lock);
        const phxscan::Head s = gHeadScan[h].s;
        IOLockUnlock(gHeadScan[h].lock);
        snprintf(b + n, sizeof b - n, "%u: %s presents=%llu latched=%llu replaced=%llu refused=%llu taken=%llu watchdog=%llu surface=%u%s%s\n", h,
                 s.own == phxscan::kGpu ? "gpu" : s.own == phxscan::kBack ? "back" : "cpu", s.presents, s.latched, s.replaced, s.refused, s.taken, s.watchdog, s.shown,
                 s.why ? ", last: " : "", s.why ? s.why : "");
        n += strlen(b + n);
    }
    return SYSCTL_OUT(req, b, n + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, phxscan_heads, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, phxScanHeadsSysctl, "A",
            "b136: GPU present per head of the table of lit monitors: who shows the frames, how many, and why it last ended");
