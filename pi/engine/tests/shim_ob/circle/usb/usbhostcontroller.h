#pragma once
#include <circle/usb/usbendpoint.h>
#include <circle/usb/usbrequest.h>
#include <deque>
#include <functional>
#include <vector>
struct TCtl { u8 type, req; u16 value, index; };
inline unsigned CXHCIEndpoint::DropURBs() {
  unsigned n = 0;
  for (size_t i = 0; ring && i < ring->size();) {
    if ((*ring)[i]->ep == owner) ring->erase(ring->begin() + (long)i), ++n;
    else ++i;
  }
  return n;
}
class CUSBHostController {
 public:
  int ControlMessage(CUSBEndpoint*, u8 t, u8 r, u16 v, u16 i, void*, unsigned) { 
    ctl.push_back({t, r, v, i});
    return ctl_fail_at != 0 && ctl.size() >= ctl_fail_at ? -1 : 0;
  }
  size_t ctl_fail_at = 0;   // the control request from which on the box answers nothing (pulled while it is enumerated)

  // usb=mirror's string descriptors: what get_string answers (< 0: the box STALLs)
  int GetDescriptor(CUSBEndpoint*, u8 type, u8 index, void* buf, unsigned n, u8, u16 lang) {
    return get_string ? get_string(type, index, lang, (u8*)buf, n) : -1;
  }
  // control URBs (no endpoint descriptor: EP0) to ep0, the rest by direction; refuse: the controller's submit fails
  boolean SubmitAsyncRequest(CUSBRequest* u) {
    if (refuse) return FALSE;
    if (submit_left == 0 || (u->ep && !u->ep->x.IsValid())) return FALSE;
    ++submits;
    if (submit_left > 0) --submit_left;
    std::deque<CUSBRequest*>& q = !u->ep || !u->ep->desc ? ep0 : (u->ep->desc->bEndpointAddress & 0x80) ? in : out;
    if (u->ep && !u->ep->x.ring) u->ep->x.ring = &q;
    q.push_back(u);
    return TRUE;
  }
  std::vector<TCtl> ctl;
  std::deque<CUSBRequest*> in, out, ep0;
  std::function<int(u8, u8, u16, u8*, unsigned)> get_string;
  bool refuse = false;
  int submits = 0;          // transfers taken
  int submit_left = -1;     // submits that still take (-1: all)
};
