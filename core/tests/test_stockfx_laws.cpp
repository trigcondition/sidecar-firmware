// core/tests/test_stockfx_laws.cpp - the stock DELAY and REVERB's laws as pure functions (core/fx/stockfx_laws.h), one
// test a law, against the measured laws and their anchors (the numbers in the comments are our captures' and the
// hardware takes'): send and pan, the delay time (both rules, the 16-frame dead band, even frames), the smoother
// (bit-exact against the integer recurrence), the TIM word's arrival, feedback with unity at FDB 65, G(DOV), the curve's odd symmetry and
// monotony, the filter coefficient table and the width rule, the input matrices, the returns, DREV, PRE^2, T60(RDEC), the
// decay gain from T60, the shelf's R(GAI), the compensation rule, K.
#include <math.h>
#include <stdio.h>

#include <initializer_list>

#include "check.h"
#include "fx/stockfx_laws.h"

using namespace core::fx::sfx;

static bool near(double a, double b, double rel) { return fabs(a - b) <= rel * fabs(b) + 1e-12; }

static void send_pan() {
  for (int v = 0; v < 128; ++v) CHECK((double)send_gain(v) == (double)(float)((v / 128.0) * (v / 128.0) / 4.0));
  CHECK(near(send_gain(127), 0.24610898, 1e-6));   // measured: 0.24610898 x (v / 127)^2
  float l, r;
  pan_gains(64, &l, &r);
  CHECK(l == 1.0f && r == 1.0f);
  pan_gains(0, &l, &r);
  CHECK(l == 2.0f && r == 0.0f);   // (b clamped to -1)
  pan_gains(127, &l, &r);
  CHECK(l == 0.0f && r == 2.0f);
  pan_gains(1, &l, &r);
  CHECK(l == 2.0f && r == 0.0f);
  pan_gains(96, &l, &r);
  CHECK(near(l, 1 - 32.0 / 63, 1e-6) && near(r, 1 + 32.0 / 63, 1e-6));
  printf("test_stockfx_laws: send, pan ok\n");
}

static void delay_time() {
  // N = (TIM + 1) x 90000 / BPM; settled at 2 floor(N / 2) from above, 2 floor((N - 16) / 2) from below
  const int bpm10s[9] = {300, 600, 900, 1200, 1269, 1270, 1283, 1500, 3000};
  for (int bi = 0; bi < 9; ++bi)
    for (int tim = 0; tim < 128; ++tim) {
      const int b = bpm10s[bi];
      const double N = (tim + 1) * 900000.0 / b;
      const int32_t t16 = time_t16(tim << 8, b);
      CHECK(t16 == (int32_t)floor(16.0 * N + 1e-9));
      CHECK(settled_frames(d16_reached(t16, false)) == 2 * (int)floor(N / 2 + 1e-12));
      // from below the smoother rests at T16 - 255: 2 floor((T16 - 255) / 32), which is the measured 2 floor((N - 16) / 2)
      // except where N's fraction is under 1/32 (then 2 more; no capture lands there)
      const int below = settled_frames(d16_reached(t16, true)), f2 = 2 * (int)floor((N - 16) / 2 + 1e-12);
      CHECK(below == 2 * (int)floor((t16 - 255) / 32.0) && (below == f2 || below == f2 + 2));
      CHECK(settled_frames(d16_reached(t16, true)) % 2 == 0);
    }
  // the captures' anchors: 127 BPM TIM 0 (from above) 708, TIM 23 (from below) 16990, TIM 127 90692; 120 BPM TIM 31
  // from above 24000 (take 1) and from below 23984 (take 2); 30 BPM TIM 127 383984 (8.0 s); 300 BPM TIM 0 300
  CHECK(settled_frames(d16_reached(time_t16(0, 1270), false)) == 708);
  CHECK(settled_frames(d16_reached(time_t16(23 << 8, 1270), true)) == 16990);
  CHECK(settled_frames(d16_reached(time_t16(127 << 8, 1270), true)) == 90692);
  CHECK(settled_frames(d16_reached(time_t16(31 << 8, 1200), false)) == 24000);
  CHECK(settled_frames(d16_reached(time_t16(31 << 8, 1200), true)) == 23984);
  CHECK(settled_frames(d16_reached(time_t16(127 << 8, 300), true)) == 383984);
  CHECK(settled_frames(d16_reached(time_t16(0, 3000), false)) == 300);
  // a fractional word (the TIM word glides in 1/256 steps)
  CHECK(time_t16((23 << 8) + 128, 1270) == (int32_t)floor(16.0 * 24.5 * 90000.0 / 127.0));
  printf("test_stockfx_laws: delay time ok\n");
}

