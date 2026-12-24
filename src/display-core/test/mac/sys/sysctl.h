/* SPDX-License-Identifier: MIT */
/* macOS' sysctlbyname, answered by card_sim.cpp */
#ifndef SIM_SYSCTL_H
#define SIM_SYSCTL_H
#include <stddef.h>
#ifdef __cplusplus
extern "C"
#endif
int sysctlbyname(const char *name, void *old, size_t *oldlen, void *new_, size_t newlen);
#endif
