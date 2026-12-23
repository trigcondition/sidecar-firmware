// core/tests/test_stockfx_wire.cpp - the stock pair as the report's control block drives it (X4.2; core/fx/stock_fx.h,
// core/fx/stockfx_follow.h): the report's words and tempo (1/120 BPM, as it is), a shared stem's louder track, a route
// each for the delay and the reverb (DREV rides the reverb's), the gains' ramp over a report period, the TIM word's flag,
// the tempo's glide through the stock smoother, no clamp at full scale (the return stage after it scales and saturates),
// nothing that wraps or turns non-finite at the worst levels, and Kill. Guards (they hold before and after X4.2) are marked.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_fx.h"
#include "fx/stockfx_follow.h"
#include "mod/rytm_fxrep.h"

using namespace core::fx::sfx;
using core::mod::FxReport;

#define EXPECT(c) \
  do {            \
    if (!(c)) return "line " STR_(__LINE__) ": " #c; \
  } while (0)
#define STR_(x) STR__(x)
#define STR__(x) #x

static FxReport report() {
  FxReport r;
  memset(&r, 0, sizeof r);
  r.seq = 1, r.tempo = 120 * 120;
  for (int i = 0; i < core::mod::kFxWords; ++i) r.fx[i] = (uint16_t)(64 << 8);
  r.fx[9] = 0, r.fx[17] = 0;
  for (auto& t : r.tr) t.pan = 64 << 8;
  return r;
}

// a loud pair: stem 0 into the delay, feedback up, every level at the top
static StockWords loud() {
  StockWords w;
  w.dvol = w.rvol = w.lev = 127;
  w.del.fdb = 120, w.del.dhpf = 0, w.del.dlpf = 127, w.del.tim256 = 2 << 8;
  w.del_send[0] = w.rev_send[0] = 127;
  return w;
}
static double run_peak(StockFx& f, double amp, int blocks) {
  float in[12][8], o[12][2];
  double pk = 0;
  for (int b = 0; b < blocks; ++b) {
    for (int i = 0; i < 12; ++i) {
      for (int s = 0; s < 8; ++s) in[i][s] = 0;
      in[i][0] = (float)(amp * sin(0.05 * (b * 12 + i)));
    }
    f.Process(in, o, 12);
    for (int i = 0; i < 12; ++i) pk = fmax(pk, fmax(fabs(o[i][0]), fabs(o[i][1])));
  }
  return pk;
}

// guard: a shared stem (RS / CP) takes the louder track's sends and pan; a tie takes the first
static const char* stem_pairs_louder() {
  FxReport r = report();
  r.tr[2].del = 100 << 8, r.tr[2].pan = 10 << 8;   // RS
  r.tr[3].del = 20 << 8, r.tr[3].pan = 120 << 8;   // CP
  StockWords w;
  words_from_report(r, &w);
  EXPECT(w.del_send[2] == 100 && w.pan[2] == 10);
  r.tr[3].del = 100 << 8;
  words_from_report(r, &w);
  EXPECT(w.pan[2] == 10);
  return nullptr;
}

// the report's words land in their fields: TIM keeps its low bits, the others are w >> 8, the 12 tracks reach the 8 stems;
// DVOL, RVOL and LEV stay the console's (an X4.4 item)
static const char* words_from_report_fields() {
  FxReport r = report();
  r.fx[0] = (uint16_t)(5 * 256 + 130), r.fx[1] = 1 << 8, r.fx[3] = 77 << 8, r.fx[6] = 33 << 8, r.fx[10] = 21 << 8;
  r.fx[11] = 90 << 8, r.fx[16] = 12 << 8, r.lev = 3 << 8;
  r.tr[0].del = 50 << 8, r.tr[0].rev = 60 << 8, r.tr[0].pan = 7 << 8;
  r.tr[11].rev = 99 << 8, r.tr[11].pan = 100 << 8;   // CB: the second track of stem 7
  StockWords w;
  w.dvol = 11, w.rvol = 22, w.lev = 33;
  words_from_report(r, &w);
  EXPECT(w.del.tim256 == 5 * 256 + 130 && w.del.x == 1 && w.del.fdb == 77 && w.drev == 33);
  EXPECT(w.rev.pre == 21 && w.rev.rdec == 90);
  EXPECT(w.del_send[0] == 50 && w.rev_send[0] == 60 && w.pan[0] == 7);
  EXPECT(w.rev_send[7] == 99 && w.pan[7] == 100);
  EXPECT(w.dvol == 11 && w.rvol == 22 && w.lev == 33);
  return nullptr;
}

