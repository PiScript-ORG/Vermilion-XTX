// SPDX-License-Identifier: MIT
/* test_cache_check.c - src/metal-plugin/nvmtl_cache_check.h: whole shader cache files pass, cut and zeroed ones do not.
   Any machine:
     cc -Wall -Wextra -o /tmp/test_cache_check tests/plugin/test_cache_check.c && /tmp/test_cache_check [FILE.ll|FILE.spv ...]
   The files named are taken as whole; every one is then cut at many places and has its tail zeroed. */
#include "../../src/metal-plugin/nvmtl_cache_check.h"
#include <stdio.h>
#include <stdlib.h>

static int fails, checks;
static void arm(const char *what, int ok) { checks++; if (!ok) { fails++; printf("FAIL  %s\n", what); } }

static int whole(const char *name, const void *p, size_t n)
{
    const size_t l = strlen(name);
    return l > 4 && !strcmp(name + l - 4, ".spv") ? nvmtl_spirv_whole(p, n) : nvmtl_ll_whole(p, n);
}
/* Cuts and zeroes a whole file at many places: how many of them still pass. */
static unsigned survivors(const char *name, const uint8_t *p, size_t n, unsigned *tried)
{
    unsigned left = 0;
    uint8_t *z = malloc(n);
    for (size_t at = 1; at < n; at += n > 60000 ? 997 : n > 4000 ? 61 : 1) {
        left += (unsigned)whole(name, p, at); (*tried)++;
        memcpy(z, p, at); memset(z + at, 0, n - at);
        if (memcmp(z, p, n)) { left += (unsigned)whole(name, z, n); (*tried)++; }   /* a tail that was zero anyway is no damage */
    }
    free(z);
    return left;
}

int main(int argc, char **argv)
{
    /* a module with one empty function: header, OpTypeVoid, OpTypeFunction, OpFunction, OpLabel, OpReturn, OpFunctionEnd */
    const uint32_t spv[] = { 0x07230203, 0x00010500, 0, 5, 0, (2u << 16) | 19, 1, (3u << 16) | 33, 2, 1,
                             (5u << 16) | 54, 1, 3, 0, 2, (2u << 16) | 248, 4, (1u << 16) | 253, (1u << 16) | 56 };
    unsigned tried = 0;
    arm("a whole SPIR-V module passes", nvmtl_spirv_whole(spv, sizeof spv));
    arm("no cut or zeroed one does", survivors("x.spv", (const uint8_t *)spv, sizeof spv, &tried) == 0);
    uint32_t bad[sizeof spv / 4]; memcpy(bad, spv, sizeof spv); bad[0] = 0x03022307;
    arm("another magic number does not", !nvmtl_spirv_whole(bad, sizeof bad));
    arm("nor does nothing at all", !nvmtl_spirv_whole(NULL, 0) && !nvmtl_spirv_whole(spv, 0) && !nvmtl_ll_whole(NULL, 0) && !nvmtl_ll_whole("", 0));

    const char ll[] = "define void @k(i32 %a) #0 {\n  ret void\n}\n\nattributes #0 = { nounwind }\n\n!air.kernel = !{!0}\n\n"
                      "!0 = !{ptr @k, !1, !2}\n!1 = !{}\n!2 = !{!3}\n!3 = !{i32 0, !\"air.buffer\", !\"wow!\"}\n";
    arm("a whole LLVM text passes", nvmtl_ll_whole(ll, sizeof ll - 1));
    arm("no cut or zeroed one does", survivors("x.ll", (const uint8_t *)ll, sizeof ll - 1, &tried) == 0);

    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb"); if (!f) { perror(argv[i]); return 2; }
        fseek(f, 0, SEEK_END); const size_t n = (size_t)ftell(f); rewind(f);
        uint8_t *p = malloc(n ? n : 1); if (fread(p, 1, n, f) != n) return 2; fclose(f);
        char what[1200]; unsigned t = 0;
        snprintf(what, sizeof what, "whole: %s", argv[i]); arm(what, whole(argv[i], p, n));
        const unsigned left = survivors(argv[i], p, n, &t); tried += t;
        snprintf(what, sizeof what, "%u of %u damaged copies pass: %s", left, t, argv[i]); arm(what, left == 0);
        free(p);
    }
    printf("test_cache_check: %d checks, %d failures, %u damaged copies\n", checks, fails, tried);
    return fails != 0;
}
