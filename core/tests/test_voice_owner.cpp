// core/tests/test_voice_owner.cpp - which track a shared voice plays (core/fx/voice_owner.h): the message out of the MIDI bytes,
// the frame clock against a made Rytm (stems, messages with their waits, repeats, jitter, drops), the switch in the send FX and
// in FX OFFLOAD's pair against a reference that has each track on a stem of its own, and the asking side (core/mod/rytm_owner.h).
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <unistd.h>

#include "check.h"
#include "engine.h"
#include "fx/send_fx.h"
#include "fx/stock_fx.h"
#include "fx/stockfx_follow.h"
#include "fx/voice_owner.h"
#include "host_link.h"
#include "mod/mod.h"
#include "mod/rytm_out.h"
#include "mod/rytm_owner.h"
#include "seq/seq.h"

using namespace core;
using namespace core::fx;

static std::vector<uint8_t> wire(uint8_t own, uint32_t block) {
  return {0xF0, 0x7D, 0x52, 0x54, 0x2D, 0x01, 0x1A, own, (uint8_t)(block >> 7 & 0x7F), (uint8_t)(block & 0x7F), 0xF7};
}

static void scan() {
  vo::Scan s;
  int got = 0;
  auto feed = [&](std::vector<uint8_t> b) { for (uint8_t x : b) if (s.Feed(x)) ++got; };
  feed(wire(5, 300));
  CHECK(got == 1 && s.owners() == 5 && s.block() == 300);
  auto m = wire(0x4F, 16383);
  m.insert(m.begin() + 8, 0xF8), m.insert(m.begin() + 3, 0xFE);          // realtime inside it
  feed(m);
  CHECK(got == 2 && s.owners() == 0x4F && s.block() == 16383);
  m = wire(1, 1), m[6] = 0x18, feed(m);                                  // another kind (PERF's)
  m = wire(1, 1), m[4] = 0x20, feed(m);
  m = wire(1, 1), m.pop_back(), m.pop_back(), m.push_back(0xF7), feed(m);  // a byte short
  m = wire(1, 1), m[8] = 0x90, feed(m);                                  // a status inside
  feed({0x90, 36, 100, 0xB0, 1, 2, 0xF7});
  CHECK(got == 2);
  m = wire(2, 7), m.insert(m.end() - 1, 9), feed(m);                     // a field a later Rytm appends
  CHECK(got == 3 && s.owners() == 2 && s.block() == 7);
  printf("test_voice_owner: the message out of the bytes OK\n");
}

// A made Rytm and wire, in frames of its own clock: a block's stem comes `late` after a message sent with it arrives (156 measured on a unit:
// voice_owner.h kLag), in USB blocks of 7 frames; a message takes 12 frames + jitter and leaves the interrupt 16 into the block
struct World {
  static constexpr int kWire = 28;      // 16 + 12
  int late;
  vo::Owners o;
  std::vector<uint8_t> at;              // the owner heard at each stem frame, from frame 0 = block 0's
  struct Ev { long t; uint8_t own; uint32_t b; };
  std::vector<Ev> q;
  uint32_t base;                        // the block counter at block 0
  std::mt19937 rng{7};
  int jitter;
  explicit World(uint32_t b0 = 5000, int j = 24, int l = 156) : late(l), base(b0), jitter(j) {}
  void change(long block, uint8_t own, int wait = 2, int extra = 0) { send((block + wait) * 32 + 16, own, block, extra); }
  void state(long block, uint8_t own, int extra = 0) { send((block + 1) * 32 + 8, own | vo::kState, block, extra); }
  void send(long t, uint8_t own, long block, int extra) { q.push_back({t + 12 + (long)(rng() % (jitter + 1)) + extra, own, (uint32_t)(base + block)}); }
  void run(long frames) {               // until this many stem frames came
    while ((long)at.size() < frames) {
      const long now = (long)at.size() + late + kWire;
      for (size_t i = 0; i < q.size();)
        if (q[i].t <= now) o.Message(q[i].own, (uint16_t)(q[i].b & 0x3FFF)), q.erase(q.begin() + (long)i);
        else ++i;
      uint8_t w[7];
      o.Frames(w, 7);
      at.insert(at.end(), w, w + 7);
    }
  }
  // the frame the heard owner changed to `own`, relative to block's first frame, looked for within 40 blocks
  long off(long block, uint8_t own) const {
    for (long f = block * 32 - 640; f < block * 32 + 1280 && f < (long)at.size(); ++f)
      if (f > 0 && at[(size_t)f] == own && at[(size_t)f - 1] != own) return f - block * 32;
    return 99999;
  }
};

