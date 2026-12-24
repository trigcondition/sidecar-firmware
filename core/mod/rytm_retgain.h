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
// THE DUCK (x4-step, notes/research/x4-step.md "E + F"): the Rytm's gain steps when its 5B is applied, the Pi's scale when
// the 5C is read (0..50 ms later): anything the Pi sends on USB 0..3 in between is 12 dB hot (ON) or low (OFF). So a switch
// (the first 5B 01 + ask of an ON, the 5B 00 + ask of an OFF) goes:
//   - at once when USB 0..3 has been silent (< -70 dBFS of the content, before the 1/4) for kDuckQuietFrames: nothing to hear;
//     the duck goes down behind it all the same (silence fading is inaudible), so a hit that starts before the 5C meets the
//     duck (a short gap), not the step; up kDuckHoldMs after the 5C, as below (fix round F1);
//   - else the output fades USB 0..3 to 0 (kDuckFadeFrames), the 5B goes kDuckLeadMs after the fade is at 0 (the zeros
//     reach the Rytm first), the 5C sets the new scale, kDuckHoldMs later the output fades back up: the net gain never
//     leaves 1 while anything is heard; the other voices get a short smooth gap instead.
//   - kDuckCapMs from the start without that 5C: the 5B goes (if it has not yet) and the fade comes back up at the old scale:
//     today's hard step then, the retries / tries as before. An OFF during an ON's duck, a hello, a link loss end it too
//     (never a stuck mute). Retries, the hello's withdraw and a 5B 00 for a 4x never confirmed go at once, as before.
// Control side (core 3) -> output (core 0): one word each way (seq << 1 | bit), so a stale echo is never taken for this one.
// The output's own watchdog (F2): a down word that has not changed for kDuckWatchdogFrames comes back up whatever core 3 does
// (a stalled control side never mutes USB 0..3 for longer). The fade is an S-curve (smoothstep, F5): no corner at either end.
constexpr int kDuckFadeFrames = 240;           // 5 ms at 48 kHz, each way
constexpr uint32_t kDuckQuietFrames = 960;     // 20 ms of silence: the switch goes at once
constexpr int32_t kDuckQuietPeak = 679000;     // -70 dBFS of the s32 full scale (2^31)
constexpr uint32_t kDuckLeadMs = 6, kDuckHoldMs = 5, kDuckCapMs = 150;
constexpr uint32_t kDuckWatchdogFrames = 300 * 48;   // 300 ms (twice the cap)
namespace detail {
inline volatile uint32_t g_duck_cmd = 1;                    // core 3 -> 0: seq << 1 | up (1: no duck)
inline volatile uint32_t g_duck_echo = 0;                   // core 0 -> 3: that cmd's seq << 1 | the gain is at 0
inline volatile uint32_t g_quiet = kDuckQuietFrames;        // core 0 -> 3: frames of silence on USB 0..3 (saturating)
inline float g_duck_gain = 1.0f;                            // core 0's own: the gain now (for tests and meters)
inline int g_duck_pos = kDuckFadeFrames;                    // core 0's own: the place on the fade, 0 (silent) .. kDuckFadeFrames
inline uint32_t g_duck_seen = 1, g_duck_down = 0;           // core 0's own: the last word, the frames it has said "down"
inline volatile uint32_t g_duck_watchdogs = 0;              // core 0 -> any: the watchdog's lifts (console / tests)
}  // namespace detail
inline bool retgain_pi_quiet() { return detail::g_quiet >= kDuckQuietFrames; }
inline float retgain_duck_gain() { return detail::g_duck_gain; }
// The output stage's duck, for one block of F[frames][channels], after retgain_scale_block and the stock return (all of
// USB 0..3 as sent; `ch` and `scale` as there). Measures the block's peak for the quiet clock (against the threshold x scale:
// the content's level, before the 1/4), steps the fade a frame at a time toward the control side's target (an S-curve:
// x = pos / kDuckFadeFrames by a constant multiply, g = x x (3 - 2x); no divide) and echoes where it is. At rest (up, at the
// top): the peak only, the samples untouched. A down word older than kDuckWatchdogFrames counts as up.
inline void retgain_duck_block(int32_t* F, int frames, int channels, const uint8_t ch[4], float scale) {
  using namespace detail;
  uint8_t c[4];
  int n = 0;
  for (int k = 0; k < 4; k++) {   // the distinct channels on the device (a mono device names one twice)
    bool skip = ch[k] >= channels;
    for (int j = 0; j < n; j++) skip |= c[j] == ch[k];
    if (!skip) c[n++] = ch[k];
  }
  uint32_t pk = 0;
  for (int f = 0; f < frames; f++)
    for (int i = 0; i < n; i++) {
      const int32_t v = F[f * channels + c[i]];
      const uint32_t m = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
      pk = m > pk ? m : pk;
    }
  const uint32_t q = g_quiet;
  g_quiet = pk < (uint32_t)((float)kDuckQuietPeak * scale) ? (q + (uint32_t)frames < kDuckQuietFrames ? q + (uint32_t)frames : kDuckQuietFrames) : 0;
  const uint32_t cmd = g_duck_cmd;
  if (cmd != g_duck_seen) g_duck_seen = cmd, g_duck_down = 0;
  bool up = cmd & 1;
  if (!up) {
    if (g_duck_down < kDuckWatchdogFrames) g_duck_down += (uint32_t)frames;
    else {
      if (g_duck_down == kDuckWatchdogFrames) g_duck_down++, g_duck_watchdogs = g_duck_watchdogs + 1;   // (counted once a word)
      up = true;
    }
  }
  int p = g_duck_pos;
  if (!(up && p == kDuckFadeFrames)) {
    const int d = up ? 1 : -1;
    float g = 0.0f;
    for (int f = 0; f < frames; f++) {
      p += d;
      p = p < 0 ? 0 : p > kDuckFadeFrames ? kDuckFadeFrames : p;
      const float x = (float)p * (1.0f / kDuckFadeFrames);   // (a constant: folded)
      g = p == kDuckFadeFrames ? 1.0f : p == 0 ? 0.0f : x * x * (3.0f - 2.0f * x);
      for (int i = 0; i < n; i++) F[f * channels + c[i]] = (int32_t)((float)F[f * channels + c[i]] * g);
    }
    g_duck_pos = p, g_duck_gain = g;
  }
  g_duck_echo = (cmd & ~1u) | (p == 0 ? 1u : 0u);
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
