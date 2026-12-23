#pragma once
#include <circle/types.h>
#include <circle/usb/usb.h>
#include <circle/usb/usbendpoint.h>
class CUSBRequest;
typedef void TURBCompletionRoutine(CUSBRequest*, void*, void*);
class CUSBRequest {
 public:
  CUSBRequest(CUSBEndpoint* e, void* b, unsigned n, TSetupData* s = nullptr) : ep(e), buf((u8*)b), len(n), setup(s) { ++s_live; }
  // Circle's pool is fixed (1024 on a Pi 5, 256 on a Pi 4): how many are out; and how many were freed while the endpoint still
  // held them (the controller would complete a freed request)
  ~CUSBRequest() {
    --s_live;
    if (ep && ep->x.ring) for (CUSBRequest* u : *ep->x.ring) if (u == this) ++s_freed_queued;
  }
  CUSBRequest(const CUSBRequest&) = delete;
  static unsigned GetLiveCount() { return (unsigned)s_live; }   // circle-usbrequest-live.patch
  static inline int s_live = 0, s_freed_queued = 0;
  void SetCompletionRoutine(TURBCompletionRoutine* r, void* p, void* c) { fn = r, param = p, ctx = c; }
  void SetStatus(unsigned s) { status = s; }
  void SetResultLen(unsigned n) { result = n; }
  unsigned GetStatus() const { return status; }
  unsigned GetResultLength() const { return result; }
  TSetupData* GetSetupData() { return setup; }
  CUSBEndpoint* ep; u8* buf; unsigned len;
  TSetupData* setup;
  TURBCompletionRoutine* fn = nullptr; void* param = nullptr; void* ctx = nullptr;
  unsigned status = 0, result = 0;
};
