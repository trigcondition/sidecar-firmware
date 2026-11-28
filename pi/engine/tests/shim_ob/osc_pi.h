#pragma once
// OSC OUT's tap as ob_usb.cpp calls it: off in the tests (the real one: ../../osc_pi.h)
#include <stdint.h>
namespace osc_pi {
inline bool LevelsWanted () { return false; }
inline void InBlock (const uint32_t *) {}
}  // namespace osc_pi
