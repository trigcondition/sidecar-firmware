// core/tests/test_rytm_retgain.cpp - F3b, the Pi side (core/mod/rytm_retgain.h): the Rytm's USB returns at 4x.
// The message bytes (5B 01, the ask 5B 7F, 5B 00), the wait for 5C 01, the reset on a hello and on a disconnect, no scale
// without the answer (an older mod: stock, scale 1), K 6.06 always (the 1/4 is the output stage's alone), the USB-out
// values (x1 -> x1/4), the output stage's block function, the switch-off without a loud blip (1/4 until the Rytm's 5C 00)
// against a fake Rytm, and usb=mirror.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "host/core_port.h"
#include "host_link.h"
#include "mod/mod.h"
#include "mod/rytm_retgain.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static std::vector<Msg> g_out;
static void out(const uint8_t* m, int n) { g_out.emplace_back(m, m + n); }
static std::string g_log;
static void sink(const char* l, int n) { g_log.append(l, n).append("\n"); }
static uint64_t g_us = 1000000;
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
static Msg b5(uint8_t v) { return {0xF0, 0x7D, 0x52, 0x54, 0x5B, v, 0xF7}; }
static void rx5c(uint8_t s) {   // the Rytm's answer, through the host's real SysEx path
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, 0x5C, s, 0xF7};
  host_sysex(m, (int)sizeof m);
}
static int count(const Msg& m) {
  int n = 0;
  for (const Msg& o : g_out) n += o == m;
  return n;
}
static int count5b() {
  int n = 0;
  for (const Msg& o : g_out) n += o.size() == 7 && o[4] == 0x5B;
  return n;
}
static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }
static void fresh() {
  mod::reset();
  at(g_us + 1000), mod::tick(now_us());
  g_out.clear();
}
static void stock_values() {
  CHECK(!mod::retgain_on());
  CHECK(mod::retgain_out_scale() == 1.0f);
  CHECK(near(mod::retgain_k(), 6.06f));
  CHECK(mod::retgain_clamp() == 1.0f);
}

static void default_off() {
  fresh();
  mod::retgain_hello();   // a hello says stock aloud, once: 5B 00 (port up), and nothing more
  CHECK(g_out.size() == 1 && g_out[0] == b5(0));
  g_out.clear();
  run_ms(3000);
  CHECK(g_out.empty());   // never asked for: no 5B 01, no ask
  stock_values();
  CHECK(mod::retgain_state() == mod::kRgOff);
  printf("retgain: off by default, nothing sent but the hello's 5B 00\n");
}

static void on_waits_for_the_answer() {
  fresh();
  mod::retgain_hello();
  g_out.clear();
  mod::retgain_set(true);
  CHECK(g_out.empty());   // set() itself sends nothing: the tick does (ordered behind the hello's 00)
  run_ms(5);
  CHECK(g_out.size() == 2 && g_out[0] == b5(1) && g_out[1] == b5(0x7F));
  stock_values();   // asked, not answered: no scale, K stock
  CHECK(mod::retgain_state() == mod::kRgAsking);
  run_ms(500);
  stock_values();
  CHECK(g_out.size() == 2);   // not repeated inside the retry time
  rx5c(1);
  CHECK(mod::retgain_on() && mod::retgain_state() == mod::kRgOn);
  CHECK(mod::retgain_out_scale() == 0.25f);
  CHECK(near(mod::retgain_k(), 6.06f) && mod::retgain_clamp() == 4.0f);   // K never carries the 1/4 (MED-1): the clamp does the headroom
  g_out.clear();
  run_ms(3000);
  CHECK(g_out.empty());   // on: nothing more sent
  char o[160];
  CHECK(mod::retgain_command("retgain", o, sizeof o) && strstr(o, "on") && strstr(o, "K 6.06") && strstr(o, "x1/4"));
  printf("retgain: 5B 01 + ask, scale 1/4 (K stays 6.06) only after 5C 01\n");
}

static void no_answer_no_scale() {
  fresh();
  mod::retgain_hello();
  g_out.clear();
  mod::retgain_set(true);
  run_ms(10000);   // an older mod: 5B swallowed, never an answer
  stock_values();
  CHECK(count(b5(1)) == mod::kRetGainTries && count(b5(0x7F)) == mod::kRetGainTries);   // retried, then given up
  CHECK(mod::retgain_state() == mod::kRgUnsupported);
  // an unasked 5C 01 (nothing sent since the start) is no answer either
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  rx5c(1);   // before the tick has asked
  stock_values();
  mod::retgain_set(false);
  g_out.clear();
  rx5c(1);   // an answer to a 5B 01 that was withdrawn: back to stock, said aloud
  stock_values();
  CHECK(g_out.size() == 1 && g_out[0] == b5(0));
  // not wanted at all: a 5C 01 changes nothing
  fresh();
  rx5c(1);
  stock_values();
  // a 5C 00 never leaves the scale up
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  CHECK(mod::retgain_on());
  rx5c(0);
  stock_values();
  printf("retgain: no scale without the 5C 01 answer; a 5C 00 puts it back\n");
}

