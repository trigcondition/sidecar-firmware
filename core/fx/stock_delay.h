// core/fx/stock_delay.h - the Pi's stereo delay that follows the Rytm's stock DELAY (its laws: stockfx_laws.h). Two float
// lines of 2^19 frames (10.9 s, the stock's 8 s range and room for the glide), each with one gain stage (the overdrive
// table, DOV 0's gentle compression included), the one-pole high-pass (never out) and the low-pass (the width rule) in its
// write path, so every repeat passes them again; feedback FDB / 127; a hard clip at bus full scale on the line and on
// the output. The time follows the stock's smoother once every 32 frames (in 1/16 frame); settled, the read is a whole
// even frame count, so an echo is the input sample for sample; while it moves there is no fractional read: each
// 32-frame period the read is a whole frame count (the smoother's D / 16), and inside the period the output cross-fades
// linearly from the last period's read to it (the stock's loss at the top follows the glide's speed, and a sine's
// envelope dips in mid-period as deep as the read moves, as measured); a stepped read (the new position at once, once a
// period) is a test switch. The order in the write path is the stage, then the high-pass, the low-pass and the
// clip: the loop captures at FDB 16 .. 127 fit 15 .. 22 dB better so, and the high-pass after the stage takes the
// saturated wave's mean out, which is the stock's unequal sides in a runaway (DOV 127: +0.804 / -0.593 with its own
// burst; which side is larger belongs to the burst, the whole path being odd); the low-pass after the stage is the
// hardware's (DOV 127 / DLPF 64: the echo's third harmonic, 1.20 % at -66 degrees against three times the
// fundamental's phase, is the low-pass's phase on the stage's; a low-pass first leaves it at 180 degrees), a plain
// one-pole there as in the reverb's RHPF / RLPF. The stage is one law for every DOV (dov_curve), held as a table of its
// gain y / u per DOV, so small levels keep the small-signal gain. X and WID act where the lines are
// written (the hardware's): X off, the width matrix of the inputs and each line's own feedback; X on, the inputs' mono
// sum by WID into both lines, each fed back from the other (ping-pong). The outputs read the left line to L and the
// right one to R, so an X switch (a jump, the lines kept) is heard one delay time later, and the echoes then in the
// lines take the new routing at their next pass. The output is the delay bus (before DVOL, the return law and K); the
// DREV tap is L + R of the uncompensated feedback taps; with a comp the return taps read comp frames earlier (the Pi's
// return loop taken off), the repeat spacing unchanged.
//
// Real time: no allocation (the lines are inside the object: build it once, at boot), no locks, no unbounded loop; a
// kill clears the lines in pieces (silent meanwhile); denormals flushed in the filter states and the written samples; a
// NaN or wild input is replaced by 0 and counted. Set / Snap / SetStepped / Process on one thread (the render core);
// Kill from any (a flag); Init on the control side, once.
#pragma once
#include <stdint.h>

#include "fx/stockfx_laws.h"

namespace core {
namespace fx {
namespace sfx {

struct DelayWords {
  int tim256 = 23 << 8;   // TIM in 1/256 of a step (the word glides)
  int x = 0, wid = 64, fdb = 0, dhpf = 32, dlpf = 96, dov = 0;
};

class StockDelay {
 public:
  static const int kBits = 19, kN = 1 << kBits, kMask = kN - 1;
  static const int kTab = 256;   // the overdrive table (gain y / u): |u| 0..2 in kTab steps
  static const int kClearChunk = 8192;   // frames a line a Process call while a kill clears

  void Init();                                   // control side, once: the overdrive tables, the lines cleared
  // the words (cheap: coefficients and table pointers); the tempo in 1/120 BPM. ramp: frames the feedback takes to
  // reach its new value (0: at once); Snap finishes it
  void Set120(const DelayWords& w, int bpm120, int ramp = 0);
  void Set(const DelayWords& w, int bpm10) { Set120(w, bpm10 * 12); }
  void SetTime120(int tim256, int bpm120) { t16_ = time_t16_120(tim256, bpm120); }   // the TIM word alone (as it arrives)
  void Snap(bool from_below);                    // the time at rest where the smoother would leave it
  void SetStepped(bool on) { stepped_ = on; }
  void Kill() { kill_req_ = 1; }
  // STOP STOP (the Rytm's CC 120): what the line holds plays once, the feedback is cut for one delay time (+ the glide margin), the
  // input untouched; the feedback then returns over one 32-frame block (render core, as Process: a flag)
  void TailsOut() { tails_req_ = 1; }
  // The next note-on (any track) or PLAY after a STOP STOP ends the cut (the stock: <= 200 frames after it): the feedback returns over one
  // 32-frame block, the line untouched. Taken before a TailsOut in the same block (a note up to one block before the request is no end).
  // The cut's read-position pass stays the end when no note comes. Render core: a flag.
  void EndTails() { end_req_ = 1; }
  void OpenGate() { gate_ = 1.0f, gquiet_ = 0; }   // a pair that joins mid-sound (and the tests' cold start): the gate open at once
  float GateGain() const { return gate_; }   // the input gate's gain now (tests)
  // n frames of the delay's send bus in, the delay bus out; drev: the DREV tap (may be null); comp: the return loop
  void Process(const float (*in)[2], float (*out)[2], float* drev, int n, int comp = 0);

  int32_t ReadFrames() const { return settled_frames(d16_); }   // where it rests (tests)
  float ReadPos() const { return pos_; }                         // the read position of the last frame (frames)
  uint32_t Faults() const { return faults_; }
  bool Clearing() const { return clearing_ || kill_req_; }

 private:
  float Sat(float v) const;
  float Read(int ch, int32_t k) const;

  float line_[2][kN];
  float tab_[128][kTab + 1];   // the stage per DOV (gain y / u; row 0 DOV 0's compression)
  uint32_t w_ = 0;
  int32_t t16_ = 0, d16_ = 0;
  int32_t from_ = 0, to_ = 0;   // the read, frames back: the last period's and this period's
  float pos_ = 0;
  int phase_ = 0;
  bool stepped_ = false;
  // the words, applied
  bool xon_ = false, lpon_ = false;
  float fbk_ = 0, fbk_to_ = 0, fbk_step_ = 0;
  int fbk_n_ = 0;   // frames of the feedback ramp left
  float hc_ = 1, hg_ = 1, la_ = 1;
  const float* tab_row_ = nullptr;
  Matrix m_{1, 0, 0, 1};
  // the filters' states, per line
  float hx_[2] = {0, 0}, hy_[2] = {0, 0}, lp_[2] = {0, 0};
  volatile int kill_req_ = 0, tails_req_ = 0, end_req_ = 0;
  bool tails_on_ = false;  // the feedback cut runs (TailsOut) until the read pointer has passed the write position at the request
  uint32_t tails_w0_ = 0;
  int32_t tails_far_() const;   // the farthest read: the taps now and where the glide ends
  float fbm_ = 1.0f;       // the feedback's factor: 0 in the cut, back to 1 over 32 frames
  static constexpr float kGateThr = 2e-5f, kGateA = 0.0041645f;   // 1 - (7/8)^(1/32)
  static constexpr int kGateHold = 28;                          // quiet blocks before it shuts
  float gate_ = 0.0f;      // the stock's input gate on the send bus (see stock_delay.cpp)
  int gquiet_ = 1 << 20, gph_ = 0;
  bool clearing_ = false;
  int clear_pos_ = 0;
  uint32_t faults_ = 0;
};

}  // namespace sfx
}  // namespace fx
}  // namespace core
