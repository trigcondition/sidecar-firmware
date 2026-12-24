// shim_usb/circle/usb/xhcicommandmanager.h - the commands, done by the fake xHC (test_usb_unplug.cpp)
#pragma once
#include <circle/types.h>
#include <circle/usb/xhci.h>
#define XHCI_CMD_SUCCESS XHCI_TRB_SUCCESS
class CXHCICommandManager {
 public:
  int EnableSlot (u8 *pSlotID);
  int DisableSlot (u8 uchSlotID);
  int AddressDevice (u8 uchSlotID, TXHCIInputContext *pInputContext, boolean bSetAddress);
  int ConfigureEndpoint (u8 uchSlotID, TXHCIInputContext *pInputContext, boolean bDeconfigure);
  int EvaluateContext (u8, TXHCIInputContext *) { return 1; }
  int ResetEndpoint (u8, u8) { return 1; }
  int SetTRDequeuePointer (u8, u8, TXHCITRB *, boolean) { return 1; }
};