// DROUTE 0 / RROUTE 1 puts the delay on PRE and the reverb on POST only (the words), and the pair's outputs follow
static const char* routes_split() {
  FxReport r = report();
  r.fx[17] = 1 << 8;
  StockWords w;
  words_from_report(r, &w);
  EXPECT(!w.post && w.rev_route == 1);
  return nullptr;
}

// the energy of the pair's two outputs over 1.5 s, an impulse on stem 0
static void pair_energy(const StockWords& w, double* pre, double* post) {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w);
  f->Snap();
  float z[12][8] = {}, p[12][2], q[12][2];
  while (f->Clearing()) f->Process(z, p, q, 12);
  *pre = *post = 0;
  for (int k = 0; k < 6000; ++k) {
    float in[12][8] = {};
    if (k == 5) in[0][0] = 0.5f;
    f->Process(in, p, q, 12);
    for (int i = 0; i < 12; ++i)
      for (int c = 0; c < 2; ++c) *pre += (double)p[i][c] * p[i][c], *post += (double)q[i][c] * q[i][c];
  }
}
static StockWords both() {
  StockWords w;
  w.del.tim256 = 3 << 8, w.del.fdb = 0, w.del.dhpf = 0, w.del.dlpf = 127, w.dvol = w.rvol = 127, w.lev = 100;
  w.rev.rdec = 40, w.del_send[0] = w.rev_send[0] = 127;
  return w;
}

// DREV with RROUTE 1, DROUTE 0 and no direct reverb send: the DREV part is on POST only, the delay's echo stays on PRE
static const char* drev_follows_reverb() {
  StockWords w = both();
  w.post = false, w.rev_route = 1, w.rev_send[0] = 0, w.drev = 127;
  double a, b, c, d;
  pair_energy(w, &a, &b);
  w.drev = 0;
  pair_energy(w, &c, &d);
  EXPECT(b > 1e-6 && b > 2 * d);              // DREV adds reverb energy on POST
  EXPECT(fabs(a - c) < 1e-9 * (1 + c));       // and none on PRE
  return nullptr;
}

// guard: two routes equal: the pair sums to the single Process bit for bit (`test_stockfx_regress` pins that one's levels
// against its reference; it runs the same words through the pair too)
static const char* single_route_identical() {
  for (int post = 0; post < 2; ++post) {
    StockWords w = both();
    w.post = post != 0, w.rev_route = post, w.drev = 40, w.dvol = 40, w.rvol = 20;
    std::unique_ptr<StockFx> a(new StockFx()), b(new StockFx());
    for (StockFx* f : {a.get(), b.get()}) f->Init(), f->Set(w), f->Snap();
    for (int k = 0; k < 400; ++k) {
      float in[12][8] = {}, o[12][2], p[12][2], q[12][2];
      if (k % 100 == 5) in[0][0] = 0.4f, in[3][0] = -0.3f;
      a->Process(in, o, 12);
      b->Process(in, p, q, 12);
      for (int i = 0; i < 12; ++i)
        for (int c = 0; c < 2; ++c) EXPECT((post ? q : p)[i][c] == o[i][c] && (post ? p : q)[i][c] == 0.0f);
    }
  }
  return nullptr;
}

// the report's tempo is 1/120 BPM and the words carry it as it is: 15001 (not a 0.1 BPM step) gives the law's own time
static const char* tempo_120() {
  FxReport r = report();
  StockWords w;
  r.tempo = 15001;
  words_from_report(r, &w);
  EXPECT(w.bpm120 == 15001);
  const int tim = 127 << 8;
  EXPECT(time_t16_120(tim, 15001) == (int32_t)(((int64_t)(tim + 256) * 16 * 90000 / 256 * 120) / 15001));   // F2's law, exactly
  EXPECT(time_t16_120(tim, 15001) != time_t16_120(tim, 15000));
  for (int b10 : {300, 600, 900, 1200, 1269, 1270, 1283, 1500, 3000}) EXPECT(time_t16_120(tim, b10 * 12) == time_t16(tim, b10));   // round tempos: F2's law
  // the report's range: 30..300 BPM
  r.tempo = 1, words_from_report(r, &w);
  EXPECT(w.bpm120 == 3600);
  r.tempo = 0x1FFFFF, words_from_report(r, &w);
  EXPECT(w.bpm120 == 36000);
  // and the delay reads it: 15001 rests a few frames from 15000
  int fr[2];
  for (int i = 0; i < 2; ++i) {
    std::unique_ptr<StockFx> f(new StockFx());
    f->Init();
    StockWords x;
    x.del.tim256 = tim, x.bpm120 = 15000 + i;
    f->Set(x);
    f->Snap();
    fr[i] = f->Delay().ReadFrames();
  }
  EXPECT(fr[0] - fr[1] >= 4 && fr[0] - fr[1] <= 8);
  return nullptr;
}

