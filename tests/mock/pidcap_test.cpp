// SPDX-License-Identifier: MIT
// pidcap_test.cpp (audit K-06): the per-process wired-memory table (phxPidAttach / Detach / Charge / Uncharge),
// extracted from src/vermilion-boot/phx_globals.cpp by pidcap_test.sh into pidcap_fn.inc, against a random model.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
typedef int32_t SInt32;
struct IOLock { int held; };
static IOLock gTheLock;
static void IOLockLock(IOLock *l) { if (l->held++) { puts("FAIL: lock taken twice"); exit(1); } }
static void IOLockUnlock(IOLock *l) { if (!l->held--) { puts("FAIL: unlock of a free lock"); exit(1); } }
static void OSIncrementAtomic(volatile SInt32 *p) { ++*p; }
static uint64_t max_mem = 32ull << 30;
#include "pidcap_fn.inc"
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); puts(""); } } while (0)
int main() {
    gPidLock = &gTheLock;
    const uint64_t cap = phxPidCap();
    CHECK(cap == 12ull << 30, "cap %llu, not 3/8 of 32 GiB", (unsigned long long)cap);
    // two connections of one process share one slot and one budget
    int a = phxPidAttach(100), b = phxPidAttach(100), c = phxPidAttach(200);
    CHECK(a >= 0 && a == b && c >= 0 && c != a, "slots %d %d %d", a, b, c);
    CHECK(phxPidCharge(a, cap - 4096), "charge below the cap");
    CHECK(!phxPidCharge(b, 8192), "the same process past its cap through another connection");
    CHECK(phxPidCharge(b, 4096), "exactly up to the cap");
    CHECK(!phxPidCharge(a, 1), "one byte past the cap");
    phxPidUncharge(a, 4096);
    CHECK(phxPidCharge(c, cap), "another process has its own budget");
    CHECK(!phxPidCharge(a, ~0ull), "an overflowing size");
    phxPidUncharge(b, cap - 4096);
    CHECK(phxPidCharge(a, cap), "the whole cap after the release");
    // a process whose connections closed with BOs still charged (a busy close leaks them) keeps its slot
    phxPidDetach(a); phxPidDetach(b);
    { const int o = phxPidAttach(300);
      CHECK(o >= 0 && o != a, "another process does not get a slot that still holds leaked bytes (%d)", o); phxPidDetach(o); }
    CHECK(phxPidAttach(100) == a, "the slot with leaked bytes is the process's again");
    phxPidDetach(a);
    phxPidUncharge(a, cap); phxPidUncharge(c, cap); phxPidDetach(c);
    // the table: kPidSlots processes at most, a free slot reused
    int got = 0;
    for (int p = 1000; p < 1000 + static_cast<int>(kPidSlots); p++) got += phxPidAttach(p) >= 0;
    CHECK(got == static_cast<int>(kPidSlots), "%d of %u slots", got, kPidSlots);
    CHECK(phxPidAttach(5000) < 0 && gPidSlotsFull == 1, "a full table refuses (counted)");
    int s = -1; for (uint32_t i = 0; i < kPidSlots; i++) if (gPidUse[i].pid == 1005) s = static_cast<int>(i);
    phxPidDetach(s);
    CHECK(phxPidAttach(5000) == s, "a slot with no connection and no bytes is reused");
    for (uint32_t i = 0; i < kPidSlots; i++) gPidUse[i] = PhxPidUse{0, 0, 0};
    // random model: per process, the charged bytes never pass the cap and equal the model's
    srand(7);
    std::map<int, uint64_t> model; std::map<int, int> slot;
    for (int i = 0; i < 200000; i++) {
        const int p = 1 + rand() % 20;
        if (!slot.count(p)) { slot[p] = phxPidAttach(p); }
        const uint64_t sz = static_cast<uint64_t>(1 + rand() % 4096) << 20;
        if (rand() % 2) {
            const bool ok = phxPidCharge(slot[p], sz), want = model[p] + sz <= cap;
            if (ok != want) { CHECK(false, "charge %llu at %llu: %d, model %d", (unsigned long long)sz, (unsigned long long)model[p], ok, want); break; }
            if (ok) model[p] += sz;
        } else if (model[p]) {
            const uint64_t r = model[p] < sz ? model[p] : sz;
            phxPidUncharge(slot[p], r); model[p] -= r;
        }
        if (gPidUse[slot[p]].bytes != model[p] || gPidUse[slot[p]].bytes > cap) { CHECK(false, "bytes %llu, model %llu", (unsigned long long)gPidUse[slot[p]].bytes, (unsigned long long)model[p]); break; }
    }
    checks++;
    CHECK(gTheLock.held == 0, "lock left held");
    printf("RESULT: %d passed, %d failed\n", checks - fails, fails);
    return fails ? 1 : 0;
}
