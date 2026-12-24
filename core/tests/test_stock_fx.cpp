// core/tests/test_stock_fx.cpp - the stock-following pair as one unit (core/fx/stock_fx.h): the 8 stems' sends (the
// square law, the pan's balance) into the delay and the reverb, DREV (the delay's output into the reverb, the square
// law), the returns (DVOL / RVOL with the FX track's LEV, the reverb's factor 2) times K, both pairs in phase (the Pi's output
// stage negates PRE once), the clamp at the Pi's full scale; the comp (the echo and the reverb's onset earlier by it); the core
// switch; kill; silence stays under half an int32 bus step (the reverb's denormal guard); a TIM step's track against
// the hardware's.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <vector>

#include "check.h"
#include "fx/out.h"
#include "fx/stock_fx.h"

using namespace core::fx::sfx;
using std::vector;

static std::unique_ptr<StockFx> fresh(const StockWords& w, int comp = 0) {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w, comp);
  f->Snap();
  float z[12][8] = {}, o[12][2];
  while (f->Clearing()) f->Process(z, o, 12);
  return f;
}
// n frames; stem s gets an impulse of a at frame 100
static vector<float> run(StockFx& f, int n, int s = 0, float a = 0.5f) {
  vector<float> o(2 * (size_t)n);
  float in[12][8], y[12][2];
  for (int k = 0; k < n; k += 12) {
    const int m = n - k < 12 ? n - k : 12;
    for (int i = 0; i < m; ++i) {
      for (int c = 0; c < 8; ++c) in[i][c] = 0.0f;
      if (k + i == 100) in[i][s] = a;
    }
    f.Process(in, y, m);
    for (int i = 0; i < m; ++i) o[2 * (k + i)] = y[i][0], o[2 * (k + i) + 1] = y[i][1];
  }
  return o;
}
static StockWords delay_only() {
  StockWords w;
  w.del.tim256 = 3 << 8, w.del.fdb = 0, w.del.dhpf = 0, w.del.dlpf = 127, w.del.wid = 64, w.del.x = 0, w.del.dov = 0;
  w.bpm120 = 14400, w.dvol = 127, w.lev = 100;
  w.del_send[0] = 127;
  return w;
}

static void echo_law() {
  // one echo of stem 0 (DEL 127, PAN 64): (stem x send law) through the stage x (the high-pass's first frame) x return
  // law x K
  StockWords w = delay_only();
  auto f = fresh(w);
  const int D = f->Delay().ReadFrames();
  vector<float> o = run(*f, D + 300);
  const float c = 1.0f - coef(0);
  const double want = dov_curve(0, 0.5f * send_gain(127)) * (1 + c) / 2 * delay_return(127, 100) * kK;
  printf("test_stock_fx: echo at %d frames: %.6f %.6f (the laws %.6f, PRE and POST in phase)\n", D, o[2 * (100 + D)],
         o[2 * (100 + D) + 1], want);
  CHECK(fabs(o[2 * (100 + D)] - want) < 1e-6 && fabs(o[2 * (100 + D) + 1] - want) < 1e-6);
  // before it: below half an int32 bus step (the reverb's denormal guard leaves some 1e-16 there, never a whole step)
  for (int i = 0; i < 100 + D; ++i) CHECK(fabsf(o[2 * i]) < 0x1p-32f && fabsf(o[2 * i + 1]) < 0x1p-32f);
  // POST: the same sign
  w.post = true;
  auto g = fresh(w);
  o = run(*g, D + 300);
  CHECK(fabs(o[2 * (100 + D)] - want) < 1e-6);
  CHECK(g->Post());
  // the pan: PAN 0 sends the left side only, at twice the centre's gain (linear balance); WID 64 keeps it left
  w.post = false, w.pan[0] = 0;
  auto h = fresh(w);
  o = run(*h, D + 300, 0, 0.2f);   // (0.2: under the clamp)
  const double want2 = dov_curve(0, 2 * 0.2f * send_gain(127)) * (1 + c) / 2 * delay_return(127, 100) * kK;
  CHECK(fabs(o[2 * (100 + D)] - want2) < 2e-6 && fabsf(o[2 * (100 + D) + 1]) < 0x1p-32f);
  // the comp: the echo comp frames earlier
  w.pan[0] = 64;
  auto k = fresh(w, 289);
  o = run(*k, D + 300);
  CHECK(fabs(o[2 * (100 + D - 289)] - want) < 1e-6);
  printf("test_stock_fx: sends, pan, returns, K, PRE / POST, comp ok\n");
}

static int onset(const vector<float>& o) {
  double mx = 0;
  for (float v : o) mx = fmax(mx, fabs(v));
  for (size_t i = 0; i < o.size(); ++i)
    if (fabs(o[i]) > 1e-3 * mx) return (int)(i / 2);
  return -1;
}