// a return louder than full scale comes out as it is, from either Process. Control: the pair is alive at a low level
static const char* no_clamp() {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(loud());
  f->Snap();
  EXPECT(run_peak(*f, 0.01, 2000) > 1e-4);
  EXPECT(run_peak(*f, 4.0, 4000) > 1.0);
  return nullptr;
}

// the worst levels: all 8 stems loud (full scale and past the input's own clamp), every send 127, DREV, feedback, the
// returns at 127 with LEV 100 (the reverb fix's levels), on both routes, 20 s: every sample finite and bounded far inside
// what the stages after the pair take (the Pi's int64 add saturates; Rytm retgain and the negation are in the Pi test)
static const char* no_overflow() {
  for (int route = 0; route < 3; ++route) {   // one route PRE, one POST, split
    StockWords w;
    w.del.fdb = 127, w.del.dhpf = 0, w.del.dlpf = 127, w.del.tim256 = 1 << 8, w.del.dov = 127, w.drev = 127;
    w.dvol = w.rvol = 127, w.lev = 100, w.rev.rdec = 127;
    w.post = route == 1, w.rev_route = route == 2 ? 1 : -1;
    for (int s = 0; s < 8; ++s) w.del_send[s] = w.rev_send[s] = 127, w.pan[s] = (uint8_t)(s * 18);
    for (int core = 0; core < 2; ++core) {
      w.core = core;
      std::unique_ptr<StockFx> f(new StockFx());
      f->Init();
      f->Set(w);
      f->Snap();
      uint32_t r = 2463534242u;
      double pk = 0;
      for (int k = 0; k < 80000; ++k) {   // 12 frames each: 20 s
        float in[12][8], p[12][2], q[12][2], o[12][2];
        for (int i = 0; i < 12; ++i)
          for (int s = 0; s < 8; ++s) {
            r ^= r << 13, r ^= r >> 17, r ^= r << 5;
            in[i][s] = (k / 2000) & 1 ? ((r & 1) ? 1.0f : -1.0f) : (float)(int32_t)r * (8.0f / 2147483648.0f);   // +-1 squares, then noise to +-4
          }
        f->Process(in, p, q, 12);
        for (int i = 0; i < 12; ++i)
          for (int c = 0; c < 2; ++c) {
            EXPECT(isfinite(p[i][c]) && isfinite(q[i][c]));
            pk = fmax(pk, fmax(fabs(p[i][c]), fabs(q[i][c])));
          }
        if (k % 8 == 0) {
          f->Process(in, o, 12);   // (the single output carries the same sums)
          for (int i = 0; i < 12; ++i) EXPECT(isfinite(o[i][0]) && isfinite(o[i][1]));
        }
      }
      EXPECT(f->Faults() < 0xFFFFFFFFu);
      printf("test_stockfx_wire:   no_overflow route %d core %d: peak %.2f\n", route, core, pk);
      EXPECT(pk < 256.0);   // (the Pi's add takes 4e9 and saturates at 1.0 x 2^31 after the scale: 8 orders of room)
    }
  }
  return nullptr;
}

// run n frames of a sine on stem 0 in 12-frame blocks into a window rms list (L, window frames wn)
static void rms_windows(StockFx& f, int n, int wn, std::vector<double>* out, int* at) {
  float in[12][8] = {}, o[12][2];
  double e = 0;
  int cnt = 0;
  for (int k = 0; k < n; k += 12) {
    for (int i = 0; i < 12; ++i) in[i][0] = 0.5f * sinf(2.0f * 3.14159265f * 480.0f * (float)(*at + i) / 48000.0f);
    f.Process(in, o, 12);
    *at += 12;
    for (int i = 0; i < 12; ++i) e += (double)o[i][0] * o[i][0], ++cnt;
    if (cnt >= wn) out->push_back(sqrt(e / cnt)), e = 0, cnt = 0;
  }
}

