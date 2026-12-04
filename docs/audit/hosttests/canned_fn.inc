static const void *
acd_canned_device(void)
{
   const char *name = getenv("RADV_DARWIN_CANNED");
   if (name && *name)
      return find_canned(name);
   /* XTX fork: the RX 7900 XTX (PCI revision 0xC8) gets its own entry (all 96 CUs, 384-bit). Any other revision, or
    * no answer from the registry, keeps navi31_xt: its CU masks are a subset of the XTX's, so it is safe on both
    * (an XTX is then described as an XT: 84 CUs reported, 20 GL2 channels, extra L2 flushes). Looked up once; the
    * cache is read and written atomically and only through the local copy, so two first calls on two threads at
    * worst both read the registry (the same answer) instead of racing on a plain static. */
   static int rev = -2;
   int r = p_atomic_read(&rev);
   if (r == -2) {
      r = acd_iokit_pci_revision();
      p_atomic_set(&rev, r);
   }
   return find_canned(r == 0xC8 ? "navi31_xtx" : "navi31_xt");
}
