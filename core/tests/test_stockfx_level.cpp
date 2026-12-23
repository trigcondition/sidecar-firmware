// core/tests/test_stockfx_level.cpp - the stock reverb's return level against the unit's. (1) The chain stem -> the
// reverb's return word: steady noise on one stem at REV 127, RVOL 127, LEV 100 (RDEC, FRQ, GAI 64), by octave from 125 Hz
// to 8 kHz against our capture of the unit's stock reverb (its return word over the BD stem under steady noise, each
// side, through the same octave filters): within 1 dB on the mean of the octaves, within 2.5 dB in each (the model's
// tone leans a little bright: +1.5 dB at 125 Hz to -1.5 dB at 8 kHz against the unit). REV 32 and RVOL 64 move it by the
// square laws, as on the unit. (2) The rvol sweep heard on the unit, from its log: one kick alone on track 1 (stem 0,
// REV 87, DEL 0), the FX report's words (delay PRE, reverb POST, TIM 23, FDB 38, PRE 8, RDEC 40, GAI 32, RHPF 32,
// RLPF 96, DREV 42), dvol 110 and lev 100 on the console, the Rytm's own effects gated. The kick's dry peak on MAIN was
// 0.175: a stem peak of 0.124 at the dry gain measured on the unit's test kit (MAIN 1.405 x the stem). The POST pair
// (the reverb's return, the Pi's samples) past +-1.0 saturates in the Pi's output stage (sendfx_pi.cpp Add). On the
// unit, before the level factor, it was clean at rvol 40 and distorted from about 60, and MAIN held at the Pi's full
// scale from rvol 70; the return without kRevLevel (the POST pair carries only the reverb here, so that is the pair
// over kRevLevel) must do the same, and with it stay clean up to rvol 127. (3) Headroom: the FX report's words of a
// fuller kit (RDEC 100, DREV 28), a drum pattern on six stems near full scale with REV sends up to 111, at rvol 127:
// the return reaches the Pi's full scale (a stock return word of 1 / K, 0.165: the stock's word has more room), within
// 1 dB of where the level in (1) puts it.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_fx.h"
#include "fx/stockfx_follow.h"
#include "mod/rytm_fxrep.h"

using namespace core::fx::sfx;
using core::mod::FxReport;

static std::unique_ptr<StockFx> fresh(const StockWords& w) {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w);
  float z[32][8] = {}, p[32][2], q[32][2];
  while (f->Clearing()) f->Process(z, p, q, 32);
  f->Snap();
  return f;
}

static uint32_t g_seed = 1;
static float noise() {   // uniform in -1 .. 1
  g_seed = g_seed * 1664525u + 1013904223u;
  return (float)((int32_t)g_seed >> 8) * (1.0f / 8388608.0f);
}

// an octave's band-pass: two RBJ band-passes (0 dB at fc, one octave wide) in series
struct Band {
  double b0, b2, a1, a2, s[2][2] = {{0, 0}, {0, 0}};
  explicit Band(double fc) {
    const double w = 2 * M_PI * fc / 48000.0, al = sin(w) * sinh(log(2.0) / 2 * w / sin(w)), a0 = 1 + al;
    b0 = al / a0, b2 = -al / a0, a1 = -2 * cos(w) / a0, a2 = (1 - al) / a0;
  }
  double operator()(double x) {   // (direct form II, twice)
    for (auto& z : s) {
      const double v = x - a1 * z[0] - a2 * z[1];
      x = b0 * v + b2 * z[1], z[1] = z[0], z[0] = v;
    }
    return x;
  }
};

const int kOcts = 7;
static const int kOct[kOcts] = {125, 250, 500, 1000, 2000, 4000, 8000};
static const double kUnit[kOcts][2] = {{-11.27, -11.21}, {-11.29, -11.51}, {-12.14, -11.64}, {-11.82, -11.77},
                                       {-12.57, -12.57}, {-14.45, -14.48}, {-17.19, -17.21}};

