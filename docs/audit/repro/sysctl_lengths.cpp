// Worst-case output length of the kext's fixed-buffer sysctl formatters (format strings copied verbatim), with the widest
// values each argument type can take. A result >= the buffer means SYSCTL_OUT(req, b, len + 1) reads past it, and for the
// appending formatters that `sizeof b - o` wraps.
#include <climits>
#include <cstdio>
#include <cstring>
int main() {
    char big[65536];
    const long long L = LLONG_MIN; const int I = INT_MIN; const unsigned U = UINT_MAX; const unsigned long long LLU = ULLONG_MAX;
    int n;
    // phx_sysctl.cpp:349 phxWaitStatSysctl, char b[384]
    n = snprintf(big, sizeof big, "wait_irq %d (active %d); sleeps %lld irq wakes %lld deadline wakes %lld (fence already done %lld) self wakes %lld; filter->waiter latency avg %lld ns max %lld ns",
                 I, 1, L, L, L, L, L, L, L);
    printf("phxwait_stat        buf 384  worst %d\n", n);
    // phx_sysctl.cpp:315-322 phxWaitLatSysctl, char b[1024] (appending)
    {
        int o = snprintf(big, sizeof big, "waits done in spin %lld", L);
        for (unsigned m = 0; m < 2; m++) {
            o += snprintf(big + o, sizeof big - o, "\n%s: slept %lld, measured %lld avg %lld us, no stamp %lld, before stamp %lld; us<=", m ? "irq" : "timed", L, L, L, L, L);
            const unsigned edges[] = {5, 10, 25, 50, 100, 200, 500, 1000, 2000};
            for (unsigned k = 0; k < 9; k++) o += snprintf(big + o, sizeof big - o, " %u:%lld", edges[k], L);
            o += snprintf(big + o, sizeof big - o, " more:%lld", L);
        }
        printf("phxwait_lat         buf 1024 worst %d\n", o);
    }
    // phx_vm.cpp:467 faultDefStat first part + page part, char b[640] (phx_sysctl.cpp:237)
    {
        int o = snprintf(big, sizeof big, "faultdef %d last err %d (%s); on %u off %u kept %u; CNTL 0x%08x DEFAULT_ADDR 0x%x_%08x (pa 0x%llx); "
                     "fault STATUS 0x%08x (VMID %u CID %u RW %u mapping %u perm 0x%x walker %u more %u) ADDR 0x%x_%08x (VA 0x%llx); "
                     "GRBM_STATUS 0x%08x (GUI_ACTIVE %u); flush ack timeouts %u max %u us; ",
                     I, I, "page allocation failed", U, U, U, U, U, U, LLU, U, 15u, 511u, 1u, 1u, 15u, 7u, 1u, U, U, LLU, U, 1u, U, U);
        o += snprintf(big + o, sizeof big - o, "page pa 0x%llx fill 0x%08x: %u dwords != fill, first at +0x%x = 0x%08x", LLU, U, 1024u, 0xffcu, U);
        printf("phxfaultdef_stat    buf 640  worst %d (realistic values: see below)\n", o);
        o = snprintf(big, sizeof big, "faultdef %d last err %d (%s); on %u off %u kept %u; CNTL 0x%08x DEFAULT_ADDR 0x%x_%08x (pa 0x%llx); "
                     "fault STATUS 0x%08x (VMID %u CID %u RW %u mapping %u perm 0x%x walker %u more %u) ADDR 0x%x_%08x (VA 0x%llx); "
                     "GRBM_STATUS 0x%08x (GUI_ACTIVE %u); flush ack timeouts %u max %u us; ",
                     1, 0, "ok", 100u, 100u, 10u, 0x1ffeu, 0xfu, 0xffffffffu, 0xfffffffff000ull, 0xffffffffu, 15u, 511u, 1u, 1u, 15u, 7u, 1u, 0xfu, 0xffffffffu, 0xfffffffff000ull, 0xffffffffu, 1u, 10000u, 100000u);
        o += snprintf(big + o, sizeof big - o, "page pa 0x%llx fill 0x%08x: %u dwords != fill, first at +0x%x = 0x%08x", 0x7ffffffff000ull, U, 1024u, 0xffcu, U);
        printf("phxfaultdef_stat    buf 640  realistic max %d\n", o);
    }
    // phx_vcn_mmhub.cpp:196 mmvmStat, char b[640]
    {
        int o = snprintf(big, sizeof big, "mmvm %d bad 0x%x; MX_L1_TLB_CNTL 0x%08x L2_CNTL 0x%08x L2_CNTL3 0x%08x L2_STATUS 0x%08x; fault status 0x%08x addr 0x%x_%08x; flushes %u timeouts %u max %u us; vcn submits %lld; ctx:",
                         I, U, U, U, U, U, U, U, U, U, U, U, L);
        for (unsigned v = 8; v < 16; v++) o += snprintf(big + o, sizeof big - o, " %u:%08x/%08x(gc %08x)", v, U, U, U);
        printf("phxmmvm_stat        buf 640  worst %d\n", o);
    }
    // phx_ih_irq.cpp:218 irqStat, char b[512]
    n = snprintf(big, sizeof big, "irq %d index %d storm %d; msi %lld spurious %lld drain passes %lld; IVs %lld eop %lld other %lld overflow %lld last seq 0x%x; MSI cap 0x%x ctl 0x%04x; IH_RB_CNTL 0x%08x rptr 0x%x wptr 0x%x",
                 I, I, I, L, L, L, L, L, L, L, U, 255u, 0xffffu, U, U, U);
    printf("phxirq_stat         buf 512  worst %d\n", n);
    // phx_vcn_mmhub.cpp:93 vcnStat, char b[512]
    n = snprintf(big, sizeof big, "vcn %d stuck %d (times %d) queue %d; wptr 0x%x; tests ok %u fail %u last %u us; last err %u; UVD_POWER_STATUS 0x%08x UVD_STATUS 0x%08x RB_ENABLE 0x%08x RB_BASE 0x%x_%08x RB_SIZE 0x%x RPTR 0x%x WPTR 0x%x; fence 0x%x",
                 I, I, I, 1, U, U, U, U, U, U, U, U, U, U, U, U, U, U);
    printf("phxvcn_stat         buf 512  worst %d\n", n);
    // phx_ih_irq.cpp:98 ihStat, char b[1024]
    {
        int o = snprintf(big, sizeof big, "IH on %s 0x%llx IH_RB_CNTL 0x%08x wptr wb 0x%x mmio 0x%x rptr 0x%x status 0x%08x rb_status 0x%08x; IVs %lld eop %lld other %lld overflow %lld; CP_INT_CNTL_RING0 0x%08x ME1_PIPE0 0x%08x eopirq %d; last IV %08x %08x %08x %08x %08x %08x %08x %08x; by client:src",
                         "sysmem", LLU, U, U, U, U, U, U, L, L, L, L, U, U, I, U, U, U, U, U, U, U, U);
        for (unsigned k = 0; k < 16; k++) o += snprintf(big + o, sizeof big - o, " %02x:%02x=%u", 255u, 255u, U);
        printf("phxih_stat          buf 1024 worst %d\n", o);
    }
    return 0;
}