static void smoother() {
  // bit-exact against the recurrence D += floor((T - D) / 256), D and T in 1/16 frame, both ways, and it reaches
  // T - 255 from below and T itself from above
  for (int dir = 0; dir < 2; ++dir) {
    int32_t d = dir ? 400000 : 100000, ref = d;
    const int32_t t = 272125;
    for (int k = 0; k < 6000; ++k) {
      d = smoother_step(d, t);
      ref = ref + (int32_t)floor((double)(t - ref) / 256.0);
      CHECK(d == ref);
    }
    CHECK(d == (dir ? t : t - 255));
    CHECK(d == d16_reached(t, !dir));
  }
  // time constant 256 periods of 32 frames (171 ms): after 256 periods 1 - 1/e of the way
  int32_t d = 0;
  const int32_t t = 1600000;
  for (int k = 0; k < 256; ++k) d = smoother_step(d, t);
  CHECK(near(d / (double)t, 1 - exp(-1.0), 0.01));
  printf("test_stockfx_laws: smoother ok\n");
}

// the TIM word that steps arrives as the stock's CC'd word: 0.97 of the rest left a 32-frame period (a time constant
// of 21.9 ms; the hardware 21.9 / 22.0 ms), rounded to the 1/256 step: TIM 23 -> 27 gives our capture's word period
// for period, and it lands on the target
static void tim_word_arrival() {
  static const int kCap[11] = {5919, 5949, 5977, 6005, 6033, 6059, 6085, 6109, 6134, 6157, 6180};   // glide-sine-23-27
  float w = 23 << 8;
  for (int k = 0; k < 11; ++k) {
    w = tim_word_step(w, 27 << 8);
    CHECK(tim_word(w) == kCap[k]);
  }
  for (int k = 0; k < 300; ++k) w = tim_word_step(w, 27 << 8);
  CHECK(tim_word(w) == 27 << 8);
  const double tau_ms = -32.0 / log(1.0 - kTimWordA) / 48.0;
  printf("test_stockfx_laws: the TIM word's time constant %.2f ms\n", tau_ms);
  CHECK(fabs(tau_ms - 22.0) < 0.3);
  printf("test_stockfx_laws: TIM word ok\n");
}

