// core/mod/rytm_retgain.h - F3b, the Pi side: the Rytm's USB return gain at 4x (rytm-mods 0030-fx-in design.md, "F3b").
// The stock return mixers multiply the host's USB 0..3 (POST 0/1, PRE 2/3) by 0.163, so the Pi's full scale on those
// channels is only 0.163 of a stock return word (K = 6.06 undoes it). A 4x switch in the Rytm's mod (0030) lifts that to
// 0.651; while it is on, everything the Pi sends on USB 0..3 must be 1/4 as loud. Messages (F0 7D 52 54 ... F7):
//   host -> Rytm  5B <v>   v 1: the returns at 4x, 0: stock, 7F: ask (no change)
//   Rytm -> host  5C <s>   s 1 at 4x, 0 stock: the answer to each 5B, never unasked
// The Rytm falls back to stock by itself when its USB port goes down and on the host's re-hello ask (3C 01, flag bit 0),
// so its hello always comes after that reset.
//
// THE ONE SCALE (fix round 1, MED-1). The 1/4 is applied exactly once: in the Pi's output stage (ob_usb.cpp FillOut), on
// whatever is on USB 0..3 at that point (retgain_scale_block, out_scale()). K does NOT carry it: retgain_k() is 6.06
// always, on or off. What the F4 return (the offload's send FX return) must do, so it is not attenuated twice:
//   1. multiply the FX output by retgain_k() (6.06), never by 6.06 / 4;
//   2. hard clamp the result at retgain_clamp(): 1.0 stock, 4.0 while on (the clamp is in the units of the Pi's output stage,
//      before FillOut's 1/4: the 1/4 brings the 4.0 back to the 1.0 the stock word allows, so the 4x buys the return its
//      headroom). Check at F4 that the sample type before FillOut (s32) can carry 4x the stock clamp;
//   3. add the return to the output frame and do NOT scale it by out_scale() itself: FillOut does that for it and for
//      everything else on USB 0..3. (The machine limiters stay before the scale; net level is unchanged.)
//
// Rules (owner, 2026-12-02 and 2026-12-03): nothing is scaled before the Rytm has said 5C 01 (an older mod never answers:
// stock, scale 1). NO LOUD BLIPS when switching off: with the port up and the scale at 1/4 the Rytm is at 4x, so the host
// sends 5B 00 and the ask (7F) and keeps the 1/4 until the Rytm answers 5C 00; only then stock. If no answer comes in
// kRetGainTries tries, stock then, logged. The same on a hello (the Rytm has already reset itself, but the Pi does not
// bet on it: 1/4 until the 5C 00 answer). On a disconnect the Rytm resets itself at the port down, so stock at once is
// right there (nothing can be sent into a dead port). Not ramped on the way on: the Rytm's gain steps when its 5B is
// applied, the Pi's scale when the 5C is read (up to about 50 ms later): switch it while the returns are silent.
// Not covered (LOW-3): an engine that dies without a port drop leaves the Rytm at 4x until the next engine's hello sends
// its 5B 00; the new engine's first blocks before that hello are 12 dB hot.
// usb=mirror (MED-2): the computer's audio reaches the Rytm without passing FillOut, so the scale cannot cover it:
// retgain_set(true) is refused while the USB-C mode is mirror (logged), and a switch to mirror takes it off (as above).
// Nothing here is on by itself: retgain_set(true) is the SEND FX offload's call (and the console's `retgain=1`).
// Control side (core 3 on the Pi), cold; out_scale() is the one value the output reads.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kRetGainSet = 0x5B, kRetGainState = 0x5C;
constexpr float kReturnKStock = 6.06f;    // the Pi's return level against the stock return word (measured, f4-hw-checks)
constexpr float kReturnFactor = 4.0f;     // the Rytm mod's gain factor
constexpr uint32_t kRetGainRetryMs = 1000;
constexpr int kRetGainTries = 3;          // 5B 01 + the ask this many times without a 5C: "unsupported", stock

enum RetGainState : uint8_t { kRgOff, kRgNoLink, kRgAsking, kRgOn, kRgUnsupported, kRgMirror };

bool retgain_set(bool want);               // the offload turns on / off; false: refused (on in usb=mirror)
void retgain_mirror(bool mirror);          // the USB-C mode is mirror (any core: one flag, taken by the next tick)
bool retgain_withdrawing();                // off asked, the Rytm not yet at stock: the 1/4 stays until its 5C 00
bool retgain_want();
bool retgain_on();                         // the Rytm said 5C 01 (and nothing since has put it back to stock)
RetGainState retgain_state();
const char* retgain_state_name(RetGainState s);
float retgain_k();                         // kReturnKStock, always (the 1/4 is FillOut's alone)
float retgain_clamp();                     // the F4 return's hard clamp: 1.0 stock, kReturnFactor while on (see above)
namespace detail {
inline volatile float g_out_scale = 1.0f;   // the one value another core reads (header-only: the Pi's output stage links no more)
}
inline float retgain_out_scale() { return detail::g_out_scale; }   // 1, or 1 / kReturnFactor while on: the gain on USB 0..3
// The output stage's scale, for one block of F[frames][channels] (s32 words): `ch` is the device table's four return
// channels (post0, post1, pre0, pre1); each distinct channel < channels gets x scale, the others are untouched, and at
// scale 1 nothing at all (bit for bit). tap0, if given, gets channel 0 as it was BEFORE the scale (the recorder's capture
// tap: a take keeps its level).
inline void retgain_scale_block(int32_t* F, int frames, int channels, const uint8_t ch[4], float scale, int32_t* tap0 = nullptr) {
  if (tap0)
    for (int f = 0; f < frames; f++) tap0[f] = F[f * channels];
  if (scale == 1.0f) return;
  for (int f = 0; f < frames; f++)
    for (int k = 0; k < 4; k++) {
      bool dup = false;
      for (int j = 0; j < k; j++) dup |= ch[j] == ch[k];
      if (ch[k] < channels && !dup) F[f * channels + ch[k]] = (int32_t)((float)F[f * channels + ch[k]] * scale);
    }
}
void retgain_hello();                      // the Rytm's hello: 5B 00 + ask, the 1/4 (if up) kept until 5C 00
void retgain_link_lost();                  // the USB port went down: stock assumed (nothing to send)
void retgain_state_seen(int s);            // 5C <s>
void retgain_tick(uint32_t ms);            // mod::tick
bool retgain_command(const char* p, char* o, int cap);   // retgain, retgain=1|0
int retgain_json(char* o, int cap);
void retgain_reset();                      // tests (mod::reset)

}  // namespace mod
}  // namespace core