// steady noise on stem 0 for 12 s: the reverb's return word (the POST pair over K) over the stem in each octave, dB from
// 4 s on, each side
static void chain(int rev, int rvol, double (*g)[2]) {
  StockWords w;
  w.rev.pre = 0, w.rev.rdec = 64, w.rev.frq = 64, w.rev.gai = 64, w.rev.rhpf = 0, w.rev.rlpf = 127;
  w.dvol = 0, w.rvol = rvol, w.lev = 100, w.post = false, w.rev_route = 1;
  w.rev_send[0] = (uint8_t)rev;
  auto f = fresh(w);
  g_seed = 7;
  std::vector<Band> bs, bo;
  for (int o = 0; o < kOcts; ++o) bs.emplace_back(kOct[o]), bo.emplace_back(kOct[o]), bo.emplace_back(kOct[o]);
  double es[kOcts] = {}, e[kOcts][2] = {};
  for (int k = 0; k < 12 * 48000 / 32; ++k) {
    float x[32][8] = {}, p[32][2], q[32][2];
    for (int i = 0; i < 32; ++i) x[i][0] = 0.17f * noise();
    f->Process(x, p, q, 32);
    for (int i = 0; i < 32; ++i)
      for (int o = 0; o < kOcts; ++o) {
        const double s = bs[o](x[i][0]), yl = bo[2 * o](q[i][0] / kK), yr = bo[2 * o + 1](q[i][1] / kK);
        if (k < 4 * 48000 / 32) continue;
        es[o] += s * s, e[o][0] += yl * yl, e[o][1] += yr * yr;
      }
  }
  for (int o = 0; o < kOcts; ++o) g[o][0] = 10 * log10(e[o][0] / es[o]), g[o][1] = 10 * log10(e[o][1] / es[o]);
}

static void unit_level() {
  double g[kOcts][2], g2[kOcts][2], mean = 0, worst = 0;
  chain(127, 127, g);
  for (int o = 0; o < kOcts; ++o)
    for (int c = 0; c < 2; ++c) {
      const double d = g[o][c] - kUnit[o][c];
      mean += d / (2 * kOcts), worst = fmax(worst, fabs(d));
    }
  printf("stockfx level: REV 127 RVOL 127 LEV 100, the reverb's return word / stem by octave 125 Hz .. 8 kHz (L, R), model - unit:");
  for (int o = 0; o < kOcts; ++o) printf(" %+.2f %+.2f", g[o][0] - kUnit[o][0], g[o][1] - kUnit[o][1]);
  printf(" dB; mean %+.2f, worst %.2f\n", mean, worst);
  CHECK(fabs(mean) <= 1.0 && worst <= 2.5);
  chain(32, 127, g2);   // the unit: -23.96 dB (REV 32), -11.90 (RVOL 64)
  CHECK(fabs((g2[3][0] - g[3][0]) - 20 * log10(pow(32 / 127.0, 2))) <= 0.1);
  chain(127, 64, g2);
  CHECK(fabs((g2[3][0] - g[3][0]) - 20 * log10(pow(64 / 127.0, 2))) <= 0.1);
}

// an FX report (knob values; the word is the knob << 8): the FX track's 18 words, tracks 1 .. 12's DEL and REV (PAN
// centre), LEV 100
static FxReport report(const int (&fx)[18], const int (&del)[12], const int (&rev)[12]) {
  FxReport r;
  memset(&r, 0, sizeof r);
  r.seq = 1, r.flags = 1, r.tempo = 120 * 120;
  for (int i = 0; i < core::mod::kFxWords; ++i) r.fx[i] = (uint16_t)(fx[i] << 8);
  r.lev = 100 << 8;
  for (int t = 0; t < core::mod::kFxTracks; ++t)
    r.tr[t].del = (uint16_t)(del[t] << 8), r.tr[t].rev = (uint16_t)(rev[t] << 8), r.tr[t].pan = 64 << 8;
  return r;
}
//                         TIM X WID FDB DHPF DLPF DREV - DOV DROUTE PRE RDEC FRQ GAI RHPF RLPF RVOL RROUTE
static const int kSweepFx[18] = {23, 1, 127, 38, 39, 72, 42, 0, 0, 0, 8, 40, 64, 32, 32, 96, 110, 1};
static const int kSweepDel[12] = {0, 0, 83, 0, 70, 6, 0, 0, 54, 0, 82, 72};   // tracks 1 .. 12 (only track 1 sounded)
static const int kSweepRev[12] = {87, 0, 111, 56, 40, 92, 0, 0, 67, 0, 61, 0};
static const int kKitFx[18] = {23, 0, 64, 38, 32, 96, 28, 0, 0, 0, 8, 100, 64, 32, 32, 96, 127, 1};
static const int kKitDel[12] = {0, 40, 0, 60, 0, 0, 0, 0, 30, 30, 0, 0};
static const int kKitRev[12] = {111, 111, 0, 90, 70, 80, 0, 0, 100, 100, 0, 0};

// the POST pair's peak and its samples past +-1.0 over 8 s from the second second on, for 9 s of stems from make(n, x)
template <class Make>
static void post_peak(const StockWords& w, Make&& make, float* peak, int* over) {
  auto f = fresh(w);
  g_seed = 3;
  *peak = 0, *over = 0;
  for (int k = 0; k < 9 * 48000 / 32; ++k) {
    float x[32][8] = {}, p[32][2], q[32][2];
    for (int i = 0; i < 32; ++i) make(32 * k + i, x[i]);
    f->Process(x, p, q, 32);
    if (k < 48000 / 32) continue;
    for (int i = 0; i < 32; ++i)
      for (int c = 0; c < 2; ++c) {
        const float a = fabsf(q[i][c]);
        *peak = fmaxf(*peak, a), *over += a > 1.0f;
      }
  }
}

