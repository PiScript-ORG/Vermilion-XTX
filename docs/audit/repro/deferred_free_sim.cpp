// SPDX-License-Identifier: MIT
// deferred_free_sim.cpp (audit K-12): the user client's BO free, map / unmap and deferred-release code, compiled on the
// host and run against a model of the GPU. Nothing of that code is copied here: deferred_free_sim.sh extracts it from
// phx_client.cpp / phx_classes.cpp / phx_globals.cpp (the Bo and Map structs, waitGpuPastLast, findBo, doBoFree,
// doGemVa, reap, freeAll and the functions they call) into the .inc files this includes. Only what they call outside
// the client is stubbed: the GPU (gpuRetired, vmMap, vmMapVram, vmUnmap) and the waits (IODelay / IOSleep let the GPU
// run, unless it is stalled: then a wait times out). BO creation is doBoCreate's / doBoImportHost's bookkeeping (pool,
// gBoBytes), with the real domains and placement bits: VRAM, VRAM in the hi pool, GTT, host imports, scanout BOs.
//
// The model: a submission can reach the pages of every BO a PTE points at while it is in flight (from its submission to
// its retirement), PTEs cleared under it included (requests translated before the invalidation still land). PTEs are
// per 4 KiB page; maps have any page-aligned size and offset in their BO, at any page of a 160 KiB window. A random
// sequence of BO creates, maps, unmaps, frees, submissions and GPU progress (and GPU stalls), with reap() before every
// call as externalMethod does. Checked after every step:
//   - pages are released only when no submission in flight can reach them, and with no PTE left pointing at them;
//   - a PTE is cleared only after the client released its VA (unmap or BO free), and only once the GPU retired every
//     submission the client made before that (RADV frees and unmaps right after submitting work that uses the BO: a PTE
//     cleared under that work is a GPU page fault, b52);
//   - a map never overwrites a live PTE;
//   - `deferred` counts exactly the pending deferred unmaps and frees;
//   - progress (after each reap): no deferred unmap or first phase left with its seqno retired, and a freed BO's pages
//     are gone once the GPU retired the client's last submission as of when its free's seqno retired (no re-arming, no
//     waiting for the client to submit again);
//   - at the end, either the client keeps calling with the GPU idle (everything freed released, the pools and gBoBytes
//     hold the live BOs only), or it closes (the GPU idle, its page tables zeroed, freeAll: every BO released exactly
//     once, gBoBytes back to 0). Odd seeds take the first ending, even ones the second.
// Not modelled: the real gpuRetired() counts a VCN submission older than 200 ms as retired (phx_queue.cpp); every
// path here, the deferred one and the immediate one, trusts it the same way.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <random>
#include <set>
#include <vector>
#include "PhxNativeABI.h"

typedef int IOReturn;
typedef int32_t SInt32;
typedef int64_t SInt64;
typedef uint64_t IOByteCount;
enum : IOReturn { kIOReturnSuccess = 0, kIOReturnBadArgument = 1, kIOReturnNotFound, kIOReturnTimeout, kIOReturnUnsupported,
                  kIOReturnNoMemory, kIOReturnNoResources, kIOReturnNotReady };
static void OSIncrementAtomic(volatile SInt32 *p) { *p = *p + 1; }
static void OSAddAtomic64(SInt64 d, volatile SInt64 *p) { *p = *p + d; }
static volatile SInt64 gBoBytes[4];
static volatile SInt32 gDeferFrees, gDeferUnmaps, gDeferOverlapWaits, gDeferWaitTimeouts, gDeferPendingMax, gDeferLateRel,
    gVmUnmapTimeouts;
static void IOLog(const char *, ...) {}
static int proc_selfpid() { return 1; }
#define kIODirectionInOut 3
static void proc_selfname(char *b, int n) { snprintf(b, n, "sim"); }

static std::mt19937_64 rng;
static int fails;
static uint64_t step;
#define VIOLATION(...) do { if (fails++ < 12) { printf("VIOLATION step %llu: ", (unsigned long long)step); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct IOMemoryDescriptor {
    int id;
    bool released{false};
    void complete() {}
    void release();
};

