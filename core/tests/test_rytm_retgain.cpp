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
#include "host_link.h"
#include "mod/mod.h"
#include "mod/rytm_retgain.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static std::vector<Msg> g_out;
static void out(const uint8_t* m, int n) { g_out.emplace_back(m, m + n); }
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
  // off while only asking (the Pi is still at 1): 5B 00 at once, no wait
  fresh();
  f = Fake();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_fake(f, 5);
  g_out.clear();
  mod::retgain_set(false);
  CHECK(g_out.size() == 1 && g_out[0] == b5(0) && !mod::retgain_withdrawing());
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
  CHECK(!mod::retgain_want() && g_out.size() == 1 && g_out[0] == b5(0));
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

int main() {
  char tmpl[] = "/tmp/core_retgain_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = out;
  default_off();
  on_waits_for_the_answer();
  no_answer_no_scale();
  off_hello_and_disconnect_reset();
  off_without_a_blip();
  hello_and_disconnect_paths();
  real_hello();
  mirror();
  scale_block();
  console();
  printf("test_rytm_retgain: PASS\n");
  return 0;
}
