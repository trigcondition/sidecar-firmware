// core/tests/test_stock_reverb_unit.cpp - the network reverb (core 0) against the unit's own figures (the unit's recordings: RDEC 64, GAI 64, FRQ 64, the reverb alone; 20 impulses 7.105 s apart, so at 20 LFO phases, and
// 265 s of noise). Only figures that hold over many phases, bands and both channels. Every figure is measured here as
// it was on the unit: from impulse responses at many LFO phases, the input through the stem's own playback filter
// (kStem: the Rytm's F2 samples, -0.8 dB at 8 kHz, -7 dB at 16 kHz; the broadband figures depend on it).
//   - the stereo: under steady noise the outputs' L / R correlation (the unit: 0.364 measured on the noise, 0.365 from
//     its impulses) and per octave 1k .. 16k (it rises with frequency: the unit's early part is mono and holds most of
//     the high octaves); the tail 0.1 .. 0.9 s after the noise stops (the unit's noise never stopped in the impulse recordings: from its
//     impulses, E[yL yR] after a stop = the phase-averaged hL hR summed over the paths still sounding; checked on the
//     model against real stops); R - L power per octave.
//   - the movement: the impulse pair (the mean correlation of the 100 ms slices 0.2 .. 0.9 s of two responses whose
//     LFO phases are 0.275 cycle apart, as two impulses 3.5 s apart), third octaves 500 .. 8k, averaged over 8 base
//     phases (the unit: a smooth surface over its 171 pairs of impulses, evaluated there).
//   - the decay: T30 per octave 125 .. 16k of the phase-averaged response.
//   - the early part: the phase-averaged response's first 150 ms (identical at every phase on the unit: its movement
//     starts at 130 ms): L / R correlation and L's level by 10 ms, the latency.
//   - the GAI dependence: the earlier GAI 127 recording's figures at GAI 127 (0.226 under noise, the tail -0.19, the pair 0.738 / 0.461 /
//     0.255), the same measures.
// Tolerances: the unit's own uncertainty (95 %: jackknife over its impulses or its noise blocks) plus the difference
// between this test's measure and the unit's estimator on the model (a fixed 8 or 16 phases here against the unit's
// 19 impulses and its surface fit); the numbers by each gate.
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_reverb.h"
#include "gate_known.h"
#include "stockfx_analysis.h"

using namespace core::fx::sfx;
using std::vector;

