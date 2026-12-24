// core/tests/test_rytm_cp.cpp - the offload's ask on the Rytm (core/mod/rytm_cp.h): the project's two switches and its
// excluded tracks go to the Rytm's mod as one ask (5A 01 62 <bits> <excl lo> <excl hi>) and are answered 2D 01 10 62
// <status>. Only a Rytm whose hello says it can (the capability bits) is asked. The ask is sent after every hello and on a
// change, never renewed (no lease), op 63 is never sent, a refusal is kept until the next hello.
#include <cstdio>
#include <cstring>
#include <vector>

#include "check.h"
#include "core.h"
#include "mod/mod.h"
#include "mod/rytm_cp.h"
#include "mod/rytm_out.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static std::vector<Msg> g_out;
static void out(const uint8_t* m, int n) { g_out.emplace_back(m, m + n); }
static uint64_t g_us = 1000000;
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
static std::vector<Msg> asks() {   // the 62s sent since the last call
  std::vector<Msg> v;
  for (const Msg& m : g_out)
    if (m.size() >= 8 && m[4] == mod::kHostCmd && m[6] == mod::kOpCp) v.push_back(m);
  g_out.clear();
  return v;
}
static bool is62(const Msg& m, int bits, int excl) {
  const uint8_t w[10] = {0xF0, 0x7D, 0x52, 0x54, 0x5A, 1, 0x62, (uint8_t)bits, (uint8_t)(excl & 0x7F), (uint8_t)(excl >> 7)};
  return m.size() == 11 && !memcmp(m.data(), w, 10) && m[10] == 0xF7;
}
static void ack(int status) {
  const uint8_t a[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x10, 0x62, (uint8_t)status, 0xF7};   // 2D 01 10 62 <status>
  engine_sysex(a, (int)sizeof a);
}

