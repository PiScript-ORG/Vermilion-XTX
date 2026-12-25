/* SPDX-License-Identifier: MIT */
/* as much of IOKitLib.h as card_iokit.c uses; card_sim.cpp answers the calls with the kext's own rules. For a Mac target
 * (tools/dev/linux-check/maccheck.sh) also what the programs in tools/phxctl use: declared only. */
#ifndef SIM_IOKITLIB_H
#define SIM_IOKITLIB_H
#include <stddef.h>
#include <stdint.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/vm_types.h>
#else
typedef int kern_return_t;
static inline int mach_task_self(void) { return 0; }
#endif
typedef unsigned io_connect_t, io_service_t;
#define kIOMainPortDefault 0
#define kIOReturnError ((kern_return_t)0xe00002bc)
#define kIOReturnNoDevice ((kern_return_t)0xe00002c0)
#define kIOReturnNotPrivileged ((kern_return_t)0xe00002c1)
#define kIOReturnBadArgument ((kern_return_t)0xe00002c2)
#define kIOReturnExclusiveAccess ((kern_return_t)0xe00002c5)
#define kIOReturnUnsupported ((kern_return_t)0xe00002c7)
#define kIOReturnNotOpen ((kern_return_t)0xe00002cd)
#define kIOReturnNotReady ((kern_return_t)0xe00002d8)
#define kIOReturnNoSpace ((kern_return_t)0xe00002db)
#define kIOReturnNotPermitted ((kern_return_t)0xe00002e2)
#ifdef __cplusplus
extern "C" {
#endif
static inline const char *IOServiceMatching(const char *n) { return n; }
io_service_t IOServiceGetMatchingService(int port, const char *name);
kern_return_t IOServiceOpen(io_service_t s, int task, uint32_t type, io_connect_t *c);
kern_return_t IOServiceClose(io_connect_t c);
static inline void IOObjectRelease(unsigned o) { (void)o; }
const void *IORegistryEntryCreateCFProperty(io_service_t s, const char *key, const void *a, unsigned o);
kern_return_t IOConnectCallMethod(io_connect_t c, uint32_t sel, const uint64_t *in, uint32_t nin, const void *sin, size_t sinsz, uint64_t *out, uint32_t *nout, void *sout, size_t *soutsz);
static inline kern_return_t IOConnectCallScalarMethod(io_connect_t c, uint32_t sel, const uint64_t *in, uint32_t nin, uint64_t *out, uint32_t *nout)
{ return IOConnectCallMethod(c, sel, in, nin, NULL, 0, out, nout, NULL, NULL); }
#ifdef __APPLE__
#define kIOMapAnywhere 1u
kern_return_t IOConnectMapMemory64(io_connect_t c, uint32_t type, task_port_t task, mach_vm_address_t *at, mach_vm_size_t *size, unsigned options);
static inline kern_return_t IOConnectCallStructMethod(io_connect_t c, uint32_t sel, const void *in, size_t n, void *out, size_t *nout)
{ return IOConnectCallMethod(c, sel, NULL, 0, in, n, NULL, NULL, out, nout); }
#endif
#ifdef __cplusplus
}
#endif
#endif
