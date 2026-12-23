// the spectrum view's tap (../specview_pi.h), counted: what ob_usb.cpp hands it
#pragma once
#include <stdint.h>
namespace specview_pi {
inline bool g_On = false;
inline int g_nA = 0, g_nB = 1, g_nIn = 0, g_nOut = 0, g_nGaps = 0;
inline int32_t g_Got[7][2] = {};   // the last IN block's samples
inline bool On() { return g_On; }
inline bool InChannels(int* a, int* b) { return *a = g_nA, *b = g_nB, true; }
inline void FromIn(const int32_t (*ab)[2], unsigned n, bool gap) {
  ++g_nIn, g_nGaps += gap;
  for (unsigned i = 0; i < n && i < 7; ++i) g_Got[i][0] = ab[i][0], g_Got[i][1] = ab[i][1];
}
inline void FromOut(const int32_t (*)[12], unsigned) { ++g_nOut; }
}
