// core/tests/test_shared_stems.cpp - the pairs that share a voice, and so one stem (RS/CP, MT/HT, CH/OH, CY/CB), in the
// send FX (core/fx/send_fx.h) and in FX OFFLOAD's words (core/fx/stockfx_follow.h): a track the Rytm reports silenced
// (2D 05 MUTES, 2D 0D SOLO) does not count while the other track of its pair is heard; two heard or two silenced tracks:
// the louder. The state comes in as the Rytm sends it; the audio is a steady sine on one stem, checked for its
// level and for a step in the waveform where the level changes. A stem with one track plays bit for bit as without mutes.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include "check.h"
#include "engine.h"
#include "fx/send_fx.h"
#include "fx/stock_fx.h"
#include "fx/stockfx_follow.h"
#include "host_link.h"
#include "lfo.h"
#include "mod/rytm_fxrep.h"
#include "seq/seq.h"

using namespace core;
using namespace core::fx;
using Audio = std::vector<std::array<float, 2>>;

static void state(uint8_t kind, uint16_t m) {
  const uint8_t x[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 0x01, kind, (uint8_t)(m & 0x7F), (uint8_t)(m >> 7 & 0x3F), 0xF7};
  engine_sysex(x, (int)sizeof x);
}
static void mutes(uint16_t m) { state(seq::kMutes, m); }
static void solo(uint16_t m) { state(seq::kSolo, m); }
static void transport(uint8_t s) {   // 0 stop, 1 play, 2 pause
  const uint8_t x[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 0x01, 0x01, s, 0, 0, 0, 1, 0xF7};
  engine_sysex(x, (int)sizeof x);
}
static constexpr uint16_t bit(int t) { return (uint16_t)(1u << t); }

constexpr int kPairStems[4] = {2, 5, 6, 7};

// a report: the delay alone (FDB 0), its return at full; track t's DEL, REV, PAN
static mod::FxReport g_rep;
static void rep_reset() {
  memset(&g_rep, 0, sizeof g_rep);
  g_rep.flags = 1, g_rep.tempo = 14400;
  g_rep.fx[0] = 1 << 8, g_rep.fx[2] = 64 << 8, g_rep.fx[5] = 127 << 8, g_rep.fx[15] = 127 << 8;
  for (auto& t : g_rep.tr) t.pan = 64 << 8;
}
static void rep_track(int t, int del, int rev, int pan) {
  g_rep.tr[t].del = (uint16_t)(del << 8), g_rep.tr[t].rev = (uint16_t)(rev << 8), g_rep.tr[t].pan = (uint16_t)(pan << 8);
}
static sfx::StockWords words() {
  sfx::StockWords w;
  sfx::words_from_report(g_rep, &w);
  w.dvol = w.rvol = 127, w.lev = 100;
  return w;
}

static float sine(int i) { return 0.02f * std::sin(6.2831853f * 220.0f * (float)i / 48000.0f); }

// one rig: the send FX (COMB, a linear effect) and the stock pair on the same stem, a sine that never stops
struct Rig {
  std::unique_ptr<SendFx> fx = std::make_unique<SendFx>(48000.0f);
  std::unique_ptr<sfx::StockFx> st = std::make_unique<sfx::StockFx>();
  int stem, i = 0;
  explicit Rig(int s) : stem(s) {
    st->Init();
    st->Set(words());
    st->Snap();
    float z[12][8] = {}, p[12][2];
    while (st->Clearing()) st->Process(z, p, 12);
  }
  void run(int n, Audio* a, Audio* b) {
    a->clear(), b->clear();
    st->Set(words(), 0, sfx::StockFx::kReportRampFrames);   // (as the Pi does on a report or a change of the mutes)
    for (int k = 0; k < n; k += 12) {
      float x[12][8] = {}, o[12][2], p[12][2];
      for (int f = 0; f < 12; ++f) x[f][stem] = sine(i++);
      fx->Process(x, 12, o, control);
      st->Process(x, p, 12);
      for (int f = 0; f < 12; ++f) a->push_back({o[f][0], o[f][1]}), b->push_back({p[f][0], p[f][1]});
    }
  }
};
static float rms_tail(const Audio& y) {
  double s = 0;
  const size_t from = y.size() - 4800;
  for (size_t i = from; i < y.size(); ++i) s += (double)y[i][0] * y[i][0] + (double)y[i][1] * y[i][1];
  return (float)std::sqrt(s / 4800);
}
static float step_max(const Audio& y, float last = NAN) {   // the largest step from one sample to the next
  float m = 0;
  for (auto& f : y) {
    if (!std::isnan(last)) m = std::fmax(m, std::fabs(f[0] - last));
    last = f[0];
  }
  return m;
}

