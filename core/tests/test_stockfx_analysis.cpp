// core/tests/test_stockfx_analysis.cpp - the analysis helpers the stock-following delay and reverb tests measure with
// (tests/stockfx_analysis.h): octave bands, the Schroeder decay curve, the T60 fit, slice energies and correlations, the
// echo density, the onset, single-frequency magnitudes, envelopes, a level series and its strongest rate. Each one on synthetic signals with a known answer: a noise
// decay with a known T60 reads back within 1 %, a band filter passes its band and stops the others, a one-pole's
// magnitude is read at its corner, and so on.
#include <math.h>
#include <stdio.h>

#include <vector>

#include "check.h"
#include "stockfx_analysis.h"

using namespace stockfx_an;

static std::vector<double> noise_decay(int n, double t60, uint32_t seed) {
  std::vector<double> x(n);
  uint32_t r = seed;
  const double k = -6.907755278982137 / (t60 * kFs);   // ln(10^-3) a T60
  for (int i = 0; i < n; ++i) {
    r ^= r << 13, r ^= r >> 17, r ^= r << 5;
    x[i] = ((double)(r >> 8) / 8388608.0 - 1.0) * exp(k * i);
  }
  return x;
}

static void t60_reads_back() {
  for (double t : {0.5, 1.0, 2.3, 8.0}) {
    std::vector<double> x = noise_decay((int)(t * 1.6 * kFs), t, 12345u);
    double m = fit_t60(x);
    printf("T60 %.2f s reads %.4f s\n", t, m);
    CHECK(m > 0 && fabs(m / t - 1.0) < 0.01);
    // and in every octave band from 125 Hz to 8 kHz (white noise: the same decay everywhere)
    std::vector<double> b = band_t60(x);
    for (int k = 1; k < kOctaves - 1; ++k) {
      CHECK(b[k] > 0);
      CHECK(fabs(b[k] / t - 1.0) < 0.03);
    }
  }
  // a decay too short for the window's floor: no reading
  std::vector<double> z(4800, 0.0);
  z[0] = 1.0;
  CHECK(fit_t60(z) < 0);
  printf("test_stockfx_analysis: T60 ok\n");
}

static void bands_pass_and_stop() {
  // a 1 kHz sine: in the 1 kHz band at the pair's own loss at the centre (each 4th-order edge half an octave away,
  // run twice: 4 x 10 log10(1 + 1/16) = -1.05 dB), 40 dB less two octaves away
  std::vector<double> x(48000);
  for (int i = 0; i < 48000; ++i) x[i] = sin(2 * M_PI * 1000.0 * i / kFs);
  double e[kOctaves];
  for (int k = 0; k < kOctaves; ++k) {
    std::vector<double> y = band(x, k);
    e[k] = 0;
    for (int i = 4800; i < 43200; ++i) e[k] += y[i] * y[i];
  }
  double ein = 0;
  for (int i = 4800; i < 43200; ++i) ein += x[i] * x[i];
  printf("1 kHz through the 1 kHz band: %.2f dB; 250 Hz band %.1f dB, 4 kHz band %.1f dB\n", 10 * log10(e[4] / ein),
         10 * log10(e[2] / ein), 10 * log10(e[6] / ein));
  CHECK(fabs(10 * log10(e[4] / ein) + 4 * 10 * log10(1 + 1.0 / 16)) < 0.05);
  CHECK(10 * log10(e[2] / ein) < -40 && 10 * log10(e[6] / ein) < -40);
  printf("test_stockfx_analysis: bands ok\n");
}

