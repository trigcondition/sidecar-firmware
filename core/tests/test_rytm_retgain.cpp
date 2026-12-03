// core/tests/test_rytm_retgain.cpp - F3b, the Pi side (core/mod/rytm_retgain.h): the Rytm's USB returns at 4x.
// The message bytes (5B 01, the ask 5B 7F, 5B 00), the wait for 5C 01, the reset on a hello and on a disconnect, no scale
// without the answer (an older mod: stock, K 6.06), and the K and the USB-out values (K 6.06 -> 1.515, out x1 -> x1/4).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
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
  CHECK(near(mod::retgain_k(), 1.515f));
  g_out.clear();
  run_ms(3000);
  CHECK(g_out.empty());   // on: nothing more sent
  char o[160];
  CHECK(mod::retgain_command("retgain", o, sizeof o) && strstr(o, "on") && strstr(o, "K 1.52") && strstr(o, "x1/4"));
  printf("retgain: 5B 01 + ask, scale 1/4 and K 1.52 only after 5C 01\n");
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

static void off_hello_and_disconnect_reset() {
  // off: stock at once, 5B 00 with the port up
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  CHECK(mod::retgain_on());
  g_out.clear();
  mod::retgain_set(false);
  stock_values();
  CHECK(g_out.size() == 1 && g_out[0] == b5(0));
  // a hello while on: stock at once, 5B 00, then (still wanted) the whole start again, and again nothing scaled until 5C
  fresh();
  mod::retgain_hello();
  mod::retgain_set(true);
  run_ms(5);
  rx5c(1);
  CHECK(mod::retgain_on());
  g_out.clear();
  mod::retgain_hello();
  stock_values();
  CHECK(g_out.size() == 1 && g_out[0] == b5(0));
  run_ms(5);
  CHECK(g_out.size() == 3 && g_out[1] == b5(1) && g_out[2] == b5(0x7F));   // 00 first, then on + ask
  stock_values();
  rx5c(1);
  CHECK(mod::retgain_on() && mod::retgain_out_scale() == 0.25f);
  // a disconnect: stock at once, nothing sent into a dead port, nothing asked until the next hello
  g_out.clear();
  link_lost();
  stock_values();
  CHECK(mod::retgain_state() == mod::kRgNoLink);
  run_ms(5000);
  CHECK(g_out.empty());
  rx5c(1);   // a late answer from a gone Rytm: not taken
  stock_values();
  mod::retgain_set(false);   // off while the port is down: stock, no 5B 00 into the dead port
  CHECK(g_out.empty());
  // off with the port never up, then on: asks only after the hello
  fresh();
  mod::retgain_set(true);
  run_ms(2000);
  CHECK(g_out.empty());
  mod::retgain_hello();
  run_ms(5);
  CHECK(count(b5(1)) == 1);
  printf("retgain: off, a hello and a disconnect put stock back at once; 5B 00 only with the port up\n");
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
  stock_values();
  CHECK(count(b5(0)) == 1);   // stock said aloud (other hello traffic goes out too)
  run_ms(5);
  CHECK(count(b5(1)) == 1 && count(b5(0x7F)) == 1);   // wanted still: asked again
  stock_values();
  rx5c(1);
  CHECK(mod::retgain_on());
  printf("retgain: the Rytm's hello message resets and asks again\n");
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
  real_hello();
  console();
  printf("test_rytm_retgain: PASS\n");
  return 0;
}
