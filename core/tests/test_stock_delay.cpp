// core/tests/test_stock_delay.cpp - the stock-following delay (core/fx/stock_delay.h) on our own test signals: the echo
// lands at the settled time, sample for sample, with the stage gain; feedback; X off and the width matrix, X on and its
// alternating echoes; the filters in the loop (echo 2 over echo 1 is echo 1 over the input); the overdrive's
// small-signal gain; DOV 0's compression (one pass and in the loop, against the unit's); the overdrive and the hard
// clip in a runaway; the time glide (no jump, lands where the smoother rests; the stepped switch); the compensation tap
// and the DREV tap; kill; silence gives exact zeros; a NaN is caught.
// The A/B against the stock's own captures is test_stockfx_golden (STOCKFX_GOLDEN).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_delay.h"
#include "stockfx_analysis.h"

using namespace core::fx::sfx;

static std::unique_ptr<StockDelay> fresh(DelayWords w, int bpm10 = 1200, bool below = false) {
  std::unique_ptr<StockDelay> d(new StockDelay());
  d->Init();
  d->Set(w, bpm10);
  d->Snap(below);
  d->OpenGate();   // (the stock's input gate is shut at a cold start: the first frames of a sound meet it; see gate_*)
  return d;
}
// run n frames of (l, r) through d; returns the output, drev in *dv when given
static std::vector<float> run(StockDelay& d, const std::vector<float>& l, const std::vector<float>& r,
                              std::vector<float>* dv = nullptr, int comp = 0) {
  const int n = (int)l.size();
  std::vector<float> o(2 * n);
  if (dv) dv->assign(n, 0.0f);
  float in[12][2], out[12][2], drev[12];
  for (int k = 0; k < n; k += 12) {
    const int m = n - k < 12 ? n - k : 12;
    for (int i = 0; i < m; ++i) in[i][0] = l[k + i], in[i][1] = r[k + i];
    d.Process(in, out, drev, m, comp);
    for (int i = 0; i < m; ++i) {
      o[2 * (k + i)] = out[i][0], o[2 * (k + i) + 1] = out[i][1];
      if (dv) (*dv)[k + i] = drev[i];
    }
  }
  return o;
}
static int peak_at(const std::vector<float>& o, int ch, int from, int to) {
  int b = from;
  for (int i = from; i < to; ++i)
    if (fabsf(o[2 * i + ch]) > fabsf(o[2 * b + ch])) b = i;
  return b;
}

static void echo_time_gain() {
  DelayWords w;
  w.tim256 = 31 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127;
  auto d = fresh(w, 1200, false);
  CHECK(d->ReadFrames() == 24000);
  std::vector<float> l(30000, 0.0f), r(30000, 0.0f);
  l[100] = 0.25f;
  std::vector<float> o = run(*d, l, r);
  CHECK(peak_at(o, 0, 0, 30000) == 24100);
  const float c = 1.0f - coef(0);   // the high-pass at 0 lets (1 + c) / 2 of an impulse's first frame through
  CHECK(fabsf(o[2 * 24100] / 0.25f - dov_curve(0, 0.25f) / 0.25f * (1 + c) / 2) < 1e-5f);   // (the stage's law: G at 0)
  for (int i = 0; i < 24100; ++i) CHECK(o[2 * i] == 0.0f && o[2 * i + 1] == 0.0f);
  CHECK(fabsf(o[2 * 24100 + 1]) == 0.0f);   // WID 64: true stereo
  // from below: 16 frames short (23984), as the hardware's second take
  w.tim256 = 31 << 8;
  auto e = fresh(w, 1200, true);
  CHECK(e->ReadFrames() == 23984);
  printf("test_stock_delay: echo time and gain ok\n");
}

static void feedback_ratio() {
  for (int f : {16, 32, 64}) {
    DelayWords w;
    w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.fdb = f;
    auto d = fresh(w, 1270, false);
    const int D = d->ReadFrames();
    CHECK(D == 2834);
    std::vector<float> l(6 * D, 0.0f), r(6 * D, 0.0f);
    l[10] = 0.05f;
    std::vector<float> o = run(*d, l, r);
    for (int k = 1; k < 5; ++k) {
      const double ratio = o[2 * (10 + (k + 1) * D)] / o[2 * (10 + k * D)];
      const float u = feedback(f) * o[2 * (10 + k * D)];   // (the stage's gain at the echo's level: DOV 0 compresses)
      const double want = dov_curve(0, u) / u * f / 127.0 * kLoopTrim * (2 - coef(0)) / 2;
      CHECK(fabs(ratio / want - 1) < 1e-3);
    }
  }
  printf("test_stock_delay: feedback ok\n");
}

