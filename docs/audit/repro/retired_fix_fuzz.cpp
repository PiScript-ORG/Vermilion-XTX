// Randomized interleaving check of gpuRetiredMask, original vs fixed. The reader is a step machine: every shared load is a
// step, and between any two steps the writer (gpuSubmit's retire+append, under gpuLock) or the GPU (fence advance) may run.
// Invariant: the value returned never exceeds the true retired value at the moment of return.
#include <cstdint>
#include <cstdio>
#include <random>
struct Q { uint64_t fseq[64] = {}; uint32_t head = 0, tail = 0; uint64_t fence = 0; };
static Q q; static uint64_t gSeq = 0;
static void submit() {                     // phx_queue.cpp gpuSubmit: retire, then append if the history has room
    while (q.head != q.tail && q.fseq[q.head & 63] <= q.fence) q.head++;
    if (q.tail - q.head >= 63) return;       // the kext would wait (spin); here: try later
    const uint64_t s = ++gSeq; q.fseq[q.tail & 63] = s; q.tail++;
}
static void gpuStep() { if (q.fence < gSeq) q.fence++; }   // the GPU finishes the oldest submission
static uint64_t trueRetired() {
    for (uint32_t i = q.head; i != q.tail; i++) if (q.fseq[i & 63] > q.fence) return q.fseq[i & 63] - 1;
    return gSeq;
}
template <class Sched> uint64_t readerOrig(Sched yield) {   // phx_queue.cpp:24-55, one queue, not VCN
    uint64_t r = gSeq; yield();
    const uint64_t done = q.fence; yield();
    const uint32_t tail = q.tail; yield();
    uint32_t i = q.head; yield();
    for (uint64_t guard = 0; i != tail && guard < 70; i++, guard++) {
        const uint64_t s = q.fseq[i & 63]; yield();
        if (s > done) { if (s - 1 < r) r = s - 1; break; }
    }
    return r;
}
template <class Sched> uint64_t readerFixed(Sched yield) {  // the proposed fix
    const uint64_t emitted = gSeq; uint64_t r = emitted; yield();
    const uint64_t done = q.fence; yield();
    const uint32_t head = q.head; yield();
    const uint32_t tail = q.tail; yield();
    const uint32_t n = tail - head;
    for (uint32_t k = 0; k < n && k < 64; k++) {
        const uint64_t s = q.fseq[(head + k) & 63]; yield();
        if (s > emitted) continue;          // slot reused after the scan began: its entry had retired
        if (s > done) { if (s - 1 < r) r = s - 1; break; }
    }
    return r;
}
int main() {
    for (int variant = 0; variant < 2; variant++) {
        std::mt19937_64 rng(98765 + variant);
        uint64_t bad = 0, runs = 0, worst = 0;
        for (int trial = 0; trial < 2000000; trial++) {
            q = Q{}; gSeq = 0;
            const int pre = rng() % 70;
            for (int k = 0; k < pre; k++) { submit(); if (rng() % 3 == 0) gpuStep(); }
            const int pWriter = 1 + rng() % 40;   // per step: chance in 100 that other threads run in between
            auto yield = [&] {
                while (rng() % 100 < (uint64_t)pWriter) { if (rng() % 2) submit(); else gpuStep(); }
                if (rng() % 50 == 0) {   // the reader is preempted: other clients submit and the GPU retires meanwhile
                    const int burst = rng() % 300;
                    for (int b = 0; b < burst; b++) { if (rng() % 2) submit(); else gpuStep(); }
                }
            };
            const uint64_t r = variant ? readerFixed(yield) : readerOrig(yield);
            const uint64_t t = trueRetired();
            runs++;
            if (r > t) { bad++; if (r - t > worst) worst = r - t; }
        }
        printf("%s: %llu of %llu reads over-reported retirement (worst by %llu submissions)\n", variant ? "fixed   " : "original",
               (unsigned long long)bad, (unsigned long long)runs, (unsigned long long)worst);
    }
}
