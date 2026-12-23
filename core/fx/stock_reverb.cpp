// core/fx/stock_reverb.cpp - see stock_reverb.h.
#include "fx/stock_reverb.h"

#include <math.h>
#include <string.h>

// the fixed high damping in the loop, dB per second above the corner (a shelf), whatever RDEC / GAI: fitted on the
// captures' long RDEC at GAI 127 (the network with its moved reads: 0.60 / 0.70 / 0.80 give RDEC 117..126 within 9.2 /
// 5.8 / 5.8 % to 8 kHz and 12.6 / 8.7 / 5.3 % at 16 kHz), and on the stock's RDEC 127, where only the top octaves
// fall: 0.724 dB/s at 8 kHz, 1.173 at 16 kHz; the network falls 0.645 / 1.083 with 0.70, 0.702 / 1.155 with 0.80 (the
// hardware's T60 at RDEC 64 cannot tell them apart); the plate a compromise with 16 kHz. The network's corner moved from
// 4 to 6 kHz (with kLoopFcB in stockfx_tables.h) when the unit's decay after a stop showed the 4 and 8 kHz octaves 3 to
// 6 % short
static const double kDampDbs = 0.80, kDampHz = 6000.0, kDampDbsA = 0.25, kDampHzA = 4000.0;

namespace core {
namespace fx {
namespace sfx {

namespace {
const float kTiny = 1e-18f;   // into the tank each frame: keeps its states out of the denormals
const int kApLenB[7] = {53, 73, 113, 163, 219, 251, 367};
// 16 primes spread geometrically from 1931 to 5521 frames (40 .. 115 ms)
const int kLnB[16] = {1931, 2081, 2221, 2383, 2557, 2741, 2953, 3163, 3389, 3631, 3907, 4177, 4481, 4799, 5153, 5521};
const int kApAin[4] = {150, 214, 319, 527};
enum { D1A, D1B, DEL1, D2A, D2B, DEL2 };
const int kTank[6] = {2182, 2690, 4501, 2525, 2197, 6312};
const float kLfo1 = 0.6f, kLfo2 = 0.77f;   // Hz (the plate's two)
// the network's one LFO (the stock's level and phase move at 0.650 Hz) and its depth: the loop reads of the four longest
// lines move kModFramesB each way, lines 13 and 14 by the LFO's sine, lines 12 and 15 by its cosine (in a loop every path
// goes round, so the later generations move further); the output taps of those lines are not moved
const float kLfoB = 0.65f, kModFramesB = 8.0f;
const int kFirstMovedB = 12;   // the lines from here move (the rest are fixed)
const signed char kMoveB[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2};   // 0 fixed, 1 the sine, 2 the cosine
// the mono tap takes the line's diffused input whole and its tank part by kTapTankB (see ProcessNetwork)
const float kTapTankB = 0.10f;
// the network's output make-up in dB by RDEC (linear between the points, the last held +0.3 dB at RDEC 127): the tank part
// of the mono tap is smaller than the old network's (0.8 dB less level at RDEC 0 to 2.8 dB at RDEC 126) and the direct
// part's high shelf takes 1.7 dB at RDEC 0 to 0.2 dB at RDEC 126; this brings the golden's level (one output channel's
// energy over one send channel's) back to the stock's at its 28 RDEC values, within 0.02 dB (held non-decreasing)
const int kMakeVB[28] = {0, 4, 8, 12, 16, 20, 24, 28, 32, 40, 48, 56, 64, 72, 80, 88, 96, 100, 104, 108, 112, 116, 118, 120, 122, 124, 125, 126};
const float kMakeDbB[28] = {2.56f, 2.64f, 2.70f, 2.76f, 2.80f, 2.83f, 2.86f, 2.88f, 2.90f, 2.90f, 2.90f, 2.90f, 2.90f, 2.93f,
                            2.97f, 2.99f, 3.00f, 3.00f, 3.01f, 3.01f, 3.01f, 3.01f, 3.01f, 3.01f, 3.01f, 3.01f, 3.01f, 3.01f};
// the tank sums of the two sides each pass a short delay moved by the LFO, kSumMoveB frames each way around kSumBaseB: the
// left by the sine, the right by the cosine. A common move of the lines leaves the two sides' cross term unmoved; this
// moves it, as the stock's left and right correlation moves at the LFO
const float kSumBaseB = 8.0f, kSumMoveB = 0.6f;
const int kSumRingB = 24;
// the first pass of the tank's taps (each line's diffused input, one line length late, through the line's own loop
// filters): a share of it leaves the moved sums and comes out unmoved in one mono pattern (on both sides the sign of
// one side, the left's on the odd lines and the right's on the even ones), above a one-pole high-pass. The share is
// kFirstShareB for the lines up to kFirstMs0B long and falls linearly to 0 at kFirstMs1B: the unit's early part stays
// L / R correlated (and repeats exactly) to some 100 ms and holds most of its high octaves' L / R correlation there,
// while its later part is uncorrelated
const float kFirstShareB = 0.72f, kFirstMs0B = 60.0f, kFirstMs1B = 130.0f, kFirstHpHzB = 1500.0f;
// the direct part (the diffused input and the mono tap) through a high shelf: a one-pole low-pass at kDirHzB plus
// kDirHfB of the rest, so -1.1 dB at 2 kHz, -2.0 at 3k, -2.8 at 4k, -4.5 at 8k, -5.3 at 16k. The tank's taps are read
// after the loop's filters, the direct part was not; with it as bright as the input the unit's late high octaves (its
// energy still to come after a stop, 4 to 16 kHz) came out 2 to 4.4 dB short. kDirHfB is fitted to those figures. The
// older stock captures, not used in the fit (RDEC 0 .. 120 at GAI 64, FRQ 0 .. 127 at GAI 0 and 127), agree: their
// share of the 4 .. 16 kHz energy later than 0.2 s is 0.1 .. 2.5 dB from the stock's with the shelf, 0.7 .. 5.9 dB
// short without it. Without it the 4 .. 16 kHz L / R correlation under noise also comes out 0.14 .. 0.17 over the
// unit's (the direct part is mono)
const float kDirHzB = 3000.0f, kDirHfB = 0.42f;
// the network's RDEC-dependent output gains (the make-up, the early gain) glide to a new word's value (a one-pole at
// this corner: 5 ms) rather than step; a fresh or cleared reverb takes the words' values at once
const float kGainGlideHzB = 32.0f;
const int kPreSize = 32768;                // PRE 127: 16129 frames plus the latency

const float kLcLo = 6.0f;   // the loop shelf's coefficient table starts at 2^6 = 64 Hz, 32 entries an octave
inline float flush0(float x) { return (x > -1e-20f && x < 1e-20f) ? 0.0f : x; }
// the one-pole low-pass with its zero at Nyquist at fc: y = b (x + x1) + p y1 (control side)
void lp_nyq(double fc, float* b, float* p) {
  if (fc > 0.49 * kSampleRate) fc = 0.49 * kSampleRate;
  const double t = tan(M_PI * fc / kSampleRate);
  *b = (float)(t / (1.0 + t)), *p = (float)((1.0 - t) / (1.0 + t));
}
int pow2_above(int n) {
  int p = 1;
  while (p < n) p <<= 1;
  return p;
}
// the plate's loop-length factor by RDEC (linear between the calibration points)
float plate_lscale(int rdec) {
  int i = 0;
  while (i < 15 && rdec > kCalVA[i + 1]) ++i;
  const float t = (float)(rdec - kCalVA[i]) / (float)(kCalVA[i + 1] - kCalVA[i]);
  return kCalLsA[i] + t * (kCalLsA[i + 1] - kCalLsA[i]);
}
}  // namespace

double network_makeup_db(int rdec) {
  const int v = clamp_v(rdec);
  int i = 0;
  while (i < 26 && v > kMakeVB[i + 1]) ++i;
  const double t = v > kMakeVB[27] ? 1.0 : (double)(v - kMakeVB[i]) / (kMakeVB[i + 1] - kMakeVB[i]);
  return v > kMakeVB[27] ? kMakeDbB[27] + 0.3 : kMakeDbB[i] + t * (kMakeDbB[i + 1] - kMakeDbB[i]);
}

void StockReverb::Layout() {
  int off = 0;
  auto take = [&](int len) {
    const int n = pow2_above(len + 8);
    Line l{off, n - 1};
    off += n;
    return l;
  };
  pre_ = take(kPreSize - 8);
  const int base = off;
  for (int i = 0; i < 7; ++i) apB_[i] = take(kApLenB[i]);
  for (int i = 0; i < kLines; ++i) lnB_[i] = take(kLnB[i]);
  // (the ring of the diffused input serves the mono tap and the first pass of every line: as long as the longest)
  tapr_ = take(kLnB[kLines - 1]), sumL_ = take(kSumRingB), sumR_ = take(kSumRingB);
  int top = off;
  off = base;   // the plate shares the space after the pre-delay (one core runs at a time)
  for (int i = 0; i < 4; ++i) apA_[i] = take(kApAin[i]);
  for (int i = 0; i < 6; ++i) tA_[i] = take(kTank[i]);
  sdA_ = take(kSideDelayA[2]);
  top_ = off > top ? off : top;
}

void StockReverb::Init() {
  Layout();
  for (int v = 0; v < 128; ++v) fcoef_[v] = onepole(rfilter_hz(v));
  {
    const double dbs = kDampDbs, fc = kDampHz, dbsA = kDampDbsA, fcA = kDampHzA;
    dpaB_ = onepole((float)fc), dpaA_ = onepole((float)fcA);
    for (int i = 0; i < kLines; ++i) hdB_[i] = (float)pow(10.0, -dbs * kLnB[i] / kSampleRate / 20.0);
    hdA_[0] = (float)pow(10.0, -dbsA * (kTank[D1A] + kTank[D1B] + kTank[DEL1]) / kSampleRate / 20.0);
    hdA_[1] = (float)pow(10.0, -dbsA * (kTank[D2A] + kTank[D2B] + kTank[DEL2]) / kSampleRate / 20.0);
  }
  for (int v = 0; v < 128; ++v) {
    const float T = t60(v), R = shelf_r(v);
    for (int i = 0; i < kLines; ++i) gB_[v][i] = decay_gain(kLnB[i], T), hB_[v][i] = shelf_gain(kLnB[i], R);
    lp_nyq(shelf_fc(0, v), &sibB_[v], &sipB_[v]);
    shaA_[v] = onepole(shelf_fc(1, v));
    const double ls = plate_lscale(v);
    const double L1 = (kTank[D1A] + kTank[D1B] + kTank[DEL1]) * ls, L2 = (kTank[D2A] + kTank[D2B] + kTank[DEL2]) * ls;
    k1A_[v] = (float)pow(10.0, -3.0 * L1 / (kSampleRate * T)), k2A_[v] = (float)pow(10.0, -3.0 * L2 / (kSampleRate * T));
    const float kl = (float)pow(10.0, -3.0 * kTank[D1B] / (kSampleRate * kApFloorA * T));
    kaplA_[v] = kl < kApA ? kl : kApA;
    lmeanA_[v] = (float)(0.5 * (L1 + L2));
  }
  for (int i = 0; i < kLines; ++i) gT_[i] = decay_gain(kLnB[i], 0.45f);
  for (int j = 0; j <= kLc; ++j) lp_nyq(pow(2.0, kLcLo + j / 32.0), &lcb_[j], &lcp_[j]);
  SetLoopShelf(kLoopFcB, kLoopPowB);
  SetEarly(kTapOffB, kTapGB, kEB, kTB);
  for (int i = 0; i < kLines; ++i) {   // the first pass's unmoved share and mono sign by line
    const float ms = 1000.0f * (float)kLnB[i] / kSampleRate;
    const float t = ms <= kFirstMs0B ? 1.0f : ms >= kFirstMs1B ? 0.0f : (kFirstMs1B - ms) / (kFirstMs1B - kFirstMs0B);
    fwB_[i] = kFirstShareB * t, fmB_[i] = (i & 1) ? kSignL[i] : kSignR[i];
  }
  fha_ = onepole(kFirstHpHzB), dsa_ = onepole(kDirHzB);
  for (int v = 0; v < 128; ++v) {   // the early gain: dB by RDEC, linear between the table's points, 0 from RDEC 64
    int i = 0;
    while (i < 8 && v > kEarlyVB[i + 1]) ++i;
    const double t = v >= kEarlyVB[9] ? 1.0 : (double)(v - kEarlyVB[i]) / (kEarlyVB[i + 1] - kEarlyVB[i]);
    const double db = v >= kEarlyVB[9] ? 0.0 : kEarlyDbB[i] + t * (kEarlyDbB[i + 1] - kEarlyDbB[i]);
    egB_[v] = (float)pow(10.0, db / 20.0);
  }
  for (int v = 0; v < 128; ++v) mkB_[v] = (float)pow(10.0, network_makeup_db(v) / 20.0);
  gsk_ = onepole(kGainGlideHzB);
  const double w1 = 2 * M_PI * kLfo1 / kSampleRate, w2 = 2 * M_PI * kLfo2 / kSampleRate;
  cw1_ = (float)cos(w1), sw1_ = (float)sin(w1), cw2_ = (float)cos(w2), sw2_ = (float)sin(w2);
  cwB_ = (float)cos(2 * M_PI * kLfoB / kSampleRate), swB_ = (float)sin(2 * M_PI * kLfoB / kSampleRate);
  memset(pool_, 0, sizeof pool_);
  w_ = 0, core_ = 0, faults_ = 0, kill_req_ = 0, tails_req_ = 0, end_req_ = 0, tails_t_ = -1, clearing_ = false;
  Reset();
  Set(ReverbWords());
}

void StockReverb::SetLoopShelf(float fc_factor, float pw) {
  for (int v = 0; v < 128; ++v) {
    lfcB_[v] = (float)log2((double)fc_factor * shelf_fc(0, v));
    for (int i = 0; i < kLines; ++i) lhB_[v][i] = (float)(pw * log2((double)hB_[v][i]));
  }
}

void StockReverb::SetEarly(int tap_off, float tap_gain, float eb, float tb) {
  tap_off_ = tap_off < 1 ? 1 : tap_off > kLnB[kTapLineB] ? kLnB[kTapLineB] : tap_off;
  tap_g_ = tap_gain, eb_ = eb, tb_ = tb;
}

void StockReverb::Reset() {
  lps_ = hps_ = hpx_ = iss_ = isx_ = 0.0f;
  for (int i = 0; i < kLines; ++i) lp_[i] = lx_[i] = dp_[i] = dpt_[i] = lpt_[i] = lxt_[i] = dpf_[i] = lpf_[i] = lxf_[i] = 0.0f;
  for (int i = 0; i < 3; ++i) fhs_[i] = 0.0f;
  for (int i = 0; i < kFirstRing; ++i) fq_[i] = 0.0f;
  dss_ = 0.0f;
  mks_ = mk_, egs_ = eg_, snap_ = true;
  lpA_[0] = lpA_[1] = dpA_[0] = dpA_[1] = 0.0f;
  s1_ = s2_ = sB_ = 0.0f, c1_ = c2_ = cB_ = 1.0f;
}

void StockReverb::SetCore(int core) {
  const int c = core ? 1 : 0;
  if (c == core_) return;
  core_ = c;
  Set(words_, comp_);   // (the other core's tables)
  kill_req_ = 1;
}

void StockReverb::Set(const ReverbWords& w, int comp) {
  words_ = w, comp_ = comp;
  const int hp = clamp_v(w.rhpf), lv = clamp_v(w.rhpf) + clamp_v(w.rlpf);
  hpa_ = hp > 0 ? fcoef_[hp] : 0.0f;
  lpa_ = lv >= 127 ? 1.0f : fcoef_[lv];
  pre_frames_ = (int)reverb_pre(w.pre, core_ ? kLatA : kLatB, comp);
  const int rdec = clamp_v(w.rdec), gai = clamp_v(w.gai), frq = clamp_v(w.frq);
  sib_ = sibB_[frq], sip_ = sipB_[frq], ish_ = (float)gai * (1.0f / 127.0f);   // (the input mix, both cores)
  if (core_ == 0) {
    g_ = gB_[rdec], h_ = hB_[gai], eg_ = egB_[rdec], mk_ = mkB_[rdec];
    if (snap_) mks_ = mk_, egs_ = eg_;
    for (int i = 0; i < kLines; ++i) {   // the loop shelf's corner: a log2 sum, then the coefficient table
      float x = (lfcB_[frq] + lhB_[gai][i] - kLcLo) * 32.0f;
      x = x < 0.0f ? 0.0f : x > (float)kLc - 0.001f ? (float)kLc - 0.001f : x;
      const int k = (int)x;
      const float f = x - (float)k;
      lb_[i] = lcb_[k] + f * (lcb_[k + 1] - lcb_[k]), lpp_[i] = lcp_[k] + f * (lcp_[k + 1] - lcp_[k]);
    }
  } else {
    k1_ = k1A_[rdec], k2_ = k2A_[rdec], kapl_ = kaplA_[rdec], sha_ = shaA_[frq];
    hA_ = expf(-shelf_r(gai) * lmeanA_[rdec] / kSampleRate * (float)(M_LN10 / 20.0));
  }
}

float StockReverb::Cub(Line l, float k) const {   // a 4-point cubic read k frames back (k >= 2)
  const int i = (int)k;
  const float f = k - (float)i;
  const float xm = Rd(l, i - 1), x0 = Rd(l, i), x1 = Rd(l, i + 1), x2 = Rd(l, i + 2);
  const float c = (x1 - xm) * 0.5f, v = x0 - x1, ww = c + v, a = ww + v + (x2 - x0) * 0.5f, bn = ww + a;
  return (((a * f) - bn) * f + c) * f + x0;
}

void StockReverb::ProcessNetwork(float x, float* l, float* r) {
  float e = x * kGainB + kTiny;
  for (int i = 0; i < 7; ++i) e = Ap(apB_[i], kApLenB[i], e, kApB);
  const float back = (float)kModFramesB + 4.0f, mS = kModFramesB * sB_, mC = kModFramesB * cB_;
  float q[kLines], aL = 0.0f, aR = 0.0f;
  // one line's loop filters (the damping, then the shelf): v in, the filtered f out, q[i] the loop's gain on it
  auto filt = [&](int i, float v) {
    dp_[i] = flush0(dp_[i] + dpaB_ * (v - dp_[i]));
    v = dp_[i] + hdB_[i] * (v - dp_[i]);
    lp_[i] = flush0(lb_[i] * (v + lx_[i]) + lpp_[i] * lp_[i]), lx_[i] = v;
    const float f = lp_[i] + h_[i] * (v - lp_[i]);
    q[i] = g_[i] * f;
    return f;
  };
  // the output tap is read after the loop's filters (the damping and the shelf)
  for (int i = 0; i < kFirstMovedB; ++i) {   // the fixed lines: the loop's read is the tap's
    const float tf = filt(i, Rd(lnB_[i], kLnB[i]));
    aL += kSignL[i] * tf, aR += kSignR[i] * tf;
  }
  for (int i = kFirstMovedB; i < kLines; ++i) {   // the moved reads: the loop's; the output tap stays at a fixed read (the
    const int mv = kMoveB[i];                     // stock repeats its first 130 ms), through its own copy of the filters
    const float t = Rd(lnB_[i], kLnB[i] - 2);
    filt(i, Cub(lnB_[i], (float)kLnB[i] - back - (mv == 1 ? mS : mC)));
    dpt_[i] = flush0(dpt_[i] + dpaB_ * (t - dpt_[i]));
    const float u = dpt_[i] + hdB_[i] * (t - dpt_[i]);
    lpt_[i] = flush0(lb_[i] * (u + lxt_[i]) + lpp_[i] * lpt_[i]), lxt_[i] = u;
    const float tf = lpt_[i] + h_[i] * (u - lpt_[i]);
    aL += kSignL[i] * tf, aR += kSignR[i] * tf;
  }
  for (int len = 1; len < kLines; len <<= 1)   // the fast Walsh-Hadamard transform: 64 adds
    for (int i = 0; i < kLines; i += len << 1)
      for (int j = i; j < i + len; ++j) {
        const float u = q[j], v = q[j + len];
        q[j] = u + v, q[j + len] = u - v;
      }
  // (the tap before the write; its offset also sets the phase a steady sine's tap meets: stockfx_tables.h). The mono tap
  // is the line's diffused input (kept in its own ring) plus kTapTankB of the line's tank part
  const float e4 = 0.25f * e;
  Wr(tapr_, e4);
  const float er = Rd(tapr_, tap_off_), ln = Rd(lnB_[kTapLineB], tap_off_);
  const float tap = tap_g_ * (er + kTapTankB * (ln - er));
  mks_ += gsk_ * (mk_ - mks_), egs_ += gsk_ * (eg_ - egs_);
  dss_ = flush0(dss_ + dsa_ * (egs_ * eb_ * e + tap - dss_));   // (the direct part's high shelf)
  const float d = dss_ + kDirHfB * (egs_ * eb_ * e + tap - dss_);
  // the first pass: each line's diffused input one line length back (a fixed tap's read, as above), its share through
  // the line's own loop filters; summed in the two sides' patterns (taken off the moved sums) and in the mono one
  float fl = 0.0f, fr = 0.0f, fm = 0.0f;
  for (int i = 0; i < kLines; ++i) {
    const float xf = fwB_[i] * Rd(tapr_, i < kFirstMovedB ? kLnB[i] : kLnB[i] - 2);
    dpf_[i] = flush0(dpf_[i] + dpaB_ * (xf - dpf_[i]));
    const float v = dpf_[i] + hdB_[i] * (xf - dpf_[i]);
    lpf_[i] = flush0(lb_[i] * (v + lxf_[i]) + lpp_[i] * lpf_[i]), lxf_[i] = v;
    const float y = lpf_[i] + h_[i] * (v - lpf_[i]);
    fl += kSignL[i] * y, fr += kSignR[i] * y, fm += fmB_[i] * y;
  }
  fhs_[0] = flush0(fhs_[0] + fha_ * (fl - fhs_[0])), fhs_[1] = flush0(fhs_[1] + fha_ * (fr - fhs_[1]));
  fhs_[2] = flush0(fhs_[2] + fha_ * (fm - fhs_[2]));
  aL -= fl - fhs_[0], aR -= fr - fhs_[1];
  for (int i = 0; i < kLines; ++i) Wr(lnB_[i], e4 + 0.25f * q[i]);
  // the two sides' tank sums, each through its own moved delay (4-point cubic); the mono first pass unmoved, at the
  // moved delays' centre
  Wr(sumL_, aL), Wr(sumR_, aR);
  const uint32_t fi = w_ & (uint32_t)(kFirstRing - 1);
  const float m = fq_[(w_ - (uint32_t)kSumBaseB) & (uint32_t)(kFirstRing - 1)];
  fq_[fi] = fm - fhs_[2];
  *l = mks_ * (d + tb_ * (Cub(sumL_, kSumBaseB + kSumMoveB * sB_) + m)),
  *r = mks_ * (d + tb_ * (Cub(sumR_, kSumBaseB + kSumMoveB * cB_) + m));
}

void StockReverb::ProcessPlate(float x, float* l, float* r) {
  float acc = x * kGainA + kTiny;
  for (int i = 0; i < 4; ++i) acc = Ap(apA_[i], kApAin[i], acc, kApA);
  const float apout = acc;
  const float a1 = 40.0f * kModA, a2 = 50.0f * kModA, l1 = 0.5f - 0.5f * c1_, l2 = 0.5f - 0.5f * c2_;
  // left half
  acc = apout + k1_ * Cub(tA_[DEL2], (float)kTank[DEL2] - 3.0f - a2 + a2 * l2);
  dpA_[0] = flush0(dpA_[0] + dpaA_ * (acc - dpA_[0]));
  acc = dpA_[0] + hdA_[0] * (acc - dpA_[0]);
  lpA_[0] = flush0(lpA_[0] + sha_ * (acc - lpA_[0]));
  acc = lpA_[0] + hA_ * (acc - lpA_[0]);
  acc = Ap(tA_[D1A], kTank[D1A], acc, -kapl_);
  acc = Ap(tA_[D1B], kTank[D1B], acc, kapl_);
  const float wl = acc;
  // right half (reads its line before this frame's write: a full line of delay)
  acc = apout + k2_ * Cub(tA_[DEL1], (float)kTank[DEL1] - 3.0f - a1 + a1 * l1);
  Wr(tA_[DEL1], wl);
  dpA_[1] = flush0(dpA_[1] + dpaA_ * (acc - dpA_[1]));
  acc = dpA_[1] + hdA_[1] * (acc - dpA_[1]);
  lpA_[1] = flush0(lpA_[1] + sha_ * (acc - lpA_[1]));
  acc = lpA_[1] + hA_ * (acc - lpA_[1]);
  acc = Ap(tA_[D2A], kTank[D2A], acc, kapl_);
  acc = Ap(tA_[D2B], kTank[D2B], acc, -kapl_);
  const float wr = acc;
  Wr(tA_[DEL2], wr);
  const float M = 0.5f * (wl + wr), S = 0.5f * (wl - wr);
  Wr(sdA_, S);
  const float Sd = kSideWeightA[0] * Rd(sdA_, kSideDelayA[0]) + kSideWeightA[1] * Rd(sdA_, kSideDelayA[1]) +
                   kSideWeightA[2] * Rd(sdA_, kSideDelayA[2]);
  const float e = kEA * apout;
  *l = e + kTA * (M + Sd), *r = e + kTA * (M - Sd);
}

void StockReverb::Process(const float (*in)[2], float (*out)[2], int n, float gate_peak) {
  if (top_ > kPool) {   // (a layout past the pool: never with today's lines, test_stock_reverb checks; silent, never past it)
    for (int i = 0; i < n; ++i) out[i][0] = out[i][1] = 0.0f;
    ++faults_;
    return;
  }
  if (kill_req_) {
    kill_req_ = 0, tails_req_ = 0, end_req_ = 0, tails_t_ = -1;
    clearing_ = true, clear_pos_ = 0;
    Reset();
  }
  if (end_req_) end_req_ = 0, tails_t_ = -1;   // a note-on / PLAY (before a request of this block: that note came first)
  if (tails_req_) {   // the plate's short-decay coefficients, once a request (the pow()s stay out of the blocks)
    tails_req_ = 0, tails_t_ = 0;
    const double ls = plate_lscale(clamp_v(words_.rdec));
    const double L1 = (kTank[D1A] + kTank[D1B] + kTank[DEL1]) * ls, L2 = (kTank[D2A] + kTank[D2B] + kTank[DEL2]) * ls;
    k1T_ = (float)pow(10.0, -3.0 * L1 / (kSampleRate * 0.45)), k2T_ = (float)pow(10.0, -3.0 * L2 / (kSampleRate * 0.45));
    const float kl = (float)pow(10.0, -3.0 * kTank[D1B] / (kSampleRate * kApFloorA * 0.45));
    kaplT_ = kl < kApA ? kl : kApA;
  }
  const float *g_keep = g_, k1_keep = k1_, k2_keep = k2_, kapl_keep = kapl_;
  bool short_decay = false;
  if (tails_t_ >= 0 && !clearing_) {   // STOP STOP: held for kTailsHoldFrames, then T60 0.45 s until new input or kTailsMaxFrames
    float pk = gate_peak;   // (the caller's: the send bus before the DREV tap; else this input)
    if (pk < 0.0f) {
      pk = 0.0f;
      for (int i = 0; i < n; ++i) pk = fmaxf(pk, fmaxf(fabsf(in[i][0]), fabsf(in[i][1])));
    }
    if (pk > 2e-5f || tails_t_ >= kTailsMaxFrames) tails_t_ = -1;
    else if (tails_t_ >= kTailsHoldFrames) {
      short_decay = true;
      if (core_ == 0) g_ = gT_;
      else k1_ = k1T_, k2_ = k2T_, kapl_ = kaplT_;
    }
    if (tails_t_ >= 0) tails_t_ += n;
  }
  if (clearing_) {   // a piece of the pool a call; silent meanwhile
    int m = top_ - clear_pos_;
    if (m > kClearChunk) m = kClearChunk;
    memset(&pool_[clear_pos_], 0, (size_t)m * sizeof(float));
    clear_pos_ += m;
    if (clear_pos_ >= top_) clearing_ = false;
    for (int i = 0; i < n; ++i) out[i][0] = out[i][1] = 0.0f;
    w_ += (uint32_t)n;
    return;
  }
  for (int i = 0; i < n; ++i) {
    float xl = in[i][0], xr = in[i][1];
    xl = InClamp(xl, &faults_), xr = InClamp(xr, &faults_);
    float x = xl + xr;
    lps_ = flush0(lps_ + lpa_ * (x - lps_));
    if (lpa_ < 1.0f) x = lps_;
    if (hpa_ > 0.0f) {   // RHPF: one pole, its zero at 0 Hz, unity at Nyquist (as the delay's high-pass)
      const float c = 1.0f - hpa_, y = flush0(c * hps_ + 0.5f * (1.0f + c) * (x - hpx_));
      hpx_ = x, hps_ = y, x = y;
    }
    Wr(pre_, x);
    x = Rd(pre_, pre_frames_ - 1);
    iss_ = flush0(sib_ * (x + isx_) + sip_ * iss_), isx_ = x;   // the input mix: dry x GAI / 127, the low-pass the rest
    x = iss_ + ish_ * (x - iss_);
    if (core_ == 0) ProcessNetwork(x, &out[i][0], &out[i][1]);
    else ProcessPlate(x, &out[i][0], &out[i][1]);
    // the LFOs (quadrature, one rotation a frame): the network's one, the plate's two
    if (core_ == 0) {
      const float sb = sB_ * cwB_ + cB_ * swB_, cb = cB_ * cwB_ - sB_ * swB_;
      sB_ = sb, cB_ = cb;
    } else {
      const float s1 = s1_ * cw1_ + c1_ * sw1_, c1 = c1_ * cw1_ - s1_ * sw1_;
      const float s2 = s2_ * cw2_ + c2_ * sw2_, c2 = c2_ * cw2_ - s2_ * sw2_;
      s1_ = s1, c1_ = c1, s2_ = s2, c2_ = c2;
    }
    ++w_;
  }
  snap_ = false;
  if (short_decay) g_ = g_keep, k1_ = k1_keep, k2_ = k2_keep, kapl_ = kapl_keep;
  // keep the LFOs on the unit circle
  const float k1 = 1.5f - 0.5f * (s1_ * s1_ + c1_ * c1_), k2 = 1.5f - 0.5f * (s2_ * s2_ + c2_ * c2_),
              kb = 1.5f - 0.5f * (sB_ * sB_ + cB_ * cB_);
  s1_ *= k1, c1_ *= k1, s2_ *= k2, c2_ *= k2, sB_ *= kb, cB_ *= kb;
}

}  // namespace sfx
}  // namespace fx
}  // namespace core
