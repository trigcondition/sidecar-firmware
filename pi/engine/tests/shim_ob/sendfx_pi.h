#pragma once
#include <stdint.h>
namespace sendfx_pi {
inline bool On() { return false; }
inline void FromVoices(const int16_t (*)[8], unsigned, const float (*)[8] = nullptr) {}
inline void AddReturn(int32_t (*)[12], unsigned, float (*)[4] = nullptr, bool = false) {}
inline void AddStockReturn(int32_t (*)[12], unsigned, float, const float* = nullptr) {}
inline void StockTap(float (*)[4], unsigned) {}
inline void FromRytm(const int32_t (*)[8], unsigned) {}
inline unsigned g_OwnFrames, g_OwnLost, g_OwnFirst;   // test_ob_usb: the blocks of the stream as the shared voices' clock counts them
inline void OwnerBlock(unsigned n, unsigned lost, bool first) { g_OwnFrames += n, g_OwnLost += lost, g_OwnFirst += first; }
}