static void gain_feedback_curve() {
  // G at the table points (DOV 0: 1.95588, the stage gain the captures null on)
  const int dv[11] = {0, 8, 16, 24, 32, 48, 64, 80, 96, 112, 127};
  const double g[11] = {1.95588, 1.990, 2.157, 2.330, 2.505, 2.857, 3.209, 3.562, 3.915, 4.269, 4.600};
  for (int i = 0; i < 11; ++i) CHECK(near(dov_gain(dv[i]), g[i], 1e-6));
  for (int v = 32; v <= 127; ++v) CHECK(near(dov_gain(v), 1.797 + 0.02208 * v, 0.002));   // linear from DOV 32
  // the knee below DOV 8: the captured small-signal gains of DOV 0 .. 8 (a 0.007 FS ramp, scaled by DOV 0's 1.95588),
  // a dip at DOV 2, not a straight line from DOV 0 to 8
  const double knee[9] = {1.95588, 1.90702, 1.90128, 1.90844, 1.92118, 1.93683, 1.95418, 1.97264, 1.99182};
  for (int v = 0; v <= 8; ++v) CHECK(near(dov_gain(v), knee[v], 0.003));
  CHECK(dov_gain(2) < dov_gain(1) && dov_gain(1) < dov_gain(0));
  // feedback linear in FDB; at DOV 0 unity falls between 64 and 65 (64: 0.9855, 65: 1.0009 measured)
  for (int f = 1; f < 128; ++f) CHECK(near(feedback(f) / feedback(1), f, 1e-6));
  CHECK(near(feedback(64) * dov_gain(0), 0.9855, 0.002) && near(feedback(65) * dov_gain(0), 1.0009, 0.002));
  CHECK(feedback(64) * dov_gain(0) < 1.0f && feedback(65) * dov_gain(0) > 1.0f);
  CHECK(near(feedback(127) * dov_gain(0), 1.9555, 0.002));
  // the curve, one law for every DOV: y = sign(u) (G / a) (1 - exp(-(a |u|)^p))^(1/p), a = a0 + a1 DOV: odd, not
  // falling in |u| (flat at its ceiling G / a), the small-signal gain G at 0, never above the ceiling
  for (int v : {1, 16, 32, 64, 96, 127}) {
    const double ceil = dov_gain(v) / (kOdA0 + kOdA1 * v);
    float prev = 0;
    for (int i = 1; i <= 400; ++i) {
      const float u = i * 0.005f, y = dov_curve(v, u);
      CHECK(dov_curve(v, -u) == -y);
      CHECK(y >= prev);
      CHECK(y <= ceil * (1 + 1e-6));
      prev = y;
    }
    CHECK(near(dov_curve(v, 1e-5f) / 1e-5f, dov_gain(v), 1e-3));
    CHECK(near(dov_curve(v, 1000.0f), ceil, 1e-4));
  }
  // the loop captures' law (gain y / u against |u|): DOV 64 at 0.089 / 0.22 / 0.48: 2.78 / 2.25 / 1.54; DOV 127:
  // 3.46 / 2.35 / 1.30, within 2 %
  const double u3[3] = {0.089, 0.22, 0.48}, g64[3] = {2.78, 2.25, 1.54}, g127[3] = {3.46, 2.35, 1.30};
  for (int k = 0; k < 3; ++k) {
    CHECK(near(dov_curve(64, (float)u3[k]) / u3[k], g64[k], 0.02));
    CHECK(near(dov_curve(127, (float)u3[k]) / u3[k], g127[k], 0.02));
  }
  // DOV 0: the same family with p = 1, y = (G / a) (1 - exp(-a |u|)): odd, rising, the small-signal gain G at 0, and
  // the unit's deficit under G (one pass of its loop at DOV 0, the loop excess taken out: 0.175 / 0.349 / 0.697 / 1.043 %
  // at u 0.05 / 0.1 / 0.2 / 0.3) within 0.03 %
  const double u0[4] = {0.05, 0.10, 0.20, 0.30}, def0[4] = {0.175, 0.349, 0.697, 1.043};
  for (int k = 0; k < 4; ++k) {
    const double def = 100.0 * (1.0 - dov_curve(0, (float)u0[k]) / (dov_gain(0) * u0[k]));
    CHECK(fabs(def - def0[k]) < 0.03);
  }
  // small signals see G: the gain within 1e-6 of it at u 1e-5 and within 5e-5 at 1e-3 (the law: a u / 2, 3.5e-7 and
  // 3.5e-5); odd and rising over 0 .. 2
  CHECK(near(dov_curve(0, 1e-5f) / 1e-5f, dov_gain(0), 1e-6) && near(dov_curve(0, 1e-3f) / 1e-3f, dov_gain(0), 5e-5));
  CHECK(dov_curve(0, 0.0f) == 0.0f);
  for (int i = 1; i <= 400; ++i) {
    const float u = i * 0.005f;
    CHECK(dov_curve(0, u) > dov_curve(0, u - 0.005f) && dov_curve(0, -u) == -dov_curve(0, u));
  }
  printf("test_stockfx_laws: gain, feedback, curve ok\n");
}

