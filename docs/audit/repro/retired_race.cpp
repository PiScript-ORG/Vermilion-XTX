// Host model of PhxBringup::gpuRetiredMask (phx_queue.cpp:24-55) and gpuSubmit's queue bookkeeping (phx_queue.cpp:79-125).
// The reader is the kext's loop verbatim, split at the point where a preemption lets the writer (gpuSubmit under gpuLock)
// retire and append entries. Prints what the reader returns vs. the true global retired value.
#include <cstdint>
#include <cstdio>
struct GpuQueue { bool ready = true, vcn = false; uint64_t fseq[64] = {}, fend[64] = {}; volatile uint32_t head = 0, tail = 0; uint64_t fence = 0; };
static uint64_t gSeq = 0;
static GpuQueue q;
static uint64_t queueFence(const GpuQueue &x) { return x.fence; }
// writer: the gpuSubmit retire loop + append (wptr bookkeeping omitted)
static void submit() {
    const uint64_t done = queueFence(q);
    while (q.head != q.tail && q.fseq[q.head & 63] <= done) q.head++;
    const uint64_t seq = ++gSeq;
    q.fseq[q.tail & 63] = seq;
    q.tail = q.tail + 1;
}
static uint64_t trueRetired() {      // oldest unfinished submission - 1 (what gpuRetired must never exceed)
    for (uint32_t i = q.head; i != q.tail; i++) if (q.fseq[i & 63] > q.fence) return q.fseq[i & 63] - 1;
    return gSeq;
}
int main() {
    // 62 submissions outstanding, the GPU finished the first 12 (fence = 12)
    for (int i = 0; i < 62; i++) submit();
    q.fence = 12;
    // reader (gpuRetiredMask with one queue), first half: r = gSeq; done; head/tail snapshot
    uint64_t r = gSeq;
    const uint64_t done = queueFence(q);
    const uint32_t h0 = q.head, t0 = q.tail;
    // --- reader preempted here; meanwhile the GPU finishes 3 more and other clients submit 14 more ---
    q.fence = 15;
    for (int i = 0; i < 14; i++) submit();
    // reader resumes: the kext's loop body, unchanged
    for (uint32_t i = h0; i != t0; i++) {
        if (q.fseq[i & 63] > done) { if (q.fseq[i & 63] - 1 < r) r = q.fseq[i & 63] - 1; break; }
    }
    printf("reader returned retired=%llu, true retired=%llu (emitted %llu, fence %llu)\n",
           (unsigned long long)r, (unsigned long long)trueRetired(), (unsigned long long)gSeq, (unsigned long long)q.fence);
    printf(r > trueRetired() ? "BUG: reader reports %llu submissions retired that are still running\n" : "ok\n",
           (unsigned long long)(r - trueRetired()));
    return r > trueRetired();
}