// the GPU: PTEs of the one context, the submissions in flight with every BO they can reach
struct Pte { uint64_t va, size; IOMemoryDescriptor *md; uint64_t releasedAt; };   // the client's last submission when it let the VA go; ~0 = it has not
struct Sub { uint64_t seq; std::set<IOMemoryDescriptor *> reach; };
static std::vector<Pte> ptes;
static std::deque<Sub> inflight;
static uint64_t gSeq, gRetired;
static bool hung;   // the GPU makes no progress while a wait waits (so waits time out), until the main loop moves it
static std::map<uint64_t, IOMemoryDescriptor *> scanVramOf;   // a scanout BO's VRAM base -> the BO
static void gpuStep() {
    if (gRetired < gSeq) gRetired++;
    while (!inflight.empty() && inflight.front().seq <= gRetired) inflight.pop_front();
}
static void maybeRun() { if (!hung && rng() % 8 == 0) gpuStep(); }   // the GPU runs while a wait waits
static void IODelay(unsigned) { maybeRun(); }
static void IOSleep(unsigned) { maybeRun(); }

void IOMemoryDescriptor::release() {
    if (released) { VIOLATION("BO %d released twice", id); return; }
    released = true;
    for (const Pte &p : ptes)
        if (p.md == this) VIOLATION("BO %d released with a live PTE at 0x%llx", id, (unsigned long long)p.va);
    for (const Sub &s : inflight)
        if (s.reach.count(this))
            VIOLATION("BO %d released while submission %llu (GPU at %llu) can reach it", id, (unsigned long long)s.seq, (unsigned long long)gRetired);
}

class PhxBringup {
public:
    uint64_t gpuRetired() const { return gRetired; }
    void recoverPoll() {}
    bool gpuReady() const { return true; }
    bool scanHeldBy(const void *) const { return false; }
    void scanRelease(const void *, void *) {}
    IOReturn vmMap(uint32_t, uint64_t va, IOMemoryDescriptor *md, uint64_t, uint64_t size) {
        for (const Pte &p : ptes)
            if (va < p.va + p.size && p.va < va + size) VIOLATION("map 0x%llx overwrites a live PTE (BO %d)", (unsigned long long)va, p.md->id);
        for (uint64_t o = 0; o < size; o += 4096) ptes.push_back(Pte{va + o, 4096, md, ~0ull});
        for (Sub &s : inflight) s.reach.insert(md);   // work already running can use a page mapped under it
        return kIOReturnSuccess;
    }
    // a scanout BO's maps point at its VRAM slot (scanVram + offset): counted as reaching the BO, so its free is held
    // to the same rules
    IOReturn vmMapVram(uint32_t v, uint64_t va, uint64_t vram, uint64_t size) {
        const auto it = scanVramOf.find(vram & ~0xffffffffull);
        if (it == scanVramOf.end()) { VIOLATION("vmMapVram 0x%llx: no scanout BO there", (unsigned long long)vram); return kIOReturnBadArgument; }
        return vmMap(v, va, it->second, 0, size);
    }
    IOReturn vmUnmap(uint32_t, uint64_t va, uint64_t size) {
        for (size_t i = 0; i < ptes.size();)
            if (va < ptes[i].va + ptes[i].size && ptes[i].va < va + size) {
                if (ptes[i].releasedAt == ~0ull)
                    VIOLATION("PTE 0x%llx (BO %d) cleared while the client still maps it", (unsigned long long)ptes[i].va, ptes[i].md->id);
                else if (gRetired < ptes[i].releasedAt)
                    VIOLATION("PTE 0x%llx (BO %d) cleared under submission %llu, made before the client let it go (GPU at %llu)",
                              (unsigned long long)ptes[i].va, ptes[i].md->id, (unsigned long long)ptes[i].releasedAt, (unsigned long long)gRetired);
                ptes.erase(ptes.begin() + i);
            } else i++;
        return kIOReturnSuccess;   // in-flight submissions keep what they could reach
    }
};

struct IOExternalMethodArguments {
    uint32_t scalarInputCount{0}, scalarOutputCount{0};
    const uint64_t *scalarInput{nullptr};
    uint64_t *scalarOutput{nullptr};
    const void *structureInput{nullptr};
    uint32_t structureInputSize{0};
    void *structureOutput{nullptr};
    uint32_t structureOutputSize{0};
    void *structureInputDescriptor{nullptr}, *structureOutputDescriptor{nullptr};
};

#include "sim_globals.inc"   // kVaMask, kMaxMaps, vaCanonical (phx_globals.cpp)