static void frame_clock() {
  // CH / OH in 16ths at 200 BPM (112.5 blocks), swung, waits of 2 and 3 blocks: every switch at the hit, a little early. With hits in the blocks after
  // it a message waits longer: 4 blocks come about with the stem, 5 up to 0.7 ms into the hit
  for (uint32_t b0 : {5000u, 16300u, 0xFFFFFF80u}) {
    World w(b0);
    w.state(4, 0), w.state(80, 0), w.state(155, 0);
    std::vector<std::pair<long, uint8_t>> hits;
    long b = 300;
    for (int k = 0; k < 400; ++k, b += k & 1 ? 98 : 127) hits.push_back({b, (uint8_t)(k & 1 ? 0 : 4)}), w.change(b, k & 1 ? 0 : 4, 2 + (k * 7 % 11 < 4 ? k & 1 : 0));
    w.run(b * 32);
    long lo = 9999, hi = -9999;
    for (auto& h : hits) lo = std::min(lo, w.off(h.first, h.second)), hi = std::max(hi, w.off(h.first, h.second));
    printf("  counter from %u: the switch %ld to %ld frames from the hit's first, late %u, ahead by %d at least\n", b0, lo, hi, w.o.stats().late,
           w.o.stats().margin_min);
    CHECK(lo >= -72 && hi <= 0 && w.o.stats().changes == 400);
  }
  {
    World w;
    w.state(4, 0), w.state(80, 0), w.state(155, 0), w.change(300, 4, 5), w.change(420, 0, 5);
    w.run(500 * 32);
    CHECK(w.off(300, 4) > 0 && w.off(300, 4) <= 36 && w.off(420, 0) <= 36 && w.o.stats().late == 2);
    World x;
    x.state(4, 0), x.state(80, 0), x.state(155, 0), x.change(300, 4, 4), x.change(420, 0, 4);
    x.run(500 * 32);
    CHECK(x.off(300, 4) <= 8 && x.off(420, 0) <= 8 && x.o.stats().late == 0);   // (a 4-block wait is no fault)
  }
  // kLag against other stems: at 160 (the measured one and a bit) in time; at 100 it is too long and shows: the switch is after the hit's
  // first frame. The lag a measurement would give (the stem's less 48) puts that right; 240, the first guess, is late at 160
  auto at = [](int late, int lag) {
    World w(5000, 24, late);
    if (lag) w.o.SetLag(lag);
    w.state(4, 0), w.state(80, 0), w.state(155, 0), w.change(300, 4), w.change(420, 0);
    w.run(500 * 32);
    return std::max(w.off(300, 4), w.off(420, 0));
  };
  printf("  the switch after the hit's first frame, stem at 160: %ld, at 100: %ld (lag 52: %ld); lag 240 at 160: %ld\n", at(160, 0), at(100, 0), at(100, 52), at(160, 240));
  CHECK(at(160, 0) <= 0 && at(160, 0) >= -72 && at(100, 0) > 0 && at(100, 0) <= 8 + 24 && at(160, 240) > 60);
  CHECK(at(100, 52) <= 0);       // (52 is before a 2-block message can arrive: it is taken as it comes)
  // 30 s without a hit (the 14 bits go round twice and more), then a hit
  World w;
  w.state(4, 0), w.state(40, 0), w.change(100, 4), w.change(45100, 0), w.change(45300, 4);
  w.run(45400 * 32);
  CHECK(w.off(45100, 0) <= 0 && w.off(45100, 0) > -72 && w.off(45300, 4) <= 0 && w.off(45300, 4) > -72);
  // a first message that took 0.8 ms more than the next ones: only until the next one
  World v;
  v.state(4, 0, 40), v.change(100, 4), v.change(300, 0);
  v.run(400 * 32);
  CHECK(v.off(100, 4) <= 0 && v.off(300, 0) <= 0);
  // the message itself 10 ms late: taken when it comes, counted; the next one is on time
  World l;
  l.state(4, 0), l.state(40, 0), l.change(100, 4, 2, 480), l.change(300, 0);
  l.run(400 * 32);
  CHECK(l.off(100, 4) > 100 && l.off(100, 4) < 480 && l.off(300, 0) <= 0 && l.o.stats().late >= 1 && l.o.stats().late_max > 100);
  printf("test_voice_owner: the frame clock OK\n");
}

