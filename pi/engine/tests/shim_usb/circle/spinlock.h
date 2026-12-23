// shim_usb/circle/spinlock.h - taken twice is a deadlock on the Pi
#pragma once
#include <circle/synchronize.h>
class CSpinLock {
 public:
  CSpinLock (unsigned = IRQ_LEVEL) {}
  void Acquire (void) { assert (!m_bHeld); m_bHeld = TRUE; }
  void Release (void) { assert (m_bHeld); m_bHeld = FALSE; }
 private:
  boolean m_bHeld = FALSE;
};