// A fake Rytm: it applies a 5B at once (the worst case for the Pi), answers 5C after `delay` ms (or never), resets itself at
// a port down. The invariant of the fix round: once the Pi has scaled (armed), the Pi never runs at scale 1 while the Rytm is at 4x.
struct Fake {
  bool x4 = false, answers = true, armed = false;
  int delay = 40, ms = 0, bad = 0;
  std::vector<std::pair<int, int>> q;   // (due ms, state)
  void on_msg(const Msg& m) {
    if (m.size() != 7 || m[4] != 0x5B) return;
    if (m[5] == 1) x4 = true;
    if (m[5] == 0) x4 = false;
    if (answers) q.emplace_back(ms + delay, x4 ? 1 : 0);
  }
  void port_down() { x4 = false, q.clear(); }
  void step() {
    ++ms;
    if (mod::retgain_on()) armed = true;
    if (!x4) armed = false;
    for (size_t i = 0; i < q.size();)
      if (q[i].first <= ms) rx5c((uint8_t)q[i].second), q.erase(q.begin() + i);
      else ++i;
    if (armed && x4 && mod::retgain_out_scale() == 1.0f) ++bad;   // the loud blip
  }
};
static Fake* g_fake = nullptr;
static void fake_out(const uint8_t* m, int n) {
  g_out.emplace_back(m, m + n);
  if (g_fake) g_fake->on_msg(g_out.back());
}
static void run_fake(Fake& f, int ms) {
  for (int i = 0; i < ms; ++i) {
    for (int k = 0; k < 4; ++k) at(g_us + 250), mod::tick(now_us());
    f.step();
  }
}
// bring a fake Rytm to 4x with the Pi on
static void fake_on(Fake& f) {
  fresh();
  g_fake = &f;
  f = Fake();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_fake(f, 200);
  CHECK(mod::retgain_on() && f.x4 && mod::retgain_out_scale() == 0.25f);
  g_out.clear();
}

static void off_without_a_blip() {
  Fake f;
  hooks.to_rytm = fake_out;
  // off with the port up: 5B 00 + ask, the 1/4 stays until the 5C 00, then stock
  fake_on(f);
  mod::retgain_set(false);
  CHECK(g_out.size() == 2 && g_out[0] == b5(0) && g_out[1] == b5(0x7F));
  CHECK(mod::retgain_out_scale() == 0.25f && mod::retgain_withdrawing());   // not stock yet: the Rytm is at 4x until it says so
  run_fake(f, 20);
  CHECK(mod::retgain_out_scale() == 0.25f && !f.x4);   // its answer is still on the way
  run_fake(f, 100);
  stock_values();
  CHECK(!mod::retgain_withdrawing() && f.bad == 0);
  g_out.clear();
  run_fake(f, 3000);
  CHECK(g_out.empty() && f.bad == 0);   // nothing more
  // a slow answer (700 ms): still no scale-1 sample
  fake_on(f);
  f.delay = 700;
  mod::retgain_set(false);
  run_fake(f, 2000);
  stock_values();
  CHECK(f.bad == 0);
  // no answer at all (an old mod cannot be at 4x; a dead one is the case): retried, stock after the tries, logged
  fake_on(f);
  f.answers = false;
  mod::retgain_set(false);
  run_fake(f, 2500);
  CHECK(mod::retgain_out_scale() == 0.25f);   // 3 tries, 1 s apart: not yet
  CHECK(count(b5(0)) == mod::kRetGainTries && count(b5(0x7F)) == mod::kRetGainTries);
  run_fake(f, 1500);
  stock_values();
  CHECK(count5b() == 2 * mod::kRetGainTries);
  // off, on again at once, off again: the withdraw is not cut short, and nothing hot
  fake_on(f);
  mod::retgain_set(false);
  mod::retgain_set(true);   // withdrawing still: the want is kept, the asking waits for the Rytm to be at stock
  CHECK(mod::retgain_out_scale() == 0.25f);
  run_fake(f, 100);
  CHECK(f.bad == 0);
  run_fake(f, 500);
  CHECK(mod::retgain_on() && f.x4 && f.bad == 0);   // then asked again from scratch
  // off while only asking (the Pi is still at 1): 5B 00 at once, no wait (fix round F1: the silent ON's duck is down behind its
  // 5B 01, so the ask goes with the 5B 00 and the duck stays down until the 5C 00)
  fresh();
  f = Fake();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_fake(f, 5);
  g_out.clear();
  mod::retgain_set(false);
  CHECK(g_out.size() == 2 && g_out[0] == b5(0) && g_out[1] == b5(0x7F) && !mod::retgain_withdrawing());
  stock_values();
  g_fake = nullptr;
  hooks.to_rytm = out;
  printf("retgain: off keeps the 1/4 until the Rytm's 5C 00 (or the tries run out): no scale-1 sample at 4x\n");
}

