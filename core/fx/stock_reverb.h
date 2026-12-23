// core/fx/stock_reverb.h - the Pi's reverb that follows the Rytm's stock REVERB (its laws: stockfx_laws.h). Mono in
// (the send bus's L + R, as the stock's reverb takes it), stereo out (the reverb bus, before RVOL, the return law and
// K). The input chain is the measured one: RLPF / RHPF one-poles (RLPF by the width rule with RHPF), the pre-delay
// (PRE^2 plus the core's latency, less the Pi's return loop when a comp is given), then the input mix: dry x GAI / 127
// plus a low-pass x (1 - GAI / 127), the low-pass a one-pole with its zero at Nyquist at FRQ's corner (the stock's first
// 30 ms show it; both cores). Two cores, chosen by SetCore:
//   0, the network (the default): 7 allpasses in series, 16 prime-length lines (40 .. 115 ms) mixed by a 16-point
//      Hadamard matrix, each line with its decay gain (from the RDEC table's T60) and a first-order high shelf (GAI's
//      extra high-frequency decay; its low-pass of the input's form, the corner the input's x kLoopFcB x the line's
//      shelf gain to kLoopPowB, so its half-way point stays put however deep the line cuts); the four longest lines'
//      loop reads moved 8 frames each way by one LFO at 0.65 Hz (cubic; two by its sine, two by its cosine); left and
//      right are two sign patterns over the lines' taps, read after each line's loop filters, and each side's sum passes
//      a short delay moved a little by the LFO (the left by its sine, the right by its cosine: the stock's left / right
//      correlation moves at the LFO); a share of the taps' first pass (the lines up to 60 ms, less to 130 ms, above
//      1.5 kHz) comes out unmoved in one mono pattern instead (the stock's early part stays correlated and repeats);
//      plus the direct part, through a high shelf (-2 dB at 3 kHz to -5.3 at 16k, as the taps come after the loop's
//      filters): the diffused input (turned down below RDEC 64 by the early gain table, as the stock's first 20 ms are)
//      and one mono tap on line kTapLineB (the diffused input some 22 ms late, later a tenth of the tank in mono: the
//      stock's early part is one mono hump to 50 ms).
//   1, the plate: 4 input allpasses and a figure-eight tank of two allpass pairs and two lines (the structure of the
//      Mutable Instruments Rings reverb, MIT, Copyright 2014 Emilie Gillet), its loop low-passes made shelves, the
//      tank's reads modulated (cubic), the decay from the T60 with a loop-length table by RDEC, the loop allpasses
//      eased for short decays; out: mid plus a side delayed in three taps, plus the diffused input.
// The constants are fitted to our captures of the stock (stockfx_tables.h). RDEC 127 holds.
//
// Real time: no allocation (one pool inside the object: build it once, at boot), no locks, no unbounded loop; the
// tables (decay and shelf gains per word, the filter coefficients, the loop shelf's coefficient over a log-frequency
// index) are built by Init; Set looks them up (the network's 16 loop corners: an add and a table read each; the plate's
// shelf gain is one expf; the network's make-up and early gain by RDEC glide to the new values over some 5 ms, so a
// turn of RDEC steps no output gain); a kill or a core switch clears the pool in pieces (silent meanwhile); denormals:
// a tiny offset into the tank and the filter states flushed; a NaN or wild input is replaced by 0 and counted. Set /
// SetCore / Process on one thread (the render core); Kill from any (a flag); Init on the control side, once.
#pragma once
#include <stdint.h>

#include "fx/stockfx_laws.h"

namespace core {
namespace fx {
namespace sfx {

struct ReverbWords {
  int pre = 0, rdec = 64, frq = 64, gai = 64, rhpf = 0, rlpf = 127;
};

// the network's output make-up (dB) by RDEC, as its table gives it (the tests check the table's shape)
double network_makeup_db(int rdec);

class StockReverb {
 public:
  static const int kPool = 1 << 17;       // floats: the pre-delay and the larger core's lines
  static const int kClearChunk = 8192;    // floats a Process call while a kill clears
  static const int kLines = 16;

  void Init();                                  // control side, once: the tables, the pool laid out and cleared
  // Init and the golden test's fits only (no handoff to the render core: never while Process may run elsewhere): the
  // network's loop shelf corner, the input's x fc_factor x the line's shelf gain ^ pw (Init sets the fitted kLoopFcB /
  // kLoopPowB; the loop shelf's fit sweeps them); takes effect at the next Set
  void SetLoopShelf(float fc_factor, float pw);
  // Init and the golden test's fits only, as SetLoopShelf: the network's early part, the mono tap's offset (frames) and
  // gain and the levels of the diffusor's direct output and the tank's taps (Init sets the fitted kTapOffB, kTapGB,
  // kEB, kTB; the tap's fit sweeps them)
  void SetEarly(int tap_off, float tap_gain, float eb, float tb);
  void SetCore(int core);                       // 0 the network (default), 1 the plate; clears (as a kill)
  void Set(const ReverbWords& w, int comp = 0); // the words; comp: the Pi's return loop, taken off the pre-delay
  void Kill() { kill_req_ = 1; }
  // STOP STOP (the Rytm's CC 120): the tank holds its decay for kTailsHoldFrames, then loses ~13 dB / 100 ms (T60 0.45 s) until the
  // next input above the gate's threshold or kTailsMaxFrames, then the RDEC decay again (render core: a flag)
  void TailsOut() { tails_req_ = 1; }
  // A note-on (any track) or PLAY after it ends the short decay at once (the RDEC decay again); the input-above-threshold / kTailsMaxFrames ends stay.
  void EndTails() { end_req_ = 1; }
  static const int kTailsHoldFrames = 2400, kTailsMaxFrames = 48000;
  // n frames of the reverb's send bus in (stereo: summed), the reverb bus out
  // gate_peak: the peak the STOP STOP end condition judges (the send bus before a tap the delay adds); < 0: this input's own
  void Process(const float (*in)[2], float (*out)[2], int n, float gate_peak = -1.0f);

