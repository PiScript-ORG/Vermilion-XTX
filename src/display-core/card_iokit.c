/* SPDX-License-Identifier: MIT */
/* card_iokit.c: struct card on macOS: the user client of the boot kext (PhxNativeABI.h; root, and the boot-arg phxdebug=1) */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <assert.h>	/* the ABI header is C++ too */
#include "../vermilion-boot/PhxNativeABI.h"
#include "card.h"
#include "vbios.h"

enum { OPEN = 1, WRITE, COMMAND, MEMORY, WATERMARKS, LIT, CLOSE, DARK };	/* PhxDisplaySession.h Op */
static io_connect_t conn;

static int door(uint64_t op, uint64_t a, uint64_t b, const void *bytes, size_t n, uint64_t out[4])
{
	const uint64_t in[3] = {op, a, b};
	uint32_t k = 4;
	const kern_return_t kr = IOConnectCallMethod(conn, PHXN_SEL_DISPLAY, in, 3, bytes, n, out, &k, NULL, NULL);

	return kr == kIOReturnNoSpace ? ENOSPC : (int)kr;
}
static int c_open(uint64_t *mc, uint64_t *off, uint64_t *size, uint64_t *window)
{
	io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PhxBringup"));
	uint64_t o[4] = {0};
	const uint64_t hello[2] = {PHXN_ABI_VERSION, 0};
	uint32_t k = 4;
	int e;

	if (!s)
		return (int)kIOReturnNoDevice;
	e = (int)IOServiceOpen(s, mach_task_self(), PHXN_UC_TYPE, &conn);
	IOObjectRelease(s);
	if (e || (e = (int)IOConnectCallScalarMethod(conn, PHXN_SEL_HELLO, hello, 2, o, &k)))
		return e;
	e = door(OPEN, 0, 0, NULL, 0, o);
	*mc = o[0]; *off = o[1]; *size = o[2]; *window = (o[3] >> 32) << 20;
	return e ? e : (uint32_t)o[3] == 1 ? 0 : (int)kIOReturnUnsupported;
}
static uint32_t c_read(uint32_t reg)
{
	const uint64_t in[3] = {reg, 1, 0xFFFFFFFFull};
	uint32_t v = 0xFFFFFFFFu;
	size_t n = 4;

	return IOConnectCallMethod(conn, PHXN_SEL_READREGS, in, 3, NULL, 0, NULL, NULL, &v, &n) ? 0xFFFFFFFFu : v;
}
static int c_write(uint32_t reg, uint32_t v) { uint64_t o[4]; return door(WRITE, reg, v, NULL, 0, o); }
static int c_command(const uint32_t w[16], uint64_t *off) { uint64_t o[4] = {0}; const int e = door(COMMAND, 0, 0, w, 64, o); *off = o[0]; return e; }
static int c_memory(uint64_t off, const void *p, uint32_t n) { uint64_t o[4]; return door(MEMORY, off, 0, p, n, o); }
static int c_watermarks(const void *p, uint32_t n) { uint64_t o[4]; return door(WATERMARKS, 0, 0, p, n, o); }
static int c_dark(uint64_t off, uint64_t n)
{
	uint64_t o[4];

	for (uint64_t at = 0; at < n; at += 1 << 20) {	/* a megabyte a call: the door is locked during one */
		const int e = door(DARK, off + at, n - at < 1 << 20 ? n - at : 1 << 20, NULL, 0, o);
		if (e)
			return e;
	}
	return 0;
}
static int c_lit(const void *t, uint32_t n) { uint64_t o[4]; return door(LIT, 0, 0, t, n, o); }
static int c_vram_read(uint64_t off, uint32_t *w, uint32_t n)
{
	const uint64_t in[2] = {off, n};
	size_t bytes = 4 * (size_t)n;

	return (int)IOConnectCallMethod(conn, PHXN_SEL_DBG_VRAM_READ, in, 2, NULL, 0, NULL, NULL, w, &bytes);
}
static int c_dal(uint32_t id, uint32_t arg, uint32_t *answer, uint32_t *after)
{
	const uint64_t in[2] = {0x10000u | id, arg};
	uint64_t o[2] = {0};
	uint32_t k = 2;
	const kern_return_t kr = IOConnectCallScalarMethod(conn, PHXN_SEL_DBG_SMU, in, 2, o, &k);

	*answer = (uint32_t)o[0]; *after = (uint32_t)o[1];
	return (int)kr;
}
static int c_firmware(uint32_t type, const void *bytes, uint32_t n)
{
	const uint8_t *p = bytes;

	for (uint32_t at = 0; at < n; at += 4096) {
		const uint64_t in[1] = {at};
		const kern_return_t kr = IOConnectCallMethod(conn, PHXN_SEL_DBG_FW_STAGE, in, 1, p + at, n - at < 4096 ? n - at : 4096, NULL, NULL, NULL, NULL);
		if (kr)
			return (int)kr;
	}
	const uint64_t in[3] = {type, 0, n};
	uint64_t o[4] = {0};
	uint32_t k = 4;
	const kern_return_t kr = IOConnectCallScalarMethod(conn, PHXN_SEL_DBG_PSP_LOADIPFW, in, 3, o, &k);
	return kr ? (int)kr : o[0] ? (int)kIOReturnError : 0;	/* what the security processor said */
}
static int c_heads(void)	/* what the accelerator kext needs to be told: debug.phxheads (docs/INSTALL.md 7.3) */
{
	int v = 1, have = 0;
	size_t n = sizeof(have);

	sysctlbyname("debug.phxheads", NULL, NULL, &v, sizeof(v));
	return sysctlbyname("debug.phxheads", &have, &n, NULL, 0) ? -1 : have;
}
static void c_close(void)
{
	uint64_t o[4];

	if (conn) {
		door(CLOSE, 0, 0, NULL, 0, o);
		IOServiceClose(conn);
		conn = 0;
	}
}
static const char *c_error(int e)
{
	static char b[48];

	switch ((kern_return_t)e) {
	case kIOReturnNoDevice: return "it is not loaded";
	case kIOReturnNotPrivileged: return "not run as root";
	case kIOReturnUnsupported: return "the boot-arg phxdebug=1 is missing, or an older build of it";
	case kIOReturnNotReady: return "the card is not started, or its protected memory is not where Linux puts it";
	case kIOReturnNotPermitted: return "refused: sysctl debug.phxdisplays debug.phxregguard";
	case kIOReturnExclusiveAccess: return "another program has it";
	}
	snprintf(b, sizeof(b), "error 0x%08x", (unsigned)e);
	return b;
}
/* the VFCT table as macOS keeps it in the registry */
static uint8_t *c_vbios(size_t *n)
{
	io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleACPIPlatformExpert"));
	CFTypeRef all = s ? IORegistryEntryCreateCFProperty(s, CFSTR("ACPI Tables"), kCFAllocatorDefault, 0) : NULL;
	CFDataRef d = all && CFGetTypeID(all) == CFDictionaryGetTypeID() ? CFDictionaryGetValue(all, CFSTR("VFCT")) : NULL;
	uint8_t *copy = NULL;

	if (d && CFGetTypeID(d) == CFDataGetTypeID()) {
		const uint8_t *b = vfct_image(CFDataGetBytePtr(d), (size_t)CFDataGetLength(d), n);
		if (b && (copy = malloc(*n)))
			memcpy(copy, b, *n);
	}
	if (all) CFRelease(all);
	if (s) IOObjectRelease(s);
	return copy;
}
static const struct card iokit = {.real_time = true, .open = c_open, .read = c_read, .write = c_write, .command = c_command, .memory = c_memory, .watermarks = c_watermarks,
	.vram_read = c_vram_read, .dal = c_dal, .firmware = c_firmware, .dark = c_dark, .lit = c_lit, .heads = c_heads, .close = c_close, .error = c_error, .vbios = c_vbios};
const struct card *card = &iokit;