static void edc_slices_corr() {
  // the Schroeder curve starts at 0 dB and falls
  std::vector<double> x = noise_decay(48000, 0.5, 7u);
  std::vector<double> d = edc_db(x);
  CHECK(fabs(d[0]) < 1e-9 && d[12000] < -25 && d[12000] > -35);
  // slice energy: a constant 0.5 over 480 frames = 480 x 0.25
  std::vector<double> c(4800, 0.5);
  std::vector<double> s = slice_db(c, 480, 10);
  CHECK(fabs(s[3] - 10 * log10(120.0)) < 1e-9);
  // correlation: identical channels 1, inverted -1, independent noise near 0
  std::vector<double> a = noise_decay(9600, 100.0, 1u), b = noise_decay(9600, 100.0, 99u), na(9600);
  for (int i = 0; i < 9600; ++i) na[i] = -a[i];
  CHECK(fabs(corr(a, a, 0, 9600) - 1) < 1e-12 && fabs(corr(a, na, 0, 9600) + 1) < 1e-12 && fabs(corr(a, b, 0, 9600)) < 0.05);
  printf("test_stockfx_analysis: edc, slices, correlation ok\n");
}

static void density_onset_mag() {
  // Gaussian noise (twelve uniforms summed) is as dense as noise (about 1); a sparse train of clicks is far below
  std::vector<double> x(19200, 0.0), sp(19200, 0.0);
  for (uint32_t k = 0; k < 12; ++k) {
    std::vector<double> u = noise_decay(19200, 1000.0, 5u + 77u * k);
    for (int i = 0; i < 19200; ++i) x[i] += u[i];
  }
  for (int i = 0; i < 19200; i += 400) sp[i] = 1.0;
  double dn = mean_density(x, 0, 19200), ds = mean_density(sp, 0, 19200);
  printf("echo density: noise %.3f, clicks %.3f\n", dn, ds);
  CHECK(dn > 0.95 && dn < 1.05 && ds < 0.2);
  // the onset: the first frame above 1e-3 of the peak
  std::vector<double> o(1000, 0.0);
  o[300] = 1e-4, o[333] = 0.01, o[400] = 1.0;
  CHECK(onset(o) == 333);
  // a one-pole low-pass at fc: -3.01 dB at fc (the analog corner; the digital form is within 0.05 dB at 1 kHz)
  const double fc = 1000.0, a = 1 - exp(-2 * M_PI * fc / kFs);
  std::vector<double> imp(4096, 0.0), y(4096);
  imp[0] = 1;
  double st = 0;
  for (int i = 0; i < 4096; ++i) st += a * (imp[i] - st), y[i] = st;
  double m = 20 * log10(mag_at(y, fc) / mag_at(imp, fc));
  printf("one-pole at its corner: %.3f dB\n", m);
  CHECK(fabs(m + 3.01) < 0.1);
  // the best lag of a delayed copy
  std::vector<double> u = noise_decay(4000, 100.0, 3u), v(4000, 0.0);
  for (int i = 37; i < 4000; ++i) v[i] = 2 * u[i - 37];
  CHECK(best_lag(u, v, 100) == 37);
  printf("test_stockfx_analysis: density, onset, magnitude, lag ok\n");
}

static void envelope_dip() {
  // the envelope of a 1 kHz sine moved slowly in level (20 Hz, 20 %) follows the level away from the ends
  std::vector<double> x(16000), lev(16000);
  for (int i = 0; i < 16000; ++i) lev[i] = 1 + 0.2 * sin(2 * M_PI * 20 * i / kFs), x[i] = lev[i] * sin(2 * M_PI * 1000 * i / kFs);
  const std::vector<double> e = envelope(x);
  double we = 0;
  for (int i = 2000; i < 14000; ++i) we = fmax(we, fabs(e[i] - lev[i]));
  printf("envelope of a slowly moved sine: within %.5f\n", we);
  CHECK(we < 2e-3);
  // a 32-frame period that dips 10 % in its middle reads 10 %; a flat one 0
  std::vector<double> d(64 * 32), f(64 * 32, 1.0);
  for (int i = 0; i < 64 * 32; ++i) d[i] = 1 - 0.1 * sin(M_PI * ((i + 5) % 32) / 32.0) * sin(M_PI * ((i + 5) % 32) / 32.0);
  const double dd = period_dip(d, 1), df = period_dip(f, 1);
  printf("period dip: %.4f (flat %.4f)\n", dd, df);
  CHECK(fabs(dd - 0.1) < 2e-3 && df == 0);
  printf("test_stockfx_analysis: envelope, period dip ok\n");
}

