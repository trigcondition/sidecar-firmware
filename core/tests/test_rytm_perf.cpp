// core/tests/test_rytm_perf.cpp - the Rytm's PERF macros on the sends and the send FX (core/mod/rytm_perf.h), from the wire to fx::control:
// the sum against stock's arithmetic (its pole, its clamp after each entry), what else plays on the same target (a trig lock, a scene, a morph,
// an LFO), a kit change (begin .. end), the mute, lost messages, an older Rytm, no Rytm.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <unistd.h>

#include "check.h"
#include "core.h"
#include "engine.h"
#include "fx/send_fx.h"
#include "host_link.h"
#include "mod/mod.h"
#include "mod/rytm_out.h"
#include "mod/target.h"
#if __has_include("mod/rytm_perf.h")   // (so that this file also runs, and fails, on the engine before it)
#include "mod/rytm_perf.h"
#define HAVE_PERF 1
#endif

using namespace core;
using namespace core::mod;

static std::vector<std::vector<uint8_t>> g_out;
static int asks(uint8_t mode) {
  int n = 0;
  for (auto& m : g_out) n += m == std::vector<uint8_t>{0xF0, 0x7D, 0x52, 0x54, 0x5A, 0x01, 0x0E, mode, 0xF7};
  return n;
}
static void rx(std::vector<uint8_t> b) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54};
  m.insert(m.end(), b.begin(), b.end()), m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static uint64_t g_us = 1000000;
static std::function<void()> g_each;
static void run(int ms) {
  for (int i = 0; i < ms; ++i) {
    g_us += 1000, host_fake_time(true, g_us), mod::tick(now_us());
    if (g_each) g_each();
  }
}
static std::function<void()> g_src;
static void src_tramp(uint32_t, uint32_t) { if (g_src) g_src(); }

// ---- the Rytm's side
static void hello() { rx({0x35, 1, 2, 0, 127, 63, 2, 57}); }
static void amounts(std::vector<std::pair<int, int>> v, bool mute = false) {   // {macro 0..11, stock's word}
  int mask = 0;
  for (auto& x : v) mask |= 1 << x.first;
  std::vector<uint8_t> m = {0x2D, 1, 0x18, 0, (uint8_t)mute, (uint8_t)(mask >> 7), (uint8_t)(mask & 127)};
  for (auto& x : v) m.push_back((uint8_t)(x.second >> 8 & 127)), m.push_back((uint8_t)(x.second >> 1 & 127));
  rx(m);
}
struct D { int track, field, macro, depth; };
static void table(int kit, int num, std::vector<D> d) {
  size_t i = 0;
  do {
    const size_t k = std::min<size_t>(10, d.size() - i);
    std::vector<uint8_t> m = {0x2D, 1, 0x19, (uint8_t)kit, (uint8_t)num, (uint8_t)((i ? 0 : 1) | (i + k == d.size() ? 2 : 0)), (uint8_t)k};
    for (size_t j = i; j < i + k; ++j)
      m.push_back((uint8_t)d[j].track), m.push_back((uint8_t)(d[j].field | (d[j].depth < 0 ? 0x40 : 0))), m.push_back((uint8_t)d[j].macro),
          m.push_back((uint8_t)std::abs(d[j].depth));
    rx(m), i += k;
  } while (i < d.size());
}
static void begin(int kit, int num) { rx({0x2D, 1, 0x1B, (uint8_t)kit, (uint8_t)num, 0}); }
static void end(int kit, int num, bool mute = false) { rx({0x2D, 1, 0x1B, (uint8_t)kit, (uint8_t)num, (uint8_t)(1 | (mute ? 2 : 0))}); }
static void sends(int t, int a, int b) { rx({0x20, 1, (uint8_t)t, (uint8_t)a, (uint8_t)b}); }
static void knobs(int p2, int p3, int p4, int p5) { rx({0x20, 1, 12, 0, 0, 1, 10, (uint8_t)p2, (uint8_t)p3, (uint8_t)p4, (uint8_t)p5, 70, 71, 72, 73}); }