static void reverb_and_drev() {
  // REV 127 alone: the reverb's onset at its latency, its level by RVOL x 2
  StockWords w;
  w.rev_send[0] = 127, w.rvol = 127, w.lev = 127, w.rev.gai = 127;
  auto f = fresh(w);
  vector<float> o = run(*f, 4800);
  const int on = onset(o) - 100;
  printf("test_stock_fx: reverb onset %d frames (latency %d)\n", on, f->Reverb().Latency());
  CHECK(abs(on - f->Reverb().Latency()) <= 1);
  // DREV: the delay's echo into the reverb; DREV 0 gives none, DREV 127 the reverb one delay time later
  StockWords d = delay_only();
  d.dvol = 0, d.rvol = 127, d.drev = 127, d.rev.gai = 127;
  auto g = fresh(d);
  const int D = g->Delay().ReadFrames();
  o = run(*g, D + 4800);
  const int on2 = onset(o) - 100;
  printf("test_stock_fx: DREV 127: the reverb from frame %d (delay %d + latency %d)\n", on2, D, g->Reverb().Latency());
  CHECK(abs(on2 - (D + g->Reverb().Latency())) <= 1);
  d.drev = 0;
  auto h = fresh(d);
  o = run(*h, D + 4800);
  for (float v : o) CHECK(fabs(v) < 0x1p-32);
  // the square law: DREV 90 against 127 (energies)
  auto energy = [&](int v) {
    StockWords e = delay_only();
    e.dvol = 0, e.rvol = 127, e.drev = v, e.rev.gai = 127;
    auto q = fresh(e);
    vector<float> y = run(*q, D + 9600, 0, 0.02f);   // (under the clamp)
    double s = 0;
    for (float x : y) s += (double)x * x;
    return s;
  };
  const double r = 10 * log10(energy(90) / energy(127)), law = 20 * log10(drev_gain(90) / drev_gain(127));
  printf("test_stock_fx: DREV 90 against 127: %.2f dB (the law %.2f dB)\n", r, law);
  CHECK(fabs(r - law) < 0.01);
  printf("test_stock_fx: reverb send, DREV ok\n");
}

// a TIM step through the pair (the words as a CC brings them): the read's track, a whole frame count a 32-frame
// period, against the hardware's (TIM 23 -> 27 at 120 BPM, a noise burst through the delay, the read identified period
// by period; every 16th period from the last one at rest, 18000, to 20984): the word arrives as an exponential of 22 ms,
// then the smoother (171 ms). Within 1 frame rms at the best start; a word that steps at once is some 9 frames off
static void tim_track() {
  static const int kHw[96] = {
      18000, 18044, 18139, 18260, 18394, 18532, 18669, 18803, 18931, 19053, 19169, 19279, 19382, 19479, 19571, 19657,
      19738, 19814, 19885, 19952, 20015, 20075, 20130, 20183, 20232, 20278, 20321, 20362, 20400, 20436, 20470, 20501,
      20531, 20559, 20585, 20610, 20633, 20655, 20675, 20695, 20713, 20730, 20745, 20760, 20774, 20788, 20800, 20812,
      20823, 20833, 20842, 20851, 20860, 20868, 20875, 20882, 20889, 20895, 20901, 20907, 20912, 20917, 20921, 20925,
      20929, 20933, 20937, 20940, 20943, 20946, 20949, 20952, 20954, 20956, 20958, 20960, 20962, 20964, 20966, 20968,
      20969, 20970, 20971, 20972, 20973, 20974, 20975, 20976, 20977, 20978, 20979, 20980, 20981, 20982, 20983, 20984};
  StockWords w = delay_only();
  w.del.tim256 = 23 << 8;
  auto f = fresh(w);
  CHECK(f->Delay().ReadFrames() == 18000);
  const int np = 2400, at = 100;
  std::vector<float> track(np);
  float in[32][8] = {}, y[32][2];
  for (int j = 0; j < np; ++j) {
    if (j == at) w.del.tim256 = 27 << 8, f->Set(w, 0);
    f->Process(in, y, 32);
    track[j] = f->Delay().ReadPos();   // (the period's last frame: its whole-frame read)
  }
  double best = 1e9;
  int bs = 0;
  for (int s = at - 48; s <= at + 48; ++s) {
    double e = 0;
    for (int k = 0; k < 96; ++k) e += (track[s + 16 * k] - kHw[k]) * (track[s + 16 * k] - kHw[k]);
    if (sqrt(e / 96) < best) best = sqrt(e / 96), bs = s;
  }
  printf("test_stock_fx: TIM 23 -> 27 at 120 BPM: the read's track within %.2f frames rms of the hardware's (start %d "
         "periods after the word), rests at %d\n", best, bs - at, f->Delay().ReadFrames());
  CHECK(best <= 1.0 && f->Delay().ReadFrames() == 20984);
  printf("test_stock_fx: TIM word and track ok\n");
}

