int
acd_iokit_pci_revision(void)
{
   io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(ACD_SERVICE_PHOENIX));
   if (!svc)
      return -1;
   int rev = -1;
   CFTypeRef p = IORegistryEntrySearchCFProperty(svc, kIOServicePlane, CFSTR("revision-id"), kCFAllocatorDefault,
                                                 kIORegistryIterateRecursively | kIORegistryIterateParents);
   if (p) {
      if (CFGetTypeID(p) == CFDataGetTypeID() && CFDataGetLength((CFDataRef)p) >= 1)
         rev = CFDataGetBytePtr((CFDataRef)p)[0];
      CFRelease(p);
   }
   IOObjectRelease(svc);
   return rev;
}