static void hello_and_disconnect_paths() {
  Fake f;
  hooks.to_rytm = fake_out;
  // a hello while on, the Rytm did NOT reset (a stray hello): 5B 00 + ask first, the 1/4 stays, stock on its answer, asked again
  fake_on(f);
  mod::retgain_hello();
  CHECK(g_out.size() == 2 && g_out[0] == b5(0) && g_out[1] == b5(0x7F));
  CHECK(mod::retgain_out_scale() == 0.25f);
  run_fake(f, 10);
  CHECK(mod::retgain_out_scale() == 0.25f && f.bad == 0);
  run_fake(f, 100);   // answered: stock, then (still wanted) the whole start again, scaled only after the 5C 01
  CHECK(f.bad == 0);
  run_fake(f, 500);
  CHECK(mod::retgain_on() && f.x4 && f.bad == 0);
  CHECK(count(b5(1)) == 1 && count(b5(0)) == 1);
  // the real thing: the Rytm resets (port down), the Pi hears the disconnect: stock at once is right, nothing sent
  fake_on(f);
  f.port_down();
  g_out.clear();
  link_lost();
  stock_values();
  CHECK(mod::retgain_state() == mod::kRgNoLink && !mod::retgain_withdrawing());
  run_fake(f, 3000);
  CHECK(g_out.empty() && f.bad == 0);
  rx5c(1);   // a late answer from a gone Rytm: not taken
  stock_values();
  mod::retgain_set(false);   // off while the port is down: stock, no 5B 00 into the dead port
  CHECK(g_out.empty());
  // a disconnect in the middle of a withdraw: stock at once (the Rytm reset), nothing owed
  fake_on(f);
  mod::retgain_set(false);
  f.port_down();
  link_lost();
  stock_values();
  g_out.clear();
  run_fake(f, 3000);
  CHECK(g_out.empty() && !mod::retgain_withdrawing());
  // the Rytm's hello after the re-hello ask (it reset itself there): the same hello, the answer is 5C 00 at once
  fake_on(f);
  f.x4 = false;   // the reset on the ask
  mod::retgain_hello();
  run_fake(f, 100);
  CHECK(f.bad == 0);
  run_fake(f, 500);
  CHECK(mod::retgain_on() && f.bad == 0);
  g_fake = nullptr;
  hooks.to_rytm = out;
  printf("retgain: hello and disconnect never leave the Pi at scale 1 against a Rytm at 4x\n");
}

static void off_hello_and_disconnect_reset() {
  // off with no fake Rytm answering: stock only after the tries
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  CHECK(mod::retgain_on());
  g_out.clear();
  mod::retgain_set(false);
  CHECK(g_out.size() == 2 && g_out[0] == b5(0) && g_out[1] == b5(0x7F));
  CHECK(mod::retgain_out_scale() == 0.25f);
  rx5c(1);   // a 5C 01 while withdrawing: no scale change, no new 5B
  CHECK(mod::retgain_out_scale() == 0.25f && g_out.size() == 2);
  rx5c(0);
  stock_values();
  // a hello (direct): 5B 00 + ask, then the whole start again once the Rytm is at stock
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  g_out.clear();
  mod::retgain_hello();
  CHECK(g_out.size() == 2 && g_out[0] == b5(0) && g_out[1] == b5(0x7F) && mod::retgain_out_scale() == 0.25f);
  rx5c(0);
  stock_values();
  run_ms(5);
  CHECK(count(b5(1)) == 1);   // asked again only after the 5C 00
  // off with the port never up, then on: asks only after the hello
  fresh();
  mod::retgain_set(true);
  run_ms(2000);
  CHECK(g_out.empty());
  mod::retgain_hello();
  run_ms(5);
  CHECK(count(b5(1)) == 1);
  printf("retgain: off and hello (direct)\n");
}

static void real_hello() {   // the Rytm's own hello message (35: uptime, caps), through the engine's SysEx path
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  CHECK(mod::retgain_on());
  g_out.clear();
  const uint8_t h[] = {0xF0, 0x7D, 0x52, 0x54, 0x35, 1, 0, 40, 127, 0xF7};
  engine_sysex(h, (int)sizeof h);
  CHECK(mod::retgain_out_scale() == 0.25f);   // not stock until the Rytm says so
  CHECK(count(b5(0)) == 1 && count(b5(0x7F)) == 1);   // other hello traffic goes out too
  rx5c(0);
  stock_values();
  run_ms(5);
  CHECK(count(b5(1)) == 1);   // wanted still: asked again
  rx5c(1);
  CHECK(mod::retgain_on());
  printf("retgain: the Rytm's hello message withdraws, then asks again\n");
}

static void mirror() {
  fresh();
  mod::retgain_hello();
  mod::retgain_mirror(true);
  CHECK(!mod::retgain_set(true) && !mod::retgain_want());   // refused in usb=mirror
  CHECK(mod::retgain_state() == mod::kRgMirror);
  g_out.clear();
  run_ms(3000);
  CHECK(g_out.empty());   // never asked
  stock_values();
  char o[160];
  CHECK(mod::retgain_command("retgain=1", o, sizeof o) && !mod::retgain_want() && strstr(o, "mirror"));
  mod::retgain_mirror(false);
  CHECK(mod::retgain_set(true));
  // on, then the mode goes to mirror: dropped, with the 1/4 kept until the Rytm answers
  Fake f;
  hooks.to_rytm = fake_out;
  fake_on(f);
  mod::retgain_mirror(true);
  run_fake(f, 5);
  CHECK(!mod::retgain_want() && mod::retgain_withdrawing() && mod::retgain_out_scale() == 0.25f);
  run_fake(f, 300);
  stock_values();
  CHECK(f.bad == 0 && !f.x4);
  // on (asking only), then mirror: 5B 00, never on
  fresh();
  g_fake = nullptr;
  hooks.to_rytm = out;
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  g_out.clear();
  mod::retgain_mirror(true);
  run_ms(5);
  CHECK(!mod::retgain_want() && g_out.size() == 2 && g_out[0] == b5(0) && g_out[1] == b5(0x7F));   // (+ the ask: F1's duck)
  rx5c(1);   // the Rytm had applied the 5B 01: back to stock, said aloud again
  stock_values();
  printf("retgain: refused in usb=mirror, and a switch to mirror takes it off\n");
}

