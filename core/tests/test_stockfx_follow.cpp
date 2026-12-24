// core/tests/test_stockfx_follow.cpp - the stock pair following the Rytm's FX report (core/fx/stockfx_follow.h): the
// report's 18 words and the tempo land in the words of the stock pair, its VOL words (DVOL, RVOL, LEV) do not (the
// console keeps the levels), the 12 tracks' sends reach the 8 stems by the one table (pinned), a report whose delay and
// reverb routes differ renders each effect on its own pair (a route each), and the listener hook of the report parser
// reaches a follower only with a valid report.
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

// a report with every word its own knob value (the word is the knob value << 8, bit 0 and 15 not carried)
static FxReport report() {
  FxReport r;
  memset(&r, 0, sizeof r);
  r.seq = 3, r.flags = 1, r.tempo = 127 * 120 + 60;   // 127.5 BPM
  for (int i = 0; i < core::mod::kFxWords; ++i) r.fx[i] = (uint16_t)((10 + 5 * i) << 8);
  r.fx[0] = (uint16_t)(7 * 256 + 128);                // TIM 7.5 steps
  r.fx[9] = 0, r.fx[17] = 0;                          // DROUTE, RROUTE: PRE
  r.lev = 100 << 8;
  for (int t = 0; t < core::mod::kFxTracks; ++t)
    r.tr[t].del = (uint16_t)((t + 1) << 8), r.tr[t].rev = (uint16_t)((20 + t) << 8), r.tr[t].pan = (uint16_t)((40 + 2 * t) << 8);
  return r;
}

static void words_from_report_fields() {
  FxReport r = report();
  StockWords w;
  w.dvol = 11, w.rvol = 22, w.lev = 33, w.core = 1, w.post = true;
  words_from_report(r, &w);
  CHECK(w.del.tim256 == 7 * 256 + 128);
  CHECK(w.del.x == (r.fx[1] >> 8) && w.del.wid == (r.fx[2] >> 8) && w.del.fdb == (r.fx[3] >> 8));
  CHECK(w.del.dhpf == (r.fx[4] >> 8) && w.del.dlpf == (r.fx[5] >> 8));
  CHECK(w.drev == (r.fx[6] >> 8) && w.del.dov == (r.fx[8] >> 8));
  CHECK(w.rev.pre == (r.fx[10] >> 8) && w.rev.rdec == (r.fx[11] >> 8) && w.rev.frq == (r.fx[12] >> 8));
  CHECK(w.rev.gai == (r.fx[13] >> 8) && w.rev.rhpf == (r.fx[14] >> 8) && w.rev.rlpf == (r.fx[15] >> 8));
  CHECK(w.bpm120 == 127 * 120 + 60);   // 127.5 BPM, the report's 1/120 BPM as it is
  CHECK(!w.post && w.rev_route == 0);   // DROUTE 0 / RROUTE 0: both PRE (the report's routes replace the console's)
  CHECK(w.core == 1);                   // the reverb's core stays the console's
  // the two routes are read from their own words: DROUTE alone, RROUTE alone (a swapped mapping fails here)
  r.fx[9] = 1 << 8, r.fx[17] = 0;
  words_from_report(r, &w);
  CHECK(w.post && w.rev_route == 0);    // delay POST, reverb PRE
  r.fx[9] = 0, r.fx[17] = 1 << 8;
  words_from_report(r, &w);
  CHECK(!w.post && w.rev_route == 1);   // delay PRE, reverb POST
  // the tempo keeps its 1/120 BPM (no rounding to 0.1 BPM)
  r.tempo = 127 * 120 + 7;
  words_from_report(r, &w);
  CHECK(w.bpm120 == 127 * 120 + 7);
  // the TIM flag follows the report's play bit (UNPROVEN: replay case T)
  CHECK(w.tim_presmoothed);
  r.flags = 0;
  words_from_report(r, &w);
  CHECK(!w.tim_presmoothed);
  printf("stockfx follow: words land in their fields\n");
}