// a DEL step 0 -> 127 arrives as a 2400-frame linear ramp, not a step: the delay's output (a steady sine, its echo one
// delay time late) climbs by twelfths. Control: ramp 0 (the old Set) steps at once
static const char* ramp_gains() {
  for (int ramp : {0, 2400}) {
    StockWords w;
    w.del.tim256 = 0, w.del.fdb = 0, w.del.dhpf = 0, w.del.dlpf = 127, w.dvol = 127, w.lev = 127;
    std::unique_ptr<StockFx> f(new StockFx());
    f->Init();
    f->Set(w);
    f->Snap();
    const int D = f->Delay().ReadFrames();
    int at = 0;
    std::vector<double> sink;
    rms_windows(*f, 3000, 200, &sink, &at);   // the sine runs with the send at 0 (silence out)
    w.del_send[0] = 127;
    f->Set(w, 0, ramp);
    f->Delay().OpenGate();   // (the 3000 quiet frames shut the stock's input gate; this test is the gains' ramp, not the gate's rise)
    std::vector<double> win;
    const int skip = D / 12 * 12;
    rms_windows(*f, skip, 200, &sink, &at);   // up to where the first sample of the ramp reaches the output
    win.clear();
    rms_windows(*f, 200 * 17, 200, &win, &at);   // (200 frames: two cycles of the 480 Hz sine)
    const double fin = win[14];
    EXPECT(fin > 1e-3);
    if (ramp == 0) {
      EXPECT(win[0] > 0.9 * fin);   // the control: at its level in the first window
    } else {
      for (int k = 0; k < 12; ++k) EXPECT(fabs(win[k] / fin - (k + 0.5) / 12.0) < 0.06);
      EXPECT(fabs(win[13] / fin - 1.0) < 0.02 && fabs(win[15] / fin - 1.0) < 0.02);
    }
  }
  return nullptr;
}

// the TIM word: a step reaches the delay time as the stock's CC'd word does (the 22 ms exponential, then the 1/256
// smoother); with tim_presmoothed (the report while playing: the word already glided) it passes the smoother only
static const char* tim_steps_and_glides() {
  int rd[2], rest[2];
  for (int pre = 0; pre < 2; ++pre) {
    StockWords w;
    w.del.tim256 = 23 << 8;
    std::unique_ptr<StockFx> f(new StockFx());
    f->Init();
    f->Set(w);
    f->Snap();
    w.del.tim256 = 27 << 8, w.tim_presmoothed = pre != 0;
    f->Set(w);
    float z[12][8] = {}, o[12][2];
    for (int k = 0; k < 125; ++k) f->Process(z, o, 12);   // 1500 frames, 31 ms
    rd[pre] = f->Delay().ReadFrames();
    for (int k = 0; k < 40000; ++k) f->Process(z, o, 12);
    rest[pre] = f->Delay().ReadFrames();
  }
  StockWords w;
  w.del.tim256 = 27 << 8;
  EXPECT(rd[0] > 18000 && rd[1] > rd[0] + 30);   // (the presmoothed word is at its value from the first period; the other still on its way)
  EXPECT(rest[0] == rest[1]);                    // both arrive at the same rest
  return nullptr;
}

// a tempo step moves T16 at once and D follows D16 += (T16 - D16) / 256 once a 32-frame period (the stock smoother)
static const char* tempo_glide() {
  StockWords w;
  w.del.tim256 = 23 << 8, w.bpm120 = 12 * 1200;
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w);
  f->Snap();
  w.bpm120 = 12 * 2000;
  f->Set(w);
  int32_t d16 = d16_reached(time_t16_120(23 << 8, 12 * 1200), false);
  const int32_t t16 = time_t16_120(23 << 8, 12 * 2000);
  float z[12][8] = {}, o[12][2];
  for (int periods = 1; periods <= 40; ++periods) {   // 12-frame blocks: 8 blocks = 3 periods
    d16 = smoother_step(d16, t16);
    for (int k = 0; k < 32; k += 8) f->Process(z, o, 8);
    EXPECT(f->Delay().ReadFrames() == settled_frames(d16));
  }
  EXPECT(abs(f->Delay().ReadFrames() - settled_frames(t16)) > 300);   // still on its way
  return nullptr;
}

