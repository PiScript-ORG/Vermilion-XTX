// SPDX-License-Identifier: MIT
// phx_display.cpp: selector 114, the door for the program that lights the monitors (PhxDisplaySession.h), and
// `sysctl debug.phxdisplays`, what it lit.
// Part of the PhxBringup.cpp translation unit (included there, in order); not compiled on its own.

static phxdisp::Session gDisp;

bool PhxBringup::displaysLit() const { return gDisp.taken != 0 || gDisp.cpu.running; }

bool PhxBringup::displaySession() const { return gDisp.owner != nullptr; }

bool PhxBringup::displayProcessor() const { return gDisp.cpu.running; }

IOReturn PhxBringup::display(const void *who, uint32_t op, uint64_t a, uint64_t b, const void *bytes, uint32_t len, uint64_t out[4]) {
    if (!mmio || !fbAper || !gDispLock)
        return kIOReturnNotReady;
    const phxdisp::Io io{this, [](void *c, uint32_t r) { return static_cast<PhxBringup *>(c)->rreg(r); },
                         [](void *c, uint32_t r, uint32_t v) { static_cast<PhxBringup *>(c)->wreg(r, v); },
                         [](void *c, uint64_t off, const void *p, uint32_t n) { static_cast<PhxBringup *>(c)->displayPut(off, p, n); }};
    IOLockLock(gDispLock);
    const phxdisp::Place place{fbMcBase, PHX_VRAM_DISP_OFF, PHX_VRAM_DISP_SIZE, PHX_VRAM_DALWM_OFF, fbAperLen, 0x1000u,
                               ringMc && tmrSetUp && tmrOff != PHX_VRAM_TMR_LOW && fbAperLen >= PHX_VRAM_DISP_OFF + PHX_VRAM_DISP_SIZE};
    const phxdisp::Result r = gDisp.run(who, op, a, b, bytes, len, out, io, place);
    const uint32_t why = gDisp.why, reg = gDisp.whyReg, value = gDisp.whyValue;
    const char *notLit = gDisp.notLit;
    IOLockUnlock(gDispLock);
    switch (r) {
    case phxdisp::kDone: return kIOReturnSuccess;
    case phxdisp::kRefused:
        IOLog("PhxBringup: display: refused (0x%x, 0x%x): %s\n", reg, value, op == phxdisp::kLit ? (notLit ? notLit : "?") : phxdisp::whyText(why));
        return kIOReturnNotPermitted;
    case phxdisp::kNotOpen: return kIOReturnNotOpen;
    case phxdisp::kBusy: return kIOReturnExclusiveAccess;
    case phxdisp::kFull: return kIOReturnNoSpace;
    case phxdisp::kNotReady: return kIOReturnNotReady;
    default: return kIOReturnBadArgument;
    }
}

void PhxBringup::displayPut(uint64_t off, const void *bytes, uint32_t len) {   // whole dwords, inside BAR0: PhxDisplaySession.h checked both
    volatile uint32_t *to = reinterpret_cast<volatile uint32_t *>(fbAper->getVirtualAddress() + off);
    for (uint32_t i = 0; i < len / 4; i++) {
        uint32_t v;
        memcpy(&v, static_cast<const uint8_t *>(bytes) + 4 * i, 4);
        to[i] = v;
    }
    __asm__ __volatile__("sfence" ::: "memory");
    (void)to[len / 4 - 1];   // read back: the write is on the card, as Linux does for its queue (dmub_rb_flush_pending)
    hdpFlush();
}

void PhxBringup::displayLeave(const void *who) {
    if (!gDispLock) return;
    IOLockLock(gDispLock);
    gDisp.leave(who);
    IOLockUnlock(gDispLock);
}

// For the accelerator kext ("phxDisplays"): the table, when the monitors were lit this way in this boot
bool PhxBringup::displayTable(struct phx_displays *out) {
    if (!gDispLock || !out) return false;
    IOLockLock(gDispLock);
    const bool have = gDisp.taken != 0;
    if (have) *out = gDisp.lit;
    IOLockUnlock(gDispLock);
    return have;
}

IOReturn IOAccelPhxNativeClient::doDisplay(IOExternalMethodArguments *a) {
    if (!owner->debugEnabled())
        return kIOReturnUnsupported;
    if (!privileged)
        return kIOReturnNotPrivileged;
    if (a->scalarInputCount != 3 || a->scalarOutputCount != 4 || a->structureOutputSize || a->structureInputDescriptor ||
        a->structureOutputDescriptor || a->structureInputSize > 4096 || (a->structureInputSize && !a->structureInput) ||
        a->scalarInput[0] > 0xFFFFFFFFull)
        return kIOReturnBadArgument;
    uint64_t out[4] = {0, 0, 0, 0};
    const IOReturn r = owner->display(this, static_cast<uint32_t>(a->scalarInput[0]), a->scalarInput[1], a->scalarInput[2],
                                      a->structureInput, a->structureInputSize, out);
    for (int i = 0; i < 4; i++)
        a->scalarOutput[i] = out[i];
    return r;
}

static int phxDisplaysSysctl SYSCTL_HANDLER_ARGS {
    char b[640];
    size_t n = 0;
    b[0] = 0;
    if (gDispLock) {
        IOLockLock(gDispLock);
        snprintf(b, sizeof b, "taken=%u session=%d processor=%s refused=%s\n", gDisp.taken, gDisp.owner != nullptr,
                      gDisp.cpu.running ? "running" : "off", phxdisp::whyText(gDisp.why));
        n = strlen(b);
        for (unsigned i = 0; gDisp.taken && i < gDisp.lit.n; i++) {
            const struct phx_display &d = gDisp.lit.d[i];
            snprintf(b + n, sizeof b - n, "%u: pipe %u, %ux%u at %u mHz, picture at 0x%llx%s\n", i, d.pipe, d.width, d.height,
                           phx_display_mhz(&d), static_cast<unsigned long long>(d.a), d.b ? ", double buffer" : "");
            n += strlen(b + n);
        }
        IOLockUnlock(gDispLock);
    }
    return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, phxdisplays, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, phxDisplaysSysctl, "A",
            "b133: the monitors lit by src/display-core, and the last thing it was refused");
