// SPDX-License-Identifier: MIT
// Stand-in for Apple's IOKitLib.h with the few calls tools/phxctl/*.c make. fakecard.cpp answers them; no kext, no card.
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __APPLE__
#include <mach/mach.h>
#else
typedef int kern_return_t;
typedef unsigned int mach_port_t;
#define mach_task_self() 0u
#endif
typedef mach_port_t io_object_t, io_service_t, io_connect_t;
typedef const void *CFMutableDictionaryRef_;
#define kIOMainPortDefault 0u
#define FAKE_IORETURN(e) ((kern_return_t)(0xe0000000u | (e)))   // IOReturn.h: sys_iokit | sub_iokit_common | e
#define kIOReturnSuccess 0
#define kIOReturnError FAKE_IORETURN(0x2bc)
#define kIOReturnNotPrivileged FAKE_IORETURN(0x2c1)
#define kIOReturnBadArgument FAKE_IORETURN(0x2c2)
#define kIOReturnUnsupported FAKE_IORETURN(0x2c7)
#define kIOReturnBusy FAKE_IORETURN(0x2d5)
#define kIOReturnTimeout FAKE_IORETURN(0x2d6)
#define kIOReturnNotReady FAKE_IORETURN(0x2d8)
#define kIOReturnNotPermitted FAKE_IORETURN(0x2e2)
#define kIOReturnNotResponding FAKE_IORETURN(0x2ed)
#ifdef __cplusplus
extern "C" {
#endif
CFMutableDictionaryRef_ IOServiceMatching(const char *name);
io_service_t IOServiceGetMatchingService(mach_port_t port, CFMutableDictionaryRef_ match);
kern_return_t IOServiceOpen(io_service_t svc, mach_port_t task, uint32_t type, io_connect_t *conn);
kern_return_t IOServiceClose(io_connect_t conn);
kern_return_t IOObjectRelease(io_object_t o);
kern_return_t IOConnectCallMethod(io_connect_t conn, uint32_t sel, const uint64_t *in, uint32_t nin, const void *sin, size_t sinsz,
                                  uint64_t *out, uint32_t *nout, void *sout, size_t *soutsz);
kern_return_t IOConnectCallScalarMethod(io_connect_t conn, uint32_t sel, const uint64_t *in, uint32_t nin, uint64_t *out, uint32_t *nout);
// for phxctl.c's PHX_* macros (fakecard.sh fc_build): files of the fake world, its clock and its waits
const char *fc_path(const char *name);
void fc_nap(unsigned ms);
uint64_t fc_now(void);
#ifdef __cplusplus
}
#endif