class IOAccelPhxNativeClient {
public:
#include "sim_structs.inc"   // struct Bo, struct Map (phx_classes.cpp)
    Bo *bos{nullptr};
    Map *maps{nullptr};
    uint32_t deferred{0};
    uint64_t reapedAt{0};
    PhxBringup *owner{nullptr};
    uint32_t vmid{0};
    uint64_t lastSeq{0};
    uint64_t visUsed{0}, hiUsed{0}, gttUsed{0}, hostUsed{0};
    bool ensureVmid() { if (!vmid) vmid = 1; return true; }
    void mapComplain(const char *, uint64_t, uint64_t, uint32_t, uint32_t, IOReturn) {}
    void scanUnbind() {}
#include "sim_cls.inc"   // waitGpuPastLast (phx_classes.cpp, defined in the class)
    Bo *findBo(uint32_t h);
    IOReturn doBoFree(IOExternalMethodArguments *a);
    IOReturn doGemVa(IOExternalMethodArguments *a);
    void finishFree(uint32_t h);
    void dropMaps(uint32_t h);
    void releasePages(uint32_t h);
    void clearFreed(uint32_t h);
    void reap();
    bool waitRetired(uint64_t s, const char *why);
    bool settleOverlaps(uint64_t va, uint64_t size);
    void boRelease(Bo &b);
    void freeAll();
};

#include "sim_fns.inc"   // shape, findBo, doBoFree, doGemVa, finishFree ... boRelease, freeAll (phx_client.cpp)

static constexpr uint32_t kH = 12, kWin = 40;   // handles; VA window in pages (160 KiB)
static IOAccelPhxNativeClient C;
static PhxBringup G;
static std::vector<IOMemoryDescriptor *> mds;

static void checkDeferred() {
    uint32_t n = 0;
    for (int i = 0; i < kMaxMaps; i++) if (C.maps[i].used && C.maps[i].unmapSeq) n++;
    for (uint32_t h = 1; h < PHXN_MAX_BOS; h++) if (C.bos[h].md && C.bos[h].freeSeq) n++;
    if (n != C.deferred) VIOLATION("deferred %u, pending %u", C.deferred, n);
}
// the client lets PTEs go (a VA range, or every map of a BO) as of its last submission; undone if the call fails
static std::vector<std::pair<size_t, uint64_t>> letGo(uint64_t va, uint64_t size, IOMemoryDescriptor *md) {
    std::vector<std::pair<size_t, uint64_t>> was;
    for (size_t i = 0; i < ptes.size(); i++)
        if ((md ? ptes[i].md == md : ptes[i].va >= va && ptes[i].va < va + size) && ptes[i].releasedAt == ~0ull) {
            was.push_back({i, ptes[i].releasedAt});
            ptes[i].releasedAt = C.lastSeq;
        }
    return was;
}
static void undo(const std::vector<std::pair<size_t, uint64_t>> &was) { for (auto &w : was) ptes[w.first].releasedAt = w.second; }
static IOReturn gemVa(uint32_t op, uint32_t h, uint64_t va, uint64_t size, uint64_t off = 0) {
    phxn_gem_va v{}; v.handle = h; v.operation = op; v.va_address = va; v.map_size = size; v.offset_in_bo = off;
    IOExternalMethodArguments a; a.structureInput = &v; a.structureInputSize = sizeof v;
    if (op != PHX_AMDGPU_VA_OP_UNMAP)
        return C.doGemVa(&a);
    const size_t n = ptes.size();
    const auto was = letGo(va, size, nullptr);
    const IOReturn r = C.doGemVa(&a);
    if (r != kIOReturnSuccess && ptes.size() == n) undo(was);
    return r;
}
static IOReturn boFree(uint32_t h) {
    uint64_t in[1] = {h};
    IOExternalMethodArguments a; a.scalarInputCount = 1; a.scalarInput = in;
    const size_t n = ptes.size();
    const auto was = letGo(0, 0, C.bos[h].md);
    const IOReturn r = C.doBoFree(&a);
    if (r != kIOReturnSuccess && ptes.size() == n) undo(was);
    return r;
}

