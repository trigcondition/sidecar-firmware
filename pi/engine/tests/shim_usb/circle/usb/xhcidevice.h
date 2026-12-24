// shim_usb/circle/usb/xhcidevice.h - CXHCIDevice with the real slot manager and the fake xHC behind the registers and commands
#pragma once
#include <circle/usb/usbhostcontroller.h>
#include <circle/usb/usbrequest.h>
#include <circle/usb/xhci.h>
#include <circle/usb/xhcicommandmanager.h>
#include <circle/usb/xhciendpoint.h>
#include <circle/usb/xhcimmiospace.h>
#include <circle/usb/xhcirootport.h>
#include <circle/usb/xhcislotmanager.h>
#include <circle/usb/xhciusbdevice.h>
class CXHCIDevice : public CUSBHostController {
 public:
  CXHCIDevice (void) : CUSBHostController (TRUE) { m_pSlots = new CXHCISlotManager (this); }
  boolean SubmitBlockingRequest (CUSBRequest *pURB, unsigned n = USB_TIMEOUT_NONE) { return pURB->GetEndpoint ()->GetXHCIEndpoint ()->Transfer (pURB, n); }
  boolean SubmitAsyncRequest (CUSBRequest *pURB, unsigned n = USB_TIMEOUT_NONE) { return pURB->GetEndpoint ()->GetXHCIEndpoint ()->TransferAsync (pURB, n); }
  boolean Initialize (boolean) { return TRUE; }
  void ReScanDevices (void) {}
  CXHCIMMIOSpace *GetMMIOSpace (void) { return &m_MMIO; }
  CXHCISlotManager *GetSlotManager (void) { return m_pSlots; }
  CXHCICommandManager *GetCommandManager (void) { return &m_Cmd; }
  void *AllocateSharedMem (size_t nSize, size_t nAlign = 64, size_t = 0);
  void FreeSharedMem (void *pBlock);
  int m_nShared = 0;	// blocks in use
 private:
  CXHCIMMIOSpace m_MMIO;
  CXHCICommandManager m_Cmd;
  CXHCISlotManager *m_pSlots;
};