static void x_and_width() {
  // X off, WID 32: left in -> 0.75 x left; right in -> 0.25 left, 0.5 right; X on, WID 0: echoes alternate L, R
  DelayWords w;
  w.tim256 = 3 << 8, w.wid = 32, w.dhpf = 0, w.dlpf = 127;
  auto d = fresh(w, 1270, false);
  const int D = d->ReadFrames();
  std::vector<float> l(2 * D, 0.0f), r(2 * D, 0.0f);
  r[10] = 0.1f;
  std::vector<float> o = run(*d, l, r);
  const float e = o[2 * (10 + D) + 1] / 0.5f, hg = (2 - coef(0)) / 2;   // the line's echo
  CHECK(fabsf(o[2 * (10 + D)] - hg * dov_curve(0, 0.025f)) < 1e-6f);
  CHECK(fabsf(o[2 * (10 + D) + 1] - hg * dov_curve(0, 0.05f)) < 1e-6f);
  CHECK(e > 0.19f);
  w.x = 1, w.wid = 0, w.fdb = 64;
  auto x = fresh(w, 1270, false);
  std::vector<float> l2(5 * D, 0.0f), r2(5 * D, 0.0f);
  l2[10] = 0.05f, r2[10] = 0.05f;
  std::vector<float> p = run(*x, l2, r2);
  for (int k = 1; k <= 4; ++k) {
    const float L = p[2 * (10 + k * D)], R = p[2 * (10 + k * D) + 1];
    // (the other side holds only the high-pass's own tail, which never stops: it is never out)
    if (k & 1) CHECK(fabsf(L) > 0.01f && fabsf(R) < 1e-3f * fabsf(L));
    else CHECK(fabsf(R) > 0.01f && fabsf(L) < 1e-3f * fabsf(R));
  }
  // X on ignores the input's pan: left only and right only give the same echoes
  auto y1 = fresh(w, 1270, false), y2 = fresh(w, 1270, false);
  std::vector<float> a(3 * D, 0.0f), z(3 * D, 0.0f);
  a[10] = 0.1f;
  std::vector<float> q1 = run(*y1, a, z), q2 = run(*y2, z, a);
  CHECK(!memcmp(q1.data(), q2.data(), q1.size() * sizeof(float)));
  printf("test_stock_delay: X and WID ok\n");
}

// X switched while the loop repeats (the hardware's take: WID 0, FDB 48, DOV 0, noise on the left): a jump of the
// routing where the lines are written (the input matrix and the feedback), within the block, with no fade; the lines
// keep what they hold; the outputs read the left line to L and the right one to R whatever X is. So nothing changes at
// the output until one delay time after the switch; after X on, each echo moves to the other side at its next pass;
// after X off, each stays on the side it is on. Every repeat keeps the loop's gain (no fade, nothing cleared)
static void x_switch() {
  DelayWords w;
  w.tim256 = 3 << 8, w.wid = 0, w.dhpf = 0, w.dlpf = 127, w.fdb = 48;
  auto d = fresh(w, 1270, false), ref = fresh(w, 1270, false);
  const int D = d->ReadFrames(), n = 10 * D, on = 10 + 5 * D / 2, off = 10 + 11 * D / 2;
  std::vector<float> l(n, 0.0f), r(n, 0.0f), o(2 * n), q(2 * n);
  l[10] = 0.1f;
  float in[2][2], y[2][2], yr[2][2];
  for (int i = 0; i < n; ++i) {
    if (i == on) w.x = 1, d->Set(w, 1270);
    if (i == off) w.x = 0, d->Set(w, 1270);
    in[0][0] = l[i], in[0][1] = r[i];
    d->Process(in, y, nullptr, 1);
    ref->Process(in, yr, nullptr, 1);
    o[2 * i] = y[0][0], o[2 * i + 1] = y[0][1], q[2 * i] = yr[0][0], q[2 * i + 1] = yr[0][1];
  }
  // up to one delay time after the switch the output is the unswitched delay's, sample for sample
  bool same = true;
  for (int i = 0; i < 2 * (on + D); ++i) same = same && o[i] == q[i];
  // echo k at 10 + k D: its side and its level against the one before
  int side[10];
  float lev[10];
  for (int k = 1; k < 10; ++k) {
    const float L = o[2 * (10 + k * D)], R = o[2 * (10 + k * D) + 1];
    side[k] = fabsf(L) > fabsf(R) ? 0 : 1;
    lev[k] = fmaxf(fabsf(L), fabsf(R));
    const float other = fminf(fabsf(L), fabsf(R));
    printf("test_stock_delay: X switch: echo %d on %s, %.6f (the other side %.2g)\n", k, side[k] ? "R" : "L", lev[k], other);
    CHECK(other < 1e-3f * lev[k]);   // (the other side holds only the high-pass's tail)
  }
  // each pass's ratio over the stage's gain at its input (DOV 0 compresses: dov_curve(0, u) / u, u = FDB / 127 of the
  // echo before) the same
  auto sg = [&](int k) { const float u = feedback(48) * lev[k]; return dov_curve(0, u) / u; };
  const float g = lev[2] / lev[1] / sg(1);
  for (int k = 2; k < 10; ++k) CHECK(fabsf(lev[k] / lev[k - 1] / sg(k - 1) / g - 1) < 1e-3f);   // (the high-pass tails: 3e-4)
  // X off: all on the left; X on from 2.5 D: echo 3 was written before, then they alternate; X off from 5.5 D: echo
  // 6 was written while X was on, then each stays where it is
  static const int kSide[10] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 1};
  bool sides = true;
  for (int k = 1; k < 10; ++k) sides = sides && side[k] == kSide[k];
  printf("test_stock_delay: X switch: the output the unswitched one's to a delay time after %s, the sides %s\n",
         same ? "yes" : "NO", sides ? "as the hardware's" : "NOT as the hardware's");
  CHECK(same && sides);
}

