// core/fx/stock_fx.h - the stock-following delay and reverb as one unit (stock_delay.h, stock_reverb.h; the laws:
// stockfx_laws.h): the 8 Overbridge stems' sends into the two buses (each stem's DEL / REV word by the square law, its
// PAN by the linear balance), DREV (the delay's output into the reverb), the two returns (DVOL / RVOL with the FX
// track's LEV; the reverb's factor 2 and its level against the unit's, kRevLevel) summed and turned into the Pi's return sample: times K on either pair (host -> Rytm 2/3
// PRE, 0/1 POST; the Pi's output stage negates PRE once). Neither Process clamps: the return stage after it scales and
// saturates (the single-output Process sums both effects on one pair; the two-output one puts each on its own route).
// The words' changes ramp (Set's ramp: every send, the returns, DREV and the feedback move linearly over that many
// frames, not in a step: no zipper on the report's 20 Hz steps). A stem shared by two tracks takes one
// set of words (the caller's choice), or its owner's while that is known (Process own: the switch ramps vo::kRampFrames). The words come from the caller: the Pi's console, or the Rytm's FX report (stockfx_follow.h).
// The caller's TIM word steps (as a CC does): it reaches the delay as the stock's CC'd word does, an exponential of
// 22 ms ahead of the smoother (stockfx_laws.h tim_word_step), once every 32 frames counted across the calls.
//
// Real time: as its parts (no allocation: build it once, at boot; ~4.8 MB); Set is cheap (table lookups; a core change
// clears the reverb in pieces); Set / Process on one thread, Kill from any.
#pragma once
#include <stdint.h>

#include "fx/stock_delay.h"
#include "fx/stock_reverb.h"
#include "fx/voice_owner.h"

namespace core {
namespace fx {
namespace sfx {

struct StockWords {
  DelayWords del;
  ReverbWords rev;
  int bpm120 = 14400;                                // the tempo in 1/120 BPM (the report's unit; 30..300 BPM)
  bool tim_presmoothed = false;                      // the TIM word already glided (the report while playing reads the
                                                     // modulated word): it passes the delay time smoother only
  int drev = 0, dvol = 110, rvol = 110, lev = 100;   // the FX track's DREV, DVOL, RVOL, LEV
  int core = 0;                                      // the reverb's core: 0 the network, 1 the plate
  bool post = false;                                 // the delay's return on the POST pair (0/1), else PRE (2/3)
  int rev_route = -1;                                // the reverb's: -1 as post (one route for both), 0 PRE, 1 POST
  uint8_t del_send[8] = {0, 0, 0, 0, 0, 0, 0, 0};    // each stem's DEL and REV send, its PAN
  uint8_t rev_send[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  uint8_t pan[8] = {64, 64, 64, 64, 64, 64, 64, 64};
  // the shared stems' two tracks (RS/CP, MT/HT, CH/OH, CY/CB: DEL, REV, PAN each), played while the voice's owner is known
  // (voice_owner.h) in place of the stem's words above; pairs false: always those above (the console's words)
  struct Track { uint8_t del, rev, pan; };
  Track pair[4][2] = {};
  bool pairs = false;
};

class StockFx {
 public:
  static const int kChunk = 32;   // frames a pass inside Process
  static const int kReportRampFrames = 2400;   // one report period (50 ms): the ramp the follow and console paths pass to Set

  void Init();                                    // control side, once
  // the words; comp: the Pi's return loop (frames), taken off; ramp: frames the gains and the feedback take to arrive
  // (0: at once; a new Set mid-ramp starts from where the gains are)
  void Set(const StockWords& w, int comp = 0, int ramp = 0);
  void Snap();                                    // the delay time at rest and the gains arrived at once (else they glide there, as the stock)
  void TailsOut() { del_.TailsOut(), rev_.TailsOut(); }   // STOP STOP: what is in the delay's line plays once, the reverb dies in ~0.5 s (the Rytm's CC 120)
  void EndTails() { del_.EndTails(), rev_.EndTails(); }   // the next note-on or PLAY after a STOP STOP: the feedback and the RDEC decay return
  void Kill() { del_.Kill(), rev_.Kill(), snap_ = true; }   // (also: the gains arrive at once, a re-ON does not fade from the old ones)
  // n frames of the stems (full scale 1.0) -> the Pi's return pair, for the pair Post() names
  void Process(const float (*stems)[8], float (*out)[2], int n);
  // The same, each effect on the pair its route names (the delay's: post, the reverb's: rev_route; DREV rides the
  // reverb): pre and post are overwritten (the pair no effect returns on is zero), the sum unclamped. With both routes
  // equal the pair is the single Process's output (the same sum), but for the clamp at 1.0 the single one keeps.
  // own (optional): the shared voices' owners at each frame (vo::kNone: not known).
  void Process(const float (*stems)[8], float (*pre)[2], float (*post)[2], int n, const uint8_t* own = nullptr);

  bool Post() const { return post_; }                // the delay's route (both, with one route)
  bool RevPost() const { return rpost_; }            // the reverb's
  bool Clearing() const { return del_.Clearing() || rev_.Clearing(); }
  uint32_t Faults() const { return del_.Faults() + rev_.Faults(); }
  StockDelay& Delay() { return del_; }
  StockReverb& Reverb() { return rev_; }

 private:
  StockDelay del_;
  StockReverb rev_;
  // the ramped gains: each stem's delay and reverb send gains L / R (0..15, 16..31), DVOL's and RVOL's return, DREV
  enum { kGDret = 32, kGRret = 33, kGDrev = 34, kGains = 35 };
  float g_[kGains] = {}, gt_[kGains] = {}, gs_[kGains] = {};   // now, target, step a frame
  // the shared stems by their owner: both tracks' four gains (DEL L R, REV L R), and the stem's own words' (nobody known)
  float gp_[4][3][4] = {};
  bool pairs_ = false;
  uint8_t own_ = vo::kNone;                                    // the owners at the last frame
  int sn_[4] = {0, 0, 0, 0};                                   // frames of a switch's ramp left
  float sy_[4][4] = {}, ss_[4][4] = {};                        // its gains, their step a frame
  static int Gain(int p, int j) { constexpr int kS[4] = {2, 5, 6, 7}; return (j & 2 ? 16 : 0) + 2 * kS[p] + (j & 1); }
  void Aim(int p) {                                            // pair p's targets by its owner
    const int o = pairs_ ? vo::which(own_, vo_stem(p)) : -1;
    for (int j = 0; j < 4; ++j) gt_[Gain(p, j)] = gp_[p][o < 0 ? 2 : o][j];
  }
  static constexpr int vo_stem(int p) { return p ? 4 + p : 2; }
  void Owner(uint8_t own);                                     // a frame whose owners are not the last one's
  volatile bool snap_ = false;                                 // Kill: take the target gains at the next Process
  int rn_ = 0;                                                 // frames of the ramp left
  float k_ = 0;
  float tw_ = 23 << 8;                  // the TIM word on its way (1/256 step)
  int tim_ = 23 << 8, tnow_ = 23 << 8;  // the caller's word, the word the delay has
  int bpm120_ = 14400, wph_ = 0;          // (wph_: frames into the word's 32-frame period)
  bool post_ = false, rpost_ = false, presm_ = false;
  int comp_ = 0;
  // the chunked render both Process forms share: emit(i, delay frame, reverb frame, DVOL's return, RVOL's) for each frame
  // (the returns' own, before K), i counted from the start of the call
  template <class Emit>
  void Run(const float (*stems)[8], int n, const uint8_t* own, Emit&& emit);
};

}  // namespace sfx
}  // namespace fx
}  // namespace core