static void order() {
  // a change lost: the repeat 20 ms later brings it at once; the change after it is on time
  World w;
  w.state(4, 0), w.state(40, 0), w.state(130, 4), w.change(300, 0);
  w.run(400 * 32);
  const long f = w.off(100, 4);
  CHECK(f > 640 && f < 1200 && w.off(300, 0) <= 0);
  // a state read before a change and one read in the change's wait, both arriving after it: neither undoes it
  World v;
  v.state(4, 0), v.state(40, 0), v.change(100, 4), v.state(99, 0, 90), v.state(101, 0, 40), v.state(130, 4);
  v.run(200 * 32);
  CHECK(v.off(100, 4) <= 0 && v.at.back() == 4 && v.o.stats().old == 2);
  for (size_t i = 100 * 32; i < v.at.size(); ++i) CHECK(v.at[i] == 4);
  // two pairs a block apart, one message: both at the first one's block; four changes in a row keep their order
  World u;
  u.state(4, 0), u.state(40, 0), u.change(100, 5), u.change(104, 1), u.change(108, 9), u.change(112, 0);
  u.run(200 * 32);
  CHECK(u.off(100, 5) < u.off(104, 1) + 128 && u.at.back() == 0);
  // nothing known, no stems, a new stream, a new link
  vo::Owners o;
  uint8_t a[32];
  CHECK(o.Now() == vo::kNone);
  o.Frames(a, 32);
  CHECK(a[0] == vo::kNone && a[31] == vo::kNone);
  o.NewStream(), o.Message(6, 100); CHECK(o.Now() == 6);                 // no stems yet: at once
  o.Message(9, 200); CHECK(o.Now() == 9);
  o.Frames(a, 7); CHECK(a[0] == 9);
  o.Message(3, 300), o.NewStream(), o.Frames(a, 7);                      // the stream restarts with one waiting: taken
  CHECK(a[0] == 3 && o.Now() == 3);
  o.Forget(), o.Frames(a, 7); CHECK(a[0] == vo::kNone && o.Now() == vo::kNone);
  // frames that never came are counted: the switch does not move
  World g;
  g.state(4, 0), g.state(40, 0), g.change(100, 4);
  g.run(200 * 32);
  g.o.Lost(700), g.at.insert(g.at.end(), 700, 4);
  g.change(300, 0);
  g.run(400 * 32);
  CHECK(g.off(300, 0) <= 0 && g.off(300, 0) >= -72);
  // the counter jumps (a Rytm that restarted unseen): learned again
  World j;
  j.state(4, 0), j.state(40, 0), j.change(100, 4);
  j.run(200 * 32);
  j.base += 6000, j.state(210, 4), j.state(240, 4), j.change(300, 0);
  j.run(400 * 32);
  CHECK(j.off(300, 0) <= 0 && j.off(300, 0) >= -140);
  // the queue: more changes than it holds within the lag: the last one stands
  vo::Owners k;
  k.Frames(a, 32), k.SetLag(2400);
  for (int i = 0; i < 40; ++i) k.Message((uint8_t)(i & 15), (uint16_t)(100 + i));
  for (int i = 0; i < 200; ++i) k.Frames(a, 32);
  CHECK(a[31] == (39 & 15) && k.Now() == (39 & 15));
  printf("test_voice_owner: lost, late and crossing messages, restarts OK\n");
}