int main() {
  hooks.to_rytm = out;
  host_fake_time(true, g_us);
  engine_begin();
  mod::reset();

  // nothing wanted, or no mod command: nothing sent
  mod::cp_hello(true, 3);
  run_ms(2500);
  CHECK(asks().empty() && mod::cp_state() == mod::kCpOff);
  mod::cp_hello(false, 0);
  mod::cp_set(3, 0);
  run_ms(2500);
  CHECK(asks().empty() && mod::cp_state() == mod::kCpNoLink && mod::cp_want() == 3);

  // a Rytm that cannot (no capability bits: every build today): nothing sent, and the state says why
  mod::cp_hello(true, 0);
  run_ms(2500);
  CHECK(asks().empty() && mod::cp_state() == mod::kCpNeedsBuild && mod::cp_can() == 0);
  CHECK(mod::cp_needs(mod::kOffSamples) && mod::cp_needs(mod::kOffFx));
  mod::cp_set(1, 0);
  run_ms(2500);
  CHECK(asks().empty() && mod::cp_state() == mod::kCpNeedsBuild && mod::cp_needs(mod::kOffSamples) && !mod::cp_needs(mod::kOffFx));

  // a Rytm that can do both: asked at once after the hello, then never renewed (no lease)
  mod::cp_set(3, 0);
  mod::cp_hello(true, 3);
  run_ms(10);
  std::vector<Msg> v = asks();
  CHECK(v.size() == 1 && is62(v[0], 3, 0) && mod::cp_state() == mod::kCpAsking && mod::cp_on() == 0);
  ack(0);
  CHECK(mod::cp_state() == mod::kCpOn && mod::cp_on() == 3);
  run_ms(10000);
  CHECK(asks().empty() && mod::cp_state() == mod::kCpOn && mod::cp_on() == 3);   // no renew, no freshness window

  // the same ask again after every hello (the Rytm's state is gone), and asking until its answer
  mod::cp_hello(true, 3);
  CHECK(mod::cp_state() == mod::kCpAsking && mod::cp_on() == 0);
  run_ms(10);
  v = asks();
  CHECK(v.size() == 1 && is62(v[0], 3, 0));
  ack(0);

  // a change goes at once; the excluded tracks travel with it (12 bits over two 7-bit bytes)
  mod::cp_set(1, 0x0A5);
  run_ms(5);
  v = asks();
  CHECK(v.size() == 1 && is62(v[0], 1, 0x0A5));
  ack(0);
  CHECK(mod::cp_on() == 1 && mod::cp_excl() == 0x0A5);
  mod::cp_set(1, 0xA05);
  run_ms(5);
  v = asks();
  CHECK(v.size() == 1 && is62(v[0], 1, 0xA05));
  ack(0);
  mod::cp_set(1, 0xA05);   // the same again: nothing
  run_ms(50);
  CHECK(asks().empty());

  // only what the Rytm can: samples wanted and fx wanted, a Rytm with the samples bit only is asked for the samples
  mod::cp_hello(true, 1);
  mod::cp_set(3, 0);
  run_ms(5);
  v = asks();
  CHECK(v.size() == 1 && is62(v[0], 1, 0) && mod::cp_state() == mod::kCpNeedsBuild && mod::cp_needs(mod::kOffFx));
  ack(0);
  CHECK(mod::cp_on() == 1 && !mod::cp_needs(mod::kOffSamples));
  mod::cp_hello(true, 3);

  // off: one ask for 0 (the Rytm had something on), then silence; the mask goes unsent while nothing is on
  run_ms(5);
  asks();
  ack(0);
  mod::cp_set(0, 0x0FF);
  run_ms(5);
  v = asks();
  CHECK(v.size() == 1 && is62(v[0], 0, 0));
  ack(0);
  run_ms(3000);
  CHECK(asks().empty() && mod::cp_state() == mod::kCpOff && mod::cp_on() == 0);
  mod::cp_hello(true, 3);   // nothing in force after a hello: an off project asks nothing
  run_ms(3000);
  CHECK(asks().empty());

  // two asks in flight: the answers are matched in order
  mod::cp_set(1, 0);
  run_ms(5);
  mod::cp_set(3, 0);
  run_ms(5);
  v = asks();
  CHECK(v.size() == 2 && is62(v[0], 1, 0) && is62(v[1], 3, 0));
  ack(0);
  CHECK(mod::cp_on() == 1 && mod::cp_state() == mod::kCpAsking);
  ack(0);
  CHECK(mod::cp_on() == 3 && mod::cp_state() == mod::kCpOn);

  // a mod that refuses: not asked again until its next hello; the scene / macro command path is untouched
  mod::cp_set(2, 0);
  run_ms(5);
  CHECK(asks().size() == 1);
  uint32_t refused = mod::rytm_out_stats().refused;
  ack(1);
  CHECK(mod::cp_state() == mod::kCpRefused && mod::cp_on() == 0 && mod::rytm_out_stats().refused == refused);
  mod::cp_set(3, 0);
  run_ms(3000);
  CHECK(asks().empty());
  mod::cp_hello(true, 3);
  run_ms(5);
  CHECK(asks().size() == 1 && mod::cp_state() == mod::kCpAsking);

  // op 63 (the experiment's automatic gates) is never sent: not in anything above, and a console line for it is not ours
  char o[64];
  CHECK(!mod::command("cpa=1", o, sizeof o) && !mod::command("cp=1", o, sizeof o));
  run_ms(3000);
  for (const Msg& m : g_out) CHECK(!(m.size() >= 8 && m[4] == mod::kHostCmd && m[6] == 0x63));

  // a state report for /status
  mod::cp_set(3, 0x0F0);
  char js[128];
  CHECK(mod::cp_json(js, sizeof js) > 0 && strstr(js, "\"want\":3") && strstr(js, "\"can\":3") && strstr(js, "\"excl\":240"));

  // a reset: nothing wanted
  mod::reset();
  CHECK(mod::cp_want() == 0 && mod::cp_excl() == 0 && mod::cp_state() == mod::kCpOff && mod::cp_can() == 0);
  printf("rytm_cp: asked after every hello and on a change, never renewed, only what the Rytm can, a refusal kept\n");
  return 0;
}