static void sends(int t, int s1, int s2) {
  const uint8_t x[] = {0xF0, 0x7D, 0x52, 0x54, 0x20, 0x01, (uint8_t)t, (uint8_t)s1, (uint8_t)s2, 0xF7};
  engine_sysex(x, (int)sizeof x);
  CHECK(control.send[t][0] == s1 && control.send[t][1] == s2);
}
static void fresh() {
  mutes(0), solo(0);
  rep_reset();
  for (int t = 0; t < kTracks; ++t) sends(t, 0, 0);
  control.knob[0][0] = kComb, control.knob[0][2] = 48;
}

// what stem s plays at now, as {send FX level, FX OFFLOAD level}: the settled rms
static std::array<float, 2> level(int s) {
  Rig r(s);
  Audio a, b;
  r.run(24000, &a, &b);
  return {rms_tail(a), rms_tail(b)};
}
static bool near(float a, float b) { return std::fabs(a - b) <= 1e-3f * std::fmax(std::fabs(a), std::fabs(b)) + 1e-9f; }
static bool same(std::array<float, 2> a, std::array<float, 2> b) { return near(a[0], b[0]) && near(a[1], b[1]); }

// each pair: which track's level, by the mutes and the solos
static void pairs() {
  for (int s : kPairStems) {
    const int lo = kStemTracks[s][0], hi = kStemTracks[s][1];
    fresh();
    sends(lo, 40, 0), rep_track(lo, 40, 0, 64);
    const auto quiet = level(s);
    fresh();
    sends(hi, 120, 0), rep_track(hi, 120, 0, 64);
    const auto loud = level(s);
    CHECK(quiet[0] > 1e-5f && quiet[1] > 1e-5f && loud[0] > 3 * quiet[0] && loud[1] > 3 * quiet[1]);
    sends(lo, 40, 0), rep_track(lo, 40, 0, 64);
    CHECK(same(level(s), loud));                    // both heard, whose trig it is not known: the louder
    mutes(bit(hi));
    CHECK(same(level(s), quiet));                   // the loud one muted: the quiet one's
    mutes(bit(lo));
    CHECK(same(level(s), loud));
    mutes(bit(lo) | bit(hi));
    CHECK(same(level(s), loud));                    // both muted (a pad, a tail): as with both heard
    mutes(0);
    CHECK(same(level(s), loud));
    solo(bit(lo));
    CHECK(same(level(s), quiet));                   // the quiet one soloed
    solo(bit(hi));
    CHECK(same(level(s), loud));
    solo(bit(lo) | bit(hi));
    CHECK(same(level(s), loud));
    solo(bit(0));                                   // another track soloed: both silenced
    CHECK(same(level(s), loud));
    solo(bit(lo) | bit(hi)), mutes(bit(hi));        // both soloed, one of them muted: the mute wins
    CHECK(same(level(s), quiet));
    solo(0), mutes(0);
    // the muted track's send at 0 against the heard one's, and the other way round
    sends(lo, 0, 0), rep_track(lo, 0, 0, 64);
    mutes(bit(hi));
    const auto none = level(s);
    CHECK(none[0] == 0.0f && none[1] < 1e-6f);
    mutes(0);
  }
  printf("test_shared_stems: each pair by mutes and solos OK\n");
}

// both sends of the send FX, and DEL / REV / PAN of FX OFFLOAD, come from the heard track
static void every_word() {
  fresh();
  sends(8, 100, 5), sends(9, 10, 90);
  rep_track(8, 100, 10, 20), rep_track(9, 20, 30, 110);
  sfx::StockWords w = words();
  CHECK(w.del_send[6] == 100 && w.rev_send[6] == 10 && w.pan[6] == 20);
  mutes(bit(8));
  w = words();
  CHECK(w.del_send[6] == 20 && w.rev_send[6] == 30 && w.pan[6] == 110);
  mutes(bit(9));
  w = words();
  CHECK(w.del_send[6] == 100 && w.rev_send[6] == 10 && w.pan[6] == 20);
  // the send FX's second send: CH 5, OH 90
  control.knob[0][0] = kOff, control.knob[1][0] = kComb, control.knob[1][2] = 48;
  mutes(0);
  const float oh = level(6)[0];
  mutes(bit(9));
  const float ch = level(6)[0];
  const float want = (5.0f * 5.0f) / (90.0f * 90.0f);
  printf("  SEND FX 2: CH / OH %.6f, by the squared levels %.6f\n", ch / oh, want);
  CHECK(std::fabs(ch / oh / want - 1.0f) < 0.05f);   // (the loud one a little into the return's soft limit)
  control.knob[1][0] = kOff;
  printf("test_shared_stems: SEND FX 2 and DEL / REV / PAN OK\n");
}