// ---- the sound: CH / OH alternate on stem 6, their owner by the frame; the reference has CH's part of the stem on BD's and OH's on SD's,
// with the switch's ramp made into the signal
static uint32_t g_seed = 1;
static float noise() { return (float)((int32_t)(g_seed = g_seed * 1664525u + 1013904223u) >> 8) * (0.05f / 8388608.0f); }
static mod::FxReport g_rep;
static void track(int t, int s1, int s2, int del, int rev, int pan) {
  control.send[t][0] = (uint8_t)s1, control.send[t][1] = (uint8_t)s2;
  g_rep.tr[t].del = (uint16_t)(del << 8), g_rep.tr[t].rev = (uint16_t)(rev << 8), g_rep.tr[t].pan = (uint16_t)(pan << 8);
}
static sfx::StockWords words() {
  sfx::StockWords w;
  sfx::words_from_report(g_rep, &w);
  w.dvol = w.rvol = 127, w.lev = 100;
  return w;
}
static void fresh() {
  memset(&g_rep, 0, sizeof g_rep);
  g_rep.flags = 1, g_rep.tempo = 14400;
  g_rep.fx[0] = 1 << 8, g_rep.fx[2] = 64 << 8, g_rep.fx[5] = 127 << 8, g_rep.fx[11] = 60 << 8, g_rep.fx[15] = 127 << 8;
  for (int t = 0; t < 12; ++t) track(t, 0, 0, 0, 0, 64);
  memset((void*)control.knob, 0, sizeof control.knob);
  control.knob[0][0] = kComb, control.knob[0][2] = 48, control.knob[1][0] = kChorus;
  control.silenced = 0;
}
struct Rig {
  std::unique_ptr<SendFx> fx = std::make_unique<SendFx>(48000.0f);
  std::unique_ptr<sfx::StockFx> st = std::make_unique<sfx::StockFx>();
  Rig() {
    st->Init(), st->Set(words()), st->Snap();
    float z[12][8] = {}, p[12][2];
    while (st->Clearing()) st->Process(z, p, 12);
  }
};
using Out = std::vector<std::array<float, 8>>;   // the send FX's pre and post pair, the stock pair's
static void render(Rig& r, const std::vector<std::array<float, 8>>& x, const std::vector<uint8_t>* own, Out* out, int block = 12) {
  for (size_t k = 0; k + (size_t)block <= x.size(); k += (size_t)block) {
    float s[128][8], a[128][2], b[128][2], c[128][2], d[128][2];
    for (int i = 0; i < block; ++i) memcpy(s[i], x[k + (size_t)i].data(), sizeof s[i]);
    const uint8_t* w = own ? own->data() + k : nullptr;
    r.fx->Process(s, block, a, control, b, nullptr, nullptr, w);
    r.st->Process(s, c, d, block, w);
    for (int i = 0; i < block; ++i) out->push_back({a[i][0], a[i][1], b[i][0], b[i][1], c[i][0], c[i][1], d[i][0], d[i][1]});
  }
}

