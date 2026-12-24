// core/tests/stockfx_analysis.h - the measures the stock-following delay and reverb tests reduce a response to (the
// model's and a capture's alike, by the same routine): octave bands (a zero-phase 4th-order Butterworth high-pass and
// low-pass pair around each centre, run forward and backward), the Schroeder decay curve, the T60 fit (-3 dB to
// max(-45 dB, the floor + 10 dB)), energies and L / R correlations in slices, the normalised echo density (the share
// of samples outside one standard deviation in a 20 ms window over the Gaussian 0.3173), the onset, one frequency's
// magnitude (a direct DFT term), the best lag of a cross-correlation, an envelope (the analytic signal), the dip
// of an envelope inside the delay's 32-frame period, one frequency's level in steps, the strongest rate in a series
// and the one rate shared by several series (the reverb's modulation). Self-tested in test_stockfx_analysis.cpp.
// Test code: doubles and std::vector, no real-time rules.
#pragma once
#include <math.h>
#include <stdint.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace stockfx_an {

const double kFs = 48000.0;
const int kOctaves = 9;
const double kOct[kOctaves] = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

struct Biquad {
  double b0, b1, b2, a1, a2;
  void run(std::vector<double>& x, bool backward) const {
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    const int n = (int)x.size();
    for (int k = 0; k < n; ++k) {
      const int i = backward ? n - 1 - k : k;
      const double in = x[i], y = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1, x1 = in, y2 = y1, y1 = y, x[i] = y;
    }
  }
};
// the bilinear high- or low-pass with quality q at fc (prewarped)
inline Biquad biquad(bool high, double fc, double q) {
  const double w = 2 * M_PI * fc / kFs, c = cos(w), al = sin(w) / (2 * q), a0 = 1 + al;
  Biquad b;
  if (high) b.b0 = (1 + c) / 2 / a0, b.b1 = -(1 + c) / a0, b.b2 = (1 + c) / 2 / a0;
  else b.b0 = (1 - c) / 2 / a0, b.b1 = (1 - c) / a0, b.b2 = (1 - c) / 2 / a0;
  b.a1 = -2 * c / a0, b.a2 = (1 - al) / a0;
  return b;
}
// octave band k (kOct[k] / sqrt 2 .. min(kOct[k] x sqrt 2, 23 kHz)), zero phase
inline std::vector<double> band(const std::vector<double>& x, int k) {
  static const double q4[2] = {0.5411961001461970, 1.3065629648763766};   // 4th-order Butterworth sections
  const double lo = kOct[k] / sqrt(2.0), hi = fmin(kOct[k] * sqrt(2.0), 23000.0);
  std::vector<double> y = x;
  for (int pass = 0; pass < 2; ++pass)
    for (int s = 0; s < 2; ++s) {
      biquad(true, lo, q4[s]).run(y, pass == 1);
      biquad(false, hi, q4[s]).run(y, pass == 1);
    }
  return y;
}
// the Schroeder backward integral in dB against its start
inline std::vector<double> edc_db(const std::vector<double>& x) {
  const int n = (int)x.size();
  std::vector<double> e(n);
  double s = 0;
  for (int i = n - 1; i >= 0; --i) s += x[i] * x[i], e[i] = s;
  const double e0 = e[0] > 0 ? e[0] : 1e-300;
  for (int i = 0; i < n; ++i) e[i] = 10 * log10(e[i] / e0 + 1e-30);
  return e;
}
// T60 (s) from a straight line through the decay curve between lo and hi dB; -1 when it does not reach (or too short)
inline double t60_between(const std::vector<double>& d, double lo, double hi) {
  int a = -1, b = -1;
  for (int i = 0; i < (int)d.size(); ++i) {
    if (a < 0 && d[i] <= lo) a = i;
    if (d[i] <= hi) { b = i; break; }
  }
  if (a < 0 || b < 0 || b - a < 100) return -1;
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  const int n = b - a;
  for (int i = a; i < b; ++i) {
    const double t = i / kFs;
    sx += t, sy += d[i], sxx += t * t, sxy += t * d[i];
  }
  const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
  return slope < 0 ? -60.0 / slope : -1;
}
// the captures' fit: from -3 dB to max(-45, floor + 10), the floor read at 85 % of the window
inline double fit_t60(const std::vector<double>& x) {
  std::vector<double> d = edc_db(x);
  const double floor = d[(size_t)(d.size() * 0.85)], hi = fmax(-45.0, floor + 10.0);
  if (hi > -8) return -1;
  return t60_between(d, -3.0, hi);
}
inline std::vector<double> band_t60(const std::vector<double>& x) {
  std::vector<double> r(kOctaves);
  for (int k = 0; k < kOctaves; ++k) r[k] = fit_t60(band(x, k));
  return r;
}
inline std::vector<double> slice_db(const std::vector<double>& y, int n, int count, int start = 0) {
  std::vector<double> r(count);
  for (int k = 0; k < count; ++k) {
    double e = 0;
    for (int i = start + k * n; i < start + (k + 1) * n && i < (int)y.size(); ++i) e += y[i] * y[i];
    r[k] = 10 * log10(e + 1e-30);
  }
  return r;
}
inline double corr(const std::vector<double>& a, const std::vector<double>& b, int from, int to) {
  double ab = 0, aa = 0, bb = 0;
  for (int i = from; i < to && i < (int)a.size() && i < (int)b.size(); ++i) ab += a[i] * b[i], aa += a[i] * a[i], bb += b[i] * b[i];
  return ab / sqrt(aa * bb + 1e-60);
}
// the mean normalised echo density over [from, to) (20 ms windows, 5 ms hop)
inline double mean_density(const std::vector<double>& x, int from, int to, int win = 960, int hop = 240) {
  double sum = 0;
  int cnt = 0;
  for (int k = from; k + win <= to && k + win <= (int)x.size(); k += hop) {
    double e = 0;
    for (int i = k; i < k + win; ++i) e += x[i] * x[i];
    const double sd = sqrt(e / win) + 1e-30;
    int out = 0;
    for (int i = k; i < k + win; ++i) out += fabs(x[i]) > sd;
    sum += (double)out / win / 0.3173, ++cnt;
  }
  return cnt ? sum / cnt : 0;
}
inline int onset(const std::vector<double>& x) {
  double pk = 0;
  for (double v : x) pk = fmax(pk, fabs(v));
  for (int i = 0; i < (int)x.size(); ++i)
    if (fabs(x[i]) > 1e-3 * pk) return i;
  return -1;
}
// |X(f)| of the whole vector (one DFT term)
inline double mag_at(const std::vector<double>& x, double f) {
  const double w = 2 * M_PI * f / kFs;
  double re = 0, im = 0;
  for (int i = 0; i < (int)x.size(); ++i) re += x[i] * cos(w * i), im -= x[i] * sin(w * i);
  return sqrt(re * re + im * im);
}
// an in-place radix-2 FFT (re, im of a power-of-two length; inv: the inverse, unscaled)
inline void fft(std::vector<double>& re, std::vector<double>& im, bool inv) {
  const size_t n = re.size();
  for (size_t i = 1, j = 0; i < n; ++i) {
    size_t b = n >> 1;
    for (; j & b; b >>= 1) j ^= b;
    j ^= b;
    if (i < j) std::swap(re[i], re[j]), std::swap(im[i], im[j]);
  }
  for (size_t len = 2; len <= n; len <<= 1) {
    const double a = (inv ? 2 : -2) * M_PI / (double)len;
    for (size_t k = 0; k < len / 2; ++k) {
      const double cr = cos(a * k), ci = sin(a * k);
      for (size_t i = 0; i < n; i += len) {
        const size_t p = i + k, q = p + len / 2;
        const double tr = re[q] * cr - im[q] * ci, ti = re[q] * ci + im[q] * cr;
        re[q] = re[p] - tr, im[q] = im[p] - ti, re[p] += tr, im[p] += ti;
      }
    }
  }
}
// the envelope |x + j H(x)| (the analytic signal by FFT over the vector, zero-padded to a power of two)
inline std::vector<double> envelope(const std::vector<double>& x) {
  size_t n = 1;
  while (n < x.size()) n <<= 1;
  std::vector<double> re(n, 0.0), im(n, 0.0);
  for (size_t i = 0; i < x.size(); ++i) re[i] = x[i];
  fft(re, im, false);
  for (size_t i = 1; i < n / 2; ++i) re[i] *= 2, im[i] *= 2;
  for (size_t i = n / 2 + 1; i < n; ++i) re[i] = im[i] = 0;
  fft(re, im, true);
  std::vector<double> e(x.size());
  for (size_t i = 0; i < x.size(); ++i) e[i] = sqrt(re[i] * re[i] + im[i] * im[i]) / (double)n;
  return e;
}
// the dip inside a 32-frame period of an envelope: periods k .. k + 59 (from frame 32 k), each divided by its 90th
// percentile, the median of each of the 32 places, divided by the largest; at the best of the 32 alignments, 1 less
// the least place (a read cross-faded inside the period between positions d frames apart dips a sine there)
inline double period_dip(const std::vector<double>& env, int k) {
  double best = 0;
  for (int p = 0; p < 32; ++p) {
    if ((size_t)(k + 60) * 32 + p > env.size()) break;
    std::vector<std::vector<double>> col(32);
    for (int j = 0; j < 60; ++j) {
      std::vector<double> row(env.begin() + (k + j) * 32 + p, env.begin() + (k + j + 1) * 32 + p), s = row;
      std::sort(s.begin(), s.end());
      const double q = s[27] + 0.9 * (s[28] - s[27]);
      for (int i = 0; i < 32; ++i) col[i].push_back(row[i] / q);
    }
    double f[32], mx = 0, mn = 1e300;
    for (int i = 0; i < 32; ++i) {
      std::sort(col[i].begin(), col[i].end());
      f[i] = 0.5 * (col[i][29] + col[i][30]), mx = fmax(mx, f[i]);
    }
    for (int i = 0; i < 32; ++i) mn = fmin(mn, f[i] / mx);
    best = fmax(best, 1 - mn);
  }
  return best;
}
// the level of frequency f in steps of `step` frames (|the mean of x e^-jwk| over each step), as a share of its mean
// (the mean itself, in the input's units, in *mean_out when given)
inline std::vector<double> level_series(const std::vector<double>& x, double f, int step, double* mean_out = nullptr) {
  const double w = 2 * M_PI * f / kFs;
  std::vector<double> a(x.size() / step);
  double m = 0;
  for (size_t j = 0; j < a.size(); ++j) {
    double re = 0, im = 0;
    for (size_t i = j * step; i < (j + 1) * step; ++i) re += x[i] * cos(w * (double)i), im -= x[i] * sin(w * (double)i);
    a[j] = sqrt(re * re + im * im) / step, m += a[j];
  }
  m /= a.empty() ? 1 : (double)a.size();
  if (mean_out) *mean_out = m;
  for (double& v : a) v /= m > 0 ? m : 1;
  return a;
}
// the delay of frequency f's component (frames) in steps of `step` frames: its phase, unwrapped across the steps, as a
// delay (a later component reads larger), the mean taken off. At the output of the tank this depends on the tone as the
// level does (a sum of many paths: near a notch the phase swings widely), so it is a figure at one tone, not a law
inline std::vector<double> delay_series(const std::vector<double>& x, double f, int step) {
  const double w = 2 * M_PI * f / kFs;
  std::vector<double> a(x.size() / step);
  double prev = 0, off = 0, m = 0;
  for (size_t j = 0; j < a.size(); ++j) {
    double re = 0, im = 0;
    for (size_t i = j * step; i < (j + 1) * step; ++i) re += x[i] * cos(w * (double)i), im -= x[i] * sin(w * (double)i);
    const double p = atan2(im, re);
    if (j) {
      while (p + off - prev > M_PI) off -= 2 * M_PI;
      while (p + off - prev < -M_PI) off += 2 * M_PI;
    }
    prev = p + off;
    a[j] = -(p + off) / w, m += a[j];
  }
  for (double& v : a) v -= a.empty() ? 0 : m / (double)a.size();
  return a;
}
inline double std_dev(const std::vector<double>& a) {
  double m = 0, v = 0;
  for (double x : a) m += x;
  m /= (double)a.size();
  for (double x : a) v += (x - m) * (x - m);
  return sqrt(v / (double)a.size());
}
// the strongest rate (Hz) in a series sampled every dt s: |FFT| of (a - its mean) x Hann, zero-padded to at least 8
// times its length, from 0.1 Hz up
inline double strongest_rate(const std::vector<double>& a, double dt) {
  const size_t n = a.size();
  size_t m = 1;
  while (m < 8 * n) m <<= 1;
  double mean = 0;
  for (double x : a) mean += x;
  mean /= (double)n;
  std::vector<double> re(m, 0.0), im(m, 0.0);
  for (size_t i = 0; i < n; ++i) re[i] = (a[i] - mean) * (0.5 - 0.5 * cos(2 * M_PI * (double)i / (double)(n - 1)));
  fft(re, im, false);
  double best = -1, fr = 0;
  for (size_t k = 1; k < m / 2; ++k) {
    const double f = (double)k / ((double)m * dt), p = re[k] * re[k] + im[k] * im[k];
    if (f >= 0.1 && p > best) best = p, fr = f;
  }
  return fr;
}
// the one rate shared by level series (each sampled every dt s, as level_series gives them), as the hardware's
// reverb modulation was measured: the rate f0 in lo .. hi (a 0.0005 Hz grid) whose least-squares fit of a line plus
// sines at f0 and 2 f0 to each series leaves the least (the series weighted alike); the fundamental's amplitude and
// phase p (degrees, A sin(2 pi f0 t + p), t from the first sample) per series in *amp / *ph when given. Unlike the
// strongest rate it does not jump to the octave where the fundamental is the weaker
inline double mod_rate(const std::vector<std::vector<double>>& s, double dt, double lo, double hi,
                       std::vector<double>* amp = nullptr, std::vector<double>* ph = nullptr) {
  auto fit = [&](const std::vector<double>& y, double f, double q[6]) {   // the residual's share of y's variance
    const size_t n = y.size();
    double M[6][7] = {}, m = 0, v = 0;
    for (double x : y) m += x;
    m /= (double)n;
    for (size_t i = 0; i < n; ++i) {
      const double t = (double)i * dt, w = 2 * M_PI * f * t;
      const double a[6] = {1, t, sin(w), cos(w), sin(2 * w), cos(2 * w)};
      for (int r = 0; r < 6; ++r) {
        for (int c = 0; c < 6; ++c) M[r][c] += a[r] * a[c];
        M[r][6] += a[r] * y[i];
      }
      v += (y[i] - m) * (y[i] - m);
    }
    for (int c = 0; c < 6; ++c) {   // Gauss-Jordan with partial pivoting
      int pr = c;
      for (int r = c + 1; r < 6; ++r)
        if (fabs(M[r][c]) > fabs(M[pr][c])) pr = r;
      for (int k = 0; k < 7; ++k) std::swap(M[c][k], M[pr][k]);
      for (int r = 0; r < 6; ++r)
        if (r != c) {
          const double g = M[r][c] / M[c][c];
          for (int k = c; k < 7; ++k) M[r][k] -= g * M[c][k];
        }
    }
    double e = 0;
    for (int r = 0; r < 6; ++r) q[r] = M[r][6] / M[r][r];
    for (size_t i = 0; i < n; ++i) {
      const double t = (double)i * dt, w = 2 * M_PI * f * t;
      const double d = y[i] - (q[0] + q[1] * t + q[2] * sin(w) + q[3] * cos(w) + q[4] * sin(2 * w) + q[5] * cos(2 * w));
      e += d * d;
    }
    return v > 0 ? e / v : 0.0;
  };
  double best = 1e300, f0 = lo, q[6];
  for (double f = lo; f <= hi + 1e-9; f += 0.0005) {
    double e = 0;
    for (const std::vector<double>& y : s) e += fit(y, f, q);
    if (e < best) best = e, f0 = f;
  }
  if (amp) amp->clear();
  if (ph) ph->clear();
  for (const std::vector<double>& y : s) {
    fit(y, f0, q);
    if (amp) amp->push_back(hypot(q[2], q[3]));
    if (ph) ph->push_back(atan2(q[3], q[2]) * 180 / M_PI);
  }
  return f0;
}
// the lag of y against x (y[i] ~ x[i - lag]) with the largest |cross-correlation|, 0 .. maxlag
inline int best_lag(const std::vector<double>& x, const std::vector<double>& y, int maxlag) {
  int best = 0;
  double bv = -1;
  for (int l = 0; l <= maxlag; ++l) {
    double s = 0;
    for (int i = l; i < (int)y.size() && i - l < (int)x.size(); ++i) s += y[i] * x[i - l];
    if (fabs(s) > bv) bv = fabs(s), best = l;
  }
  return best;
}

}  // namespace stockfx_an