  int Core() const { return core_; }
  int Latency() const { return (core_ ? kLatA : kLatB) - 1; }   // frames to the first output at PRE 0, comp 0
  uint32_t Faults() const { return faults_; }
  int PoolUsed() const { return top_; }   // floats the layout takes (<= kPool, else Process stays silent)
  bool Clearing() const { return clearing_ || kill_req_; }

 private:
  struct Line {
    int off, mask;
  };
  float Rd(Line l, int k) const { return pool_[l.off + ((w_ - (uint32_t)k) & (uint32_t)l.mask)]; }
  void Wr(Line l, float x) { pool_[l.off + (w_ & (uint32_t)l.mask)] = x; }
  float Cub(Line l, float k) const;
  static const int kLc = 280;   // the loop shelf's coefficient table: 32 a octave from 64 Hz (kLcLo, log2)
  float Ap(Line l, int len, float x, float k) {
    const float t = Rd(l, len), a = x + t * k;
    Wr(l, a);
    return a * (-k) + t;
  }
  void Layout();
  void Reset();   // the filter and LFO states
  void ProcessNetwork(float x, float* l, float* r);
  void ProcessPlate(float x, float* l, float* r);

  float pool_[kPool];
  uint32_t w_ = 0;
  int core_ = 0;
  // the layout
  Line pre_{0, 0}, apB_[7], lnB_[kLines], apA_[4], tA_[6], sdA_{0, 0}, tapr_{0, 0}, sumL_{0, 0}, sumR_{0, 0};
  int top_ = 0;
  // the tables (Init)
  float fcoef_[128];                       // the RHPF / RLPF one-pole by word
  float gB_[128][kLines], hB_[128][kLines], sibB_[128], sipB_[128];   // (the input low-pass by FRQ: y = b (x + x1) + p y1)
  float lfcB_[128], lhB_[128][kLines], lcb_[kLc + 1], lcp_[kLc + 1];   // (log2 corners; the coefficients by log2 Hz)
  float k1T_ = 1, k2T_ = 1, kaplT_ = 1;   // the plate's short-decay coefficients (taken at the request)
  float gT_[kLines];   // the network's loop gains at T60 0.45 s (STOP STOP's decay)
  float mkB_[128], mk_ = 1;   // the network's output make-up by RDEC (amplitude)
  float mks_ = 1, egs_ = 1, gsk_ = 1;   // (the make-up and the early gain as they glide; the glide's coefficient)
  bool snap_ = true;                    // (a fresh or cleared reverb: the next Set's gains at once)
  float egB_[128];   // the network's early gain by RDEC (the diffusor's direct output below RDEC 64)
  int tap_off_ = 1;
  float tap_g_ = 0, eb_ = 0, tb_ = 0;
  float k1A_[128], k2A_[128], kaplA_[128], lmeanA_[128], shaA_[128];
  // the words, applied
  ReverbWords words_;
  int comp_ = 0;
  int pre_frames_ = 1;
  float eg_ = 1, hpa_ = 0, lpa_ = 1, sha_ = 1, ish_ = 1, sib_ = 0, sip_ = 0, lb_[kLines], lpp_[kLines];
  const float *g_ = nullptr, *h_ = nullptr;
  float k1_ = 0, k2_ = 0, kapl_ = 0, hA_ = 1;
  // the states
  float lps_ = 0, hps_ = 0, hpx_ = 0, iss_ = 0, isx_ = 0, lp_[kLines], lx_[kLines], lpA_[2];
  float dpt_[kLines], lpt_[kLines], lxt_[kLines];   // (the loop filters' copies for a moved line's fixed output tap)
  // the first pass (Init: its share and mono sign by line; the states: each line's loop filters' copy, the high-pass of
  // the left, right and mono sums, the mono sum's ring) and the direct part's high shelf
  static const int kFirstRing = 16;
  float fwB_[kLines], fmB_[kLines], fha_ = 0, dsa_ = 0;
  float dpf_[kLines], lpf_[kLines], lxf_[kLines], fhs_[3], fq_[kFirstRing], dss_ = 0;
  // the fixed high damping in the loop (a shelf: dB per second above its corner, whatever RDEC / GAI)
  float dpaB_ = 1, dpaA_ = 1, hdB_[kLines], hdA_[2], dp_[kLines], dpA_[2];
  float s1_ = 0, c1_ = 1, s2_ = 0, c2_ = 1, cw1_ = 1, sw1_ = 0, cw2_ = 1, sw2_ = 0, sB_ = 0, cB_ = 1, cwB_ = 1, swB_ = 0;
  volatile int kill_req_ = 0, tails_req_ = 0, end_req_ = 0;
  int tails_t_ = -1;   // frames since the request (-1: none); the short decay runs from kTailsHoldFrames on
  bool clearing_ = false;
  int clear_pos_ = 0;
  uint32_t faults_ = 0;
};

}  // namespace sfx
}  // namespace fx
}  // namespace core