#ifdef HAVE_PERF
static float level(int t, int s) { return fx::control.Level(t, s); }
#else
static float level(int t, int s) { return fx::control.send[t][s]; }
#endif
static int S(int t, int s = 0) { return fx::control.send[t][s]; }
static int K(int s, int p) { return fx::control.knob[s][p]; }   // P2..P5: p 2..5

// stock's own, a block (1/1500 s) at a time: the amounts' pole, then depth x amount with its clamp after each entry
struct Stock {
  double at[12] = {};
  int to[12] = {};
  std::vector<D> d;
  double value(double v, int track, int field) const {
    for (auto& e : d)
      if (e.track == track && e.field == field) v = std::min(127.99609375, std::max(0.0, v + e.depth * at[e.macro] / 32768.0));
    return v;
  }
  void block() { for (int m = 0; m < 12; ++m) at[m] += 0.03 * (to[m] - at[m]); }
};

static void fresh() {                    // a Rytm that told kit 0 without depths, all sends and knobs 0
  mod::reset();
  mod::set_source_fn(src_tramp);
  g_src = nullptr, g_each = nullptr;
  g_us += 5000000, host_fake_time(true, g_us), mod::tick(now_us());
  link_lost();
  g_out.clear(), hello();
  rx({0x2D, 1, 0x10, 0x0E, 0});
  amounts({{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 0}, {6, 0}, {7, 0}, {8, 0}, {9, 0}, {10, 0}, {11, 0}});
  begin(0, 0);
  for (int t = 0; t < 12; ++t) sends(t, 0, 0);
  knobs(0, 0, 0, 0), end(0, 0);
  run(5);
}

static void sum() {
  fresh();
  CHECK(asks(1) == 1);
  sends(0, 20, 100), sends(3, 0, 5), knobs(10, 20, 30, 40);
  const std::vector<D> d = {{0, 0, 0, 64}, {0, 1, 0, -127}, {3, 1, 5, 30}, {12, 0, 0, 100}, {12, 4, 1, 50}, {12, 1, 1, -20}, {12, 5, 2, 127}, {12, 7, 2, 10}};
  table(0, 1, d);
  run(3);
  CHECK(S(0) == 20 && S(0, 1) == 100 && K(0, 2) == 10);   // no amount: the kit's values
  Stock st;
  st.d = d;
  // a pad: steps of the amount at 40 a second, up and down; the value against stock's own at each ms
  double worst = 0, t_blocks = 0;
  long blocks = 0;
  g_each = [&] {
    t_blocks += 1.5;
    while (blocks < (long)t_blocks) st.block(), ++blocks;
    worst = std::max(worst, std::fabs(level(0, 0) - st.value(20, 0, 0)));
    worst = std::max(worst, std::fabs(level(0, 1) - st.value(100, 0, 1)));
  };
  for (int w : {0x1000, 0x2800, 0x4800, 0x7f80, 0x7f80, 0x6000, 0x2000, 0x7f80}) amounts({{0, w}}), st.to[0] = w, run(25);
  run(400);
  printf("  against stock's arithmetic: %.2f steps off at most, at rest %d (stock %.2f), %d (%.2f)\n", worst, S(0), st.value(20, 0, 0), S(0, 1), st.value(100, 0, 1));
  CHECK(worst < 3.0);                                     // (one ms of phase between two clocks, on a full jump)
  CHECK(S(0) == (int)(st.value(20, 0, 0) + 0.5) && S(0, 1) == (int)(st.value(100, 0, 1) + 0.5) && K(0, 2) == 110);
  g_each = nullptr;
  amounts({{1, 0x4000}, {2, 0x7f00}, {5, 0x7f00}}), run(400);
  // the FX words' halves: 38 hi / lo = FX 1's P2 / P3, 39 its P4 / P5; 40, 41 FX 2's
  CHECK(K(0, 3) == 20 + 25 && K(0, 4) == 30 - 10 && K(0, 5) == 127 && K(1, 2) == 70 && K(1, 5) == 73 + 10 && S(3, 1) == 5 + 30);
  amounts({{0, 0}, {1, 0}, {2, 0}, {5, 0}}), run(500);
  CHECK(S(0) == 20 && S(0, 1) == 100 && K(0, 2) == 10 && K(0, 3) == 20 && K(0, 4) == 30 && K(0, 5) == 40 && S(3, 1) == 5);
  CHECK(!mod::find(tid(kSnd, 0, 0)) && level(0, 0) == 20.0f);   // nothing left behind
  printf("test_rytm_perf: the sum OK\n");
}