namespace {
const double kLfo = 0.65;   // the network's LFO (Hz); the unit's 0.6500 +- 0.0001
// the stem's impulse (32 frames from 4 before its peak, unit energy): the Rytm's playback filter
const float kStem[32] = {-0.000798f, -0.038650f, -0.017943f, 0.467855f, 0.844791f, 0.216669f, -0.118117f, 0.043115f, -0.039087f, 0.022177f, 0.004030f, 0.020132f, -0.004662f, -0.001598f, 0.000895f, -0.005396f, 0.003826f, -0.006272f, 0.004599f, -0.007023f, 0.004263f, -0.006760f, 0.003818f, -0.006292f, 0.003379f, -0.005681f, 0.002841f, -0.005243f, 0.002388f, -0.004763f, 0.002040f, -0.004277f};
const int kPre = 200, kLen = 4 * 48000;   // frames kept before the stem's peak, and after

struct Ir {
  vector<double> l, r;
};
std::unique_ptr<StockReverb> fresh(int gai) {
  std::unique_ptr<StockReverb> r(new StockReverb());
  r->Init();
  ReverbWords w;
  w.rdec = 64, w.gai = gai, w.frq = 64;
  r->Set(w, 0);
  return r;
}
// a fresh reverb, the stem's impulse at the LFO phase `ph` (cycles; the LFO starts at frame 0), the response from kPre
// frames before the impulse's peak
Ir impulse(int gai, double ph) {
  auto r = fresh(gai);
  const int n0 = 2000 + (int)lround(ph / kLfo * 48000.0), n = n0 + 4 + kLen;
  Ir o;
  o.l.assign(kPre + kLen, 0.0), o.r.assign(kPre + kLen, 0.0);
  float in[12][2], out[12][2];
  for (int k = 0; k < n; k += 12) {
    const int m = n - k < 12 ? n - k : 12;
    for (int i = 0; i < m; ++i) {
      const int j = k + i - n0;
      in[i][0] = j >= 0 && j < 32 ? kStem[j] : 0.0f, in[i][1] = 0.0f;
    }
    r->Process(in, out, m);
    for (int i = 0; i < m; ++i) {
      const int j = k + i - (n0 + 4 - kPre);
      if (j >= 0 && j < kPre + kLen) o.l[j] = out[i][0], o.r[j] = out[i][1];
    }
  }
  return o;
}
// zero-phase band: flat over fc +- b, raised-cosine edges `edge` Hz wide outside (by FFT, zero-padded)
vector<double> bandf(const vector<double>& x, double fc, double b, double edge) {
  size_t n = 1;
  while (n < x.size() + 4096) n <<= 1;
  vector<double> re(n, 0.0), im(n, 0.0);
  std::copy(x.begin(), x.end(), re.begin());
  stockfx_an::fft(re, im, false);
  for (size_t k = 0; k < n; ++k) {
    const double f = (k <= n / 2 ? (double)k : (double)k - (double)n) * 48000.0 / (double)n;
    double w = (b + edge - fabs(fabs(f) - fc)) / edge;
    w = w < 0 ? 0 : w > 1 ? 1 : w;
    w = 0.5 - 0.5 * cos(M_PI * w);
    re[k] *= w, im[k] *= w;
  }
  stockfx_an::fft(re, im, true);
  return vector<double>(re.begin(), re.begin() + x.size());
}
vector<double> octave(const vector<double>& x, double fo) {
  const double lo = fo / sqrt(2.0), hi = std::min(fo * sqrt(2.0), 23500.0);
  return bandf(x, (lo + hi) / 2, (hi - lo) / 2, std::min(fo / 8, 200.0));
}
double dot(const vector<double>& a, const vector<double>& b, int from, int to) {
  double s = 0;
  for (int i = from; i < to; ++i) s += a[i] * b[i];
  return s;
}
// the mean correlation of the 100 ms slices 0.2 .. 0.9 s
double pair_slices(const vector<double>& a, const vector<double>& b) {
  double s = 0;
  for (int j = 0; j < 7; ++j) s += stockfx_an::corr(a, b, kPre + 9600 + 4800 * j, kPre + 14400 + 4800 * j) / 7;
  return s;
}
// T30 (-5 .. -35 dB) of an energy sequence's Schroeder curve
double t30(const vector<double>& e) {
  vector<double> c(e.size());
  double s = 0;
  for (size_t i = e.size(); i-- > 0;) s += e[i], c[i] = s;
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  int m = 0;
  for (size_t i = 0; i < c.size(); ++i) {
    const double d = 10 * log10(c[i] / c[0] + 1e-300);
    if (d <= -5 && d >= -35) {
      const double t = i / 48000.0;
      sx += t, sy += d, sxx += t * t, sxy += t * d, ++m;
    }
  }
  return -60.0 / ((m * sxy - sx * sy) / (m * sxx - sx * sx));
}
// the gates the model fails today (gate_known.h): each is a measured difference from the unit, listed so it stays visible
const char* const kKnown[] = {
    "L / R, octave 1000",
    "L / R, octave 2000",
    "the pair, band 1000",
    "the pair, band 2000",
    "the pair, band 8000",
    "T30 (s), octave 125",
    "GAI 127: the pair, band 2000",
};
GateLog g_log("test_stock_reverb_unit", kKnown, sizeof kKnown / sizeof kKnown[0]);
void gate(bool ok, const char* what) {
  char d[200];
  snprintf(d, sizeof d, "%s", what);
  g_log.gate(ok, what, d);
}
void gate_at(bool ok, const char* what, double at, double got, double want, double tol) {
  char k[200], d[300];
  snprintf(k, sizeof k, "%s %g", what, at);
  snprintf(d, sizeof d, "%s at %g: %.3f, the unit %.3f +- %.3f", what, at, got, want, tol);
  g_log.gate(ok, k, d);
}

// the impulses: 8 base phases and each 0.275 cycle later (the pair's partner): 16 responses
struct Set16 {
  vector<Ir> a, b;
};
Set16 responses(int gai) {
  Set16 s;
  for (int p = 0; p < 8; ++p) s.a.push_back(impulse(gai, p / 8.0)), s.b.push_back(impulse(gai, p / 8.0 + 0.275));
  return s;
}

// the stereo, from the 16 responses: steady state (broadband and per octave), the tail after a stop, R - L
void stereo(const Set16& s, double* ss, double* tail, double* oct, double* rl) {
  const int n = kPre + kLen;
  double xl = 0, ll = 0, rr = 0, txl = 0, tll = 0, trr = 0;
  for (int k = 0; k < 16; ++k) {
    const Ir& h = k < 8 ? s.a[k] : s.b[k - 8];
    for (int i = kPre; i < n; ++i) {
      const double t = (i - kPre) / 48000.0, w = std::min(std::max(t - 0.1, 0.0), 0.8);   // (the window's time with the path sounding)
      xl += h.l[i] * h.r[i], ll += h.l[i] * h.l[i], rr += h.r[i] * h.r[i];
      txl += w * h.l[i] * h.r[i], tll += w * h.l[i] * h.l[i], trr += w * h.r[i] * h.r[i];
    }
  }
  *ss = xl / sqrt(ll * rr), *tail = txl / sqrt(tll * trr);
  const double fo[7] = {1000, 2000, 4000, 8000, 16000, 250, 500};
  for (int j = 0; j < 7; ++j) {
    double a = 0, b = 0, c = 0;
    for (int k = 0; k < 16; ++k) {
      const Ir& h = k < 8 ? s.a[k] : s.b[k - 8];
      const vector<double> L = octave(h.l, fo[j]), R = octave(h.r, fo[j]);
      a += dot(L, R, kPre, n), b += dot(L, L, kPre, n), c += dot(R, R, kPre, n);
    }
    if (j < 5) oct[j] = a / sqrt(b * c);
    rl[j] = 10 * log10(c / b);
  }
}
void pairs(const Set16& s, double* m) {
  const double fc[5] = {500, 1000, 2000, 4000, 8000}, bw[5] = {58, 116, 232, 464, 928}, edge[5] = {19.33, 20, 20, 20, 20};
  for (int k = 0; k < 5; ++k) {
    m[k] = 0;
    for (int p = 0; p < 8; ++p) {
      const vector<double> a(s.a[p].l.begin(), s.a[p].l.begin() + kPre + 72000), b(s.b[p].l.begin(), s.b[p].l.begin() + kPre + 72000);
      m[k] += pair_slices(bandf(a, fc[k], bw[k], edge[k]), bandf(b, fc[k], bw[k], edge[k])) / 8;
    }
  }
}
void decay(const Set16& s, double* t) {
  const double fo[8] = {125, 250, 500, 1000, 2000, 4000, 8000, 16000};
  for (int j = 0; j < 8; ++j) {
    vector<double> e(kLen, 0.0);
    for (int k = 0; k < 16; ++k) {
      const Ir& h = k < 8 ? s.a[k] : s.b[k - 8];
      const vector<double> L = octave(h.l, fo[j]), R = octave(h.r, fo[j]);
      for (int i = 0; i < kLen; ++i) e[i] += L[kPre + i] * L[kPre + i] + R[kPre + i] * R[kPre + i];
    }
    t[j] = t30(e);
  }
}
// the phase-averaged first 150 ms: L / R correlation and L's level (dB re its largest) by 10 ms, the latency
void early(const Set16& s, double* lr, double* sl, int* lat) {
  vector<double> L(kPre + 7200, 0.0), R(kPre + 7200, 0.0);
  for (int k = 0; k < 16; ++k) {
    const Ir& h = k < 8 ? s.a[k] : s.b[k - 8];
    for (int i = 0; i < kPre + 7200; ++i) L[i] += h.l[i] / 16, R[i] += h.r[i] / 16;
  }
  double mx = 0, emax = 0;
  for (int i = kPre; i < kPre + 7200; ++i) mx = std::max(mx, fabs(L[i]));
  *lat = 0;
  for (int i = kPre; i < kPre + 7200; ++i)
    if (fabs(L[i]) > 0.01 * mx) {
      *lat = i - kPre;
      break;
    }
  for (int j = 0; j < 15; ++j) {
    const int a = kPre + 480 * j, b = a + 480;
    lr[j] = stockfx_an::corr(L, R, a, b), sl[j] = dot(L, L, a, b), emax = std::max(emax, sl[j]);
  }
  for (int j = 0; j < 15; ++j) sl[j] = 10 * log10(sl[j] / emax);
}
}  // namespace