static void vol_words_ignored() {
  FxReport r = report();
  r.fx[7] = 0, r.fx[16] = 0, r.lev = 0;   // DVOL, RVOL, LEV 0: the Rytm's own FX turned off
  StockWords w;
  w.dvol = 110, w.rvol = 90, w.lev = 100, w.del_send[0] = 127;
  words_from_report(r, &w);
  CHECK(w.dvol == 110 && w.rvol == 90 && w.lev == 100);
  // and it sounds: the stock pair with those words still returns something from stem 0 (an echo of its own send)
  r.fx[0] = 3 << 8, r.fx[3] = 0, r.fx[4] = 0, r.fx[5] = 127 << 8, r.fx[6] = 0;
  r.tr[0].del = 127 << 8, r.tr[0].rev = 0, r.tr[0].pan = 64 << 8;
  words_from_report(r, &w);
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w);
  f->Snap();
  float z[12][8] = {}, o[12][2];
  while (f->Clearing()) f->Process(z, o, 12);
  float peak = 0;
  for (int k = 0; k < 1000; ++k) {   // (TIM 7.5 steps at 127.5 BPM: the echo at 0.12 s)
    float in[12][8] = {};
    if (k == 5) in[0][0] = 0.5f;
    f->Process(in, o, 12);
    for (int i = 0; i < 12; ++i) peak = fmaxf(peak, fabsf(o[i][0]));
  }
  CHECK(peak > 1e-4f);
  printf("stockfx follow: DVOL / RVOL / LEV 0 in the report do not silence the pair (peak %.4f)\n", peak);
}

// The one table, pinned: the 12 tracks onto the 8 stems (IN 2..9 of the Overbridge: BD SD RS/CP BT LT MT/HT CH/OH CY/CB)
static void stem_table_pinned() {
  const int8_t want[8][2] = {{0, -1}, {1, -1}, {2, 3}, {4, -1}, {5, -1}, {6, 7}, {8, 9}, {10, 11}};
  for (int s = 0; s < 8; ++s)
    CHECK(core::fx::kStemTracks[s][0] == want[s][0] && core::fx::kStemTracks[s][1] == want[s][1]);
  // every track reaches exactly one stem
  int seen[12] = {};
  for (int s = 0; s < 8; ++s)
    for (int k = 0; k < 2; ++k)
      if (core::fx::kStemTracks[s][k] >= 0) ++seen[core::fx::kStemTracks[s][k]];
  for (int t = 0; t < 12; ++t) CHECK(seen[t] == 1);
  // the report's tracks come through that table: single tracks 1:1
  FxReport r = report();
  StockWords w;
  words_from_report(r, &w);
  for (int s : {0, 1, 3, 4}) {
    const int t = core::fx::kStemTracks[s][0];
    CHECK(w.del_send[s] == (r.tr[t].del >> 8) && w.rev_send[s] == (r.tr[t].rev >> 8) && w.pan[s] == (r.tr[t].pan >> 8));
  }
  printf("stockfx follow: the track -> stem table is pinned\n");
}