static void order() {   // stock clamps after each entry, in the list's order
  fresh();
  sends(1, 100, 0), sends(2, 100, 0);
  table(0, 2, {{1, 0, 0, 127}, {1, 0, 1, -60}, {2, 0, 1, -60}, {2, 0, 0, 127}});
  amounts({{0, 0x7f80}, {1, 0x7f80}}), run(500);
  CHECK(S(1) == 68 && S(2) == 127);
  printf("test_rytm_perf: the clamp's order OK\n");
}

static void others() {   // what else moves the same target
  fresh();
  sends(4, 30, 0);
  table(0, 3, {{4, 0, 0, 40}});
  amounts({{0, 0x7f80}}), run(500);
  CHECK(S(4) == 70);
  sends(4, 60, 0);                                        // a trig lock (or a scene) under the held pad: the base, at once
  CHECK(S(4) == 100);
  run(20); CHECK(S(4) == 100);
  sends(4, 30, 0); CHECK(S(4) == 70);
  const Tid t = tid(kSnd, 4, 0);
  g_src = [=] { mod::offset(0, t, 10, 1.0f); };           // an LFO on top
  run(5); CHECK(S(4) == 80);
  g_src = [=] { mod::offset(0, t, 10, 1.0f), mod::morph(t, 5); };   // a morph scene of this side: under both
  run(5); CHECK(S(4) == 55);
  sends(4, 90, 0); CHECK(S(4) == 55);
  g_src = nullptr, run(5); CHECK(S(4) == 127);
  sends(4, 30, 0); CHECK(S(4) == 70);
  // muted (FUNC + QUICK PERF): a jump, and a jump back with the amount as it stands
  amounts({{0, 0x7f80}}, true), run(1); CHECK(S(4) == 30);
  amounts({{0, 0x7f80}}, false), run(1); CHECK(S(4) == 70);
  mod::restore_all();                                     // a project load on this side: the amount stands, as on the Rytm
  CHECK(S(4) == 30);
  run(2); CHECK(S(4) == 70);
  char r[600];
  CHECK(mod::command("perfin", r, sizeof r) && strstr(r, "perfin: on, kit 1: 1 depths") && strstr(r, "amounts 127 0 "));
  printf("  %s\n", r);
  g_out.clear();
  CHECK(mod::command("perfin=off", r, sizeof r) && asks(0) == 1); run(2); CHECK(S(4) == 30);
  amounts({{0, 0x4000}}), run(50); CHECK(S(4) == 30);     // one in flight
  CHECK(mod::command("perfin=on", r, sizeof r) && asks(1) == 1);
  printf("test_rytm_perf: with a lock, a scene, a morph, an LFO, the mute OK\n");
}

static void fraction() {   // a slow squeeze low down: the level moves between the steps
  fresh();
  sends(5, 0, 0);
  table(0, 4, {{5, 0, 0, 4}});
  amounts({{0, 0x2000}}), run(400);
  CHECK(S(5) == 1 && level(5, 0) == 1.0f);
  amounts({{0, 0x2800}}), run(400);
  CHECK(S(5) == 1 && std::fabs(level(5, 0) - 1.25f) < 0.01f);
  fx::control.send[5][0] = 9;                             // (whoever writes the byte alone is heard)
  CHECK(level(5, 0) == 9.0f);
  printf("test_rytm_perf: the fractions OK\n");
}

