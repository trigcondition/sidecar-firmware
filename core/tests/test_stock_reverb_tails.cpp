// core/tests/test_stock_reverb_tails.cpp - the network reverb (core 0) against the unit's REAL noise stops (the unit's tail recordings: RDEC 64, GAI 64, FRQ 64, the reverb alone, REV 127 / RVOL 127; a looped noise of exactly 4.000 s, 28 s of it,
// then its end and 14 s of tail, twice). Where test_stock_reverb_unit.cpp measures from impulse responses at many LFO phases,
// this one drives the reverb with noise and stops it, as the unit was driven, and measures the same way on both sides:
//   - the input: 4.000 s of xorshift32 white noise through the stem's playback kernel (kStem, circular so the loop repeats
//     seamlessly), played 7 times (28 s), then silence (14 s); twice: the two cycles are two stops, their figures averaged.
//   - per octave 63 .. 16k (zero-phase analytic band, a raised-cosine edge): the steady L / R correlation over the last 5 loops
//     (S - 19.95 s .. S - 0.05 s); the tail's L / R correlation 0.1 .. 0.9 s after the stop (every window only where it is
//     10 dB over the floor); the decay curve of L + R energy (10 ms bins, the floor taken off, dB re the steady state): T30 / T40
//     by a line over -5 .. -35 / -45 dB and the energy still to come at 0.2 s and 0.5 s (smoothed +-50 ms, +-100 ms at 250 Hz
//     and below); the L / R coherence's phase modulation at the LFO: P(t) = zL conj(zR) in 0.1 s bins over exactly 20 s (5 loops =
//     13 LFO cycles, so the stem's own lines at 0.25 Hz multiples and the LFO's at 0.65 Hz fall on different 0.05 Hz DFT bins),
//     u = P / mean(P) - 1, T = -Im u: its 0.65 Hz amplitude (rad) and the floor (the rms of the bins that are neither).
//   - the figures below are the unit's (the mean of its two stops), measured by the same method on its own recordings.
// Tolerances: the unit's two stops (they share their input: the stems end identically, so they are not independent noise draws)
// plus the model's spread over eight random loops and two LFO phases (the numbers by each gate).
// Build: c++ -std=c++17 -O2 -I<core> -I<core>/tests test_stock_reverb_tails.cpp <core>/fx/stock_reverb.cpp   (about 40 s to run)
//   
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <complex>
#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_reverb.h"
#include "gate_known.h"
#include "stockfx_analysis.h"

using namespace core::fx::sfx;
using std::vector;
typedef std::complex<double> cd;