static void sound() {
  const int kSwitches[] = {48007, 53407, 58750, 58775, 64200, 64330, 69600};   // 16ths at 200 BPM; one in the ramp of the one before
  for (int block : {12, 7, 32, 96}) {
    fresh();
    track(8, 0, 127, 0, 100, 20), track(9, 127, 30, 127, 0, 110);              // CH: SEND FX 2 and REV, left; OH: SEND FX 1 and DEL, right
    const int n = 96 * 800;
    std::vector<std::array<float, 8>> x((size_t)n), y((size_t)n);
    std::vector<uint8_t> own((size_t)n);
    float g = 0, from = 0, to = 0;
    int left = 0, k = 0;
    g_seed = 1;
    for (int i = 0; i < n; ++i) {
      if (k < 7 && i == kSwitches[k]) from = g, to = k & 1 ? 0.0f : 1.0f, left = vo::kRampFrames, ++k;
      if (left > 0) --left, g = to + (from - to) * (float)left / (float)vo::kRampFrames;
      own[(size_t)i] = to > 0 ? 4 : 0;
      const float s = i < 9600 ? 0.0f : noise();   // (silent until every gain is there)
      x[(size_t)i] = {}, y[(size_t)i] = {};
      x[(size_t)i][6] = s, y[(size_t)i][0] = s * (1 - g), y[(size_t)i][1] = s * g;
    }
    Out a, b;
    { Rig r; render(r, x, &own, &a, block); }
    track(0, 0, 127, 0, 100, 20), track(1, 127, 30, 127, 0, 110);
    { Rig r; render(r, y, nullptr, &b, block); }
    float peak = 0, err = 0;
    for (size_t i = 24000; i < a.size(); ++i)
      for (size_t c = 0; c < 8; ++c) peak = std::fmax(peak, std::fabs(b[i][c])), err = std::fmax(err, std::fabs(a[i][c] - b[i][c]));
    printf("  blocks of %d: the largest difference from the reference %.2g of a peak of %.3f\n", block, err, peak);
    CHECK(peak > 0.02f && err < 2e-5f);
  }
  // no click: a steady sine through ten switches has no larger step than with either track alone
  fresh();
  track(8, 30, 0, 20, 0, 64), track(9, 120, 0, 110, 0, 64);
  auto steps = [](const Out& o, size_t frm, size_t c) {
    float m = 0;
    for (size_t i = frm + 1; i < o.size(); ++i) m = std::fmax(m, std::fabs(o[i][c] - o[i - 1][c]));
    return m;
  };
  std::vector<std::array<float, 8>> x(96000);
  std::vector<uint8_t> loud(x.size(), 4), alt(x.size());
  for (size_t i = 0; i < x.size(); ++i) x[i] = {}, x[i][6] = 0.05f * std::sin(6.2831853f * 220.0f * (float)i / 48000.0f), alt[i] = i / 5400 & 1 ? 4 : 0;
  Out a, b;
  { Rig r; render(r, x, &loud, &a); }
  { Rig r; render(r, x, &alt, &b); }
  for (size_t c : {0, 4}) {
    printf("  a 220 Hz sine, channel %zu: largest step %.5f with OH, %.5f alternating\n", c, steps(a, 24000, c), steps(b, 24000, c));
    CHECK(steps(b, 24000, c) < 2.2f * steps(a, 24000, c));   // (a 0.7 ms ramp of the sine itself: no jump)
  }
  printf("test_voice_owner: the switch in the send FX and FX OFFLOAD's pair OK\n");
}

static bool eq(const Out& a, const Out& b) { return a.size() == b.size() && !memcmp(a.data(), b.data(), a.size() * sizeof a[0]); }
static void unchanged() {
  // single stems: bit for bit the same whatever the shared voices do; a shared stem with nobody known: as without the argument
  fresh();
  for (int t = 0; t < 12; ++t) track(t, 90 + t, 30 + 5 * t, 40 + 3 * t, 100 - 5 * t, 10 * t);
  std::vector<std::array<float, 8>> x(24000);
  std::vector<uint8_t> none(x.size(), vo::kNone), alt(x.size());
  g_seed = 3;
  for (size_t i = 0; i < x.size(); ++i) x[i] = {noise(), noise(), 0, noise(), noise(), 0, 0, 0}, alt[i] = i < 5000 ? vo::kNone : (uint8_t)(i / 1111 & 15);
  Out a, b;
  { Rig r; render(r, x, nullptr, &a); }
  { Rig r; render(r, x, &alt, &b); }
  CHECK(eq(a, b));
  for (auto& f : x)
    for (float& v : f) v = noise();
  a.clear(), b.clear();
  { Rig r; render(r, x, nullptr, &a); }
  { Rig r; render(r, x, &none, &b); }
  CHECK(eq(a, b));
  // known, and the fallback's own choice: the same words; then the other track, muted by the Rytm: the owner counts, not the mute
  std::vector<uint8_t> lo(48000, 0), hi(48000, 15);
  auto tail = [&](const std::vector<uint8_t>* w) {
    std::vector<std::array<float, 8>> s(48000);
    for (size_t i = 0; i < s.size(); ++i) s[i] = {}, s[i][6] = 0.05f * std::sin(6.2831853f * 220.0f * (float)i / 48000.0f);
    Out o;
    Rig r;
    r.st->Set(words());
    render(r, s, w, &o);
    double e = 0, f = 0;
    for (size_t i = 36000; i < o.size(); ++i) e += o[i][0] * o[i][0], f += o[i][4] * o[i][4];
    return std::array<float, 2>{(float)std::sqrt(e), (float)std::sqrt(f)};
  };
  auto near = [](std::array<float, 2> p, std::array<float, 2> q) { return std::fabs(p[0] - q[0]) < 1e-3f * p[0] && std::fabs(p[1] - q[1]) < 1e-3f * p[1]; };
  fresh();
  track(8, 40, 0, 40, 0, 64), track(9, 120, 0, 120, 0, 64);
  const auto unknown = tail(nullptr), ch = tail(&lo), oh = tail(&hi);
  CHECK(near(unknown, oh) && ch[0] < 0.2f * oh[0] && ch[1] < 0.2f * oh[1]);
  control.silenced = 1 << 9;                                  // OH muted: from CH's first hit on the owner says CH, as the rule does
  CHECK(near(tail(nullptr), ch) && near(tail(&lo), ch));
  CHECK(near(tail(&hi), oh));                                 // a tail (or a pad) of the muted OH: OH's own sends
  control.silenced = 0;
  printf("test_voice_owner: single stems and nobody known bit-identical, the mute rule agrees OK\n");
}