static void kits() {
  fresh();
  sends(6, 10, 0), sends(7, 10, 0), sends(8, 10, 0);
  table(0, 1, {{6, 0, 0, 100}, {7, 0, 0, 50}});
  table(9, 5, {{6, 0, 0, 20}, {8, 0, 0, 30}});            // the next kit's, ahead
  amounts({{0, 0x7f80}}), run(500);
  CHECK(S(6) == 110 && S(7) == 60 && S(8) == 10);
  std::vector<int> seen;
  g_each = [&] { seen.push_back(S(6)), seen.push_back(S(7)), seen.push_back(S(8)); };
  begin(9, 5), run(2);
  sends(6, 40, 1), run(2), sends(7, 41, 2), run(2), sends(8, 42, 3), knobs(1, 2, 3, 4), run(2);
  for (size_t i = 0; i < seen.size(); i += 3) CHECK(seen[i] == 110 && seen[i + 1] == 60 && seen[i + 2] == 10);   // the old kit's, whole
  seen.clear();
  CHECK(K(0, 2) == 0);
  end(9, 5);
  CHECK(S(6) == 60 && S(7) == 41 && S(8) == 72 && S(6, 1) == 1 && K(0, 2) == 1);   // both at once, before the next tick
  run(5);
  for (size_t i = 0; i < seen.size(); i += 3) CHECK(seen[i] == 60 && seen[i + 1] == 41 && seen[i + 2] == 72);
  g_each = nullptr;
  // a kit whose table changed and did not come: its values without depths, asked for, and right when it comes
  g_out.clear();
  begin(0, 2), sends(6, 10, 0), sends(7, 10, 0), sends(8, 10, 0), end(0, 2), run(5);
  CHECK(S(6) == 10 && S(7) == 10 && S(8) == 10 && asks(4) == 0);
  run(400); CHECK(asks(4) == 1);
  table(0, 2, {{7, 0, 0, 90}});
  CHECK(S(7) == 100 || (run(1), S(7) == 100));
  run(3000); CHECK(asks(4) == 1);
  // a kit without depths: 0, no table needed
  begin(3, 0), sends(7, 33, 0), end(3, 0), run(2);
  CHECK(S(7) == 33); run(2000); CHECK(asks(4) == 1);
  // RELOAD KIT: the same kit, other depths
  begin(0, 2), sends(7, 10, 0), end(0, 2), run(2); CHECK(S(7) == 100);
  begin(0, 2), sends(7, 20, 0), table(0, 3, {{7, 0, 0, 10}}), run(3); CHECK(S(7) == 100);
  end(0, 3); CHECK(S(7) == 30);
  // the mute is the kit's: with its end
  begin(9, 5), sends(6, 40, 1), end(9, 5, true), run(2); CHECK(S(6) == 40);
  rx({0x2D, 1, 0x1B, 9, 5, 4}), run(2); CHECK(S(6) == 60);   // a state: the same kit, not muted
  // an end that got lost: 250 ms, then as if it came
  begin(0, 3), sends(7, 12, 0), run(100); CHECK(S(7) == 20 || S(7) == 41);
  run(200); CHECK(S(7) == 22);
  // an end alone (its begin lost): the values came straight, the depths now
  sends(6, 50, 1), end(9, 5), run(2); CHECK(S(6) == 70);
  // two changes of one track within a change: the newest
  begin(0, 3), sends(7, 1, 0), sends(7, 2, 0), end(0, 3); CHECK(S(7) == 12);
  // a depth turned on the panel with the amount standing: at once
  table(0, 4, {{7, 0, 0, 11}}), run(1); CHECK(S(7) == 13);
  // the last one cleared
  table(0, 0, {}), run(1); CHECK(S(7) == 2);
  // the kit that plays gets another table and its number comes first (the Rytm's UI tick names it, its next loop sends it), or the table is lost:
  // the old depths play on until the new ones are here
  begin(9, 5), sends(6, 40, 1), end(9, 5), run(2);
  CHECK(S(6) == 60);
  g_out.clear();
  rx({0x2D, 1, 0x1B, 9, 6, 4}), run(5);
  CHECK(S(6) == 60);
  end(9, 7), run(400);
  CHECK(S(6) == 60 && asks(4) == 1);
  table(9, 7, {{6, 0, 0, 30}}), run(1);
  CHECK(S(6) == 70);
  begin(0, 0), end(0, 0);
  // 48 depths come in five parts
  std::vector<D> d;
  for (int i = 0; i < 48; ++i) d.push_back({i % 12, i / 12 % 2, i % 12, i < 24 ? 1 : 2});
  table(0, 5, d), amounts({{0, 0x7f80}, {1, 0x7f80}, {2, 0x7f80}, {11, 0x7f80}}), sends(11, 0, 0), run(500);
  CHECK(S(11) == 3 && S(11, 1) == 3 && S(1) == 3);
  printf("test_rytm_perf: kit changes OK\n");
}

