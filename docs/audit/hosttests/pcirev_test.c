/* host test of patch 0018's acd_iokit_pci_revision() + acd_canned_device() (mesa-darwin working tree), with stand-in
 * IOKit / CoreFoundation: checks the byte it takes, every reference it must release, and the selection + caching. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned int io_service_t, io_registry_entry_t, mach_port_t, IOOptionBits; typedef const void *CFTypeRef;
typedef struct fdata { int tid; long len; unsigned char b[8]; } *CFDataRef; typedef const char *CFStringRef; typedef void *CFAllocatorRef;
typedef void *CFMutableDictionaryRef;
#define kIOMainPortDefault 0
#define kIOServicePlane "IOService"
#define kIORegistryIterateRecursively 1
#define kIORegistryIterateParents 2
#define kCFAllocatorDefault NULL
#define CFSTR(s) (s)
static int g_svc, g_prop, g_opts_ok, svc_rel, cf_rel; static unsigned char g_rev = 0xC8; static int g_type_ok = 1, g_len = 4;
static struct fdata the_data;
CFMutableDictionaryRef IOServiceMatching(const char *n) { return strcmp(n, "PhxBringup") ? NULL : (void *)1; }
io_service_t IOServiceGetMatchingService(mach_port_t p, CFMutableDictionaryRef m) { (void)p; return m && g_svc ? 42 : 0; }
CFTypeRef IORegistryEntrySearchCFProperty(io_registry_entry_t e, const char *plane, CFStringRef key, CFAllocatorRef a, IOOptionBits o) {
   (void)a; g_opts_ok = e == 42 && !strcmp(plane, "IOService") && !strcmp(key, "revision-id") && o == 3;
   if (!g_prop) return NULL; the_data.tid = g_type_ok ? 7 : 8; the_data.len = g_len; memset(the_data.b, 0, 8); the_data.b[0] = g_rev; return &the_data; }
long CFGetTypeID(CFTypeRef p) { return ((const struct fdata *)p)->tid; } long CFDataGetTypeID(void) { return 7; }
long CFDataGetLength(CFDataRef d) { return d->len; } const unsigned char *CFDataGetBytePtr(CFDataRef d) { return d->b; }
void CFRelease(CFTypeRef p) { (void)p; cf_rel++; } int IOObjectRelease(io_service_t s) { (void)s; svc_rel++; return 0; }
#define ACD_SERVICE_PHOENIX "PhxBringup"
/* ---- verbatim from src/amd/common/darwin/ac_darwin_iokit.c (patch 0018) ---- */
#include "pcirev_fn.inc"
/* ---- acd_canned_device from ac_darwin_drm.c (patch 0018), find_canned stubbed ---- */
static const char *picked;
static const void *find_canned(const char *n) { picked = n; return n; }
static int pci_calls; static int counted_rev(void) { pci_calls++; return acd_iokit_pci_revision(); }
#define acd_iokit_pci_revision counted_rev
#define p_atomic_read(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define p_atomic_set(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#include "canned_fn.inc"
#undef acd_iokit_pci_revision
int main(void) {
   int fail = 0;
#define CHK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fail++; } } while (0)
   g_svc = 0; svc_rel = cf_rel = 0; CHK(acd_iokit_pci_revision() == -1 && svc_rel == 0);                 /* no PhxBringup */
   g_svc = 1; g_prop = 0; svc_rel = cf_rel = 0; CHK(acd_iokit_pci_revision() == -1 && svc_rel == 1 && cf_rel == 0 && g_opts_ok);
   g_prop = 1; g_rev = 0xC8; svc_rel = cf_rel = 0; CHK(acd_iokit_pci_revision() == 0xC8 && svc_rel == 1 && cf_rel == 1);
   g_rev = 0xCC; CHK(acd_iokit_pci_revision() == 0xCC);
   g_type_ok = 0; cf_rel = 0; CHK(acd_iokit_pci_revision() == -1 && cf_rel == 1); g_type_ok = 1;      /* not CFData: released */
   g_len = 0; CHK(acd_iokit_pci_revision() == -1); g_len = 4;
   unsetenv("RADV_DARWIN_CANNED"); g_rev = 0xC8; pci_calls = 0;
   acd_canned_device(); CHK(!strcmp(picked, "navi31_xtx")); g_rev = 0xCC; acd_canned_device(); CHK(!strcmp(picked, "navi31_xtx") && pci_calls == 1); /* cached */
   setenv("RADV_DARWIN_CANNED", "navi31_xt", 1); acd_canned_device(); CHK(!strcmp(picked, "navi31_xt"));
   printf("pcirev_test: %s\n", fail ? "FAILED" : "all checks passed"); return fail != 0;
}
