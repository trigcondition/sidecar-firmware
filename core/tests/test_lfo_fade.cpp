// core/tests/test_lfo_fade.cpp - the LFOs' FADE (core/lfo.h): the curve (fade_len_s / fade_gain: the Rytm's own LFO
// fade as measured, every FADE's step and length), the engine handing depth x gain x wave to the
// layer, the restart per retrig mode (TRIG: the target's trig, a Rytm track's note, PLAY: a Start; FREE never; a FADE
// edit and a kit load start it too), FADE 0 bit for bit the output without it (core/tests/test_lfo_rt_golden.cpp and
// test_mod_golden.cpp carry the full traces), the look-ahead on a Rytm param (lfo::ahead: the faded value where the ramp
// lands) and the records a fake Rytm gets, the console, the JSON and the kit file's line.
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "mod/mod.h"
#include "mod/rytm_out.h"
#include "mod/target.h"
#include "pm_fake.h"
#include "seq/seq.h"

using namespace core;

static uint64_t g_us = 1000000;
static pmfake::Rytm g_fake;
static std::string g_card;
static void rx(std::vector<uint8_t> body) {   // a Rytm -> host message F0 7D 52 54 body F7
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
static void out(const uint8_t* m, int n) {
  if (n >= 8 && m[4] == mod::kHostCmd && ((m[6] >= 4 && m[6] <= 7) || m[6] == 9 || m[6] == 10)) {
    g_fake.take(m, n);
    std::vector<std::vector<uint8_t>> a;
    a.swap(g_fake.answers);
    for (auto& x : a) rx(x);
  }
}
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us), g_fake.advance(us); }
static void run_ms(int ms) {   // the control loop every 250 us (the layer ticks once a ms)
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
static void aligned() {   // passes until one ticks: the latest tick is now
  for (uint32_t n0 = mod::stats().ticks; mod::stats().ticks == n0;) at(g_us + 250), mod::tick(now_us());
}
static void loaded() {
  for (int i = 0; i < 100000 && project_loading(); ++i) idle_save();
  CHECK(!project_loading());
}
static void to_project(const char* name) {
  std::vector<uint8_t> m = {0x10};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  rx(m);
  loaded();
}
static void kit(int k) { rx({0x3B, 1, (uint8_t)k}); }
static void transport(int st) { rx({0x2D, 1, seq::kTransport, (uint8_t)st, 0, 0, 0, 0}); }
static bool cmd(const char* c, std::string* o = nullptr) {
  char b[1600];
  bool ok = lfo::command(c, b, sizeof b) && !strstr(b, "cannot") && !strstr(b, "lfo=N");
  if (o) *o = b;
  return ok;
}
static void voice(int cmd04, int vi, int seed) {   // a PLAITS voice's 0x03 PARAMS or 0x04 TRIG
  std::vector<uint8_t> m = {(uint8_t)cmd04, (uint8_t)(kPlaits | vi)};
  if (cmd04 == 0x04) m.push_back(60), m.push_back(100);
  for (int k = 0; k < 16; ++k) m.push_back((uint8_t)(40 + (seed + k) % 40)), m.push_back(0);
  rx(m);
}
static std::string rd_file(const std::string& p) {
  std::string s;
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return s;
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
static void wr_file(const std::string& p, const std::string& text) {
  CHECK(system(("mkdir -p \"$(dirname '" + p + "')\"").c_str()) == 0);
  FILE* f = fopen(p.c_str(), "wb");
  CHECK(f);
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}
static const mod::Entry* entry_of(int i) {
  const lfo::Settings& s = lfo::get(i);
  return mod::find(lfo::tid_of(s.target, s.param));
}
static float off_of(int i) {
  const mod::Entry* e = entry_of(i);
  return e ? e->off : 0.0f;
}
// a fresh state: the Rytm said hello (every caps bit), its kit, no Sidecar machine on its tracks, the voices' bases
static void fresh() {
  lfo::reset();
  mod::reset();
  g_fake = pmfake::Rytm();
  g_fake.kit = 4, g_fake.us = g_us, g_fake.last_op_us = g_us;
  std::vector<uint8_t> m = {0x33, 1, 0, 12};
  for (int t = 0; t < 12; ++t) m.push_back(0), m.push_back(0x7F);
  rx(m);
  rx({0x35, 1, 0, 40, 127});
  kit(4);
  for (int vi = 0; vi < kVoices; ++vi) voice(0x03, vi, vi);
  run_ms(2);
}
// LFO i: target, param, wave, free rate, retrig, depth; FADE last (its edit starts the fade)
static void setup(int i, const char* tgt, int par, int wave, int rate, int retrig, int depth, int fade) {
  lfo::Settings s;
  lfo::defaults(&s);
  s.target = (uint8_t)lfo::target_from_name(tgt), s.param = (uint8_t)par, s.wave = (uint8_t)wave, s.rate = (uint8_t)rate;
  s.sync = 0, s.retrig = (uint8_t)retrig, s.depth = (int8_t)depth, s.fade = (int8_t)fade;
  CHECK(lfo::set(i, s));
}

// ---- the curve (lfo.cpp fade_len / fade_at): the Rytm's own LFO's, measured in the emulator (OS 1.74): FADE, the
// envelope's step a 32-sample block (of 0x3fffffff), the blocks to the end - every FADE but 0
struct FadeRow { int f; uint32_t step, blocks; };
static const FadeRow kStock[] = {
    {-64, 3600, 298262}, {-63, 4275, 251168}, {-62, 5099, 210579}, {-61, 6075, 176748}, {-60, 7200, 149131},
    {-59, 8550, 125584}, {-58, 10199, 105280}, {-57, 12150, 88374}, {-56, 14400, 74566}, {-55, 17100, 62792},
    {-54, 20399, 52637}, {-53, 24300, 44187}, {-52, 28800, 37283}, {-51, 34200, 31396}, {-50, 40799, 26318},
    {-49, 48600, 22094}, {-48, 57600, 18642}, {-47, 68400, 15698}, {-46, 81599, 13159}, {-45, 97200, 11047},
    {-44, 115200, 9321}, {-43, 136800, 7849}, {-42, 163199, 6580}, {-41, 194400, 5524}, {-40, 230400, 4661},
    {-39, 273600, 3925}, {-38, 326399, 3290}, {-37, 388800, 2762}, {-36, 460800, 2331}, {-35, 547200, 1963},
    {-34, 652799, 1645}, {-33, 777600, 1381}, {-32, 921600, 1166}, {-31, 1094400, 982}, {-30, 1305599, 823},
    {-29, 1555200, 691}, {-28, 1843200, 583}, {-27, 2188800, 491}, {-26, 2611199, 412}, {-25, 3110400, 346},
    {-24, 3686400, 292}, {-23, 4377600, 246}, {-22, 5222399, 206}, {-21, 6220800, 173}, {-20, 7372800, 146},
    {-19, 8755200, 123}, {-18, 10444799, 103}, {-17, 12441600, 87}, {-16, 14745600, 73}, {-15, 17510400, 62},
    {-14, 20889599, 52}, {-13, 24883200, 44}, {-12, 29491200, 37}, {-11, 35020800, 31}, {-10, 41779199, 26},
    {-9, 49766400, 22}, {-8, 58982400, 19}, {-7, 70041600, 16}, {-6, 83558399, 13}, {-5, 99532800, 11},
    {-4, 117964800, 10}, {-3, 140083200, 8}, {-2, 167116799, 7}, {-1, 199065600, 6}, {1, 4275, 251168},
    {2, 5100, 210538}, {3, 6075, 176748}, {4, 7200, 149131}, {5, 8550, 125584}, {6, 10200, 105269}, {7, 12150, 88374},
    {8, 14400, 74566}, {9, 17100, 62792}, {10, 20400, 52635}, {11, 24300, 44187}, {12, 28800, 37283},
    {13, 34200, 31396}, {14, 40800, 26318}, {15, 48600, 22094}, {16, 57600, 18642}, {17, 68400, 15698},
    {18, 81600, 13159}, {19, 97200, 11047}, {20, 115200, 9321}, {21, 136800, 7849}, {22, 163200, 6580},
    {23, 194400, 5524}, {24, 230400, 4661}, {25, 273600, 3925}, {26, 326400, 3290}, {27, 388800, 2762},
    {28, 460800, 2331}, {29, 547200, 1963}, {30, 652800, 1645}, {31, 777600, 1381}, {32, 921600, 1166},
    {33, 1094400, 982}, {34, 1305600, 823}, {35, 1555200, 691}, {36, 1843200, 583}, {37, 2188800, 491},
    {38, 2611200, 412}, {39, 3110400, 346}, {40, 3686400, 292}, {41, 4377600, 246}, {42, 5222400, 206},
    {43, 6220800, 173}, {44, 7372800, 146}, {45, 8755200, 123}, {46, 10444800, 103}, {47, 12441600, 87},
    {48, 14745600, 73}, {49, 17510400, 62}, {50, 20889600, 52}, {51, 24883200, 44}, {52, 29491200, 37},
    {53, 35020800, 31}, {54, 41779200, 26}, {55, 49766400, 22}, {56, 58982400, 19}, {57, 70041600, 16},
    {58, 83558400, 13}, {59, 99532800, 11}, {60, 117964800, 10}, {61, 140083200, 8}, {62, 167116800, 7},
    {63, 199065600, 6},
};
static void curve() {
  constexpr double kBlock = 32.0 / 48000.0;
  CHECK(lfo::fade_len_s(0) == 0.0f && lfo::fade_step(0) == 0);
  for (float t : {0.0f, 0.001f, 1.0f, 100.0f}) CHECK(lfo::fade_gain(0, t) == 1.0f);
  CHECK(sizeof kStock / sizeof kStock[0] == 127);
  for (const FadeRow& r : kStock) {
    CHECK(lfo::fade_step(r.f) == r.step);
    const double len = lfo::fade_len_s(r.f);
    CHECK(fabs(len - r.blocks * kBlock) <= 1e-6 * len);   // the end: the block's, in seconds
    // the gain: on the Rytm's line block by block (in: k x step / top, out: 1 - that), ended within one Pi tick (1 ms)
    const float in = r.f < 0 ? 1.0f : 0.0f;   // where it ends
    CHECK(lfo::fade_gain(r.f, 0) == 1.0f - in && lfo::fade_gain(r.f, (float)len + 0.001f) == in && lfo::fade_gain(r.f, 1e4f) == in);
    if (len > 0.004) CHECK(lfo::fade_gain(r.f, (float)len - 0.001f) != in);
    for (uint32_t k : {1u, 2u, 5u, r.blocks / 2, r.blocks - 1}) {
      if (!k || k >= r.blocks) continue;
      const double w = (double)k * r.step / 0x3fffffff, g = r.f < 0 ? w : 1.0 - w;
      CHECK(fabs(lfo::fade_gain(r.f, (float)((k + 0.5) * kBlock)) - g) < 2e-6);
    }
  }
  // not by |FADE|: -1 and +63 the fastest (6 blocks, 4 ms), -64 the slowest; +-32 alike (1166 blocks, 777 ms)
  CHECK(lfo::fade_len_s(-1) == lfo::fade_len_s(63) && fabsf(lfo::fade_len_s(-1) - 0.004f) < 1e-6f);
  CHECK(fabsf(lfo::fade_len_s(-32) - 0.77733f) < 1e-4f && lfo::fade_len_s(32) == lfo::fade_len_s(-32));
  for (int f = -63; f <= 63; ++f) CHECK(!f || lfo::fade_len_s(f) <= lfo::fade_len_s(-64));
  CHECK(lfo::fade_len_s(-100) == lfo::fade_len_s(-64) && lfo::fade_len_s(100) == lfo::fade_len_s(63));   // (clamped)
  printf("lfo fade: the curve is the Rytm's: all 127 FADEs' steps and ends, -1 / +63 4 ms, -64 3.3 min\n");
}

// ---- the engine: the layer gets depth x gain x wave; the gain is fade_gain since the fade's start (the FADE edit)
static void engine_applies() {
  fresh();
  // a SQR at 0.02 Hz: +1 for 25 s, so the offset is the depth's fade alone
  setup(0, "V1", 2, lfo::kSquare, 0, lfo::kOnTrig, 40, -24);   // in over 0.195 s (292 blocks)
  setup(2, "FX1", 1, lfo::kSquare, 0, lfo::kFree, -30, 40);    // out over the same (FADE & 63 alike)
  const uint64_t t0 = g_us;
  double worst = 0;
  for (int k = 0; k < 250; ++k) {
    run_ms(1);
    const float t = (float)(g_us - t0) * 1e-6f;
    CHECK(fabsf(lfo::out(0) - 1.0f) < 1e-6f && fabsf(lfo::out(2) - 1.0f) < 1e-6f);
    // the layer's offset is depth x the gain now x the wave (one multiply-add: float rounding only)
    CHECK(fabsf(off_of(0) - 40.0f * lfo::fade_now(0)) < 1e-4f);
    CHECK(fabsf(off_of(2) + 30.0f * lfo::fade_now(2)) < 1e-4f);
    // and the gain is the curve's at the time since the edit (a tick late at most)
    worst = std::max(worst, (double)fabsf(lfo::fade_now(0) - lfo::fade_gain(-24, t)));
    worst = std::max(worst, (double)fabsf(lfo::fade_now(2) - lfo::fade_gain(40, t)));
  }
  CHECK(worst <= (1e-3 + 32.0 / 48000) / 0.1947);   // within a Pi tick and a Rytm block of the curve
  CHECK(lfo::fade_now(0) == 1.0f && lfo::fade_now(2) == 0.0f && off_of(0) == 40.0f && off_of(2) == 0.0f);
  // a voice's value: its base plus the faded offset (here the whole depth: the fade in is over)
  CHECK(fabsf(v[0].p[2] - (42.0f + 40.0f)) < 0.01f);
  printf("lfo fade: the layer gets depth x gain x wave, the gain on the curve within %.2f ms\n", worst * 0.1947 * 1000);
}

// ---- the restart, per retrig mode
static void restarts() {
  fresh();
  // fade in, a SQR (+1 for 25 s): the gain shows the restart
  setup(0, "V1", 2, lfo::kSquare, 0, lfo::kOnTrig, 40, -24);    // T1A TRIG on V1
  setup(1, "V1", 5, lfo::kSquare, 0, lfo::kFree, 40, -24);      // T1B FREE on V1
  setup(2, "V2", 2, lfo::kSquare, 0, lfo::kOnPlay, 40, -24);    // T2A PLAY
  setup(4, "FX1", 1, lfo::kSquare, 0, lfo::kOnTrig, 40, -24);   // T3A TRIG on FX1: any trig, a Rytm track's note
  setup(6, "V3", 3, lfo::kSquare, 0, lfo::kOnTrig, 40, 40);     // T4A TRIG, fade out
  run_ms(300);
  for (int i : {0, 1, 2, 4}) CHECK(lfo::fade_now(i) == 1.0f);
  CHECK(lfo::fade_now(6) == 0.0f);
  // V1's trig (0x04): TRIG restarts (from 0 at the next tick), FREE does not; FX1's TRIG takes any trig
  voice(0x04, 0, 1);
  run_ms(1);
  CHECK(lfo::fade_now(0) == 0.0f && lfo::fade_now(4) == 0.0f);
  CHECK(lfo::fade_now(1) == 1.0f && lfo::fade_now(2) == 1.0f && lfo::fade_now(6) == 0.0f);
  run_ms(97);
  CHECK(lfo::fade_now(0) > 0.4f && lfo::fade_now(0) < 0.6f);   // half way in (97 ms of 195)
  run_ms(120);
  CHECK(lfo::fade_now(0) == 1.0f);
  // V3's trig: the fade out from the top again
  voice(0x04, 2, 1);
  run_ms(1);
  CHECK(lfo::fade_now(6) == 1.0f);
  run_ms(97);
  CHECK(lfo::fade_now(6) > 0.4f && lfo::fade_now(6) < 0.6f);
  run_ms(120);
  CHECK(lfo::fade_now(6) == 0.0f);
  // a Rytm track's note: FX1's TRIG restarts; V1's does not (its trig is the voice's)
  for (int i : {0, 4}) CHECK(lfo::fade_now(i) == 1.0f);
  lfo::midi_in(0x93, 60, 100);
  run_ms(1);
  CHECK(lfo::fade_now(4) == 0.0f && lfo::fade_now(0) == 1.0f);
  // a Start: PLAY restarts; TRIG and FREE do not
  run_ms(200);
  lfo::clock(0xFA, 0);
  run_ms(1);
  CHECK(lfo::fade_now(2) == 0.0f && lfo::fade_now(0) == 1.0f && lfo::fade_now(1) == 1.0f && lfo::fade_now(4) == 1.0f);
  // FREE: never (trigs, notes, a Start, a Continue)
  run_ms(200);
  CHECK(lfo::fade_now(1) == 1.0f);
  for (int k = 0; k < 5; ++k) voice(0x04, 0, k), lfo::midi_in(0x90, 60, 100), lfo::clock(0xFA, 0), lfo::clock(0xFB, 0), run_ms(3);
  CHECK(lfo::fade_now(1) == 1.0f);
  // an edit of FADE starts the fade (FREE too); any other edit does not
  run_ms(200);
  CHECK(cmd("lfo=T1B:dep:30") && cmd("lfo=T1B:rate:2") && cmd("lfo=T1A:wav:4"));
  run_ms(1);
  CHECK(lfo::fade_now(1) == 1.0f && lfo::fade_now(0) == 1.0f);
  CHECK(cmd("lfo=T1B:fade:-30"));
  run_ms(1);
  CHECK(lfo::fade_now(1) < 0.01f);
  // the same value again is no edit
  run_ms(2000);
  CHECK(lfo::fade_now(1) == 1.0f && cmd("lfo=T1B:fade:-30"));
  run_ms(1);
  CHECK(lfo::fade_now(1) == 1.0f);
  // TRIG on a Rytm param: its track's note restarts it, another track's does not
  CHECK(cmd("lfo=rytm:on"));
  transport(seq::kPlay);
  setup(10, "RT6", 23, lfo::kSquare, 0, lfo::kOnTrig, 30, -24);   // T6A on RT6:FRQ
  run_ms(300);
  CHECK(lfo::fade_now(10) == 1.0f);
  lfo::midi_in(0x94, 60, 100);   // T5's note
  run_ms(1);
  CHECK(lfo::fade_now(10) == 1.0f);
  lfo::midi_in(0x95, 60, 100);   // T6's
  run_ms(1);
  CHECK(lfo::fade_now(10) == 0.0f);
  CHECK(cmd("lfo=rytm:off"));
  transport(seq::kStop);
  printf("lfo fade: restarts on TRIG's trig (a voice's 0x04, a note for FX and the Rytm's params), PLAY's Start, a FADE edit; FREE never\n");
}

// ---- FADE 0: bit for bit as without it. Two LFOs alike on two voices; one had a fade for a while: once it is 0 again
// the two offsets are the same bits, tick by tick (the golden traces check the whole output against the build before)
static void zero_is_identical() {
  fresh();
  setup(0, "V1", 2, lfo::kSine, 90, lfo::kFree, 37, 0);
  setup(2, "V2", 2, lfo::kSine, 90, lfo::kFree, 37, 0);
  for (int k = 0; k < 500; ++k) {
    if (k == 100) CHECK(cmd("lfo=T1A:fade:-20"));
    if (k == 300) CHECK(cmd("lfo=T1A:fade:0"));
    run_ms(1);
    const float a = off_of(0), b = off_of(2);
    if (k >= 100 && k < 300) continue;
    CHECK(memcmp(&a, &b, sizeof a) == 0 && lfo::fade_now(0) == 1.0f);
  }
  printf("lfo fade: FADE 0 after a fade: the offset the same bits as an LFO that never had one\n");
}

// ---- the look-ahead (an LFO on a Rytm param, the trial switch on, playing): ahead() is the offset waves() will hand the
// layer where the ramp lands, the fade's gain there included; the records the fake Rytm gets follow the faded value
static void lookahead() {
  fresh();
  CHECK(cmd("lfo=rytm:on"));
  transport(seq::kPlay);
  const mod::Tid t = mod::rytm_tid(0, 30);   // RT1:FRQ
  // a SAW+ at 0.02 Hz from -1: the fade in carries the change
  setup(0, "RT1", 23, lfo::kSawUp, 0, lfo::kOnTrig, 40, -24);
  run_ms(3);
  aligned();
  double worst = 0, by_fade = 0;
  for (int k = 0; k < 60; ++k) {
    const float before = off_of(0), g0 = lfo::fade_now(0);
    const float dv = lfo::ahead(t, now_us(), 5000u);   // (a tick just ran at now: 5 ticks to the landing)
    run_ms(5);
    worst = std::max(worst, (double)fabsf(before + dv - off_of(0)));
    by_fade = std::max(by_fade, (double)fabsf(40.0f * lfo::out(0) * (lfo::fade_now(0) - g0)));   // the fade's share of the move
  }
  printf("lfo fade: look-ahead during a fade in: lands within %.5f steps (the fade moves it up to %.3f a ramp)\n", worst, by_fade);
  CHECK(worst < 1e-3 && by_fade > 1.0);
  // a trig between two ticks: the restart is known before the tick that takes it
  run_ms(300);
  aligned();
  lfo::midi_in(0x90, 60, 100);
  at(g_us + 100);
  const float before = off_of(0);
  const float dv = lfo::ahead(t, now_us() - 100, 5000u);   // (from the latest tick, 100 us ago)
  at(g_us + 150), mod::tick(now_us());
  run_ms(5);
  CHECK(fabsf(lfo::fade_now(0) - lfo::fade_gain(-24, 0.004f)) < 0.01f);   // (restarted at the next tick, 4 ms ago)
  printf("lfo fade: a restart pending: the look-ahead lands within %.3f steps\n", fabsf(before + dv - off_of(0)));
  CHECK(fabsf(before + dv - off_of(0)) < 0.05f);
  // fade out on the Rytm: the records follow it down; at its end the Rytm's offset is 0 while the wave is not
  CHECK(cmd("lfo=T1A:fade:40") && cmd("lfo=T1A:wav:4"));   // a SQR: +1, out over 195 ms
  double lag = 0;
  for (int k = 0; k < 160; ++k) {
    run_ms(1);
    if (k >= 20) lag = std::max(lag, fabs(g_fake.off(0, 30) - (double)off_of(0)));   // (after the jump to the SQR)
  }
  run_ms(100);
  CHECK(lfo::fade_now(0) == 0.0f && off_of(0) == 0.0f && fabsf(lfo::out(0) - 1.0f) < 1e-6f);
  CHECK(fabs(g_fake.off(0, 30)) < 1.0 / 64);
  printf("lfo fade: a fade out on a Rytm param: the Rytm within %.2f steps of it on the way, 0 at its end\n", lag);
  CHECK(lag < 1.5);
  CHECK(cmd("lfo=rytm:off"));
  transport(seq::kStop);
}

// ---- the console, the JSON, the kit file
static void console_json_file() {
  fresh();
  kit(1);
  std::string o;
  CHECK(cmd("lfo=T1A:tgt:v1") && cmd("lfo=T1A:fade:-12", &o) && lfo::get(0).fade == -12);
  CHECK(o.find(" fade -12 base ") != std::string::npos);
  CHECK(cmd("lfo=T1B:fade:-100") && lfo::get(1).fade == -64 && cmd("lfo=FXA:fade:99") && lfo::get(24).fade == 63);
  CHECK(cmd("lfo=FXA:fade:0") && lfo::get(24).fade == 0);
  CHECK(cmd("lfo", &o) && o.find("T1A V1 ") != std::string::npos && o.find(" fade -12") != std::string::npos &&
        o.find(" fade -64") != std::string::npos && o.find(" fade 0") == std::string::npos);
  static char j[lfo::kJsonCap];
  int n = lfo::json(j, sizeof j);
  CHECK(n > 0 && n < (int)sizeof j && strstr(j, "\"dep\":32,\"fad\":-12,\"base\":") && strstr(j, "\"fad\":-64") && strstr(j, "\"fad\":0"));
  CHECK(!cmd("lfo=T1A:fade", &o));   // no value
  // the file: FADE after DESIGN when set, nothing when 0
  CHECK(cmd("lfo=T2A:tgt:v2") && cmd("lfo=T2A:fade:7"));
  at(g_us + 1100000);
  for (int k = 0; k < 8; ++k) idle_save();
  const std::string f = rd_file(g_card + "/.rytm/lfo/FAD/k002.txt");
  auto line = [&](const char* nm) {
    size_t a = f.find(std::string("\n") + nm + " ");
    CHECK(a != std::string::npos);
    return f.substr(a + 1, f.find('\n', a + 1) - a - 1);
  };
  const std::string l0 = line("T1A"), l2 = line("T2A"), l3 = line("T2B");
  CHECK(l0.size() > 3 && l0.compare(l0.size() - 4, 4, " -12") == 0);
  CHECK(l2.compare(l2.size() - 2, 2, " 7") == 0);
  CHECK(l3.size() > 49 && l3[l3.size() - 49] == ' ');   // T2B: 0, the line ends with DESIGN's 48 characters as before
  CHECK(line("T1B").compare(line("T1B").size() - 4, 4, " -64") == 0);
  // reading: the field, clamped; none, or not a number: 0; the file is read whole (not locked)
  kit(5);   // its file: main's
  CHECK(lfo::kit() == 5 && !lfo::file_locked());
  CHECK(lfo::get(0).fade == 48 && lfo::get(1).fade == 0 && lfo::get(2).fade == 0 && lfo::get(3).fade == -64 && lfo::get(4).fade == 0);
  CHECK(lfo::get(0).depth == 20 && lfo::get(4).target == lfo::kTVoice + 2);
  // a kit load starts every fade: T1A (48: out over 49 ms) is at its top again
  run_ms(1);
  CHECK(lfo::fade_now(0) > 0.95f);
  run_ms(100);
  CHECK(lfo::fade_now(0) == 0.0f);
  kit(1);
  run_ms(1);
  CHECK(lfo::get(0).fade == -12 && lfo::fade_now(0) < 0.05f);   // kit 2 back: its fade in from the start
  // all 26 at the widest console line still fit the Pi's 1400 B
  for (int i = 0; i < lfo::kLfos; ++i) {
    char c[40];
    snprintf(c, sizeof c, "lfo=%d:tgt:%s", i + 1, lfo::slot_of(i) ? "v2" : "i1");
    CHECK(cmd(c));
    snprintf(c, sizeof c, "lfo=%d:dep:-64", i + 1);
    CHECK(cmd(c));
    snprintf(c, sizeof c, "lfo=%d:fade:-64", i + 1);
    CHECK(cmd(c));
  }
  char big[1400];
  CHECK(lfo::command("lfo", big, sizeof big));
  printf("lfo fade: the console listing of 26 LFOs with FADE: %d of 1400 bytes\n", (int)strlen(big));
  CHECK(!strstr(big, "...") && strstr(big, "FXB V2 ") && strlen(big) < 1400 - 40);
  n = lfo::json(j, sizeof j);
  CHECK(n > 0 && n < (int)sizeof j);
  printf("lfo fade: console, JSON \"fad\", the kit file's field (only when set; read clamped; none = 0)\n");
}

int main() {
  lfo::reset_links(0x1FFF);   // every track's LINK on (core/lfo.h)
  char tmpl[] = "/tmp/core_lfofade_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = out;
  at(g_us);
  CHECK(engine_begin());
  // kit 6's file (console_json_file): FADE after DESIGN, none, not a number, out of range; an older file's short DESIGN
  const std::string des = " " + std::string(48, '0');
  wr_file(g_card + "/.rytm/lfo/FAD/k006.txt", "# Sidecar LFOs\nT1A V1 2 0 64 0 1 20 64" + des + " 48\n" +
                                                  "T1B V1 3 0 64 0 1 20 64" + des + "\n" +
                                                  "T2A V2 2 0 64 0 1 20 64" + des + " x\n" +
                                                  "T2B V2 3 0 64 0 1 20 64" + des + " -99\n" +
                                                  "T3A V3 2 0 64 0 1 20 64 0\n");
  to_project("FAD");   // (before any hello: a hello with every caps bit turns the project slots on, rui1052)
  curve();
  engine_applies();
  zero_is_identical();
  console_json_file();
#if SIDECAR_LFO_RYTM
  restarts();
  lookahead();
#endif
  puts("test_lfo_fade: PASS");
  return 0;
}
