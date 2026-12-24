// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Our code (Vermilion): is a file of the shader cache whole? A power cut or a panic can leave one that is cut short or
   ends in zeros, and every later process would trust it: a wrong shader for good, for WindowServer a desktop that does not
   come up any more until somebody deletes the cache. A file that fails is translated again and replaced. The files keep
   their format. Pure C, so tests/plugin/test_cache_check.c runs it on any machine. (NullMoth 3.0 closes the same gap with a
   footer in every file, nvmtl_cache_file.h.) */
#ifndef NVMTL_CACHE_CHECK_H
#define NVMTL_CACHE_CHECK_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* SPIR-V: the header, then instructions that follow each other to the last byte, the last one an OpFunctionEnd. A cut
   leaves an instruction without its end or a function without its OpFunctionEnd, zeros an instruction of length 0. */
static inline int nvmtl_spirv_whole(const void *data, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t w, op = 0;
    if (!p || bytes < 20 || bytes % 4) return 0;
    memcpy(&w, p, 4);
    if (w != 0x07230203u) return 0;
    for (size_t at = 20; at < bytes; at += (size_t)(w >> 16) * 4) {
        memcpy(&w, p + at, 4);
        op = w & 0xffffu;
        if (!(w >> 16) || (size_t)(w >> 16) * 4 > bytes - at) return 0;
    }
    return op == 56;   /* OpFunctionEnd */
}

/* LLVM text as LLVMPrintModuleToString writes it, of an AIR module: it ends with the numbered metadata, "!N = ...", each
   number mentioned earlier in the text. So a text that is cut has no newline at its end, ends in something else, or
   mentions a number that it does not define any more. */
static inline int nvmtl_ll_whole(const char *t, size_t n)
{
    if (!t || n < 2 || t[n - 1] != '\n' || memchr(t, 0, n)) return 0;
    size_t at = n - 1;
    while (at && t[at - 1] != '\n') at--;
    if (t[at] != '!') return 0;
    unsigned long last = 0, most = 0;
    size_t i = at + 1;
    if (i >= n || t[i] < '0' || t[i] > '9') return 0;
    for (; i < n && t[i] >= '0' && t[i] <= '9'; i++) last = last * 10 + (unsigned long)(t[i] - '0');
    if (n - i < 3 || memcmp(t + i, " = ", 3)) return 0;
    for (const char *p = t, *end = t + n; (p = (const char *)memchr(p, '!', (size_t)(end - p))) != NULL;) {
        unsigned long k = 0; int digits = 0;
        for (p++; p < end && *p >= '0' && *p <= '9' && digits < 9; p++, digits++) k = k * 10 + (unsigned long)(*p - '0');
        if (digits && k > most) most = k;
    }
    return most == last;
}
#endif