static void clamp_core_kill() {
  // a full-scale stem at full sends: the return is not clamped (the stage after it scales and saturates), and finite
  StockWords w = delay_only();
  w.rev_send[0] = 127, w.rvol = 127, w.lev = 127, w.del.fdb = 127;
  auto f = fresh(w);
  vector<float> o = run(*f, 48000, 0, 1.0f);
  float mx = 0;
  for (float v : o) {
    CHECK(isfinite(v));
    mx = fmaxf(mx, fabsf(v));
  }
  CHECK(mx > 1.0f);
  // the plate: switched by the words
  w.core = 1;
  f->Set(w, 0);
  CHECK(f->Reverb().Core() == 1 && f->Clearing());
  // kill: silent, then silent with silence in
  f->Kill();
  o = run(*f, 48000, 0, 0.0f);
  for (float v : o) CHECK(fabsf(v) < 0x1p-32f);
  CHECK(!f->Clearing());
  printf("test_stock_fx: clamp, core switch, kill ok\n");
}

// What the wire carries for one return sample: the Pi's output stage (core::out::negate_pre_pair, the code the Pi calls)
// leaves the return on its channel and negates the PRE pair (USB 2/3) there, because the Rytm mixes that pair in with a
// negative coefficient (about -0.163; the POST pair 0/1 with a positive one). The sign a return reaches the Rytm's MAIN
// with is then the product of the wire's sign and that coefficient. A positive stock word must reach MAIN positive on
// both routes, as the unit's does (+2.36 PRE, +1.75 POST for the same echo of a positive stem).
static double main_sign_gain(bool post, double sample) {
  const core::out::Device& d = core::out::kRytmMk2;
  int32_t f[1][12] = {};
  f[0][post ? d.post[0] : d.pre[0]] = (int32_t)(sample * 0x1p30);
  core::out::negate_pre_pair(&f[0][0], 1, 12, d);
  const double wire = f[0][post ? d.post[0] : d.pre[0]];
  return post ? wire : -wire;                    // the Rytm's own coefficient: negative on 2/3, positive on 0/1
}

static void negate_pre_pair_cases() {
  const core::out::Device& d = core::out::kRytmMk2;
  int32_t f[2][12];
  for (int i = 0; i < 2; i++)
    for (int c = 0; c < 12; c++) f[i][c] = 1000 * (c + 1) + i;
  f[1][d.pre[0]] = INT32_MIN;
  core::out::negate_pre_pair(&f[0][0], 2, 12, d);
  for (int i = 0; i < 2; i++)
    for (int c = 0; c < 12; c++) {
      const bool pre = c == d.pre[0] || c == d.pre[1];
      int32_t want = 1000 * (c + 1) + i;
      if (pre) want = -want;
      if (i == 1 && c == d.pre[0]) want = INT32_MAX;     // the one value that has no negation
      CHECK(f[i][c] == want);
    }
  core::out::Device other = d;                           // another box: not measured, left as it is
  other.name = "other";
  int32_t g[1][12] = {};
  g[0][other.pre[0]] = 5;
  core::out::negate_pre_pair(&g[0][0], 1, 12, other);
  CHECK(g[0][other.pre[0]] == 5);
  printf("test_stock_fx: negate_pre_pair ok\n");
}

static void pre_sign_once() {
  StockWords w = delay_only();
  auto f = fresh(w);
  const int D = f->Delay().ReadFrames();
  vector<float> o = run(*f, D + 300);
  w.post = true;
  auto g = fresh(w);
  vector<float> q = run(*g, D + 300);
  const int i = 2 * (100 + D);
  printf("test_stock_fx: PRE sample %+.6f, POST sample %+.6f (a positive stem's echo)\n", o[i], q[i]);
  CHECK(q[i] > 0);                                            // the unit's echo word is positive
  CHECK(o[i] == q[i] && o[i + 1] == q[i + 1]);                // one law, one sign: the route only picks the pair
  CHECK(main_sign_gain(false, o[i]) > 0 && main_sign_gain(true, q[i]) > 0);   // the PRE pair is negated once, not twice
  printf("test_stock_fx: PRE negated once ok\n");
}

int main() {
  negate_pre_pair_cases();
  pre_sign_once();
  echo_law();
  reverb_and_drev();
  tim_track();
  clamp_core_kill();
  printf("test_stock_fx: OK\n");
  return 0;
}
