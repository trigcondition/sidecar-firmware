// pi/engine/specview_pi.h - the SCOPE page's spectrum view (pi/ui/sidecar_spectrum.h) filled on core 0: the analysis
// (specview.h) of the signal its settings name, and the audio side's tap for it. The signals are the scope's (MAIN as L + R
// halved, a track's stem, AUDIO IN L / R, TRACK the Rytm's selected track), from the Overbridge IN stream; while that
// brings nothing the Sidecar's own mix (MAIN L + R as sent to the Rytm, after the master FX), named as such.
// The tap's writers are the xHCI interrupt on core 0 (IN completion, OUT fill): On () is their one branch while the view is
// closed, else a copy of 7 samples a block. Hosted: ob_usb.cpp and kernel.cpp call it.
#pragma once
#include <stdint.h>
#include "../ui/sidecar_spectrum.h"

namespace specview_pi {

// core 0's loop, about 30 times a second while the view shows: analyses the newest window, moves the picture on, fills o.
// s the settings, frozen / clears the page's (sidecar_spectrum_frozen, _clears)
void Fill(sidecar_spectrum_view_t* o, const sidecar_spectrum_set_t* s, bool frozen, unsigned clears);
void Leave();      // the view left: the taps off (a frozen picture stays)
unsigned Runs();   // analyses so far (tests)

// the audio side
extern volatile bool g_On;
inline bool On() { return g_On; }
// an IN block's two channels to bring (the same one twice: a mono source); false: none, the Sidecar's mix is shown
bool InChannels(int* a, int* b);
// after On(): an IN block arrived, n frames of those channels (null after InChannels' false); gap: blocks before it are
// missing, or it is the stream's first
void FromIn(const int32_t (*ab)[2], unsigned n, bool gap);
// after On(): n frames as sent to the Rytm (post: MAIN L / R's channels are core::out::device's)
void FromOut(const int32_t (*out)[12], unsigned n);

}  // namespace specview_pi