#ifdef NO_RELSEQ   // the code before K-12: one phase
static uint64_t relSeqOf(const IOAccelPhxNativeClient::Bo &) { return 0; }
#else
static uint64_t relSeqOf(const IOAccelPhxNativeClient::Bo &b) { return b.relSeq; }
#endif
// progress, after each reap: nothing deferred is left with its seqno retired, and a freed BO's pages go by their bound
struct Live { uint64_t freeSeq, bound; };   // bound: the client's last submission when freeSeq retired; 0 = not yet
static std::map<IOMemoryDescriptor *, Live> live;
static void checkLive() {
    const uint64_t r = gRetired;
    for (int i = 0; i < kMaxMaps; i++)
        if (C.maps[i].used && C.maps[i].unmapSeq && C.maps[i].unmapSeq <= r)
            VIOLATION("unmap at %llu still pending, GPU at %llu", (unsigned long long)C.maps[i].unmapSeq, (unsigned long long)r);
    for (uint32_t h = 1; h < PHXN_MAX_BOS; h++)
        if (C.bos[h].md && C.bos[h].freeSeq && !relSeqOf(C.bos[h]) && C.bos[h].freeSeq <= r)
            VIOLATION("BO %d: free at %llu not cleared, GPU at %llu", C.bos[h].md->id, (unsigned long long)C.bos[h].freeSeq, (unsigned long long)r);
    for (auto it = live.begin(); it != live.end();) {
        if (it->first->released) { it = live.erase(it); continue; }
        if (it->second.bound && r >= it->second.bound)
            VIOLATION("BO %d: pages held, GPU at %llu past their bound %llu", it->first->id, (unsigned long long)r, (unsigned long long)it->second.bound);
        if (!it->second.bound && r >= it->second.freeSeq) it->second.bound = C.lastSeq;
        ++it;
    }
}