// a value of the owner that changes (a knob, a lock): the 10 ms and the 50 ms ramps as before, not the switch's
static void other_changes() {
  fresh();
  track(8, 0, 0, 0, 0, 64), track(9, 0, 0, 0, 0, 64);
  Rig r;
  std::vector<std::array<float, 8>> x(4800);
  std::vector<uint8_t> oh(x.size(), 4);
  for (auto& f : x) f = {}, f[6] = 0.05f;
  control.knob[0][0] = kFirstUser;                            // the send FX's input itself, through a user effect
  static std::vector<float> in;
  user_ready = [](int) { return true; };
  user_run = [](int, int slot, const float* s, int n, float (*)[2], const uint8_t*) { if (!slot) in.insert(in.end(), s, s + n); };
  Out o;
  render(r, x, &oh, &o);
  in.clear();
  track(9, 127, 0, 127, 0, 64);
  render(r, x, &oh, &o);
  CHECK(in[31] < 0.10f * 0.05f && in[479] > 0.55f * 0.05f && in[479] < 0.75f * 0.05f && in.back() > 0.999f * 0.05f);
  in.clear();
  std::fill(oh.begin(), oh.end(), 0);
  render(r, x, &oh, &o);                                      // CH: from the first frame, over 32
  CHECK(in[0] > 0.96f * 0.05f && in[15] < 0.51f * 0.05f && in[15] > 0.49f * 0.05f && in[31] == 0.0f && in[32] == 0.0f);
  user_ready = nullptr, user_run = nullptr;
  printf("test_voice_owner: other changes keep their ramps OK\n");
  // a link lost (or a voice routed off TRK) inside a switch's 32 frames, FX OFFLOAD: from there on the report's ramp, not the switch's
  fresh();
  track(8, 0, 0, 0, 0, 64), track(9, 0, 0, 127, 0, 64);
  for (uint8_t gone : {(uint8_t)vo::kNone, vo::Unknown(2)}) {
    std::vector<std::array<float, 8>> z(12000);
    for (size_t i = 0; i < z.size(); ++i) z[i] = {}, z[i][6] = i < 4800 ? 0.0f : 0.05f * std::sin(6.2831853f * 220.0f * (float)i / 48000.0f);
    // OH, a switch to CH at 9600, nobody known 10 frames on (OH again, the louder): against no loss of it at all
    std::vector<uint8_t> cut(z.size(), 4), whole(z.size(), 4);
    for (size_t i = 9600; i < z.size(); ++i) cut[i] = i < 9610 ? 0 : gone;
    Out p, q;
    { Rig a; render(a, z, &cut, &p); }
    { Rig a; render(a, z, &whole, &q); }
    float step = 0, most = 0;
    for (size_t i = 9000; i < p.size(); ++i) step = std::fmax(step, std::fabs(p[i][4] - p[i - 1][4])), most = std::fmax(most, std::fabs(q[i][4] - q[i - 1][4]));
    printf("  the owner lost inside a switch: largest step %.5f, %.5f without\n", step, most);
    CHECK(most > 0 && step < 1.5f * most);
  }
  // one pair switches (OH to CH) and another becomes unknown 10 frames later: the first one's switch ends on its target and stays there
  {
    fresh();
    track(8, 0, 0, 30, 0, 64), track(9, 0, 0, 127, 0, 64), track(6, 0, 0, 100, 0, 64), track(7, 0, 0, 20, 0, 64);
    std::vector<std::array<float, 8>> z(16800);
    std::vector<uint8_t> two(z.size(), 4), one(z.size(), 4);   // two: MT / HT unknown as well; one: CH / OH's switch alone. Only stem 6 sounds
    for (size_t i = 0; i < z.size(); ++i) {
      z[i] = {}, z[i][6] = i < 4800 ? 0.0f : 0.05f * std::sin(6.2831853f * 220.0f * (float)i / 48000.0f);
      if (i >= 9600) one[i] = 0, two[i] = i < 9610 ? 0 : vo::Unknown(1);
    }
    Out p, q;
    { Rig a; render(a, z, &two, &p); }
    { Rig a; render(a, z, &one, &q); }
    float err = 0, peak = 0;
    for (size_t i = 9000; i < p.size(); ++i) err = std::fmax(err, std::fabs(p[i][4] - q[i][4])), peak = std::fmax(peak, std::fabs(q[i][4]));
    printf("  another pair unknown inside a switch: the switching pair off by %.2g of %.3f at most\n", err, peak);
    CHECK(peak > 0.01f && err < 1e-5f);
  }
}