static void scale_block() {   // the output stage's scale (FillOut's), with the Rytm's channel table
  const int kF = 6, kC = 12;
  const uint8_t rytm[4] = {0, 1, 2, 3};   // post 0/1, pre 2/3 (the Rytm's USB 0..3)
  std::vector<int32_t> F(kF * kC), G;
  for (int f = 0; f < kF; ++f)
    for (int c = 0; c < kC; ++c) F[f * kC + c] = (f + 1) * 1000000 * (c % 2 ? -1 : 1) + c * 77 + 12345678;
  G = F;
  int32_t tap[kF];
  mod::retgain_scale_block(F.data(), kF, kC, rytm, 1.0f, tap);   // scale 1: bit for bit
  CHECK(F == G);
  for (int f = 0; f < kF; ++f) CHECK(tap[f] == G[f * kC]);
  mod::retgain_scale_block(F.data(), kF, kC, rytm, 0.25f, tap);
  for (int f = 0; f < kF; ++f) {
    CHECK(tap[f] == G[f * kC]);   // the capture's tap: before the 1/4 (LOW-4)
    for (int c = 0; c < kC; ++c) {
      const int32_t want = c < 4 ? (int32_t)((float)G[f * kC + c] * 0.25f) : G[f * kC + c];
      CHECK(F[f * kC + c] == want);
    }
  }
  // a table that names a channel twice (a mono device): scaled once; a channel off the end: left alone
  F = G;
  const uint8_t dup[4] = {5, 5, 7, 200};
  mod::retgain_scale_block(F.data(), kF, kC, dup, 0.25f);
  for (int f = 0; f < kF; ++f)
    for (int c = 0; c < kC; ++c) {
      const int32_t v = G[f * kC + c];
      CHECK(F[f * kC + c] == ((c == 5 || c == 7) ? (int32_t)((float)v * 0.25f) : v));
    }
  // out_scale and the block agree end to end: off 1, on 0.25
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  F = G;
  mod::retgain_scale_block(F.data(), kF, kC, rytm, mod::retgain_out_scale());
  CHECK(F[0] == (int32_t)((float)G[0] * 0.25f) && F[4] == G[4]);
  printf("retgain: the output stage's block (channels 0..3 x 1/4, the rest untouched, scale 1 bit for bit, the capture tap before)\n");
}