int main(int argc, char **argv) {
    const uint64_t seed = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, steps = argc > 2 ? strtoull(argv[2], nullptr, 0) : 2000000;
    rng.seed(seed);
    C.bos = static_cast<IOAccelPhxNativeClient::Bo *>(calloc(PHXN_MAX_BOS, sizeof(IOAccelPhxNativeClient::Bo)));
    C.maps = static_cast<IOAccelPhxNativeClient::Map *>(calloc(kMaxMaps, sizeof(IOAccelPhxNativeClient::Map)));
    C.owner = &G;
    uint64_t creates = 0, frees = 0, released = 0, maps = 0, unmaps = 0, subs = 0, scans = 0, hosts = 0;
    for (step = 0; step < steps && fails < 12; step++) {
        C.reap();   // externalMethod, before every selector
        checkLive();
        const uint32_t h = 1 + rng() % kH;
        switch (rng() % 16) {
        case 0: case 1:   // BO create: doBoCreate's (or doBoImportHost's) bookkeeping, with the real domain and bits
            if (!C.bos[h].md) {
                IOMemoryDescriptor *md = new IOMemoryDescriptor{static_cast<int>(mds.size())};
                mds.push_back(md);
                const uint64_t size = 4096 * (1 + rng() % 4);
                IOAccelPhxNativeClient::Bo b{md, size, PHX_AMDGPU_GEM_DOMAIN_VRAM, 0, nullptr, false};
                switch (rng() % 5) {
                case 0: C.visUsed += size; gBoBytes[0] += size; break;
                case 1: b.bits = PHXN_PLACED_HI_POOL; C.hiUsed += size; gBoBytes[1] += size; break;
                case 2: b.domain = PHX_AMDGPU_GEM_DOMAIN_GTT; C.gttUsed += size; gBoBytes[2] += size; break;
                case 3: b.domain = PHX_AMDGPU_GEM_DOMAIN_GTT; b.host = true; C.hostUsed += size; gBoBytes[3] += size; hosts++; break;
                default:   // a scanout BO (SCAN_REGISTER rebinds it onto a VRAM slot)
                    C.visUsed += size; gBoBytes[0] += size;
                    b.scanSlot = 1; b.scanVram = static_cast<uint64_t>(md->id + 1) << 32; scanVramOf[b.scanVram] = md; scans++;
                }
                C.bos[h] = b; creates++;
            }
            break;
        case 2: case 3: case 4:   // a map: any page-aligned size and offset in the BO, at any page of a 160 KiB window
            if (C.bos[h].md) {
                const uint64_t pages = C.bos[h].size / 4096, n = 1 + rng() % pages, off = (rng() % (pages - n + 1)) * 4096;
                if (gemVa(PHX_AMDGPU_VA_OP_MAP, h, 0x100000 + (rng() % kWin) * 4096, n * 4096, off) == kIOReturnSuccess) maps++;
            }
            break;
        case 5: case 6: {   // unmap one of the BO's maps (its exact VA and size, as RADV does)
            for (int i = 0; i < kMaxMaps; i++)
                if (C.maps[i].used && !C.maps[i].unmapSeq && C.maps[i].handle == h) {
                    if (gemVa(PHX_AMDGPU_VA_OP_UNMAP, h, C.maps[i].va, C.maps[i].size) == kIOReturnSuccess) unmaps++;
                    break;
                }
            break;
        }
        case 7: case 8:
            if (C.findBo(h) && boFree(h) == kIOReturnSuccess) {
                frees++;
                if (C.bos[h].md && C.bos[h].freeSeq) live[C.bos[h].md] = Live{C.bos[h].freeSeq, 0};
            }
            break;
        case 9: case 10: case 11:   // a submission: doSubmit's lastSeq, reaching every BO a PTE points at
            if (C.vmid && inflight.size() < 64) {
                Sub s{++gSeq, {}};
                for (const Pte &p : ptes) s.reach.insert(p.md);
                inflight.push_back(s);
                C.lastSeq = gSeq; subs++;
            }
            break;
        case 12:
            if (rng() % 4 == 0) { hung = !hung; break; }   // the GPU stalls (or resumes) for the waits
            gpuStep();
            break;
        default:
            gpuStep();
        }
        checkDeferred();
    }
    while (gRetired < gSeq) gpuStep();   // the GPU goes idle
    hung = false;
    if (seed & 1) {   // the client keeps calling (reap) until nothing is pending
        for (int i = 0; i < 4; i++) { C.reapedAt = ~0ull; C.reap(); checkLive(); }
        checkDeferred();
        if (C.deferred) VIOLATION("%u still deferred with the GPU idle", C.deferred);
        uint64_t pool[4] = {0, 0, 0, 0};
        for (uint32_t h = 1; h < PHXN_MAX_BOS; h++) {
            const IOAccelPhxNativeClient::Bo &b = C.bos[h];
            if (b.md) pool[b.host ? 3 : b.domain == PHX_AMDGPU_GEM_DOMAIN_GTT ? 2 : (b.bits & PHXN_PLACED_HI_POOL) ? 1 : 0] += b.size;
        }
        const uint64_t used[4] = {C.visUsed, C.hiUsed, C.gttUsed, C.hostUsed};
        for (int i = 0; i < 4; i++)
            if (pool[i] != used[i] || static_cast<SInt64>(pool[i]) != gBoBytes[i])
                VIOLATION("pool %d: live %llu, client %llu, gBoBytes %lld", i, (unsigned long long)pool[i], (unsigned long long)used[i], (long long)gBoBytes[i]);
    } else {   // clientClose: vmidFree waited for lastSeq and zeroed the context's page tables, then freeAll
        ptes.clear();
        C.freeAll();
        for (IOMemoryDescriptor *md : mds)
            if (!md->released) VIOLATION("BO %d never released at close", md->id);
        for (int i = 0; i < 4; i++)
            if (gBoBytes[i]) VIOLATION("pool %d: gBoBytes %lld after close", i, (long long)gBoBytes[i]);
    }
    for (IOMemoryDescriptor *md : mds) released += md->released;
    printf("seed %llu: %llu steps, %llu creates (%llu scanout, %llu host), %llu maps, %llu unmaps, %llu frees, %llu released, "
           "%llu submissions, deferred frees %d unmaps %d remap-waits %d late-releases %d, wait timeouts %d / %d, %s: %s\n",
           (unsigned long long)seed, (unsigned long long)step, (unsigned long long)creates, (unsigned long long)scans,
           (unsigned long long)hosts, (unsigned long long)maps, (unsigned long long)unmaps, (unsigned long long)frees,
           (unsigned long long)released, (unsigned long long)subs, gDeferFrees, gDeferUnmaps, gDeferOverlapWaits, gDeferLateRel,
           gDeferWaitTimeouts, gVmUnmapTimeouts, seed & 1 ? "idle" : "close", fails ? "VIOLATIONS" : "ok");
    return fails ? 1 : 0;
}