// A Sidecar LFO on RYTM:PERF1 and a depth of macro 1 on SFX1: the amount goes out (5A 01 03), the Rytm stores it and tells it back (2D 01 18), and that
// alone moves the send, once
static void own_macro() {
  fresh();
  sends(10, 20, 0), table(0, 9, {{10, 0, 0, 100}});
  auto keep = hooks.to_rytm;
  static int cmds;
  static std::vector<int> back;
  cmds = 0;
  hooks.to_rytm = [](const uint8_t* d, int n) {
    if (n == 10 && d[4] == 0x5A && d[6] == 3 && d[7] == 1) ++cmds, back.push_back(d[8] << 8);
  };
  double ph = 0;
  g_src = [&] { mod::offset(0, tid(kRytm, 0, 1), 60, (float)(1 + std::sin(ph += 0.0063))); };   // 0..120, one turn a second
  int lo = 127, hi = 0;
  for (int i = 0; i < 3000; ++i) {
    run(1);
    if (i % 14 == 0 && !back.empty()) amounts({{0, back.back()}}), back.clear();                // (the Rytm's gap)
    if (i > 1000) lo = std::min(lo, S(10)), hi = std::max(hi, S(10));
  }
  printf("  an LFO on RYTM:PERF1: %d commands, SFX1 moves %d..%d (base 20, depth 100)\n", cmds, lo, hi);
  CHECK(cmds > 100 && lo <= 24 && hi >= 108 && hi <= 114);   // 20 + 100 x 120 / 128 = 114: once, not twice
  g_src = nullptr;
  hooks.to_rytm = keep;
  printf("test_rytm_perf: a macro moved from here OK\n");
}