// ---- the duck (x4-step): the switch steps at once on a silent Pi, else fades USB 0..3 out around the 5B / 5C ----
// The output stage is run as FillOut does (retgain_scale_block, then retgain_duck_block) on 48 frames a ms (6 blocks of 8),
// a constant `amp` on channels 0..3 (POST 0/1, PRE 2/3), 0x5555 on channel 5 (not the Rytm's return: never touched). The net
// gain the listener gets is the fake Rytm's gain now times what the Pi sent kLinkFrames ago (its samples' way to the mixer).
// Checked every frame (the sim's checks, notes/research/x4-step/sim.py): never more than +1 dB, and wherever the Pi's frame is
// not ducked to 0 the Rytm's gain times the Pi's scale is within +-1 dB (the 12 dB step only behind a 0); the net gain moves at
// most kMaxStep a frame (no edge: the sim's "max step").
struct Net {
  static constexpr int kLinkFrames = 3 * 48;   // ~2-4 ms (research x4-step 1); the fake applies a 5B at once (the worst case)
  static constexpr float kMaxStep = 0.01f;     // a 5 ms fade is 1/240 a frame; the 12 dB step is 0.75 .. 3
  std::vector<float> pi_scale, pi_duck, rytm;  // a frame each
  std::vector<bool> sounding;                  // the Pi's content was there (a content edge is no gain step)
  float min_duck = 1.0f;
  int bad_level = 0, bad_step = 0, untouched_bad = 0;
  float last_net = -1.0f;
  void check_frame() {
    const size_t i = rytm.size() - 1;
    if (i < (size_t)kLinkFrames) return;
    const size_t j = i - kLinkFrames;
    const float net = rytm[i] * pi_scale[j] * pi_duck[j];
    const float lvl = rytm[i] * pi_scale[j];
    if (net > 1.122f || (pi_duck[j] > 0.0f && (lvl > 1.122f || lvl < 0.891f))) ++bad_level;
    if (sounding[j] && j && sounding[j - 1] && last_net >= 0.0f && std::fabs(net - last_net) > kMaxStep) ++bad_step;
    last_net = net;
  }
};
static int32_t g_amp = 0;   // the Pi's content on USB 0..3 (0: silent)
static Net* g_net = nullptr;
static void out_blocks(bool rytm_x4) {   // one ms of FillOut's tail
  const int kF = 8, kC = 12;
  const uint8_t rytm[4] = {0, 1, 2, 3};
  for (int b = 0; b < 6; ++b) {
    int32_t F[kF * kC] = {};
    for (int f = 0; f < kF; ++f) {
      for (int c = 0; c < 4; ++c) F[f * kC + c] = g_amp;
      F[f * kC + 5] = 0x5555;
    }
    const float sc = mod::retgain_out_scale();
    mod::retgain_scale_block(F, kF, kC, rytm, sc);
    mod::retgain_duck_block(F, kF, kC, rytm, sc);
    for (int f = 0; f < kF; ++f) {
      const float sent = g_amp ? (float)F[f * kC] / (float)g_amp : 0.0f;   // scale x duck
      const float duck = g_amp ? sent / sc : mod::retgain_duck_gain();
      if (g_net) {
        // (a silent Pi is heard nowhere: its frames count as 0)
        g_net->pi_scale.push_back(sc), g_net->pi_duck.push_back(g_amp ? duck : 0.0f), g_net->rytm.push_back(rytm_x4 ? 4.0f : 1.0f);
        g_net->sounding.push_back(g_amp != 0);
        g_net->min_duck = std::fmin(g_net->min_duck, duck);
        if (F[f * kC + 5] != 0x5555 || F[f * kC + 1] != F[f * kC] || F[f * kC + 3] != F[f * kC]) ++g_net->untouched_bad;
        g_net->check_frame();
      }
    }
  }
}
static std::vector<uint32_t> g_out_ms;   // when each message in g_out went (ms)
static void duck_out(const uint8_t* m, int n) {
  g_out_ms.push_back(now_ms());
  fake_out(m, n);
}
// ms with the engine's ticks, the output's blocks and the fake Rytm (which answers its 5C `delay` ms after a 5B)
static void run_audio(Fake& f, int ms) {
  for (int i = 0; i < ms; ++i) {
    for (int k = 0; k < 4; ++k) at(g_us + 250), mod::tick(now_us());
    out_blocks(f.x4);
    f.step();
  }
}
static uint32_t ms_of(const Msg& m) {   // when the first `m` went; 0: never
  for (size_t i = 0; i < g_out.size(); ++i)
    if (g_out[i] == m) return g_out_ms[i] ? g_out_ms[i] : 1;
  return 0;
}
static void duck_fresh(Fake& f, int32_t amp, bool on) {   // a fake Rytm, the hello through, the Pi's content `amp` for 30 ms
  fresh();
  g_log.clear();
  f = Fake();
  g_fake = &f;
  hooks.to_rytm = duck_out;
  g_out_ms.assign(g_out.size(), now_ms());
  mod::retgain_hello();
  g_amp = 0;
  run_audio(f, 30);   // (a duck left over from an earlier case comes up)
  if (on) {
    mod::retgain_set(true);
    run_audio(f, 100);
    CHECK(mod::retgain_on() && f.x4);
  }
  g_amp = amp;
  run_audio(f, 30);
  g_out.clear(), g_out_ms.clear();
}
static void duck_done() {
  g_fake = nullptr, g_net = nullptr, g_amp = 0;
  hooks.to_rytm = out;
}
static constexpr int32_t kLoud = 1 << 29;   // -12 dBFS (the sim's voice)

// Fails: the 5B goes at once on a Pi that went silent only 10 ms ago (the 12 dB step on its tail)
static void duck_silent_pi() {
  Fake f;
  Net n;
  duck_fresh(f, 0, false);
  g_net = &n;
  mod::retgain_set(true);
  run_audio(f, 1);
  CHECK(ms_of(b5(1)) && ms_of(b5(0x7F)));   // silent: at once (the first tick)
  run_audio(f, 200);
  CHECK(mod::retgain_on() && mod::retgain_duck_gain() == 1.0f && n.bad_level == 0 && n.bad_step == 0);   // (ducked behind
  // the 5B, F1: silence fading is inaudible, back up after the 5C)
  CHECK(mod::retgain_pi_quiet());
  // sound, then silence for only 10 ms: not yet quiet, the OFF ducks
  g_amp = kLoud;
  run_audio(f, 50);
  CHECK(!mod::retgain_pi_quiet());
  g_amp = 0;
  run_audio(f, 10);
  CHECK(!mod::retgain_pi_quiet());
  g_out.clear(), g_out_ms.clear();
  mod::retgain_set(false);
  run_audio(f, 1);
  CHECK(!ms_of(b5(0)));   // not at once: the fade first
  run_audio(f, 300);
  CHECK(ms_of(b5(0)) && !mod::retgain_withdrawing() && mod::retgain_out_scale() == 1.0f && mod::retgain_duck_gain() == 1.0f);
  // and 20 ms of silence: at once again
  run_audio(f, 25);
  CHECK(mod::retgain_pi_quiet());
  g_out.clear(), g_out_ms.clear();
  mod::retgain_set(true);
  run_audio(f, 1);
  CHECK(ms_of(b5(1)));
  CHECK(n.bad_level == 0 && n.bad_step == 0 && n.untouched_bad == 0);
  duck_done();
  printf("retgain: a silent Pi (20 ms) steps at once (the duck behind it, inaudible)\n");
}