namespace {
const int kFs = 48000;
const double kLfo = 0.65;
// the stem's playback kernel (32 frames from 4 before the peak of its impulse, unit energy)
const float kStem[32] = {-0.000798f, -0.038650f, -0.017943f, 0.467855f, 0.844791f, 0.216669f, -0.118117f, 0.043115f, -0.039087f, 0.022177f, 0.004030f, 0.020132f, -0.004662f, -0.001598f, 0.000895f, -0.005396f, 0.003826f, -0.006272f, 0.004599f, -0.007023f, 0.004263f, -0.006760f, 0.003818f, -0.006292f, 0.003379f, -0.005681f, 0.002841f, -0.005243f, 0.002388f, -0.004763f, 0.002040f, -0.004277f};
const int kOcts = 9;
const double kOct[kOcts] = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
const int kLoop = 4 * kFs, kNoise = 28 * kFs, kTailS = 14 * kFs, kCycle = kNoise + kTailS;

vector<float> make_input(int cycles) {
  vector<double> u(kLoop);
  uint32_t x = 1;   // seed 1
  for (int i = 0; i < kLoop; ++i) {
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    u[i] = ((double)x / 4294967296.0 - 0.5) * 3.4641016151377544;
  }
  vector<double> y(kLoop, 0.0);
  for (int j = 0; j < 32; ++j)
    for (int i = 0; i < kLoop; ++i) y[(i + j) % kLoop] += kStem[j] * u[i];
  vector<float> in((size_t)cycles * kCycle, 0.0f);
  for (int c = 0; c < cycles; ++c)
    for (int i = 0; i < kNoise; ++i) in[(size_t)c * kCycle + i] = (float)(0.05 * y[i % kLoop]);
  return in;
}
void run_reverb(const vector<float>& in, vector<double>& l, vector<double>& r, int gai) {
  std::unique_ptr<StockReverb> rv(new StockReverb());
  rv->Init();
  ReverbWords w;
  w.rdec = 64, w.gai = gai, w.frq = 64;
  rv->Set(w, 0);
  l.assign(in.size(), 0.0), r.assign(in.size(), 0.0);
  float xi[12][2], yo[12][2];
  for (size_t k = 0; k + 12 <= in.size(); k += 12) {
    for (int i = 0; i < 12; ++i) xi[i][0] = in[k + i], xi[i][1] = 0.0f;
    rv->Process(xi, yo, 12);
    for (int i = 0; i < 12; ++i) l[k + i] = yo[i][0], r[k + i] = yo[i][1];
  }
}
// the analytic signal of x in the octave band fo (zero phase, raised-cosine edges)
vector<cd> analytic(const vector<double>& x, double fo) {
  const double lo = fo / sqrt(2.0), hi = std::min(fo * sqrt(2.0), 23500.0), fc = (hi + lo) / 2, bw = (hi - lo) / 2, edge = std::min(sqrt(hi * lo) / 8, 200.0);
  size_t n = 1;
  while (n < x.size() + 4096) n <<= 1;
  vector<double> re(n, 0.0), im(n, 0.0);
  std::copy(x.begin(), x.end(), re.begin());
  stockfx_an::fft(re, im, false);
  for (size_t k = 0; k < n; ++k) {
    const double f = (k <= n / 2 ? (double)k : (double)k - (double)n) * kFs / (double)n;
    double w = (bw + edge - fabs(fabs(f) - fc)) / edge;
    w = w < 0 ? 0 : w > 1 ? 1 : w;
    w = 0.5 - 0.5 * cos(M_PI * w);
    w = f > 0 ? 2 * w : 0.0;
    re[k] *= w, im[k] *= w;
  }
  stockfx_an::fft(re, im, true);
  vector<cd> z(x.size());
  for (size_t i = 0; i < x.size(); ++i) z[i] = cd(re[i] / n, im[i] / n);
  return z;
}
double corr(const vector<double>& a, const vector<double>& b, int i, int j) {
  double s = 0, aa = 0, bb = 0;
  for (int k = i; k < j; ++k) s += a[k] * b[k], aa += a[k] * a[k], bb += b[k] * b[k];
  return s / sqrt(aa * bb);
}
double fit_t(const vector<double>& t, const vector<double>& c, double lo, double hi) {   // T (s) from the points with hi <= c <= lo
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  int m = 0;
  for (size_t i = 0; i < c.size(); ++i)
    if (c[i] <= lo && c[i] >= hi) sx += t[i], sy += c[i], sxx += t[i] * t[i], sxy += t[i] * c[i], ++m;
  if (m < 5) return NAN;
  return -60.0 / ((m * sxy - sx * sy) / (m * sxx - sx * sx));
}

struct Fig {
  double steady[kOcts], tail[kOcts], t30[kOcts], t40[kOcts], e02[kOcts], e05[kOcts], tline[kOcts], tfloor[kOcts];
};
// one stop S (a sample index in l, r)
void measure(const vector<double>& L, const vector<double>& R, int S, Fig* f) {
  const int a = S - 26 * kFs, b = S + 14 * kFs, s0 = S - a;
  const vector<double> Ls(L.begin() + a, L.begin() + b), Rs(R.begin() + a, R.begin() + b);
  for (int o = 0; o < kOcts; ++o) {
    const vector<cd> zl = analytic(Ls, kOct[o]), zr = analytic(Rs, kOct[o]);
    vector<double> xl(zl.size()), xr(zl.size());
    for (size_t i = 0; i < zl.size(); ++i) xl[i] = zl[i].real(), xr[i] = zr[i].real();
    const int i0 = s0 - (int)(19.95 * kFs), i1 = s0 - (int)(0.05 * kFs);
    f->steady[o] = corr(xl, xr, i0, i1);
    // the tail's L / R correlation 0.1 .. 0.9 s (kept only 10 dB over the floor: else NaN)
    double fe = 0;
    for (int i = s0 + 9 * kFs; i < s0 + 13 * kFs; ++i) fe += xl[i] * xl[i] + xr[i] * xr[i];
    fe /= 4.0 * kFs;
    {
      const int i = s0 + (int)(0.1 * kFs), j = s0 + (int)(0.9 * kFs);
      double en = 0;
      for (int k = i; k < j; ++k) en += xl[k] * xl[k] + xr[k] * xr[k];
      en /= (j - i);
      f->tail[o] = 10 * log10(en / fe) >= 10 ? corr(xl, xr, i, j) : NAN;
    }
    // the decay curve
    double ss = 0;
    for (int i = i0; i < i1; ++i) ss += xl[i] * xl[i] + xr[i] * xr[i];
    ss /= (i1 - i0);
    double flo = 0;
    const int f0 = s0 + 9 * kFs, f1 = s0 + (int)(13.9 * kFs);
    for (int i = f0; i < f1; ++i) flo += xl[i] * xl[i] + xr[i] * xr[i];
    flo /= (f1 - f0);
    const int nb = 900;
    vector<double> t(nb), c(nb);
    for (int k = 0; k < nb; ++k) {
      double e = 0;
      for (int i = 0; i < 480; ++i) e += xl[s0 + k * 480 + i] * xl[s0 + k * 480 + i] + xr[s0 + k * 480 + i] * xr[s0 + k * 480 + i];
      e /= 480;
      t[k] = k * 0.01 + 0.005, c[k] = 10 * log10(std::max(e - flo, 1e-30) / ss);
    }
    f->t30[o] = fit_t(t, c, -5, -35), f->t40[o] = fit_t(t, c, -5, -45);
    for (int q = 0; q < 2; ++q) {
      const double T = q ? 0.5 : 0.2, W = kOct[o] <= 250 ? 0.10 : 0.05;
      double p = 0;
      int m = 0;
      for (int k = 0; k < nb; ++k)
        if (t[k] >= T - W - 1e-9 && t[k] <= T + W + 1e-9) p += pow(10.0, c[k] / 10), ++m;
      (q ? f->e05 : f->e02)[o] = 10 * log10(p / m);
    }
    // the coherence's modulation at the LFO: exactly 20 s before the stop
    const int blk = 4800, nbl = 200, k0 = s0 - 20 * kFs;
    vector<double> eL(nbl, 0.0), eR(nbl, 0.0);
    vector<cd> P(nbl, cd(0, 0));
    for (int k = 0; k < nbl; ++k) {
      for (int i = 0; i < blk; ++i) {
        const cd a = zl[k0 + k * blk + i], bq = zr[k0 + k * blk + i];
        P[k] += a * std::conj(bq), eL[k] += std::norm(a), eR[k] += std::norm(bq);
      }
      P[k] /= blk;
    }
    cd P0 = 0;
    for (int k = 0; k < nbl; ++k) P0 += P[k];
    P0 /= nbl;
    vector<double> th(nbl);
    for (int k = 0; k < nbl; ++k) th[k] = -(P[k] / P0 - 1.0).imag();
    auto coef = [&](double fr) {
      cd s = 0;
      for (int k = 0; k < nbl; ++k) s += th[k] * std::exp(cd(0, -2 * M_PI * fr * (k * blk / (double)kFs)));
      return 2.0 * std::abs(s / (double)nbl);
    };
    f->tline[o] = coef(kLfo);
    double fs2 = 0;
    int nj = 0;
    for (int j = 6; j <= 40; ++j)
      if (j % 5 && j % 13) fs2 += coef(0.05 * j) * coef(0.05 * j), ++nj;
    f->tfloor[o] = sqrt(fs2 / nj);
  }
}
// the gates the model fails today (gate_known.h): each is a measured difference from the unit, listed so it stays visible
const char* const kKnown[] = {
    "steady L / R, octave 1000",
    "steady L / R, octave 2000",
    "energy to come at 0.5 s (dB), octave 1000",
};
GateLog g_log("test_stock_reverb_tails", kKnown, sizeof kKnown / sizeof kKnown[0]);
void gate_band(bool ok, const char* what, double at, double got, double lo, double hi) {
  char k[200], d[300];
  snprintf(k, sizeof k, "%s %g", what, at);
  snprintf(d, sizeof d, "%s at %g: %.3f, the unit's band %.3f .. %.3f", what, at, got, lo, hi);
  g_log.gate(ok, k, d);
}
void gate_at(bool ok, const char* what, double at, double got, double want, double tol) {
  char k[200], d[300];
  snprintf(k, sizeof k, "%s %g", what, at);
  snprintf(d, sizeof d, "%s at %g: %.3f, the unit %.3f +- %.3f", what, at, got, want, tol);
  g_log.gate(ok, k, d);
}
}  // namespace