static void link() {
  fresh();
  sends(9, 10, 0), table(0, 1, {{9, 0, 0, 50}}), amounts({{0, 0x7f80}}), run(500);
  CHECK(S(9) == 60);
  // the link gone: it plays on; back (the Rytm asks nothing of it): the state again, no dip on the way
  int lo = 127;
  g_each = [&] { lo = std::min(lo, S(9)); };
  link_lost(), run(1000), hello(), run(50);
  amounts({{0, 0x7f80}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 0}, {6, 0}, {7, 0}, {8, 0}, {9, 0}, {10, 0}, {11, 0}});
  begin(0, 1), sends(9, 10, 0), end(0, 1), table(0, 1, {{9, 0, 0, 50}}), run(500);
  CHECK(lo == 60 && S(9) == 60);
  // a restart of this side with a pot that stands: the first state plays at once, no sweep up from 0
  g_each = nullptr;
  mod::reset(), mod::set_source_fn(src_tramp), hello();
  sends(9, 10, 0);
  g_us += 5000, host_fake_time(true, g_us), mod::tick(now_us());
  table(0, 1, {{9, 0, 0, 50}}), amounts({{0, 0x7f80}}), begin(0, 1), end(0, 1), run(1);
  CHECK(S(9) == 60);
  // malformed: nothing moves
  rx({0x2D, 1, 0x18, 0, 0, 0, 3, 1}), rx({0x2D, 1, 0x19, 0, 9, 3, 11, 9, 0, 0, 1}), rx({0x2D, 1, 0x1B, 0}), rx({0x2D, 1, 0x18}), run(3);
  CHECK(S(9) == 60);
  // an older Rytm: refused; its reports as ever, no command goes to the CCs for it, not asked again
  const uint32_t ccs = mod::rytm_out_stats().refused;
  link_lost(), g_out.clear(), hello(), rx({0x2D, 1, 0x10, 0x0E, 1}), run(5000);
  CHECK(asks(1) == 1 && S(9) == 10 && mod::rytm_out_stats().refused == ccs);
  sends(9, 77, 7); CHECK(S(9) == 77 && S(9, 1) == 7);
  // the one ask at a hello lost while the Rytm, its switch still on, goes on telling: asked again until it answers (it stops 4 s after a hello without an ask)
  link_lost(); g_out.clear(); hello();
  for (int i = 0; i < 8; ++i) amounts({{0, 0x1000 * (i % 7)}}), run(100);
  CHECK(asks(1) == 2 && mod::pf_state() == mod::kPfOn);
  rx({0x2D, 1, 0x10, 0x0E, 0}); amounts({{0, 0x2000}}); run(6000);
  CHECK(asks(1) == 2);
  link_lost(); g_out.clear(); hello(); amounts({{0, 0x3000}}); run(9000);
  const int slow = asks(1);                                  // never answered: six in 3 s, then one in 2 s, and no more than that
  printf("  never answered: %d asks in 9 s\n", slow);
  CHECK(slow >= 8 && slow <= 9);
  // no Rytm: no ask; one that does not answer: as above; and a Rytm without the host command: none
  link_lost(), g_out.clear(), run(3000); CHECK(asks(1) == 0);
  hello(), run(9000); CHECK(asks(1) == slow);
  link_lost(), g_out.clear(), rx({0x35, 1, 2, 0, 15, 63, 2, 57}), run(3000); CHECK(asks(1) == 0);
  printf("test_rytm_perf: the link OK\n");
}

// The Rytm 0.6.0's switch (rytm-mods 0026 rui.c prf_tick, OP_LEASE; 0029 sfu.c: a depth on SEND FX P2..P5 is taken only while it is on) and the way to it
// (pi/engine/usbmidi_merge.h: after a failed send everything for the Rytm is dropped for 5 s, then twice as long up to 60 s; the port stays up and no hello
// follows). The hello comes in while the way out is shut: the switch must come on once it is open again.
static void shut_way() {
  for (int shut : {0, 2000, 4500, 8000, 20000}) {
    fresh();
    link_lost(), run(200);
    bool on = false, open = shut == 0;
    int got = 0, ms = 0, at = -1;
    auto keep = hooks.to_rytm;
    static std::function<void(const uint8_t*, int)> way;
    static bool ack;
    ack = false;
    way = [&](const uint8_t* d, int n) {
      if (!open || n != 9 || d[4] != 0x5A || d[6] != 0x0E) return;
      ++got, ack = true;
      if (d[7] != 4) on = d[7] == 1;
    };
    hooks.to_rytm = [](const uint8_t* d, int n) { way(d, n); };
    hello();                                                 // (the ask comes with it)
    for (; ms < shut + 10000; ++ms) {
      open = ms >= shut;
      if (ack) ack = false, rx({0x2D, 1, 0x10, 0x0E, 0}), amounts({{0, 0x1000}});
      run(1);
      if (on && at < 0) at = ms;
    }
    hooks.to_rytm = keep;
    printf("  the way to the Rytm shut for %d ms after its hello: the switch on at %d ms, %d asks taken\n", shut, at, got);
    CHECK(on && at <= shut + 2000 && got == 1 && mod::pf_state() == mod::kPfOn);
  }
  printf("test_rytm_perf: the asks lost on the way OK\n");
}