// a sounding Pi: fade to 0, the 5B kDuckLeadMs later, the scale on the 5C, the fade back up kDuckHoldMs after; net gain within
// +-1 dB at every frame, no step. ON and OFF, a fast and a slow 5C. Fails: the hard step (+12 dB at ON, -12 dB at OFF)
static void duck_sounding_pi() {
  for (int delay : {1, 40, 120}) {
    for (int on = 0; on < 2; ++on) {
      Fake f;
      Net n;
      duck_fresh(f, kLoud, on == 1);
      f.delay = delay;
      g_net = &n;
      const uint32_t t0 = now_ms();
      mod::retgain_set(on == 0);   // ON from stock, OFF from 4x
      const Msg set = b5(on == 0 ? 1 : 0);
      uint32_t t_zero = 0, t_scale = 0, t_up = 0;
      const float old_scale = mod::retgain_out_scale();
      for (int i = 0; i < 400; ++i) {
        run_audio(f, 1);
        if (!t_zero && mod::retgain_duck_gain() == 0.0f) t_zero = now_ms();
        if (!t_scale && mod::retgain_out_scale() != old_scale) {
          t_scale = now_ms();
          CHECK(mod::retgain_duck_gain() == 0.0f);   // the scale steps behind the 0
        }
        if (t_scale && !t_up && mod::retgain_duck_gain() == 1.0f) t_up = now_ms();
      }
      const uint32_t t_5b = ms_of(set);
      CHECK(t_zero && t_5b && t_scale && t_up);
      CHECK(t_zero - t0 <= 7);                          // the fade: 5 ms (a tick's slack)
      CHECK(t_5b >= t_zero + mod::kDuckLeadMs);         // the 0 has reached the Rytm before the 5B
      CHECK(ms_of(b5(0x7F)) >= t_5b);                   // and the ask with it
      CHECK(t_scale + 1 >= t_5b + (uint32_t)delay);     // the 5C waited for (the fake answers within the ms it counts)
      CHECK(t_up >= t_scale + mod::kDuckHoldMs + 4 && t_up <= t_scale + mod::kDuckHoldMs + 8);   // held, then 5 ms up
      CHECK(mod::retgain_on() == (on == 0) && !mod::retgain_withdrawing());
      CHECK(n.bad_level == 0 && n.bad_step == 0 && n.untouched_bad == 0);
      CHECK(count5b() == 2);   // one 5B and one ask: no retry
      duck_done();
    }
  }
  printf("retgain: a sounding Pi ducks around the switch: 0 before the 5B, the 5C waited for, then up; net within +-1 dB\n");
}

// no 5C within kDuckCapMs: the fade comes back up at the old scale (today's step after it), the tries go on as before.
// Fails: no cap (a mute until the 3 s give-up) or no duck at all
static void duck_cap() {
  Fake f;
  duck_fresh(f, kLoud, false);
  f.answers = false;   // an older mod: never a 5C
  const uint32_t t0 = now_ms();
  mod::retgain_set(true);
  uint32_t t_zero = 0, t_back = 0;
  for (int i = 0; i < 400; ++i) {
    run_audio(f, 1);
    if (!t_zero && mod::retgain_duck_gain() == 0.0f) t_zero = now_ms();
    if (t_zero && !t_back && mod::retgain_duck_gain() == 1.0f) t_back = now_ms();
  }
  CHECK(t_zero && ms_of(b5(1)) > t_zero);
  CHECK(t_back >= t0 + mod::kDuckCapMs && t_back <= t0 + mod::kDuckCapMs + 8);   // capped, back up in 5 ms
  CHECK(mod::retgain_out_scale() == 1.0f && !mod::retgain_on());                  // at the old scale
  CHECK(g_log.find("150 ms") != std::string::npos);
  run_audio(f, 3000);   // the retries: plain (no duck), then given up
  CHECK(mod::retgain_duck_gain() == 1.0f && count(b5(1)) == mod::kRetGainTries);
  CHECK(mod::retgain_state() == mod::kRgUnsupported);
  // the output not running at all (no blocks, the fade never reaches 0): the 5B goes at the cap
  duck_fresh(f, kLoud, false);
  const uint32_t t1 = now_ms();
  mod::retgain_set(true);
  run_fake(f, 200);
  CHECK(ms_of(b5(1)) >= t1 + mod::kDuckCapMs && ms_of(b5(1)) <= t1 + mod::kDuckCapMs + 2);
  duck_done();
  printf("retgain: the duck is capped at 150 ms: back up at the old scale, the tries as before\n");
}

// ON, then OFF during the fade (nothing sent yet) and during the wait for the 5C (5B 01 out); OFF, then ON during the fade.
// No stuck mute, nothing hot. Fails: the duck stays down (or a 12 dB step)
static void duck_on_off_mid_fade() {
  for (int when : {2, 15}) {   // ms after the ON: fading out (2), waiting for the 5C (15; the 5C comes 40 ms after the 5B)
    Fake f;
    Net n;
    duck_fresh(f, kLoud, false);
    g_net = &n;
    mod::retgain_set(true);
    run_audio(f, when);
    CHECK(mod::retgain_duck_gain() < 1.0f);
    CHECK((ms_of(b5(1)) != 0) == (when == 15));
    mod::retgain_set(false);
    run_audio(f, 300);
    CHECK(mod::retgain_duck_gain() == 1.0f && mod::retgain_out_scale() == 1.0f && !mod::retgain_on() && !f.x4);
    CHECK(n.bad_level == 0 && n.bad_step == 0);
    run_audio(f, 2000);
    CHECK(mod::retgain_duck_gain() == 1.0f && !f.x4 && n.bad_level == 0);
    duck_done();
  }
  Fake f;
  Net n;
  duck_fresh(f, kLoud, true);
  g_net = &n;
  mod::retgain_set(false);
  run_audio(f, 2);
  mod::retgain_set(true);   // the withdraw goes on (as before), then the ON again: two ducks back to back
  run_audio(f, 600);
  CHECK(mod::retgain_on() && f.x4 && mod::retgain_duck_gain() == 1.0f);
  CHECK(n.bad_level == 0 && n.bad_step == 0);
  duck_done();
  printf("retgain: ON then OFF in the duck (and OFF then ON): no stuck mute, nothing hot\n");
}