static void level_and_rate() {
  // a 1 kHz sine whose level moves 5 % at 0.65 Hz: its level in 20 ms steps has a standard deviation of 5 / sqrt 2 %
  // and its strongest rate at 0.65 Hz (within the padded FFT's bin); a steady one has none
  const int n = 48000 * 5;
  std::vector<double> x(n), y(n);
  for (int i = 0; i < n; ++i)
    x[i] = (1 + 0.05 * sin(2 * M_PI * 0.65 * i / kFs)) * sin(2 * M_PI * 1000 * i / kFs), y[i] = sin(2 * M_PI * 1000 * i / kFs);
  const std::vector<double> a = level_series(x, 1000, 960), b = level_series(y, 1000, 960);
  const double sd = std_dev(a), fr = strongest_rate(a, 0.02);
  printf("level of a sine moved 5 %% at 0.65 Hz: sd %.3f %%, rate %.3f Hz; steady: sd %.5f %%\n", 100 * sd, fr, 100 * std_dev(b));
  CHECK(fabs(sd - 0.05 / sqrt(2.0)) < 0.002 && fabs(fr - 0.65) < 0.025 && std_dev(b) < 1e-6);
  // the shared rate: a level moved at 0.6497 Hz with a 2nd harmonic twice the fundamental (the strongest rate says the
  // octave), and a second series 64 degrees behind
  std::vector<double> u(450), v(450);
  for (int i = 0; i < 450; ++i) {
    const double t = 0.02 * i, w = 2 * M_PI * 0.6497 * t;
    u[i] = 1 + 0.02 * sin(w + 0.3) + 0.04 * sin(2 * w), v[i] = 1 + 0.3 * sin(w + 0.3 - 64 * M_PI / 180) + 0.001 * t;
  }
  std::vector<double> am, ph;
  const double f0 = mod_rate({u, v}, 0.02, 0.3, 1.5, &am, &ph);
  printf("shared rate %.4f Hz (strongest %.3f), fundamentals %.3f / %.3f, the first leads by %.1f deg\n", f0,
         strongest_rate(u, 0.02), am[0], am[1], ph[0] - ph[1]);
  CHECK(fabs(f0 - 0.6497) <= 0.0005 && fabs(strongest_rate(u, 0.02) - 1.3) < 0.03);
  CHECK(fabs(am[0] - 0.02) < 1e-3 && fabs(am[1] - 0.3) < 1e-3 && fabs(ph[0] - ph[1] - 64) < 1);
  // the delay series: a 1 kHz sine read 0.42 frames either way at 0.6497 Hz (a delay moved sinusoidally), 0.3 frames off
  // its mean, reads back its swing; the level series' mean is the amplitude
  std::vector<double> z(n);
  for (int i = 0; i < n; ++i) {
    const double D = 0.3 + 0.42 * sin(2 * M_PI * 0.6497 * i / kFs);
    z[i] = 0.25 * sin(2 * M_PI * 1000 * (i - D) / kFs);
  }
  double mean = 0;
  level_series(z, 1000, 960, &mean);
  std::vector<double> dam;
  mod_rate({delay_series(z, 1000, 960)}, 0.02, 0.64, 0.66, &dam);
  printf("delay swing of a sine read 0.42 frames either way: %.3f frames; its level %.4f (0.25 in)\n", dam[0], mean);
  CHECK(fabs(dam[0] - 0.42) < 0.01 && fabs(mean - 0.25 / 2) < 1e-3);
  printf("test_stockfx_analysis: level series, delay series, strongest rate, shared rate ok\n");
}

int main() {
  t60_reads_back();
  bands_pass_and_stop();
  edc_slices_corr();
  density_onset_mag();
  envelope_dip();
  level_and_rate();
  printf("test_stockfx_analysis: OK\n");
  return 0;
}