static void filters() {
  // one coefficient table, rising; its corner near the measured law 4.9 Hz x exp(0.0705 v) from 16 to 104 (the
  // captures fit about 4 % above it); never out at 0 (4.7 Hz)
  for (int v = 1; v < 128; ++v) CHECK(coef(v) > coef(v - 1));
  for (int v = 16; v <= 104; v += 8) {
    const double f = -log(1.0 - coef(v)) * 48000.0 / (2 * M_PI), law = 4.9 * exp(0.0705 * v);
    CHECK(near(f, law, 0.12));
  }
  const double f0 = -log(1.0 - coef(0)) * 48000.0 / (2 * M_PI);
  CHECK(f0 > 4.0 && f0 < 6.0);
  // the width rule: the low-pass at min(127, DHPF + DLPF), out at 127
  CHECK(!lp_on(32, 96) && !lp_on(64, 64) && !lp_on(96, 32) && !lp_on(48, 80) && !lp_on(80, 48));
  CHECK(lp_on(32, 64) && lp_index(32, 64) == 96 && lp_on(64, 32) && lp_index(64, 32) == 96);
  CHECK(lp_index(16, 96) == 112 && lp_index(0, 64) == 64 && !lp_on(0, 127));
  printf("test_stockfx_laws: filters ok\n");
}

static void matrices() {
  // X off, s >= 0: line L = (1 - s/2) inL + (s/2) inR, line R = (1 - s) inR; s < 0 the mirror; WID 64 true stereo, 0
  // all left
  Matrix m = matrix(false, 64);
  CHECK(m.ll == 1 && m.lr == 0 && m.rl == 0 && m.rr == 1);
  m = matrix(false, 0);
  CHECK(m.ll == 0.5f && m.lr == 0.5f && m.rl == 0 && m.rr == 0);
  m = matrix(false, 32);
  CHECK(m.ll == 0.75f && m.lr == 0.25f && m.rl == 0 && m.rr == 0.5f);
  m = matrix(false, 127);   // s = -63/64: all on the right
  CHECK(near(m.rr, 1 - 63.0 / 128, 1e-6) && near(m.rl, 63.0 / 128, 1e-6) && m.lr == 0 && near(m.ll, 1 / 64.0, 1e-6));
  // X on: the mono sum (inL + inR) / 2, (1 + s) of it into line L, (1 - s) into line R; the two lines' sum
  // independent of WID
  for (int w = 0; w < 128; ++w) {
    Matrix x = matrix(true, w);
    const float s = (64 - w) / 64.0f;
    CHECK(x.ll == (1 + s) / 2 && x.lr == (1 + s) / 2 && x.rl == (1 - s) / 2 && x.rr == (1 - s) / 2);
    CHECK(x.ll + x.rl == 1.0f && x.lr + x.rr == 1.0f);
  }
  printf("test_stockfx_laws: matrices ok\n");
}

static void returns_drev_pre() {
  for (int d = 0; d < 128; ++d)
    for (int lev : {0, 32, 64, 100, 127}) {
      const double g = (d / 128.0) * (lev / 128.0);
      CHECK(near(delay_return(d, lev), g * g, 1e-6));
      CHECK(near(reverb_return(d, lev), 2 * g * g, 1e-6));
    }
  CHECK(near(delay_return(127, 100), 0.6008, 1e-3));   // measured
  CHECK(near(reverb_return(64, 127) / reverb_return(127, 127), 0.2539, 1e-3));
  for (int v = 0; v < 128; ++v) CHECK(near(drev_gain(v), (v / 127.0) * (v / 127.0), 1e-6));   // kDrev 1.0 (hardware)
  for (int v = 0; v < 128; ++v) CHECK(pre_frames(v) == v * v);
  CHECK(pre_frames(127) == 16129);
  // K: a Pi sample lands at the stock word's level x K, both pairs in phase (the output stage negates PRE). The clean-kit
  // hardware take, MAIN per stock return word over MAIN per Pi return sample, PRE L / R and POST L / R: 2.363 / 0.384,
  // 2.352 / 0.382, 1.754 / 0.285, 1.760 / 0.286; times the take's echo word over the delay law's (0.2850 / 0.2891: the
  // law is what our delay gives). One K for both pairs and sides, within 0.3 % (0.03 dB) of each
  {
    const double main_word[4] = {2.363, 2.352, 1.754, 1.760}, main_pi[4] = {0.384, 0.382, 0.285, 0.286};
    for (int i = 0; i < 4; ++i) CHECK(near(return_k(i < 2), main_word[i] / main_pi[i] * (0.2850 / 0.2891), 0.003));
    CHECK(return_k(true) == return_k(false));
  }
  printf("test_stockfx_laws: returns, DREV, PRE, K ok\n");
}