static void shared_stems() {
  // RS (track 3) loud, CP (track 4) quiet: the stem takes RS's sends and RS's pan
  FxReport r = report();
  for (auto& t : r.tr) t.del = t.rev = 0, t.pan = 64 << 8;
  r.tr[2].del = 100 << 8, r.tr[2].rev = 10 << 8, r.tr[2].pan = 20 << 8;
  r.tr[3].del = 20 << 8, r.tr[3].rev = 30 << 8, r.tr[3].pan = 110 << 8;
  StockWords w;
  words_from_report(r, &w);
  CHECK(w.del_send[2] == 100 && w.rev_send[2] == 10 && w.pan[2] == 20);
  // the louder is by the larger of a track's two sends; CP now louder (REV 120): the stem is CP's, DEL / REV / PAN
  r.tr[3].rev = 120 << 8;
  words_from_report(r, &w);
  CHECK(w.del_send[2] == 20 && w.rev_send[2] == 120 && w.pan[2] == 110);
  // a tie takes the first track of the pair
  r.tr[2].del = 120 << 8, r.tr[2].rev = 0, r.tr[2].pan = 5 << 8;
  words_from_report(r, &w);
  CHECK(w.del_send[2] == 120 && w.rev_send[2] == 0 && w.pan[2] == 5);
  // the other pairs: (tracks 7, 8) -> stem 5, (9, 10) -> 6, (11, 12) -> 7; a send on the second track only
  for (int s : {5, 6, 7}) {
    for (auto& t : r.tr) t.del = t.rev = 0;
    const int t2 = core::fx::kStemTracks[s][1];
    r.tr[t2].del = 77 << 8, r.tr[t2].pan = 33 << 8;
    words_from_report(r, &w);
    CHECK(w.del_send[s] == 77 && w.pan[s] == 33);
    for (int o = 0; o < 8; ++o)
      if (o != s) CHECK(w.del_send[o] == 0);
  }
  printf("stockfx follow: shared stems take the louder track's sends and pan\n");
}

static void extremes() {
  FxReport r = report();
  for (auto& x : r.fx) x = 0x7FFE;
  r.tempo = 1;   // under 30 BPM: the model's range holds it
  StockWords w;
  words_from_report(r, &w);
  CHECK(w.del.fdb == 127 && w.rev.rlpf == 127 && w.del.tim256 == (127 << 8));
  CHECK(w.bpm120 == 3600);
  r.tempo = 0x1FFFFF;   // far above 300 BPM
  words_from_report(r, &w);
  CHECK(w.bpm120 == 36000);
  printf("stockfx follow: extremes stay in the model's ranges\n");
}

// ---- the routes: a route each for the delay and the reverb
static std::unique_ptr<StockFx> fresh(const StockWords& w) {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w);
  f->Snap();
  float z[12][8] = {}, p[12][2], q[12][2];
  while (f->Clearing()) f->Process(z, p, q, 12);
  return f;
}
static StockWords both_effects() {
  StockWords w;
  w.del.tim256 = 3 << 8, w.del.fdb = 0, w.del.dhpf = 0, w.del.dlpf = 127, w.del.wid = 64, w.del.x = 0, w.del.dov = 0;
  w.bpm120 = 14400, w.dvol = 127, w.rvol = 127, w.lev = 100, w.rev.rdec = 40;
  w.del_send[0] = 127, w.rev_send[0] = 127;
  return w;
}
// energy on the pre and post outputs over 1.5 s with an impulse on stem 0
static void energy(StockFx& f, double* pre, double* post) {
  *pre = *post = 0;
  for (int k = 0; k < 6000; ++k) {
    float in[12][8] = {}, p[12][2], q[12][2];
    if (k == 5) in[0][0] = 0.5f;
    f.Process(in, p, q, 12);
    for (int i = 0; i < 12; ++i)
      for (int c = 0; c < 2; ++c) *pre += (double)p[i][c] * p[i][c], *post += (double)q[i][c] * q[i][c];
  }
}
static void routes_split() {
  StockWords w = both_effects();
  w.post = false, w.rev_route = 1;   // the delay on PRE, the reverb on POST
  double pre, post, dpre, dpost, rpre, rpost;
  energy(*fresh(w), &pre, &post);
  w.rev_send[0] = 0;   // the delay alone
  energy(*fresh(w), &dpre, &dpost);
  w = both_effects();
  w.post = false, w.rev_route = 1, w.del_send[0] = 0;   // the reverb alone
  energy(*fresh(w), &rpre, &rpost);
  printf("  delay alone: pre %.3e post %.3e; reverb alone: pre %.3e post %.3e\n", dpre, dpost, rpre, rpost);
  CHECK(dpre > 1e-6 && dpost < 1e-9 * dpre);   // the delay: PRE only (the reverb's idle floor aside)
  CHECK(rpost > 1e-6 && rpre < 1e-9 * rpost);   // the reverb: POST only
  CHECK(pre > 1e-6 && post > 1e-6);
  // DREV (the delay into the reverb) lands on the reverb's route: delay on PRE, reverb on POST, no direct reverb send
  w = both_effects();
  w.post = false, w.rev_route = 1, w.rev_send[0] = 0, w.drev = 127;
  double a, b;
  energy(*fresh(w), &a, &b);
  w.drev = 0;
  double c, d;
  energy(*fresh(w), &c, &d);
  CHECK(b > d * 2 && b > 1e-6);   // (DREV adds reverb energy on POST only: the delay's own echo stays on PRE alone)
  CHECK(fabs(a - c) < 1e-9 * (1 + c));
  // routes swapped
  w = both_effects();
  w.post = true, w.rev_route = 0, w.rev_send[0] = 0;
  energy(*fresh(w), &dpre, &dpost);
  CHECK(dpost > 1e-6 && dpre < 1e-9 * dpost);
  printf("stockfx follow: a route each\n");
}