// a link loss or a hello in the duck: back up, no stuck mute. Fails: the duck stays at 0
static void duck_link_loss() {
  for (int when : {2, 15}) {
    Fake f;
    duck_fresh(f, kLoud, false);
    mod::retgain_set(true);
    run_audio(f, when);
    CHECK(mod::retgain_duck_gain() < 1.0f);
    f.port_down();
    link_lost();
    run_audio(f, 20);
    CHECK(mod::retgain_duck_gain() == 1.0f && mod::retgain_state() == mod::kRgNoLink);
    run_audio(f, 2000);
    CHECK(mod::retgain_duck_gain() == 1.0f && !mod::retgain_on());
    duck_done();
  }
  for (int when : {2, 15}) {   // a hello (the Rytm reset itself): the duck ends, the start again (ducked again: still sounding)
    Fake f;
    Net n;
    duck_fresh(f, kLoud, false);
    mod::retgain_set(true);
    run_audio(f, when);
    CHECK(mod::retgain_duck_gain() < 1.0f);
    f.x4 = false;   // the reset
    g_net = &n;
    mod::retgain_hello();
    run_audio(f, 600);
    CHECK(mod::retgain_on() && f.x4 && mod::retgain_duck_gain() == 1.0f);
    CHECK(n.bad_level == 0 && n.bad_step == 0);
    duck_done();
  }
  printf("retgain: a link loss or a hello in the duck: no stuck mute\n");
}

// F1 (fix round): a silent Pi's 5B goes at once, but the duck goes down behind it: a hit that starts before the 5C (10 ms after
// the 5B, the 5C at 40) is a short gap, not the 12 dB step. ON and OFF. Fails: the hit gets +12 / -12 dB
static void duck_onset_after_silent() {
  for (int on = 0; on < 2; ++on) {
    Fake f;
    Net n;
    duck_fresh(f, 0, on == 1);
    g_net = &n;
    mod::retgain_set(on == 0);
    run_audio(f, 1);
    CHECK(ms_of(b5(on == 0 ? 1 : 0)));   // at once still
    run_audio(f, 10);
    g_amp = kLoud;   // the hit
    run_audio(f, 300);
    CHECK(mod::retgain_on() == (on == 0) && mod::retgain_duck_gain() == 1.0f);
    CHECK(n.bad_level == 0 && n.bad_step == 0);
    duck_done();
  }
  printf("retgain: a hit right after a silent step meets the duck, not the 12 dB step\n");
}
static void out_only(int ms) {   // the output runs, the control side does not (a stall): no ticks, no 5C read
  for (int i = 0; i < ms; ++i) at(g_us + 1000), out_blocks(false);
}
// F2 (fix round): the control side stalls while the duck is down (in the fade, in the wait): the output comes back up by
// itself after kDuckWatchdogFrames; when the control side runs again nothing is stuck. Fails: muted for the whole stall
static void duck_watchdog() {
  for (int when : {3, 15}) {
    Fake f;
    duck_fresh(f, kLoud, false);
    mod::retgain_set(true);
    run_audio(f, when);
    CHECK(mod::retgain_duck_gain() < 1.0f);
    int t = 0;
    while (mod::retgain_duck_gain() < 1.0f && t < 1000) out_only(1), ++t;
    CHECK(t >= 290 && t <= 300 + 10);   // ~300 ms from the down word, then 5 ms up
    out_only(200);
    CHECK(mod::retgain_duck_gain() == 1.0f);
    run_audio(f, 600);   // the control side back: its cap long past; whatever it does, nothing stays down
    CHECK(mod::retgain_duck_gain() == 1.0f);
    duck_done();
  }
  printf("retgain: the output's watchdog lifts a duck the control side has left down (a stall)\n");
}
// F8 (fix round, test gaps): the OFF's wait capped (5C 00 lost: up at the old scale 1/4, the tries as before); a switch to
// usb=mirror in an ON's duck (in the fade, in the wait): no stuck mute, the Rytm back at stock
static void duck_gaps() {
  {
    Fake f;
    duck_fresh(f, kLoud, true);
    f.answers = false;
    const uint32_t t0 = now_ms();
    mod::retgain_set(false);
    uint32_t t_zero = 0, t_back = 0;
    for (int i = 0; i < 300; ++i) {
      run_audio(f, 1);
      if (!t_zero && mod::retgain_duck_gain() == 0.0f) t_zero = now_ms();
      if (t_zero && !t_back && mod::retgain_duck_gain() == 1.0f) t_back = now_ms();
    }
    CHECK(t_zero && ms_of(b5(0)) > t_zero);
    CHECK(t_back >= t0 + mod::kDuckCapMs && t_back <= t0 + mod::kDuckCapMs + 8);
    CHECK(mod::retgain_out_scale() == 0.25f && mod::retgain_withdrawing());   // the old scale, the withdraw goes on
    run_audio(f, 3500);
    CHECK(mod::retgain_out_scale() == 1.0f && mod::retgain_duck_gain() == 1.0f && count(b5(0)) == mod::kRetGainTries);
    duck_done();
  }
  for (int when : {2, 15}) {
    Fake f;
    Net n;
    duck_fresh(f, kLoud, false);
    g_net = &n;
    mod::retgain_set(true);
    run_audio(f, when);
    CHECK(mod::retgain_duck_gain() < 1.0f);
    mod::retgain_mirror(true);
    run_audio(f, (int)mod::kDuckCapMs + 20);
    CHECK(mod::retgain_duck_gain() == 1.0f && !mod::retgain_want());
    run_audio(f, 500);
    CHECK(mod::retgain_duck_gain() == 1.0f && mod::retgain_out_scale() == 1.0f && !f.x4 && n.bad_level == 0);
    mod::retgain_mirror(false);
    duck_done();
  }
  printf("retgain: the OFF's cap and a switch to mirror in the duck: no stuck mute\n");
}