// no report for 3 s: every word stays (no Set, no drift in the gains, the rest of the pair as it was); the report's
// sequence gap (missed) is the parser's, in test_rytm_fxrep `reports`
static const char* held_and_gaps() {
  StockWords w = both();
  std::unique_ptr<StockFx> f(new StockFx()), g(new StockFx());
  for (StockFx* x : {f.get(), g.get()}) x->Init(), x->Set(w, 0, StockFx::kReportRampFrames);
  float in[12][8], o[12][2], p[12][2];
  double a = 0, b = 0;
  for (int k = 0; k < 12000; ++k) {   // 3 s; f gets the same words again at 1 s, g never
    for (int i = 0; i < 12; ++i) in[i][0] = 0.3f * sinf(0.05f * (float)(12 * k + i));
    if (k == 4000) f->Set(w, 0, StockFx::kReportRampFrames);
    f->Process(in, o, 12);
    g->Process(in, p, 12);
    if (k >= 8000)
      for (int i = 0; i < 12; ++i) a += fabs(o[i][0] - p[i][0]), b += fabs(o[i][0]);
  }
  EXPECT(b > 1.0 && a < 1e-6 * b);   // the same words twice or once: the same output
  return nullptr;
}

// guard: after Kill the next Process outputs exact zeros (the Pi's power-off and its OFF cut the tails). Control: before
// it the pair rings
static const char* kill_clears() {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(loud());
  f->Snap();
  EXPECT(run_peak(*f, 0.5, 2000) > 1e-3);
  f->Kill();
  float z[12][8] = {}, o[12][2];
  f->Process(z, o, 12);
  double pk = 0;
  for (auto& fr : o) pk = fmax(pk, fmax(fabs(fr[0]), fabs(fr[1])));
  EXPECT(pk == 0.0);
  return nullptr;
}

// Kill takes the gains' targets at once: a pair killed mid-ramp and fed again is at its words' level, not fading from the old
static const char* kill_snaps_ramp() {
  StockWords w = loud();
  w.del_send[0] = w.rev_send[0] = 0;
  std::unique_ptr<StockFx> a(new StockFx()), b(new StockFx());
  for (StockFx* f : {a.get(), b.get()}) f->Init(), f->Set(w), f->Snap();
  w = loud();
  a->Set(w, 0, StockFx::kReportRampFrames);   // ramping up from 0
  a->Kill();
  b->Set(w);                                  // at once
  b->Kill();
  float z[12][8] = {}, o[12][2];
  for (int k = 0; k < 100; ++k) a->Process(z, o, 12), b->Process(z, o, 12);   // (the kill's clear, silent)
  const double pa = run_peak(*a, 0.3, 300), pb = run_peak(*b, 0.3, 300);
  EXPECT(pb > 1e-3 && fabs(pa / pb - 1.0) < 0.02);
  return nullptr;
}

struct Case {
  const char* name;
  const char* (*f)();
};
static const Case kCases[] = {{"words_from_report", words_from_report_fields},
                              {"stem_pairs_louder", stem_pairs_louder},
                              {"routes_split", routes_split},
                              {"drev_follows_reverb", drev_follows_reverb},
                              {"single_route_identical", single_route_identical},
                              {"tempo_120", tempo_120},
                              {"no_clamp", no_clamp},
                              {"no_overflow", no_overflow},
                              {"ramp_gains", ramp_gains},
                              {"tim_steps_and_glides", tim_steps_and_glides},
                              {"tempo_glide", tempo_glide},
                              {"held_and_gaps", held_and_gaps},
                              {"kill_clears", kill_clears},
                              {"kill_snaps_ramp", kill_snaps_ramp}};

int main() {
  int bad = 0;
  for (const Case& c : kCases) {
    const char* why = c.f();
    if (why) ++bad, printf("test_stockfx_wire: FAIL %s: %s\n", c.name, why);
    else printf("test_stockfx_wire: ok %s\n", c.name);
  }
  printf("test_stockfx_wire: %d failing\n", bad);
  if (bad) return 1;
  printf("test_stockfx_wire: PASS\n");
  return 0;
}
