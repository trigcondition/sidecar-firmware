#pragma once
#include <stdint.h>
struct TRecStub {
  bool wants_in() { return false; }
  bool wants_side() { return false; }
  void in_block(const int32_t (*)[12], unsigned) {}
  void out_block(const int16_t (*)[8], const float (*)[4], unsigned, const int16_t (*)[16], const float (*)[4]) {}
  void set_stereo_voices(uint8_t) {}
};
inline void (*g_play_hook)(int32_t (*)[12], unsigned) = nullptr;   // a test's marker on the take player's place
struct TPlayStub { void mix(int32_t (*F)[12], unsigned n) { if (g_play_hook) g_play_hook(F, n); } };
inline TRecStub g_Rec;
inline TPlayStub g_Play;
namespace rec_pi { inline int Slot() { return 0; } inline int PlaySlot() { return 0; } }   // the recorder's box and the playback's (rec_pi.h): the base box here
