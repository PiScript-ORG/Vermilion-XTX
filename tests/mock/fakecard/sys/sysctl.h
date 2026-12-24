// SPDX-License-Identifier: MIT
// Linux has no <sys/sysctl.h>; on a Mac this is the real one.
#pragma once
#ifdef __APPLE__
#include_next <sys/sysctl.h>
#else
#include <stddef.h>
#ifdef __cplusplus
extern "C"
#endif
int sysctlbyname(const char *name, void *old, size_t *oldlen, void *neu, size_t neulen);
#endif