// mute and unmute while the stem sounds: the level arrives, with no step in the waveform, and nothing is cut at once
static void no_click() {
  for (int muted : {9, 8}) {   // the loud track (the level falls and comes back), the quiet one (nothing changes)
    fresh();
    sends(8, 0, 0), sends(9, 127, 0);
    rep_track(8, 0, 0, 0), rep_track(9, 127, 0, 127);
    Rig r(6);
    Audio a, b;
    r.run(48000, &a, &b);
    const float sa = step_max(a), sb = step_max(b), la = rms_tail(a), lb = rms_tail(b);
    for (int k = 0; k < 3; ++k) {
      float ea = a.back()[0], eb = b.back()[0];
      mutes(bit(muted));
      r.run(48000, &a, &b);
      CHECK(step_max(a, ea) < 1.05f * sa && step_max(b, eb) < 1.05f * sb);
      if (muted == 9) {
        CHECK(rms_tail(a) < 0.01f * la && rms_tail(b) < 0.01f * lb);
        double head = 0;   // what was sent before the mute still sounds: the first 5 ms are not silence
        for (int i = 0; i < 240; ++i) head += std::fabs(a[i][0]);
        CHECK(head / 240 > 0.3f * la);
      } else {
        CHECK(near(rms_tail(a), la) && near(rms_tail(b), lb));
      }
      ea = a.back()[0], eb = b.back()[0];
      mutes(0);
      r.run(48000, &a, &b);
      CHECK(step_max(a, ea) < 1.05f * sa && step_max(b, eb) < 1.05f * sb);
      CHECK(near(rms_tail(a), la) && near(rms_tail(b), lb));
    }
  }
  printf("test_shared_stems: mute / unmute while playing, no click OK\n");
}

// the trig's track is not reported on the Rytm's default settings, so CH and OH hits both play at the louder of the heard
// tracks; the notes of a track with SEND MIDI on change nothing, nor do PLAY, STOP and STOP STOP
static void owner_unknown() {
  fresh();
  sends(8, 40, 0), sends(9, 120, 0);
  rep_track(8, 40, 0, 64), rep_track(9, 120, 0, 64);
  const auto loud = level(6);
  for (int hit = 0; hit < 4; ++hit) {
    lfo::midi_in((uint8_t)(0x90 | (hit & 1 ? 9 : 8)), 36, 100);
    CHECK(same(level(6), loud));
  }
  mutes(bit(9));
  const auto quiet = level(6);
  CHECK(quiet[0] < 0.2f * loud[0] && quiet[1] < 0.2f * loud[1]);
  lfo::midi_in(0x99, 36, 100);                      // a pad on the muted OH
  CHECK(same(level(6), quiet));
  for (uint8_t t : {1, 0, 0, 1, 2, 0}) {            // PLAY, STOP, STOP again, PLAY, PAUSE, STOP: the mutes stay
    transport(t);
    CHECK(same(level(6), quiet));
  }
  mutes(0);
  CHECK(same(level(6), loud));
  printf("test_shared_stems: owner unknown, notes, transport OK\n");
}

// a Sidecar machine on one track of the pair (CH, voice 5 of 8): its trig report names the voice, not the track, and an
// analog trig of the other track sends none, so the rule is the same
static void sidecar_machine() {
  fresh();
  sends(8, 40, 0), sends(9, 120, 0);
  rep_track(8, 40, 0, 64), rep_track(9, 120, 0, 64);
  const auto loud = level(6);
  std::vector<uint8_t> trig = {0xF0, 0x7D, 0x52, 0x54, 0x04, 0x04, 60, 100};
  trig.resize(40, 0), trig.push_back(0xF7);
  engine_sysex(trig.data(), (int)trig.size());
  CHECK(same(level(6), loud));
  mutes(bit(9));
  engine_sysex(trig.data(), (int)trig.size());
  const auto ch = level(6);
  CHECK(ch[0] < 0.2f * loud[0] && ch[1] < 0.2f * loud[1]);
  printf("test_shared_stems: a Sidecar machine on one track OK\n");
}

// BD SD BT LT: bit for bit the same whatever is muted or soloed, their own track too
static void singles() {
  for (int s : {0, 1, 3, 4}) {
    fresh();
    const int t = kStemTracks[s][0];
    sends(t, 100, 0), rep_track(t, 90, 0, 30);
    Rig r(s);
    Audio a, b;
    r.run(9600, &a, &b);
    for (int c = 0; c < 4; ++c) {
      mutes(c == 0 ? bit(t) : c == 1 ? 0x1FFF : 0), solo(c == 2 ? bit(t) : c == 3 ? bit(9) : 0);
      Rig q(s);
      Audio x, y;
      q.run(9600, &x, &y);
      CHECK(!memcmp(a.data(), x.data(), a.size() * sizeof a[0]) && !memcmp(b.data(), y.data(), b.size() * sizeof b[0]));
    }
  }
  printf("test_shared_stems: single-track stems bit-identical OK\n");
}

int main() {
  char tmpl[] = "/tmp/core_shared_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = [](const uint8_t*, int) {};
  host_fake_time(true, 1000000);
  CHECK(engine_begin());
  singles();
  pairs();
  every_word();
  no_click();
  owner_unknown();
  sidecar_machine();
  CHECK(system((std::string("rm -rf '") + tmpl + "'").c_str()) == 0);
  printf("test_shared_stems: OK\n");
  return 0;
}