int main() {
  // ---- GAI 64
  const Set16 s = responses(64);
  double ss, tail, oct[5], rl[7], pr[5], t[8], lr[15], sl[15];
  int lat;
  stereo(s, &ss, &tail, oct, rl);
  pairs(s, pr);
  decay(s, t);
  early(s, lr, sl, &lat);
  printf("test_stock_reverb_unit: GAI 64: L / R under noise %.3f (the unit %.3f), the tail 0.1 .. 0.9 s after a stop %+.3f (the unit %+.3f)\n", ss, 0.364, tail, -0.180);
  printf("test_stock_reverb_unit: L / R by octave 1k .. 16k:");
  for (int j = 0; j < 5; ++j) printf(" %.3f", oct[j]);
  printf(" (the unit 0.170 0.254 0.389 0.562 0.701); R - L 1k .. 16k, 250, 500:");
  for (int j = 0; j < 7; ++j) printf(" %+.1f", rl[j]);
  printf(" dB\n");
  printf("test_stock_reverb_unit: pair 500 / 1k / 2k / 4k / 8k: %.3f / %.3f / %.3f / %.3f / %.3f (the unit 0.729 / 0.449 / 0.233 / 0.297 / 0.106)\n", pr[0], pr[1], pr[2], pr[3], pr[4]);
  printf("test_stock_reverb_unit: T30 125 .. 16k:");
  for (int j = 0; j < 8; ++j) printf(" %.2f", t[j]);
  printf(" s (the unit 2.27 2.31 2.32 2.25 2.05 1.63 1.12 0.83)\n");
  printf("test_stock_reverb_unit: early, latency %d frames (the unit 30); L / R by 10 ms:", lat);
  for (int j = 0; j < 15; ++j) printf(" %.2f", lr[j]);
  printf("; L by 10 ms:");
  for (int j = 0; j < 15; ++j) printf(" %.1f", sl[j]);
  printf(" dB\n");
  // the unit's figures and the tolerances (the reasoning at each)
  // L / R under noise: the unit 0.364 (its 25 noise blocks: +- 0.0004; its impulses give 0.365); tolerance 0.010: the unit's 10 s blocks span 0.363 .. 0.365 (sd 0.0009), its impulses give 0.365; this test's 16-phase measure lands within 0.002 of the unit's estimator on the model; the rest is margin
  gate_at(fabs(ss - 0.364) <= 0.010, "L / R under noise, GAI", 64, ss, 0.364, 0.010);
  // the tail after a stop: the unit -0.180 (its 19 impulses one by one: -0.189 .. -0.167); tolerance 0.020: the unit's impulses one by one span -0.189 .. -0.167 (sd 0.007); the estimator is the same here (16 phases instead of 19); on the model a real stop reads 0.015 .. 0.026 below the virtual one, the same on both sides, so not added
  gate_at(fabs(tail - -0.180) <= 0.020, "the tail after a stop, GAI", 64, tail, -0.180, 0.020);
  // L / R by octave 1k .. 16k: the unit (noise) 0.170 0.254 0.389 0.562 0.701; tolerance 0.030: the unit's 95 % half-widths are 0.0003 .. 0.0018 per octave (25 noise blocks); the impulse-based per-octave figure meets the noise one within 0.003 at 2k .. 16k but 0.018 at 1k
  { const double u[5] = {0.170, 0.254, 0.389, 0.562, 0.701}; const double f[5] = {1000, 2000, 4000, 8000, 16000}; for (int j = 0; j < 5; ++j) gate_at(fabs(oct[j] - u[j]) <= 0.030, "L / R, octave", f[j], oct[j], u[j], 0.030); }
  // R - L per octave 250 .. 16k: the unit within 0.5 dB; tolerance 1.0 dB: the unit's R - L is within 0.55 dB at every octave (its 95 % half-widths 0.03 dB); the gate asks for balance, not the unit's small tilts
  for (int j = 0; j < 7; ++j) gate(fabs(rl[j]) <= 1.0, "R - L by octave");
  // the pair 500 .. 8k: the unit 0.729 / 0.449 / 0.233 / 0.297 / 0.106 (jackknife se 0.001 / 0.001 / 0.018 / 0.014 / 0.030); tolerance 2 x the jackknife se + 0.025 (the order-4 surface against this test's direct 8-phase figure on the model: within 0.024 in every band), at least 0.030
  { const double u[5] = {0.729, 0.449, 0.233, 0.297, 0.106}, tol[5] = {0.030, 0.030, 0.060, 0.055, 0.085}; const double f[5] = {500, 1000, 2000, 4000, 8000}; for (int k = 0; k < 5; ++k) gate_at(fabs(pr[k] - u[k]) <= tol[k], "the pair, band", f[k], pr[k], u[k], tol[k]); }
  // T30 125 .. 16k: the unit 2.269 2.307 2.322 2.247 2.053 1.629 1.120 0.826 s (jackknife se 0.006 0.003 0.003 0.004 0.004 0.007 0.006 0.003); tolerance 5 %: the unit's jackknife se is 0.1 .. 0.3 % per octave; the same Schroeder T30 here on the phase-averaged response; 5 % is about the just-noticeable difference of a decay time
  { const double u[8] = {2.269, 2.307, 2.322, 2.247, 2.053, 1.629, 1.120, 0.826}; const double f[8] = {125, 250, 500, 1000, 2000, 4000, 8000, 16000}; for (int j = 0; j < 8; ++j) gate_at(fabs(t[j] / u[j] - 1) <= 0.050, "T30 (s), octave", f[j], t[j], u[j], 0.050 * u[j]); }
  // the early part: the unit's L / R by 10 ms 1.00 1.00 1.00 1.00 0.99 0.94 0.89 0.70 0.53 0.42 0.21 0.19 0.06 -0.15 0.07, L by 10 ms -6.7 -3.0 -0.8 -0.1 0.0 -1.1 -1.7 -2.2 -2.7 -4.0 -3.6 -3.9 -4.5 -5.0 -6.1 dB, latency 30; the early part is identical at every phase on the unit (its spread is under 0.01 and 0.1 dB), so the tolerances are judgement: rms over the 15 slices 0.15 in the L / R correlation and 1.5 dB in L's level, the latency within 2 frames
  { const double u[15] = {1.000, 1.000, 1.000, 1.000, 0.994, 0.944, 0.888, 0.704, 0.532, 0.419, 0.208, 0.191, 0.059, -0.149, 0.068}, v[15] = {-6.67, -2.99, -0.82, -0.10, 0.00, -1.13, -1.68, -2.20, -2.66, -3.99, -3.64, -3.89, -4.55, -5.04, -6.10}; double a = 0, b = 0; for (int j = 0; j < 15; ++j) a += (lr[j] - u[j]) * (lr[j] - u[j]) / 15, b += (sl[j] - v[j]) * (sl[j] - v[j]) / 15;
    printf("test_stock_reverb_unit: early, rms from the unit: L / R %.3f, L's level %.2f dB\n", sqrt(a), sqrt(b));
    gate(sqrt(a) <= 0.150, "the early L / R"); gate(sqrt(b) <= 1.50, "the early level"); gate(abs(lat - 30) <= 2, "the latency"); }
  // ---- GAI 127 (the same measures; the earlier recording's figures)
  {
    const Set16 s3 = responses(127);
    double ss3, tail3, oct3[5], rl3[7], pr3[5];
    stereo(s3, &ss3, &tail3, oct3, rl3);
    pairs(s3, pr3);
    printf("test_stock_reverb_unit: GAI 127: L / R under noise %.3f (earlier recording: 0.226), the tail %+.3f (-0.19), pair 500 / 1k / 2k %.3f / %.3f / %.3f (0.738 / 0.461 / 0.255)\n",
           ss3, tail3, pr3[0], pr3[1], pr3[2]);
    // the GAI 127 figures come from an earlier recording (its identification from noise without repeats), so they carry more uncertainty; its pairs meet the GAI 64 recording's within 0.025 (the pairs hardly depend on GAI, on the model and on the unit); tolerances 0.030 / 0.040 / 0.050
    gate(fabs(ss3 - 0.226) <= 0.030, "GAI 127: L / R under noise");
    gate(fabs(tail3 - -0.19) <= 0.040, "GAI 127: the tail");
    { const double u[3] = {0.738, 0.461, 0.255}; const double f[3] = {500, 1000, 2000}; for (int k = 0; k < 3; ++k) gate_at(fabs(pr3[k] - u[k]) <= 0.050, "GAI 127: the pair, band", f[k], pr3[k], u[k], 0.050); }
  }
  return g_log.finish();
}
