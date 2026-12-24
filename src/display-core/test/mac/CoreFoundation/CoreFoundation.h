/* SPDX-License-Identifier: MIT */
/* as much of CoreFoundation as card_iokit.c uses, for the test on the simulated card */
#ifndef SIM_CF_H
#define SIM_CF_H
#include <stddef.h>
#include <stdint.h>
typedef const void *CFTypeRef;
typedef const struct sim_cfdata { int type; const uint8_t *b; long n; } *CFDataRef;
#define CFSTR(x) x
#define kCFAllocatorDefault NULL
static inline int CFGetTypeID(CFTypeRef t) { return *(const int *)t; }
static inline int CFDictionaryGetTypeID(void) { return 1; }
static inline int CFDataGetTypeID(void) { return 2; }
#ifdef __cplusplus
extern "C"
#endif
CFDataRef sim_vfct(CFTypeRef dictionary, const char *key);
#define CFDictionaryGetValue(d, k) sim_vfct(d, k)
static inline const uint8_t *CFDataGetBytePtr(CFDataRef d) { return d->b; }
static inline long CFDataGetLength(CFDataRef d) { return d->n; }
static inline void CFRelease(CFTypeRef t) { (void)t; }
#endif
