// shim_usb/circle/usb/xhcimmiospace.h - port 1 has the device (or not), a doorbell is the fake xHC's (test_usb_unplug.cpp)
#pragma once
#include <circle/types.h>
#include <circle/usb/xhci.h>
class CXHCIMMIOSpace {
 public:
  u32 op_read32 (u32) { return 0; }
  void op_write32 (u32, u32) {}
  void op_write64 (u32, u64) {}
  u32 pt_read32 (unsigned, u32);
  void pt_write32 (unsigned, u32, u32) {}
  void db_write32 (unsigned nSlot, u32 nValue);
  boolean op_wait32 (u32, u32, u32, unsigned) { return TRUE; }
};
