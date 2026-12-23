// core/fx/stockfx_laws.h - the Rytm's stock DELAY and REVERB as measured from outside (black-box captures of the stock
// effects with our own test signals, and recordings of the hardware): every law the Pi's stock-following pair
// (stock_delay.h, stock_reverb.h) uses, as pure functions of the FX track's words and the tempo. Units: bus samples are
// fractions of the stock bus's full scale (1.0); v is a word 0..127; frames at 48 kHz; delay times in 1/16 frame where
// the stock's smoother works in them. The fitted tables are stockfx_tables.h (tools/stockfx/fit_tables.py).
// Tested one law at a time in core/tests/test_stockfx_laws.cpp. The functions that call pow / exp are for the control
// side (building tables at init, on a word change), never per sample.
#pragma once
#include <math.h>
#include <stdint.h>

#include "fx/stockfx_tables.h"

namespace core {
namespace fx {
namespace sfx {

const float kSampleRate = 48000.0f;
const float kStageGain = 1.95588f;   // the delay's gain stage at DOV 0, small-signal (the first echo over the input)
const float kLoopTrim = 1.0f;    // the feedback path's own factor: echo k + 1 over echo k is G x FDB / 127 x this (the golden echo peaks put it at 1)
const float kDrev = 1.0f;            // DREV 127 feeds the reverb as a direct REV 127 send does (hardware)
// a Pi return sample lands at a stock return word x 6.07 (hardware, both pairs: MAIN per word over MAIN per Pi sample
// is 6.155, times the unit's echo word over the delay law's, 0.986, as our delay gives the law)
const float kK = 6.07f;

inline int clamp_v(int v) { return v < 0 ? 0 : v > 127 ? 127 : v; }
// an input sample: past +-4 clamped there; a NaN or an infinity -> 0, counted in *faults
inline float InClamp(float x, uint32_t* faults) {
  if (x >= -4.0f && x <= 4.0f) return x;
  if (x > 4.0f && x < 3.0e38f) return 4.0f;
  if (x < -4.0f && x > -3.0e38f) return -4.0f;
  ++*faults;
  return 0.0f;
}

// ---- the sends (each track's DEL / REV, its PAN): bus = stem x (v / 128)^2 / 4 x the pan side
inline float send_gain(int v) {
  const float g = (float)clamp_v(v) / 128.0f;
  return g * g / 4.0f;
}
// linear balance: L x (1 - b), R x (1 + b), b = (PAN - 64) / 63 clamped to +-1
inline void pan_gains(int pan, float* l, float* r) {
  float b = (float)(clamp_v(pan) - 64) / 63.0f;
  b = b < -1.0f ? -1.0f : b > 1.0f ? 1.0f : b;
  *l = 1.0f - b, *r = 1.0f + b;
}

// ---- the delay time. N = (TIM + 1) x 90000 / BPM frames; the smoother works in 1/16 frame: T16 = floor(16 N). tim256:
// the TIM word in 1/256 of a step (it glides when moved); bpm120: the tempo in 1/120 BPM (the report's own unit; 30..300 BPM)
inline int32_t time_t16_120(int tim256, int bpm120) {
  if (bpm120 < 3600) bpm120 = 3600;
  if (bpm120 > 36000) bpm120 = 36000;
  if (tim256 < 0) tim256 = 0;
  if (tim256 > (127 << 8)) tim256 = 127 << 8;
  return (int32_t)(((int64_t)(tim256 + 256) * 675000) / bpm120);   // 16 x 90000 / 256 x 120 = 675000
}
// the same at 0.1 BPM (a round tempo gives the same T16 as the 1/120 form)
inline int32_t time_t16(int tim256, int bpm10) { return time_t16_120(tim256, bpm10 < 300 ? 3600 : bpm10 > 3000 ? 36000 : bpm10 * 12); }
// a TIM word that steps (a CC, the Pi's console) reaches the smoother as the stock's CC'd word does: once a 32-frame
// period w += kTimWordA (W - w), the word read rounded, so it arrives as an exponential of 22 ms (the hardware: 21.9 and
// 22.0 ms; our captures of the stock's word: 0.970 of the rest left a period, rounded to the 1/256 step)
const float kTimWordA = 0.03f;
inline float tim_word_step(float w, int target) { return w + kTimWordA * ((float)target - w); }
inline int tim_word(float w) { return (int)floorf(w + 0.5f); }
// once a 32-frame period: D += floor((T - D) / 256) (a 171 ms glide; rising it stops 255 short, falling it lands)
inline int32_t smoother_step(int32_t d16, int32_t t16) { return d16 + ((t16 - d16) >> 8); }   // (>> is floor)
// where the smoother rests: from above at T, from below at T - 255
inline int32_t d16_reached(int32_t t16, bool from_below) { return from_below ? t16 - 255 : t16; }
// the settled read: a whole, even frame count
inline int32_t settled_frames(int32_t d16) { return (d16 >> 5) << 1; }

// ---- the gain stage (in the loop) and the overdrive
inline float dov_gain(int dov) { return kDovG[clamp_v(dov)]; }
// y = S_DOV(u) = sign(u) (G / a) (1 - exp(-(a |u|)^p))^(1/p), a = a0 + a1 DOV: one shape for every DOV, its drive
// linear in DOV, its ceiling G / a (0.88 of full scale at DOV 64, 0.64 at 127). DOV 0 compresses too, as the same
// family with p = 1: y = sign(u) (G / a) (1 - exp(-a |u|)), its deficit under G almost a |u| / 2. From our captures of
// the unit at DOV 0: the echo falls under the small-signal gain in proportion to its level (0.35 % at a stage input of
// 0.1, 1.03 % at 0.3), the same on the first echo and on every repeat at any FDB and TIM; one pass of the loop
// predicted from the unit's own echo before it, 14 rings, fits p = 1 (free: 0.995) within 0.007 % rms; the rings
// replayed pass by pass (31 rings, stage inputs 0.002 .. 0.5) put a at 0.0700 with kZeroLoopTrim, every level band
// within 5 ppm a pass. The DOV >= 1 law at a0 gives 70 % of it: its p = 1.053 bends too little at these levels. Control
// side: it builds the stage's table
const double kOdZeroA = 0.0700;
// the same rings, at levels where the compression stays under 0.03 %, gain over G x FDB / 127: 39 .. 40 ppm a pass at
// FDB 12 .. 120 (TIM 3 .. 47) and 25 ppm at FDB 127 (0.2 ppm of scatter within a ring). 35 ppm is a compromise between
// the two groups: the model is 4 .. 5 ppm cold below FDB 127 and about 10 ppm hot at 127, under 0.0001 dB a pass. It is
// the loop's own factor at DOV 0 (the golden echo peaks put kLoopTrim at 1 within 0.1 %; whether it holds at DOV >= 1
// too is not measured, so the overdrive keeps 1)
const float kZeroLoopTrim = 1.000035f;
inline float dov_curve(int dov, float u) {
  dov = clamp_v(dov);
  const float g = kDovG[dov];
  const double a = dov ? kOdA0 + kOdA1 * dov : kOdZeroA, x = a * fabs((double)u);
  if (x < 1e-9) return g * u;
  const double y = (double)g / a * (dov ? pow(1.0 - exp(-pow(x, kOdP)), 1.0 / kOdP) : -expm1(-x));
  return (float)(u < 0 ? -y : y);
}
inline float feedback(int fdb) { return (float)clamp_v(fdb) / 127.0f * kLoopTrim; }

// ---- the filters: one coefficient table for both. Low-pass y += a (x - y) at min(127, DHPF + DLPF), out at 127;
// high-pass y = c y1 + (1 + c) / 2 (x - x1), c = 1 - a(DHPF), never out (4.7 Hz at 0)
inline float coef(int v) { return kCoef[clamp_v(v)]; }
inline int lp_index(int hp, int lp) {
  const int s = clamp_v(hp) + clamp_v(lp);
  return s > 127 ? 127 : s;
}
inline bool lp_on(int hp, int lp) { return lp_index(hp, lp) < 127; }

// ---- the input matrix (where the lines are written; the outputs read the left line to L, the right line to R,
// whatever X is: the hardware's X switch acts one delay time later). s = (64 - WID) / 64. Line L takes ll inL + lr inR,
// line R rl inL + rr inR, each with the feedback: X off from its own line, X on from the other (ping-pong), and X on
// writes the inputs' mono sum, (1 + s) of it into line L and (1 - s) into line R
struct Matrix {
  float ll, lr, rl, rr;
};
inline Matrix matrix(bool x_on, int wid) {
  const float s = (float)(64 - clamp_v(wid)) / 64.0f;
  if (x_on) return Matrix{(1.0f + s) / 2.0f, (1.0f + s) / 2.0f, (1.0f - s) / 2.0f, (1.0f - s) / 2.0f};
  if (s >= 0.0f) return Matrix{1.0f - s / 2.0f, s / 2.0f, 0.0f, 1.0f - s};
  return Matrix{1.0f + s, 0.0f, -s / 2.0f, 1.0f + s / 2.0f};
}

// ---- the returns (stock DAC word over bus full scale) and DREV
inline float delay_return(int dvol, int lev) {
  const float g = (float)clamp_v(dvol) / 128.0f * ((float)clamp_v(lev) / 128.0f);
  return g * g;
}
inline float reverb_return(int rvol, int lev) { return 2.0f * delay_return(rvol, lev); }
// the reverb's level: the reverb cores are fitted to the emulator captures, whose reverb bus stands about 40 dB over the
// unit's against the send. Our captures of the unit's stock reverb put it here: its return word over the BD stem under
// steady noise at REV 127, RVOL 127, LEV 100 is -15.10 dB rms (L, R within 0.02), where the cores and the laws alone give
// +25.28: 40.36 dB over (40.2 .. 41.9 by octave 125 Hz .. 4 kHz, 38.4 .. 39.3 at 8 and 16 kHz); the BD hits of the
// hardware checks agree within 1.5 dB. One factor on the reverb's output, before the return law (DREV feeds the reverb
// inside it, as a send does)
const float kRevLevel = 0.00959f;   // -40.36 dB
inline float drev_gain(int drev) {
  const float g = (float)clamp_v(drev) / 127.0f;
  return kDrev * g * g;
}
// the Pi's sample for a stock return word: x kK on both pairs, in phase with the word. The PRE pair (host -> Rytm 2/3)
// reaches the Rytm's MAIN inverted; the Pi's output stage negates it once for every return, so the sign is not here
inline float return_k(bool) { return kK; }

// ---- the reverb
inline int pre_frames(int pre) { return clamp_v(pre) * clamp_v(pre); }
inline float t60(int rdec) { return kT60[clamp_v(rdec)]; }   // s; 127: a hold (1000 s)
// a line of len frames, decaying 60 dB in t60 s (control side)
inline float decay_gain(int len, float t60s) { return (float)pow(10.0, -3.0 * len / ((double)kSampleRate * t60s)); }
inline float shelf_r(int gai) { return kShelfR[clamp_v(gai)]; }   // dB a second of extra high-frequency decay
// the high-frequency gain of a line of len frames for R dB a second (control side)
inline float shelf_gain(int len, float r) { return (float)pow(10.0, -(double)r * len / kSampleRate / 20.0); }
// the shelf corner (Hz) by FRQ, core 0 = the 16-line network, 1 = the plate
inline float shelf_fc(int core, int frq) {
  const float* fc = core ? kFrqFcA : kFrqFcB;
  static const int kV[5] = {0, 32, 64, 96, 127};
  frq = clamp_v(frq);
  int i = 0;
  while (i < 3 && frq > kV[i + 1]) ++i;
  const float t = (float)(frq - kV[i]) / (float)(kV[i + 1] - kV[i]);
  return fc[i] + t * (fc[i + 1] - fc[i]);
}
// the reverb's RHPF / RLPF corner (Hz) for a word, as the delay's filters (one-poles; RLPF by the width rule with RHPF)
inline float rfilter_hz(int v) { return 4.9f * (float)exp(0.0705 * clamp_v(v)); }
// a one-pole's coefficient for a corner (control side)
inline float onepole(float hz) {
  if (hz > 0.45f * kSampleRate) hz = 0.45f * kSampleRate;
  return 1.0f - (float)exp(-2.0 * M_PI * hz / kSampleRate);
}

// ---- the compensation for the Pi's return loop: the delay's return tap reads comp frames early (at most down to 4
// frames after the write); the reverb's pre-delay is PRE^2 + its latency - comp, at least 1
inline int32_t comp_frames(int32_t d, int32_t comp) {
  const int32_t m = d - 4;
  return m < 0 ? 0 : comp < m ? comp : m;
}
inline int32_t reverb_pre(int pre, int lat, int32_t comp) {
  const int32_t p = (int32_t)pre_frames(pre) + lat - comp;
  return p < 1 ? 1 : p;
}

}  // namespace sfx
}  // namespace fx
}  // namespace core