// (2) the kick on the beats (120 BPM): 220 Hz falling to 55 Hz (14 ms), decaying in 50 ms, its stem peak 0.124
static void unit_sweep() {
  StockWords w;
  w.dvol = 110, w.lev = 100;   // the console's levels (follow keeps them)
  words_from_report(report(kSweepFx, kSweepDel, kSweepRev), &w);
  CHECK(!w.post && w.rev_route == 1 && w.rev.rdec == 40 && w.rev.pre == 8 && w.drev == 42 && w.rev_send[0] == 87 &&
        w.del_send[0] == 0);
  float before[128] = {}, after[128] = {};
  int past = 0;
  for (int rv : {40, 50, 60, 90, 127}) {
    w.rvol = rv;
    float env = 0, ph = 0, hz = 0;
    int over;
    post_peak(w, [&](int n, float* x) {
      if (n % 24000 == 0) env = 1.0f, ph = 0, hz = 220.0f;
      x[0] = 0.124f * env * sinf(ph);
      ph += 6.2831853f * hz / 48000.0f, hz = 55.0f + (hz - 55.0f) * 0.9985f, env *= 1.0f - 1.0f / 2400.0f;
    }, &after[rv], &over);
    before[rv] = after[rv] / kRevLevel, past += over;
    printf("stockfx level: the unit's sweep, rvol %3d: POST peak %.4f (%+.1f dBFS); without kRevLevel %.3f (%+.1f dBFS)\n",
           rv, after[rv], 20 * log10(after[rv]), before[rv], 20 * log10(before[rv]));
  }
  CHECK(before[40] < 1.0f && before[60] > 1.0f);   // the unit: clean at 40, distorted from about 60
  CHECK(past == 0 && after[127] < 0.1f);           // fixed: under -20 dBFS at the top of rvol
}

// (3) one hit's sample n frames after its trig: a decaying tone (BD, the toms) or noise (SD, CP, the hats)
struct Voice {
  int stem;
  float amp, hz, tau;   // peak, tone (0: noise), decay time constant in frames
  int every, at;        // a trig every `every` 16ths, at `at` within that
};
static const Voice kBeat[] = {
    {0, 0.95f, 55.0f, 2400.0f, 4, 0},    // BD on the beats
    {1, 0.90f, 0.0f, 1800.0f, 8, 4},     // SD on 2 and 4
    {2, 0.70f, 0.0f, 900.0f, 16, 10},    // CP
    {3, 0.80f, 70.0f, 3000.0f, 16, 14},  // BT
    {4, 0.80f, 100.0f, 2400.0f, 16, 7},  // LT
    {6, 0.50f, 0.0f, 500.0f, 2, 0},      // CH, the 8ths
};

static void headroom() {
  StockWords w;
  w.dvol = 110, w.rvol = 127, w.lev = 100;
  words_from_report(report(kKitFx, kKitDel, kKitRev), &w);
  CHECK(!w.post && w.rev_route == 1 && w.rev.rdec == 100 && w.rev.gai == 32 && w.drev == 28);
  CHECK(w.rev_send[0] == 111 && w.rev_send[1] == 111 && w.rev_send[2] == 90 && w.rev_send[6] == 100);
  float env[8] = {}, ph[8] = {}, top;
  int over;
  const int six = 6000;   // frames a 16th at 120 BPM
  post_peak(w, [&](int n, float* x) {
    for (const Voice& v : kBeat) {
      const int s = n / six;
      if (n % six == 0 && s % v.every == v.at) env[v.stem] = 1.0f, ph[v.stem] = 0;
      x[v.stem] += v.amp * env[v.stem] * (v.hz > 0 ? sinf(ph[v.stem]) : noise());
      ph[v.stem] += 6.2831853f * v.hz / 48000.0f;
      env[v.stem] *= 1.0f - 1.0f / v.tau;
    }
  }, &top, &over);
  printf("stockfx level: six stems near full scale, rvol 127: POST peak %.4f (%+.2f dBFS), %d samples past full scale\n",
         top, 20 * log10(top), over);
  CHECK(top > 1.008f / 1.122f && top < 1.008f * 1.122f);   // 1.008, within the 1 dB the level in (1) may move
}

int main() {
  unit_level();
  unit_sweep();
  headroom();
  printf("test_stockfx_level: PASS\n");
  return 0;
}