int main(int argc, char** argv) {
  const bool dump = argc > 1 && !strcmp(argv[1], "--dump");
  const int gai = 64;
  const vector<float> in = make_input(2);
  vector<double> L, R;
  run_reverb(in, L, R, gai);
  Fig f[2];
  for (int c = 0; c < 2; ++c) measure(L, R, c * kCycle + kNoise, &f[c]);
  double st[kOcts], tl[kOcts], t30[kOcts], t40[kOcts], e02[kOcts], e05[kOcts], tln[kOcts], tfl[kOcts];
  for (int o = 0; o < kOcts; ++o) {
    st[o] = 0.5 * (f[0].steady[o] + f[1].steady[o]), tl[o] = 0.5 * (f[0].tail[o] + f[1].tail[o]), t30[o] = 0.5 * (f[0].t30[o] + f[1].t30[o]);
    t40[o] = 0.5 * (f[0].t40[o] + f[1].t40[o]), e02[o] = 0.5 * (f[0].e02[o] + f[1].e02[o]), e05[o] = 0.5 * (f[0].e05[o] + f[1].e05[o]);
    tln[o] = 0.5 * (f[0].tline[o] + f[1].tline[o]), tfl[o] = 0.5 * (f[0].tfloor[o] + f[1].tfloor[o]);
  }
  // the raw (unfiltered) real-stop figures
  double bb_ss = 0, bb_tail = 0;
  for (int c = 0; c < 2; ++c) {
    const int S = c * kCycle + kNoise;
    bb_ss += 0.5 * corr(L, R, S - (int)(19.95 * kFs), S - (int)(0.05 * kFs));
    bb_tail += 0.5 * corr(L, R, S + (int)(0.1 * kFs), S + (int)(0.9 * kFs));
  }
  if (dump) {
    printf("bb_steady %.5f\nbb_tail %.5f\n", bb_ss, bb_tail);
    for (int o = 0; o < kOcts; ++o)
      printf("oct %g steady %.5f tail %.5f t30 %.4f t40 %.4f e02 %.3f e05 %.3f tline %.5f tfloor %.5f\n", kOct[o], st[o], tl[o], t30[o], t40[o], e02[o], e05[o], tln[o], tfl[o]);
    return 0;
  }
  printf("test_stock_reverb_tails: GAI 64, 2 stops: L / R under noise (raw) %.3f, the real tail 0.1 .. 0.9 s %+.3f (the unit 0.364 / -0.165)\n", bb_ss, bb_tail);
  printf("test_stock_reverb_tails: steady L / R by octave 125 .. 16k:");
  for (int o = 1; o < kOcts; ++o) printf(" %.3f", st[o]);
  printf(" (the unit 0.155 0.222 0.238 0.179 0.253 0.385 0.559 0.700)\n");
  printf("test_stock_reverb_tails: real tail L / R by octave 250 .. 16k:");
  for (int o = 2; o < kOcts; ++o) printf(" %+.3f", tl[o]);
  printf(" (the unit -0.154 -0.247 -0.147 -0.146 -0.158 -0.093 -0.024)\n");
  printf("test_stock_reverb_tails: T30 125 .. 16k:");
  for (int o = 1; o < kOcts; ++o) printf(" %.2f", t30[o]);
  printf(" s (the unit 2.53 2.46 2.41 2.28 2.06 1.62 1.10 0.80); T40 2k, 4k, 8k: %.2f %.2f %.2f (the unit 2.07 1.67 1.13)\n", t40[5], t40[6], t40[7]);
  printf("test_stock_reverb_tails: energy still to come at 0.2 s, 250 .. 16k:");
  for (int o = 2; o < kOcts; ++o) printf(" %.1f", e02[o]);
  printf(" dB (the unit -4.0 -3.5 -3.4 -4.3 -6.0 -8.2 -10.7); at 0.5 s:");
  for (int o = 2; o < kOcts; ++o) printf(" %.1f", e05[o]);
  printf(" (-12.5 -11.0 -11.3 -13.7 -17.6 -24.8 -34.0)\n");
  printf("test_stock_reverb_tails: L / R coherence phase modulation at the LFO, 500 .. 8k:");
  for (int o = 3; o < 8; ++o) printf(" %.3f", tln[o]);
  printf(" rad (floor");
  for (int o = 3; o < 8; ++o) printf(" %.3f", tfl[o]);
  printf("; the unit 0.065 0.092 0.038 0.044 0.022)\n");
  // ---- the real stops (2 of them, averaged): the figures of the unit are the mean of its two
  gate_at(fabs(bb_ss - 0.3638) <= 0.012, "L / R under noise (raw)", 0, bb_ss, 0.3638, 0.012);
  // tolerance 0.012: the unit's two stops give 0.363 / 0.365 and the unit's 25 noise blocks in the impulse recordings 0.3644; the model on 16 random loops (two stops each) has sd 0.0025; about 4 sd
  gate_at(fabs(bb_tail - (-0.1650)) <= 0.050, "the real tail 0.1 .. 0.9 s (raw)", 0, bb_tail, -0.1650, 0.050);
  // tolerance 0.05: the real stop's tail depends on the noise draw. The unit's two stops share their input (the stems end identically, corr 0.9999) so their -0.171 / -0.159 are one draw; the model on 16 random loops has sd 0.026 per stop (0.018 for two stops averaged), so 0.05 is 2.5 sd. The impulse-based tail gate (test_stock_reverb_unit.cpp, +-0.02) is the sharper one; this checks it on real stops
  // steady L / R by octave 1k .. 16k, the real stops (test_stock_reverb_unit.cpp gates the same figure from impulses)
  { const double u[5] = {0.1788, 0.2530, 0.3851, 0.5592, 0.7002}, f[5] = {1000, 2000, 4000, 8000, 16000}; for (int j = 0; j < 5; ++j) gate_at(fabs(st[4 + j] - u[j]) <= 0.030, "steady L / R, octave", f[j], st[4 + j], u[j], 0.030); }
  // tolerance 0.03 as the octave gate in test_stock_reverb_unit.cpp: the model's sd over 8 random loops is 0.003 .. 0.008 at 1k .. 16k; the unit's stops agree with the noise blocks of the impulse recordings within 0.01
  // the real tail's L / R by octave 500 .. 16k (0.1 .. 0.9 s after the stop)
  { const double u[6] = {-0.2474, -0.1471, -0.1459, -0.1582, -0.0934, -0.0239}, tol[6] = {0.1200, 0.0700, 0.0700, 0.0700, 0.0700, 0.0700}, f[6] = {500, 1000, 2000, 4000, 8000, 16000}; for (int j = 0; j < 6; ++j) gate_at(fabs(tl[3 + j] - u[j]) <= tol[j], "real tail L / R, octave", f[j], tl[3 + j], u[j], tol[j]); }
  // tolerances 0.07 (0.12 at 500 Hz): the model's sd over 8 random loops, two stops averaged, is 0.02 .. 0.03 per octave at 1k .. 16k and 0.05 at 500 Hz, and the unit's own draw is unknown by the same amount; the unit's two stops differ by up to 0.05 per octave. Below 500 Hz the figure is noise (sd 0.07 .. 0.15) and is not gated
  // T30 of the stop's decay, 125 .. 16k; T40 at 2k, 4k, 8k
  { const double u[8] = {2.5309, 2.4610, 2.4063, 2.2780, 2.0559, 1.6234, 1.1038, 0.7997}, tol[8] = {0.0800, 0.0600, 0.0400, 0.0400, 0.0400, 0.0400, 0.0400, 0.0400}, f[8] = {125, 250, 500, 1000, 2000, 4000, 8000, 16000}; for (int j = 0; j < 8; ++j) gate_at(fabs(t30[1 + j] / u[j] - 1) <= tol[j], "T30 (s), octave", f[j], t30[1 + j], u[j], tol[j] * u[j]); }
  { const double u[3] = {2.0689, 1.6721, 1.1318}, f[3] = {2000, 4000, 8000}; for (int j = 0; j < 3; ++j) gate_at(fabs(t40[5 + j] / u[j] - 1) <= 0.040, "T40 (s), octave", f[j], t40[5 + j], u[j], 0.040 * u[j]); }
  // tolerances 4 % from 500 Hz (6 % at 250, 8 % at 125): the model's sd over 8 random loops is 0.5 .. 2 % (2 % at 125 / 250 Hz), the unit's two stops agree within 1.5 %; T30 over -5 .. -35 dB and T40 over -5 .. -45 dB of the stop's decay curve, 10 ms bins, the floor taken off (the unit's floor is the reverberated stem noise floor, 73 dB under the steady level)
  // the energy still to come after the stop at 0.2 s and 0.5 s, 250 .. 16k
  { const double u2[7] = {-4.0176, -3.4680, -3.4434, -4.3345, -6.0461, -8.2141, -10.6614}, u5[7] = {-12.5030, -11.0202, -11.3348, -13.6723, -17.5805, -24.7793, -34.0327}, tol[7] = {3.5000, 3.5000, 2.0000, 1.5000, 1.5000, 1.5000, 1.5000}, f[7] = {250, 500, 1000, 2000, 4000, 8000, 16000}; for (int j = 0; j < 7; ++j) { gate_at(fabs(e02[2 + j] - u2[j]) <= tol[j], "energy to come at 0.2 s (dB), octave", f[j], e02[2 + j], u2[j], tol[j]); gate_at(fabs(e05[2 + j] - u5[j]) <= tol[j], "energy to come at 0.5 s (dB), octave", f[j], e05[2 + j], u5[j], tol[j]); } }
  // tolerances 3.5 dB at 250 / 500 Hz, 2 dB at 1k, 1.5 dB from 2k: the share of the response's energy later than 0.2 s / 0.5 s (the decay curve at that time, smoothed 50 ms, 100 ms at 250 Hz); the model's sd over 8 random loops (two stops averaged) is 0.75 / 0.8 dB at 250 / 500 Hz, 0.5 at 1k and 0.15 .. 0.3 from 2k, the unit's two stops agree within 0.5 dB (0.4 at 4k); the low octaves also carry the offset between the unit's loop and a random one (a model matching the unit's own stem is still 0.8 dB off at 500 Hz, on random loops 1.5 dB)
  // the L / R coherence's phase modulation at the LFO (rad), 500 .. 8k: a band around the unit's figure
  { const double u[5] = {0.0650, 0.0919, 0.0377, 0.0440, 0.0220}, lo = 0.600, hi = 1.600, f[5] = {500, 1000, 2000, 4000, 8000}; for (int j = 0; j < 5; ++j) gate_band(tln[3 + j] >= lo * u[j] && tln[3 + j] <= hi * u[j], "L / R coherence modulation at the LFO (rad), octave", f[j], tln[3 + j], lo * u[j], hi * u[j]); }
  // the band 0.6 .. 1.6 x the unit's figure: the unit's two stops agree within 10 % at 500 .. 8k (0.065 / 0.092 / 0.038 / 0.044 / 0.022 rad), the floor (the rms of the non-line bins) is 0.024 / 0.038 / 0.020 / 0.009 / 0.004, and the model's sd over 8 random loops is 0.01 .. 0.02 at 500 .. 2k and 0.004 .. 0.007 at 4k / 8k. The upper bound keeps the fix from overshooting
  return g_log.finish();
}