static void filters_in_loop() {
  // DHPF 64, DLPF 32 (the low-pass at 96): echo 2 / echo 1 has the same magnitude as echo 1 / input at every
  // frequency, after the feedback gain
  DelayWords w;
  w.tim256 = 7 << 8, w.wid = 64, w.dhpf = 64, w.dlpf = 32, w.fdb = 64;
  auto d = fresh(w, 1270, false);
  const int D = d->ReadFrames();
  std::vector<float> l(3 * D, 0.0f), r(3 * D, 0.0f);
  l[64] = 0.05f;
  std::vector<float> o = run(*d, l, r);
  std::vector<double> x(4096, 0.0), e1(4096), e2(4096);
  x[64] = 0.05;
  for (int i = 0; i < 4096; ++i) e1[i] = o[2 * (D + i)], e2[i] = o[2 * (2 * D + i)];
  const double fb = kStageGain * 64 / 127.0 * kLoopTrim;
  for (double f : {100.0, 500.0, 1000.0, 3000.0, 8000.0}) {
    const double h1 = stockfx_an::mag_at(e1, f) / stockfx_an::mag_at(x, f), h2 = stockfx_an::mag_at(e2, f) / stockfx_an::mag_at(e1, f) / fb * kStageGain;
    CHECK(fabs(20 * log10(h2 / h1)) < 0.05);
  }
  printf("test_stock_delay: filters in the loop ok\n");
}

// the overdrive at small levels keeps its small-signal gain: an impulse of 0.001 at DOV 127 comes back at G(127) times
// the curve at that level (within 0.3 %), not at the slope of the table's first step
static void overdrive_small() {
  for (int dv : {64, 127}) {
    DelayWords w;
    w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.dov = dv;
    auto d = fresh(w);
    const int D = d->ReadFrames();
    std::vector<float> l(D + 200, 0.0f), r(D + 200, 0.0f);
    const float u = 0.001f, c = 1.0f - coef(0), x = u * (1 + c) / 2;   // (what the high-pass lets through)
    l[50] = u;
    std::vector<float> o = run(*d, l, r);
    const double want = dov_curve(dv, x);
    printf("test_stock_delay: DOV %d at %.4f: %.6f (the curve %.6f)\n", dv, x, o[2 * (50 + D)], want);
    CHECK(fabs(o[2 * (50 + D)] / want - 1) < 3e-3);
  }
  printf("test_stock_delay: overdrive at small levels ok\n");
}

