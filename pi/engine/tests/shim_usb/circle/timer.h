// shim_usb/circle/timer.h - the kernel timers kept for the test, which fires them; GetTicks, which every wait of the driver spins
// on, lets the fake xHC answer (test_usb_unplug.cpp)
#pragma once
#include <vector>
#include <circle/spinlock.h>
#include <circle/string.h>
#include <circle/types.h>
#define HZ 100
#define CLOCKHZ 1000000
#define MSEC2HZ(msec) ((msec) * HZ / 1000)
typedef uintptr TKernelTimerHandle;
typedef void TKernelTimerHandler (TKernelTimerHandle hTimer, void *pParam, void *pContext);
class CTimer {
 public:
  static CTimer *Get (void) { static CTimer t; return &t; }
  static unsigned GetClockTicks (void) { return 0; }
  unsigned GetTicks (void);
  void MsDelay (unsigned) {}
  TKernelTimerHandle StartKernelTimer (unsigned, TKernelTimerHandler *h, void *p, void *c) { T.push_back ({++n, h, p, c}); return n; }
  void CancelKernelTimer (TKernelTimerHandle h) {
    for (size_t i = 0; i < T.size (); i++) if (T[i].h == h) { T.erase (T.begin () + (long) i); return; }
  }
  void FireAll (void) {   // the 10 ms are over
    std::vector<TTimer> F;
    F.swap (T);
    for (TTimer &t : F) t.pHandler (t.h, t.pParam, t.pContext);
  }
  struct TTimer { TKernelTimerHandle h; TKernelTimerHandler *pHandler; void *pParam, *pContext; };
  std::vector<TTimer> T;
  TKernelTimerHandle n = 0;
};