// ---- the asking side
static std::vector<std::vector<uint8_t>> g_out;
static int asks(uint8_t mode) {
  int n = 0;
  for (auto& m : g_out) n += m == std::vector<uint8_t>{0xF0, 0x7D, 0x52, 0x54, 0x5A, 0x01, 0x0F, mode, 0xF7};
  return n;
}
static void rx(std::vector<uint8_t> b) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54};
  m.insert(m.end(), b.begin(), b.end()), m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static vo::Owners g_o;
static int g_forgets = 0;
static bool g_take = true, g_measure = false;
static const mod::VoBoard kBoard = {[]() -> const vo::Owners& { return g_o; }, [] { ++g_forgets, g_o.Forget(); }, [](bool on) { g_take = on; }, [](int n) { g_o.SetLag(n); }, [](bool on) { g_measure = on; },
                                    [](uint32_t* n) -> int32_t { return *n = 0, 0; }};
static uint32_t g_ms = 1000;
static void ticks(int ms) {
  for (int i = 0; i < ms; i += 5) g_ms += 5, host_fake_time(true, (uint64_t)g_ms * 1000), mod::vo_tick(now_ms());
}
static void asking() {
  mod::vo_board = &kBoard;
  auto hello = [](uint8_t caps) { rx({0x35, 1, 2, 0, caps, 63, 2, 57}); };
  const uint32_t ccs = mod::rytm_out_stats().refused;
  g_out.clear(), ticks(3000);
  CHECK(mod::vo_state() == mod::kVoNoLink && asks(1) == 0);
  hello(127);
  CHECK(asks(1) == 1 && mod::vo_state() == mod::kVoAsking);
  ticks(490); CHECK(asks(1) == 1);
  ticks(20); CHECK(asks(1) == 2);                              // the answer lost: again
  rx({0x2D, 1, 0x10, 0x0F, 0});                                // "done" is not the message yet
  CHECK(mod::vo_state() == mod::kVoAsking);
  rx({0x2D, 1, 0x1A, 0x44, 3, 5});
  CHECK(mod::vo_state() == mod::kVoOn);
  ticks(5000); CHECK(asks(1) == 2);
  hello(127); CHECK(asks(1) == 3);                             // a hello again (a Rytm that restarted): asked again
  rx({0x2D, 1, 0x1A, 0x44, 3, 5});
  g_o.Message(0x44, 5); CHECK(g_o.Now() == 4);
  link_lost();
  CHECK(mod::vo_state() == mod::kVoNoLink && g_o.Now() == vo::kNone);   // its USB gone: the pairs by the rule
  // an older Rytm: refused, once in the log, and never the fallback of the scene / PERF / mute commands to CCs
  g_out.clear(), hello(127);
  rx({0x2D, 1, 0x10, 0x0F, 1});
  CHECK(mod::vo_state() == mod::kVoRefused && mod::rytm_out_stats().refused == ccs);
  ticks(5000); CHECK(asks(1) == 1);
  // one without the host command: never asked; one that never answers: six asks in 3 s, then one in 2 s
  g_out.clear(), hello(15), ticks(3000);
  CHECK(asks(1) == 0 && mod::vo_state() == mod::kVoNoLink);
  hello(127), ticks(10000);
  CHECK(asks(1) == mod::kVoAsks + 3 && mod::vo_state() == mod::kVoSilent);
  // the way to the Rytm shut around its hello (a failed send, pi/engine/usbmidi_merge.h: 5 s and more, and no hello after it): asked once it is open again
  for (int shut : {4500, 8000, 20000}) {
    link_lost(), hello(127), ticks(shut), g_out.clear();       // (all of these were dropped on the way)
    ticks(2000);
    CHECK(asks(1) == 1);
    rx({0x2D, 1, 0x10, 0x0F, 0}), rx({0x2D, 1, 0x1A, 0x44, 3, 5}), ticks(6000);
    CHECK(asks(1) == 1 && mod::vo_state() == mod::kVoOn);      // answered: no more
  }
  // the one ask at a hello lost while the Rytm, its switch still on, goes on telling: asked again until it answers (it stops 4 s after a hello without an ask)
  link_lost(), g_out.clear(), hello(127);
  for (int i = 0; i < 8; ++i) rx({0x2D, 1, 0x1A, (uint8_t)(i & 1 ? 0x04 : 0x00), 3, (uint8_t)(5 + i)}), ticks(100);
  CHECK(asks(1) == 2 && mod::vo_state() == mod::kVoOn);
  rx({0x2D, 1, 0x10, 0x0F, 0}), ticks(6000);
  CHECK(asks(1) == 2 && mod::vo_state() == mod::kVoOn);
  link_lost(), g_out.clear(), hello(127), rx({0x2D, 1, 0x1A, 0x44, 3, 5}), ticks(9000);
  CHECK(asks(1) == mod::kVoAsks + 3);                        // told but never answered: the same pace
  // the console
  char r[300];
  g_out.clear();
  CHECK(mod::command("voiceown=off", r, sizeof r) && asks(0) == 1 && mod::vo_state() == mod::kVoOff && strstr(r, "voiceown: off"));
  CHECK(!g_take && g_o.Now() == vo::kNone);
  rx({0x2D, 1, 0x1A, 0x44, 3, 5});                             // one in flight: still off
  CHECK(mod::vo_state() == mod::kVoOff);
  link_lost(), hello(127); CHECK(asks(1) == 0 && asks(0) == 2);   // a Rytm that was unplugged at the off, its switch still on: told again
  CHECK(mod::command("voiceown=measure", r, sizeof r) && g_measure && mod::command("voiceown=measure:off", r, sizeof r) && !g_measure);
  CHECK(mod::command("voiceown=on", r, sizeof r) && asks(1) == 1 && g_take);
  rx({0x2D, 1, 0x1A, 0x44, 3, 5}), g_o.Message(0x44, 5);
  CHECK(mod::command("voiceown=lag:300", r, sizeof r) && g_o.Lag() == 300);
  printf("  %s\n", r);
  CHECK(strstr(r, "voiceown: on RS MT OH CY") && strstr(r, "after the hit 0 (") && strstr(r, "lag 300"));
  CHECK(mod::command("voiceown=x", r, sizeof r) && strstr(r, "measure") && !mod::command("voiceownx", r, sizeof r));
  mod::vo_board = nullptr;
  printf("test_voice_owner: the asking side OK\n");
}

int main() {
  scan();
  frame_clock();
  order();
  sound();
  unchanged();
  other_changes();
  char tmpl[] = "/tmp/core_vowner_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = [](const uint8_t* d, int n) { g_out.emplace_back(d, d + n); };
  host_fake_time(true, 1000000);
  CHECK(engine_begin());
  asking();
  CHECK(system((std::string("rm -rf '") + tmpl + "'").c_str()) == 0);
  printf("test_voice_owner: OK\n");
  return 0;
}