// DOV 0 compresses: the unit's echo falls under the small-signal gain in proportion to its level, the same curve on the
// first echo (FDB 0) and on every repeat, whatever the FDB (our captures of the unit's stock delay at DOV 0: each pass
// of the loop predicted from the unit's own echo before it, 10 rings at FDB 48 .. 127, TIM 9 / 23 / 47, clean to 1 ppm
// at low levels; each ring's level-free loop excess, 25 .. 40 ppm a pass, taken out first; medians by level, their
// scatter under 0.0005 %; its single echoes at four sends agree within 0.04 %). The deficit in % at the stage's input u
// (line full scale 1)
static const double kDov0U[9] = {0.01, 0.02, 0.05, 0.10, 0.15, 0.20, 0.25, 0.30, 0.35};
static const double kDov0Def[9] = {0.035, 0.070, 0.175, 0.349, 0.523, 0.697, 0.870, 1.043, 1.216};
static double dov0_def(double u) {   // (linear between the table's points)
  int k = 0;
  while (k < 7 && u > kDov0U[k + 1]) ++k;
  return kDov0Def[k] + (u - kDov0U[k]) / (kDov0U[k + 1] - kDov0U[k]) * (kDov0Def[k + 1] - kDov0Def[k]);
}
static void dov0_compression() {
  // one pass (FDB 0): a 1 kHz tone at its crest (frame 12 of each 48), loud against 1/1000 of it (the filters cancel; a
  // constant 3e-5 on the right keeps the input gate open for the quiet one, the right line apart)
  for (int k = 0; k < 9; ++k) {
    DelayWords w;
    w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.dov = 0;
    double g[2];
    for (int q = 0; q < 2; ++q) {
      auto d = fresh(w, 1270, false);
      const int D = d->ReadFrames();
      const float a = (float)kDov0U[k] * (q ? 1e-3f : 1.0f);
      std::vector<float> l(D + 4800, 0.0f), r(D + 4800, 3e-5f);
      for (int i = 0; i < 4800; ++i) l[i] = a * (float)sin(2.0 * M_PI * i / 48.0);
      std::vector<float> o = run(*d, l, r);
      const int c = 12 + 48 * 60;
      g[q] = o[2 * (c + D)] / l[c];
    }
    const double def = 100.0 * (1.0 - g[0] / g[1]);
    printf("test_stock_delay: DOV 0, one pass at %.2f: %.3f %% under the small-signal gain (the unit %.3f)\n", kDov0U[k], def, kDov0Def[k]);
    CHECK(fabs(def - kDov0Def[k]) < 0.03);
  }
  // in the loop: a ring at FDB 80 / 100 / 127 from a quiet tone burst, against one 1e-5 of it; each pass's deficit at the
  // crest against the same curve, at the stage's input there (FDB / 127 of the echo before it)
  for (int f : {80, 100, 127}) {
    DelayWords w;
    w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.dov = 0, w.fdb = f;
    std::vector<float> o[2];
    int D = 0;
    for (int q = 0; q < 2; ++q) {
      auto d = fresh(w, 1270, false);
      D = d->ReadFrames();
      std::vector<float> l(16 * D, 0.0f), r(16 * D, 3e-5f);
      for (int i = 0; i < 960; ++i) l[i] = (q ? 1e-8f : 1e-3f) * (float)sin(2.0 * M_PI * i / 48.0);
      o[q] = run(*d, l, r);
    }
    const int c = 12 + 48 * 10;
    int n = 0;
    for (int k = 1; k < 15; ++k) {
      const double b0 = o[0][2 * (c + k * D)], b1 = o[0][2 * (c + (k + 1) * D)];
      const double s0 = o[1][2 * (c + k * D)], s1 = o[1][2 * (c + (k + 1) * D)];
      const double u = feedback(f) * fabs(b0);
      if (u < 0.01 || u > 0.35) continue;
      const double def = 100.0 * (1.0 - (b1 / s1) / (b0 / s0));
      printf("test_stock_delay: DOV 0, FDB %d, pass %d at %.3f: %.3f %% (the unit %.3f)\n", f, k + 1, u, def, dov0_def(u));
      CHECK(fabs(def - dov0_def(u)) < 0.03);
      ++n;
    }
    CHECK(n >= 3);
  }
  printf("test_stock_delay: DOV 0 compression ok\n");
}

static void runaway_clip() {
  // FDB 127 at DOV 0: the echoes grow to the clip and stay at +-1 at most; at DOV 127 the stage limits them first
  for (int dov : {0, 127}) {
    DelayWords w;
    w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.fdb = 127, w.dov = dov;
    auto d = fresh(w, 1270, false);
    const int D = d->ReadFrames();
    std::vector<float> l(14 * D, 0.0f), r(14 * D, 0.0f);
    uint32_t s = 1;
    for (int i = 0; i < 2400; ++i) s = s * 1664525u + 1013904223u, l[i] = r[i] = 0.05f * ((int32_t)s / 2147483648.0f);
    std::vector<float> o = run(*d, l, r);
    float pk = 0;
    for (int i = 12 * D; i < 14 * D; ++i) pk = fmaxf(pk, fabsf(o[2 * i]));
    printf("runaway DOV %d: settled peak %.3f\n", dov, pk);
    CHECK(pk <= 1.0f);
    if (dov == 0) CHECK(pk == 1.0f);
    else CHECK(pk > 0.5f && pk < 1.0f);
  }
  printf("test_stock_delay: runaway ok\n");
}