static void reverb_decay() {
  // T60(RDEC): rising, the anchors (mid bands, shelf out): 0: 0.51, 64: 2.31, 116: 8.8, 120: 15.4, 126: 45, 127 a hold
  for (int v = 1; v < 128; ++v) CHECK(t60(v) > t60(v - 1));
  CHECK(near(t60(0), 0.51, 0.04) && near(t60(64), 2.31, 0.03) && near(t60(116), 8.8, 0.04));
  CHECK(near(t60(120), 15.4, 0.05) && near(t60(126), 44.8, 0.05) && t60(127) == 1000.0f);
  // the low law: ln T60 = -0.711 + 0.02372 v + 1.13e-5 v^2 within 6 % (it is the broadband fit, the table the mid bands)
  for (int v = 0; v <= 116; v += 4) CHECK(near(t60(v), exp(-0.711 + 0.02372 * v + 1.13e-5 * v * v), 0.06));
  // a line of L frames loses 60 dB in T60: g^(48000 T60 / L) = 1e-3
  for (double T : {0.5, 2.3, 40.0})
    for (int L : {1931, 5521}) CHECK(near(pow(decay_gain(L, (float)T), 48000.0 * T / L), 1e-3, 1e-3));
  // the shelf: R 0 at GAI 127, 74.6 dB/s at 0, never rising with GAI
  CHECK(shelf_r(127) == 0.0f && near(shelf_r(0), 74.6, 0.01));
  for (int g = 1; g < 128; ++g) CHECK(shelf_r(g) <= shelf_r(g - 1) + 0.02f);
  CHECK(near(shelf_gain(4800, 20.0f), pow(10.0, -20.0 * 0.1 / 20.0), 1e-5));
  // the corner rises with FRQ for both cores
  for (int c = 0; c < 2; ++c)
    for (int f = 1; f < 128; ++f) CHECK(shelf_fc(c, f) > shelf_fc(c, f - 1));
  // RHPF / RLPF: 4.9 Hz x exp(0.0705 v)
  CHECK(near(rfilter_hz(0), 4.9, 1e-4) && near(rfilter_hz(64), 4.9 * exp(0.0705 * 64), 1e-4));
  printf("test_stockfx_laws: reverb decay, shelf ok\n");
}

static void compensation() {
  // the return tap reads comp frames early, at most down to 4 frames after the write
  CHECK(comp_frames(24000, 289) == 289 && comp_frames(300, 289) == 289 && comp_frames(290, 289) == 286);
  CHECK(comp_frames(5, 289) == 1 && comp_frames(2, 289) == 0);
  // the reverb's pre-delay with the loop taken off: max(1, PRE^2 + latency - comp)
  CHECK(reverb_pre(0, 35, 289) == 1 && reverb_pre(16, 35, 289) == 2 && reverb_pre(64, 35, 0) == 4131);
  printf("test_stockfx_laws: compensation ok\n");
}

int main() {
  send_pan();
  delay_time();
  smoother();
  tim_word_arrival();
  gain_feedback_curve();
  filters();
  matrices();
  returns_drev_pre();
  reverb_decay();
  compensation();
  printf("test_stockfx_laws: OK\n");
  return 0;
}