// A recording of the Rytm in the emulator (rytm-mods tools/emu/prf_emu.py prfrec): QUICK PERF swept, a CC, a pad, the mute, a kit change; its messages,
// and beside them one of stock's own parameters with SFX1's base and depths, as the Rytm's audio side plays it (x 256, a sample every 1..2 blocks)
static void recorded() {
  fresh();
  std::string dir = __FILE__;
  dir = dir.substr(0, dir.rfind('/')) + "/golden/rytm_perf.txt";
  FILE* f = fopen(dir.c_str(), "r");
  CHECK(f);
  static char line[400];
  struct M { long b; std::vector<uint8_t> m; };
  std::vector<M> ms;
  std::vector<std::pair<long, float>> w;
  while (fgets(line, sizeof line, f)) {
    long b;
    char kind, hex[300];
    if (line[0] == '#' || sscanf(line, "%ld %c %299s", &b, &kind, hex) != 3) continue;
    if (kind == 'W') w.push_back({b, (float)atoi(hex) / 256.0f});
    else {
      M m{b, {}};
      for (const char* p = hex; p[0] && p[1]; p += 2) m.m.push_back((uint8_t)strtol(std::string(p, 2).c_str(), nullptr, 16));
      ms.push_back(m);
    }
  }
  fclose(f);
  CHECK(w.size() > 5000 && ms.size() > 60);
  size_t i = 0, j = 0;
  float worst = 0, rest = 0;
  int rests = 0;
  long at = 0;
  for (long t = 0; (long)(t * 1.5) < w.back().first; ++t) {
    const long b = (long)(t * 1.5);
    while (i < ms.size() && ms[i].b <= b) engine_sysex(ms[i].m.data(), (int)ms[i].m.size()), ++i;
    run(1);
    while (j + 1 < w.size() && w[j + 1].first <= b) ++j;
    if (b < 3600) continue;                               // (the recording's own start: the stock parameter has its base from BD's first hit)
    float lo = 999, hi = -999, lo2 = 999, hi2 = -999;     // stock's over the last 45 ms, and over the last 400
    for (size_t k = j + 1; k-- > 0 && w[k].first >= b - 600;) {
      if (w[k].first >= b - 68) lo = std::min(lo, w[k].second), hi = std::max(hi, w[k].second);
      lo2 = std::min(lo2, w[k].second), hi2 = std::max(hi2, w[k].second);
    }
    const float v = level(0, 0), d = std::max(0.0f, std::max(lo - v, v - hi));
    if (d > worst) worst = d, at = b;
    if (hi2 - lo2 < 0.01f) ++rests, rest = std::max(rest, std::fabs(v - lo2));
  }
  printf("  the recording: outside stock's last 45 ms by %.2f steps at most (block %ld); at rest (%d ms of it) %.3f off at most\n", worst, at, rests, rest);
  CHECK(worst < 5.0f && rests > 500 && rest < 0.05f);   // (a pad let go falls 3 steps a block at first: two blocks of reading apart)
  printf("test_rytm_perf: beside a recorded stock parameter OK\n");
}

int main() {
  char tmpl[] = "/tmp/core_rperf_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = [](const uint8_t* d, int n) { g_out.emplace_back(d, d + n); };
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  sum();
  order();
  others();
  fraction();
  kits();
  own_macro();
  shut_way();
  link();
  recorded();
  CHECK(system((std::string("rm -rf '") + tmpl + "'").c_str()) == 0);
  printf("test_rytm_perf: OK\n");
  return 0;
}