// the stage comes before the high-pass in the write path: a runaway at FDB 127 / DOV 127 settles with unequal sides,
// as the high-pass takes the saturated wave's mean out; a stage last would bound both sides more alike. The plateau of
// a side: the mean of its largest 1 % of samples. The delay is odd throughout, so which side is larger belongs to the
// burst: the golden test drives the stock's own burst and gates the signed sides (stock +0.804 / -0.593)
static void overdrive_sides() {
  DelayWords w;
  w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.fdb = 127, w.dov = 127;
  auto d = fresh(w, 1270, false);
  const int D = d->ReadFrames();
  std::vector<float> l(14 * D, 0.0f), r(14 * D, 0.0f);
  uint32_t s = 1;
  for (int i = 0; i < 2400; ++i) s = s * 1664525u + 1013904223u, l[i] = r[i] = 0.05f * ((int32_t)s / 2147483648.0f);
  std::vector<float> o = run(*d, l, r);
  std::vector<float> pos, neg;
  for (int i = 12 * D; i < 14 * D; ++i) (o[2 * i] > 0 ? pos : neg).push_back(fabsf(o[2 * i]));
  auto plateau = [](std::vector<float> v) {
    std::sort(v.begin(), v.end());
    const size_t k = v.size() / 100 + 1;
    double m = 0;
    for (size_t i = v.size() - k; i < v.size(); ++i) m += v[i];
    return m / (double)k;
  };
  const double p = plateau(pos), q = plateau(neg), big = p > q ? p : q, small = p > q ? q : p;
  printf("test_stock_delay: runaway FDB 127 DOV 127 settled: + side %.3f, - side %.3f (%.1f %% apart)\n", p, q,
         100 * (big / small - 1));
  CHECK(big / small - 1 > 0.10);   // (the stage last gives 5.1 % with this burst)
}

// the low-pass comes after the stage (stage, high-pass, low-pass, clip), as the hardware's DOV 127 / DLPF 64 capture
// shows: a 1 kHz sine at 0.0583 on the send bus, the first echo's third harmonic is 1.198 % of the fundamental, at
// -66.3 degrees against three times the fundamental's phase (the stage's 180 degrees plus the low-pass's phase at 3 kHz
// less three times its phase at 1 kHz). A low-pass first drives the stage less and keeps the 180 degrees: 0.94 %
static void lowpass_after_stage() {
  DelayWords w;
  w.tim256 = 23 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 64, w.dov = 127;
  auto d = fresh(w, 1200, false);
  const int D = d->ReadFrames(), n = D + 48000;
  std::vector<float> l(n), r(n, 0.0f);
  for (int i = 0; i < n; ++i) l[i] = 0.0583f * sinf(2 * (float)M_PI * 1000.0f * i / 48000.0f);
  const std::vector<float> o = run(*d, l, r);
  // exact bins over 800 periods of the echo, from 0.1 s into it
  double re[2] = {0, 0}, im[2] = {0, 0};
  for (int i = D + 4800; i < D + 4800 + 38400; ++i)
    for (int k = 0; k < 2; ++k) {
      const double ph = 2 * M_PI * 1000.0 * (2 * k + 1) * i / 48000.0;
      re[k] += o[2 * i] * cos(ph), im[k] -= o[2 * i] * sin(ph);
    }
  const double h31 = hypot(re[1], im[1]) / hypot(re[0], im[0]);
  double ph = atan2(im[1], re[1]) - 3 * atan2(im[0], re[0]);
  ph = remainder(ph, 2 * M_PI) * 180 / M_PI;
  printf("test_stock_delay: DOV 127 DLPF 64, 1 kHz at 0.0583: echo H3 / H1 %.3f %% at %.1f degrees (the hardware 1.198 %% "
         "at -66.3)\n", 100 * h31, ph);
  CHECK(fabs(100 * h31 - 1.20) <= 0.05 && fabs(ph + 66) <= 3);
}

static void glide() {
  // TIM 23 -> 24 at 127 BPM under a sine: the read glides (no step larger than a sine's own), lands where the smoother
  // rests from below; the stepped switch moves once a period
  for (int stepped = 0; stepped < 2; ++stepped) {
    DelayWords w;
    w.tim256 = 23 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127;
    auto d = fresh(w, 1270, true);
    d->SetStepped(stepped);
    CHECK(d->ReadFrames() == 16990);
    const int n = 48000 * 3;
    std::vector<float> l(n), r(n, 0.0f);
    for (int i = 0; i < n; ++i) l[i] = 0.05f * sinf(2 * (float)M_PI * 1000.0f * i / 48000.0f);
    std::vector<float> o;
    float in[12][2], out[12][2], dv[12], last = 0, maxjump = 0, prev = 0;
    for (int k = 0; k < n; k += 12) {
      if (k == 24000) w.tim256 = 24 << 8, d->Set(w, 1270);
      for (int i = 0; i < 12; ++i) in[i][0] = l[k + i], in[i][1] = 0;
      d->Process(in, out, dv, 12);
      for (int i = 0; i < 12; ++i) {
        if (k + i > 16990 + 10) maxjump = fmaxf(maxjump, fabsf(out[i][0] - last));
        last = out[i][0];
      }
      const float p = d->ReadPos();
      if (k > 24000 && !stepped) CHECK(fabsf(p - prev) < 2.0f);   // (708 / 256 frames a period, and the settled read's 1.9 below D16 / 16 in the first)
      prev = p;
    }
    // a 1 kHz sine at 0.098 peak moves at most 0.0128 a frame; a glide adds its Doppler, never a step
    printf("glide (stepped %d): largest frame-to-frame move %.4f, rests at %d\n", stepped, maxjump, d->ReadFrames());
    if (stepped) CHECK(maxjump > 0.02f);   // the stepped read's grain: a jump each period while it moves
    else CHECK(maxjump < 0.02f);
    CHECK(d->ReadFrames() == settled_frames(d16_reached(time_t16(24 << 8, 1270), true)));
  }
  printf("test_stock_delay: glide ok\n");
}

