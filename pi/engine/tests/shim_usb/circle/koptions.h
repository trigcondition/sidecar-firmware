#pragma once
#include <circle/types.h>
#define USB_MIDI_BOOST_NO_DELAY_ON_IDLE 1
#define USB_MIDI_BOOST_EARLY_RESUBMIT 2
#define USB_MIDI_BOOST_NO_COMPLETE_ON_NAK 4
class CKernelOptions {
 public:
  static CKernelOptions *Get (void) { static CKernelOptions o; return &o; }
  unsigned GetUSBBoost (void) const { return 0; }
};