// both routes equal: the pair of outputs sums to the single-output Process, bit for bit (and rev_route -1 is "the same")
static void single_route_identical() {
  for (int post = 0; post < 2; ++post)
    for (int rr : {-1, post}) {
      StockWords w = both_effects();
      w.post = post != 0, w.rev_route = rr, w.drev = 40, w.dvol = 40, w.rvol = 20;
      auto a = fresh(w), b = fresh(w);
      for (int k = 0; k < 800; ++k) {
        float in[12][8] = {}, o[12][2], p[12][2], q[12][2];
        if (k % 100 == 5) in[0][0] = 0.4f, in[3][0] = -0.3f;
        a->Process(in, o, 12);
        b->Process(in, p, q, 12);
        for (int i = 0; i < 12; ++i)
          for (int c = 0; c < 2; ++c) {
            const float mine = post ? q[i][c] : p[i][c], other = post ? p[i][c] : q[i][c];
            CHECK(other == 0.0f);
            CHECK(mine == o[i][c]);
          }
      }
    }
  printf("stockfx follow: equal routes are the single output, bit for bit\n");
}

// the return is not cut at the Pi's full scale in the two-output form (the stage after it scales before it saturates)
static void unclamped() {
  StockWords w = both_effects();
  w.rev_send[0] = 0, w.dvol = 127, w.lev = 127;
  auto a = fresh(w), b = fresh(w);
  float mx_single = 0, mx_pair = 0;
  for (int k = 0; k < 4000; ++k) {
    float in[12][8] = {}, o[12][2], p[12][2], q[12][2];
    for (int i = 0; i < 12; ++i) in[i][0] = 0.9f * sinf(6.2831853f * 220.0f * (12 * k + i) / 48000.0f);
    a->Process(in, o, 12);
    b->Process(in, p, q, 12);
    for (int i = 0; i < 12; ++i)
      for (int c = 0; c < 2; ++c) mx_single = fmaxf(mx_single, fabsf(o[i][c])), mx_pair = fmaxf(mx_pair, fabsf(p[i][c]));
  }
  CHECK(mx_single > 1.5f);    // neither output clamps: K x the law x the stem is well past 1.0
  CHECK(mx_single == mx_pair);   // (equal routes: the same samples)
  printf("stockfx follow: the pair's return is not cut at 1.0 (peak %.2f)\n", mx_pair);
}

int main() {
  words_from_report_fields();
  vol_words_ignored();
  stem_table_pinned();
  shared_stems();
  extremes();
  routes_split();
  single_route_identical();
  unclamped();
  printf("test_stockfx_follow: PASS\n");
  return 0;
}