// while the time moves the read is a whole frame count each 32-frame period, cross-faded linearly inside the period
// from the last period's: a 1 kHz sine's envelope dips in mid-period as deep as the read is fast (the stock: 8.3 % at
// 8.1 frames a period, 0.45 % at 2.0; a fractional read has no such dip). Measured on the fastest 60 periods of the
// move as the golden test measures the captures; once at rest the output is sample for sample a delay set there
static void glide_dip() {
  double dips[2], means[2];
  for (int k8 = 0; k8 < 2; ++k8) {
    const int up = k8 ? 832 : 208;   // tim256: the fastest 60 periods move some 8 / 2 frames a period
    DelayWords w;
    w.tim256 = 23 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127;
    auto d = fresh(w, 1270, true);
    const int n = 48000 * 4, at = 48000;   // (at: a whole number of periods)
    std::vector<float> l(n), r(n, 0.0f);
    for (int i = 0; i < n; ++i) l[i] = 0.05f * sinf(2 * (float)M_PI * 1000.0f * i / 48000.0f);
    std::vector<double> y(n);
    float in[32][2], out[32][2];
    for (int k = 0; k < n; k += 32) {
      if (k == at) w.tim256 += up, d->Set(w, 1270);
      for (int i = 0; i < 32; ++i) in[i][0] = l[k + i], in[i][1] = 0;
      d->Process(in, out, nullptr, 32);
      for (int i = 0; i < 32; ++i) y[k + i] = out[i][0];
    }
    // the smoother's track, a period at a time, as the delay runs it; the whole-frame steps
    const int np = n / 32;
    int32_t d16 = d16_reached(time_t16(23 << 8, 1270), true);
    std::vector<int> step(np, 0);
    int rest = 0;
    for (int j = 0; j < np; ++j) {
      const int32_t nd = smoother_step(d16, time_t16(j * 32 >= at ? w.tim256 : 23 << 8, 1270));
      step[j] = abs((nd >> 4) - (d16 >> 4));
      if (nd != d16) rest = j + 1;
      d16 = nd;
    }
    int k0 = 0, best = -1;
    for (int j = 0; j + 60 <= np; ++j) {
      int s = 0;
      for (int i = j; i < j + 60; ++i) s += step[i];
      if (s > best) best = s, k0 = j;
    }
    std::vector<double> yz = y;
    for (int i = 0; i < 16990 + 1000; ++i) yz[i] = 0;   // (before the line holds the sine)
    const double dip = stockfx_an::period_dip(stockfx_an::envelope(yz), k0), mean = best / 60.0;
    printf("test_stock_delay: glide at %.2f frames a period: envelope dip in the period %.2f %%\n", mean, 100 * dip);
    dips[k8] = dip, means[k8] = mean;
    // at rest: the output of a delay set there, sample for sample
    auto e = fresh(w, 1270, true);
    CHECK(e->ReadFrames() == d->ReadFrames());
    const std::vector<float> o = run(*e, l, r);
    for (int i = (rest + 1) * 32; i < n; ++i) CHECK((float)y[i] == o[2 * i]);
  }
  CHECK(fabs(means[1] - 8) < 0.3 && dips[1] >= 0.08 && dips[1] <= 0.10);
  CHECK(fabs(means[0] - 2) < 0.3 && dips[0] >= 0.004 && dips[0] <= 0.006);
  printf("test_stock_delay: glide dip ok\n");
}