// the output's block itself: no duck = bit for bit; the ramp 5 ms; only the device's distinct return channels
static void duck_block() {
  const int kF = 8, kC = 12;
  const uint8_t dup[4] = {5, 5, 7, 200};
  mod::detail::g_duck_cmd = 1, mod::detail::g_duck_gain = 1.0f, mod::detail::g_duck_pos = mod::kDuckFadeFrames;
  std::vector<int32_t> F(kF * kC, 1 << 20), G = F;
  mod::retgain_duck_block(F.data(), kF, kC, dup, 1.0f);
  CHECK(F == G);
  mod::detail::g_duck_cmd = 2;   // seq 1, down
  F = G, mod::retgain_duck_block(F.data(), kF, kC, dup, 1.0f);
  CHECK(mod::retgain_duck_gain() > 0.99f);   // F5: an S-curve leaves its corner gently (linear: 1 - 8/240 = 0.967)
  int blocks = 1;
  while (mod::retgain_duck_gain() > 0.0f && blocks < 100) F = G, mod::retgain_duck_block(F.data(), kF, kC, dup, 1.0f), ++blocks;
  CHECK(blocks == mod::kDuckFadeFrames / kF || blocks == mod::kDuckFadeFrames / kF + 1);
  CHECK(mod::detail::g_duck_echo == 3);   // seq 1, at 0
  F = G, mod::retgain_duck_block(F.data(), kF, kC, dup, 1.0f);   // a whole block at 0
  for (int f = 0; f < kF; ++f)
    for (int c = 0; c < kC; ++c) CHECK(F[f * kC + c] == ((c == 5 || c == 7) ? 0 : G[f * kC + c]));   // 5 once, 200 off the end
  mod::detail::g_duck_cmd = 5;   // seq 2, up
  while (mod::retgain_duck_gain() < 1.0f && blocks < 200) F = G, mod::retgain_duck_block(F.data(), kF, kC, dup, 1.0f), ++blocks;
  CHECK(mod::detail::g_duck_echo == 4);
  mod::detail::g_duck_cmd = 1;
  printf("retgain: the duck's block (5 ms ramp, the distinct return channels only, bit for bit at rest)\n");
}

static void console() {
  fresh();
  char o[160];
  CHECK(mod::retgain_command("retgain", o, sizeof o) && strstr(o, "off") && strstr(o, "K 6.06") && strstr(o, "x1/1"));
  CHECK(mod::retgain_command("retgain=2", o, sizeof o) && strstr(o, "cannot"));
  CHECK(!mod::retgain_want());
  CHECK(mod::retgain_command("retgain=1", o, sizeof o) && mod::retgain_want() && strstr(o, "no link"));
  CHECK(!mod::retgain_command("retgainx", o, sizeof o));
  char j[96];
  CHECK(mod::retgain_json(j, sizeof j) > 0 && strstr(j, "\"want\":1") && strstr(j, "\"on\":0"));
  printf("retgain: console\n");
}

int main(int argc, char** argv) {
  char tmpl[] = "/tmp/core_retgain_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  host_set_log_sink(sink);
  hooks.to_rytm = out;
  if (argc > 1) {   // one duck case alone (the test-first runs)
    const std::string c = argv[1];
    if (c == "silent") duck_silent_pi();
    if (c == "sounding") duck_sounding_pi();
    if (c == "cap") duck_cap();
    if (c == "onoff") duck_on_off_mid_fade();
    if (c == "loss") duck_link_loss();
    if (c == "block") duck_block();
    if (c == "onset") duck_onset_after_silent();
    if (c == "watchdog") duck_watchdog();
    if (c == "gaps") duck_gaps();
    return 0;
  }
  default_off();
  on_waits_for_the_answer();
  no_answer_no_scale();
  off_hello_and_disconnect_reset();
  off_without_a_blip();
  hello_and_disconnect_paths();
  real_hello();
  mirror();
  scale_block();
  duck_block();
  duck_silent_pi();
  duck_sounding_pi();
  duck_cap();
  duck_on_off_mid_fade();
  duck_link_loss();
  duck_onset_after_silent();
  duck_watchdog();
  duck_gaps();
  console();
  printf("test_rytm_retgain: PASS\n");
  return 0;
}