static void comp_and_drev() {
  // comp 289: the return's first echo at D - 289, the repeats D apart, the DREV tap at D (uncompensated)
  DelayWords w;
  w.tim256 = 7 << 8, w.wid = 64, w.dhpf = 0, w.dlpf = 127, w.fdb = 64;
  auto d = fresh(w, 1270, false);
  const int D = d->ReadFrames();
  std::vector<float> l(3 * D, 0.0f), r(3 * D, 0.0f), dv;
  l[50] = 0.1f;
  std::vector<float> o = run(*d, l, r, &dv, 289);
  CHECK(peak_at(o, 0, 0, D) == 50 + D - 289);
  CHECK(peak_at(o, 0, D, 2 * D - 100) == 50 + 2 * D - 289);
  int pk = 0;
  for (int i = 0; i < 3 * D; ++i)
    if (fabsf(dv[i]) > fabsf(dv[pk])) pk = i;
  CHECK(pk == 50 + D);
  // with comp 0 the DREV tap is L + R of the output
  auto e = fresh(w, 1270, false);
  std::vector<float> dv0;
  std::vector<float> o0 = run(*e, l, r, &dv0);
  for (int i = 0; i < 3 * D; ++i) CHECK(fabsf(dv0[i] - (o0[2 * i] + o0[2 * i + 1])) < 1e-6f);
  // the DREV tap is the same with and without comp, never clipped: a hot loop (the return clips at +-1, the tap not)
  for (int x : {0, 1})
    for (int wid : {0, 64, 127}) {
      DelayWords h;
      h.tim256 = 7 << 8, h.x = x, h.wid = wid, h.dhpf = 0, h.dlpf = 127, h.fdb = 127, h.dov = 127;
      auto a = fresh(h, 1270, false), b = fresh(h, 1270, false);
      std::vector<float> hl(4 * D), hr(4 * D), da, db;
      for (int i = 0; i < 4 * D; ++i) hl[i] = 0.9f * sinf(0.05f * i), hr[i] = 0.9f * sinf(0.031f * i);
      std::vector<float> oa = run(*a, hl, hr, &da), ob = run(*b, hl, hr, &db, 289);
      float worst = 0, tap = 0;
      for (int i = 0; i < 4 * D; ++i) worst = fmaxf(worst, fabsf(da[i] - db[i])), tap = fmaxf(tap, fabsf(da[i]));
      printf("test_stock_delay: X %d WID %3d: DREV tap peak %.3f, comp 0 against comp 289 %.2g\n", x, wid, tap, worst);
      CHECK(worst < 1e-6f);
    }
  printf("test_stock_delay: compensation and DREV tap ok\n");
}

static void kill_silence_nan() {
  DelayWords w;
  w.tim256 = 3 << 8, w.wid = 64, w.dhpf = 32, w.dlpf = 96, w.fdb = 100;
  auto d = fresh(w, 1270, false);
  const int D = d->ReadFrames();
  std::vector<float> l(4 * D, 0.0f), r(4 * D, 0.0f);
  l[10] = 0.2f;
  run(*d, l, r);
  // kill: silent while the lines clear in pieces, then silent for good
  d->Kill();
  std::vector<float> z(6 * D, 0.0f);
  std::vector<float> o = run(*d, z, z);
  for (float v : o) CHECK(v == 0.0f);
  CHECK(!d->Clearing());
  // silence after a sound: the feedback dies to exact zeros (no denormal tail; FDB 20 repeats at 0.31)
  w.fdb = 20;
  auto e = fresh(w, 1270, false);
  run(*e, l, r);
  std::vector<float> zz(48000 * 4, 0.0f);
  std::vector<float> q = run(*e, zz, zz);
  for (size_t i = q.size() - 2 * D; i < q.size(); ++i) CHECK(q[i] == 0.0f);
  // a NaN in: counted, the line stays finite
  std::vector<float> nn(2 * D, 0.0f);
  nn[5] = NAN;
  std::vector<float> p = run(*e, nn, zz);
  for (float v : p) CHECK(isfinite(v));
  CHECK(e->Faults() == 1);
  printf("test_stock_delay: kill, silence, NaN ok\n");
}

static void clamp_in() {
  // a finite input past +-4 is clamped (as 4), not zeroed and not a fault
  DelayWords w;
  w.tim256 = 3 << 8, w.wid = 64, w.fdb = 0;
  auto a = fresh(w, 1270, false), b = fresh(w, 1270, false);
  const int D = a->ReadFrames();
  std::vector<float> z(2 * D, 0.0f), x6(2 * D, 0.0f), x4(2 * D, 0.0f);
  x6[10] = -6.0f, x4[10] = -4.0f;
  const std::vector<float> o6 = run(*a, x6, z), o4 = run(*b, x4, z);
  float mx = 0;
  for (float v : o6) mx = fmaxf(mx, fabsf(v));
  CHECK(o6 == o4 && mx > 0.5f && a->Faults() == 0);
  printf("test_stock_delay: clamp ok\n");
}

// ---- the stock's input gate (STEP 3, 2026-12-11): on the summed send bus before the stage: after 28 quiet 32-frame blocks its gain
// falls x7/8 a block to 0; on sound it starts from 0 and rises 1 - (7/8)^(n/32); not on the feedback
static void gate_rise_and_fall() {
  DelayWords w;
  w.tim256 = 31 << 8, w.dhpf = 0, w.dlpf = 127;
  auto d = fresh(w, 1200, false);
  float in[1][2] = {{0, 0}}, out[1][2];
  for (int i = 0; i < 20000; ++i) d->Process(in, out, nullptr, 1);   // quiet: the gate closes (x7/8 a block to the flush)
  CHECK(d->GateGain() == 0.0f);
  in[0][0] = in[0][1] = 0.01f;   // sound: the gain at frame n (applied before the update) is 1 - (7/8)^(n/32)
  for (int n = 0; n <= 512; ++n) {
    const double want = 1.0 - pow(7.0 / 8.0, n / 32.0);
    if (n == 0 || n == 1 || n == 32 || n == 64 || n == 128 || n == 256 || n == 512) CHECK(fabs(d->GateGain() - want) < 0.005);
    d->Process(in, out, nullptr, 1);
  }
  // quiet again: 1.0 for 28 blocks (896 frames), then x7/8 a block: after 704 / 928 / 1152 / 1888 quiet frames 1 / 0.875 / 0.344 / 0.016
  for (int i = 0; i < 4000; ++i) d->Process(in, out, nullptr, 1);   // fully open
  CHECK(d->GateGain() > 0.999f);
  in[0][0] = in[0][1] = 0.0f;
  int q = 0;
  for (int target : {704, 928, 1152, 1888}) {
    while (q < target) d->Process(in, out, nullptr, 1), ++q;
    const double want = target == 704 ? 1.0 : target == 928 ? 0.875 : target == 1152 ? 0.344 : 0.016;
    CHECK(fabs(d->GateGain() - want) < 0.02);
  }
  printf("test_stock_delay: the input gate rises 1-(7/8)^(n/32) and falls after 28 quiet blocks\n");
}
// a bus under the threshold never reaches the line; an echo of a burst after silence starts from nothing; the ring with the
// input silent goes on (the gate is input-only)
static void gate_input_only() {
  DelayWords w;
  w.tim256 = 3 << 8, w.dhpf = 0, w.dlpf = 127, w.fdb = 100;
  auto d = fresh(w, 1200, false);
  const int N = d->ReadFrames();
  std::vector<float> l(20000 + 6 * N + 4000, 0.0f), r = l;
  l[20000] = 0.25f, r[20000] = 0.25f;   // after 20000 quiet frames the gate is shut: the impulse's first frame meets gain 0
  std::vector<float> o = run(*d, l, r);
  CHECK(o[2 * (20000 + N)] == 0.0f);   // nothing entered the line (the impulse is one frame)
  // a bus of 1e-5 (under 2e-5) for a long time: exactly zero out
  DelayWords w0 = w;
  w0.fdb = 0;
  auto e = fresh(w0, 1200, false);
  std::vector<float> q(40000, 1e-5f), z(40000, 1e-5f);
  std::vector<float> oq = run(*e, q, z);
  CHECK(e->GateGain() == 0.0f);   // the gate shut: x7/8 a block to the flush; what is left is the 4.7 Hz high-pass's own slow tail
  for (size_t i = 60000; i < oq.size(); ++i) CHECK(fabsf(oq[i]) < 1e-9f);
  // the ring: sound for 3000 frames opens the gate, the line rings with fdb 100 while the input is silent for 5 delay times
  auto f = fresh(w, 1200, false);
  std::vector<float> a(7 * N, 0.0f), b = a;
  for (int i = 0; i < 3000; ++i) a[i] = b[i] = 0.2f * (float)sin(0.05 * i);
  std::vector<float> of = run(*f, a, b);
  double e1 = 0, e5 = 0;
  for (int i = N; i < 2 * N; ++i) e1 += of[2 * i] * of[2 * i];
  for (int i = 4 * N; i < 5 * N; ++i) e5 += of[2 * i] * of[2 * i];
  CHECK(e1 > 0 && e5 > 0.05 * e1);   // still ringing 4 repeats on: the gate does not touch the feedback
  printf("test_stock_delay: the gate is on the input only: sub-threshold bus silent, the ring goes on\n");
}

static void cost() {
  DelayWords w;
  w.tim256 = 23 << 8, w.wid = 40, w.dhpf = 32, w.dlpf = 60, w.fdb = 90, w.dov = 64;
  auto d = fresh(w, 1270, true);
  float in[12][2], out[12][2], dv[12];
  uint32_t s = 9;
  const int blocks = 40000;
  timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  for (int b = 0; b < blocks; ++b) {
    for (int i = 0; i < 12; ++i) s = s * 1664525u + 1013904223u, in[i][0] = in[i][1] = 0.05f * ((int32_t)s / 2147483648.0f);
    d->Process(in, out, dv, 12);
  }
  clock_gettime(CLOCK_MONOTONIC, &t1);
  const double ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / blocks;
  printf("test_stock_delay: %.0f ns a 12-frame block on this Mac (%.2f %% of a 250 us block)\n", ns, ns / 2500.0);
}

int main() {
  echo_time_gain();
  feedback_ratio();
  x_and_width();
  x_switch();
  filters_in_loop();
  overdrive_small();
  dov0_compression();
  runaway_clip();
  overdrive_sides();
  lowpass_after_stage();
  glide();
  glide_dip();
  comp_and_drev();
  kill_silence_nan();
  clamp_in();
  gate_rise_and_fall();
  gate_input_only();
  cost();
  printf("test_stock_delay: OK\n");
  return 0;
}
