// core/tests/test_rytm_meter.cpp - the Rytm link meter's host side (core/mod/rytm_meter.h; off until lm=on, a
// meter build on the Rytm): the 2D 01 60 decode and its refusals, the lease (5A 60 1 every second while on, 0 when off, nothing
// without the param link), a window's log line, a refusal logged once, and the test's steps: their loads (the param
// link's 04s, the page's 3A, the flood's raw 28-record 04s and its CLEAR), the first window of a step left out, and the
// table at the end; the transport on each logged window and the last 10 s's min/avg/max line.
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "host/core_port.h"
#include "mod/mod.h"
#include "mod/rytm_meter.h"
#include "mod/rytm_owner.h"
#include "mod/rytm_perf.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "pm_fake.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static pmfake::Rytm g_fake;
static std::vector<Msg> g_tx;   // everything the host sent the Rytm
static uint64_t g_us = 1000000;
static std::string g_log;
static void sink(const char* l, int n) { g_log.append(l, n).append("\n"); }
static void rx(std::vector<uint8_t> body) {   // a Rytm -> host message F0 7D 52 54 body F7
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
static void out(const uint8_t* m, int n) {
  g_tx.emplace_back(m, m + n);
  if (n >= 8 && m[4] == mod::kHostCmd && m[6] >= 4 && m[6] <= 7) {
    g_fake.take(m, n);
    for (auto& a : g_fake.answers) rx(a);
    g_fake.answers.clear();
  }
}
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us), g_fake.advance(us); }
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
static int count(int op, int arg = -1) {   // 5A <op> [arg] messages sent
  int n = 0;
  for (auto& m : g_tx)
    n += m.size() >= 9 && m[4] == mod::kHostCmd && m[6] == op && (arg < 0 || m[7] == arg);
  return n;
}
static void put(std::vector<uint8_t>& b, uint32_t w) {
  b.push_back((uint8_t)(w >> 28 & 0x0F)), b.push_back((uint8_t)(w >> 21 & 0x7F)), b.push_back((uint8_t)(w >> 14 & 0x7F));
  b.push_back((uint8_t)(w >> 7 & 0x7F)), b.push_back((uint8_t)(w & 0x7F));
}
// a window as 0026's lm_close builds it: 66 M counts over 750 blocks, idle tcb 0x419b2324 at idle_pm (tenths), render
// 51.6%, 2 tasks
static std::vector<uint8_t> report(uint32_t seq, uint32_t idle_pm, uint32_t x_calls = 0) {
  const uint32_t T = 66000000;
  uint32_t r = T / 1000 * 516, idle = T / 1000 * idle_pm;
  uint32_t w[24] = {seq, T, 750, r, 45900, 750, 0, 0, 0, 0, 0, x_calls, x_calls * 120, 10, 6600000, 0, 5, 151, 0, 0, 0, 0, 0, 2};
  std::vector<uint8_t> b = {0x2D, 1, mod::kLinkMeter, 1, (uint8_t)(24 + 3 * 2)};
  for (uint32_t x : w) put(b, x);
  // idle: its acc includes the render that hit it (the meter subtracts isr): gross = net + 0.9 x render
  put(b, 1u << 24 | 0x9b2324), put(b, idle + r / 10 * 9), put(b, r / 10 * 9);
  put(b, 2u << 24 | 0x123456), put(b, T / 50 + T / 500), put(b, T / 500);
  return b;
}

static void decode() {
  std::vector<uint8_t> b = report(7, 461);
  mod::LmWin w;
  CHECK(mod::lm_decode(b.data() + 3, (int)b.size() - 3, &w));
  CHECK(w.seq == 7 && w.win_t == 66000000 && w.win_blk == 750 && w.r_max == 45900 && w.ui_n == 10 && w.sw_n == 151);
  CHECK(w.nt == 2 && w.task[0].role == 1 && w.task[0].tcb == 0x9b2324 && w.task[1].role == 2);
  char l[300];
  mod::lm_line(w, l, sizeof l);
  CHECK(strstr(l, "#7 idle 46.1% render 51.6% (max 348us)") && strstr(l, "ui 2.0%") && strstr(l, "gap 50ms"));
  // malformed: a short count, a task count past the table, the wrong version
  CHECK(!mod::lm_decode(b.data() + 3, (int)b.size() - 4, &w));
  std::vector<uint8_t> c = b;
  c[3] = 2;
  CHECK(!mod::lm_decode(c.data() + 3, (int)c.size() - 3, &w));
  c = b;
  c[4 + 5 * 23 + 5] = 21;   // nt 21
  CHECK(!mod::lm_decode(c.data() + 3, (int)c.size() - 3, &w));
  printf("rytm meter: decode\n");
}

static void lease() {
  char o[400];
  mod::lm_reset();
  g_tx.clear();
  run_ms(3000);
  CHECK(count(mod::kOpMeter) == 0);   // off: nothing
  CHECK(mod::command("lm=on", o, sizeof o) && strstr(o, "lm: on"));
  run_ms(10);
  CHECK(count(mod::kOpMeter, 1) == 1);
  run_ms(1980);
  CHECK(count(mod::kOpMeter, 1) == 2);   // every second
  g_log.clear();
  rx(report(1, 461));
  CHECK(mod::lm_windows() == 1 && g_log.find("lm stop #1 idle 46.1%") != std::string::npos);   // the transport first
  rx({0x2D, 1, mod::kLinkMeter, 1, 3, 0});   // malformed: logged, not counted
  CHECK(mod::lm_windows() == 1 && g_log.find("malformed") != std::string::npos);
  CHECK(mod::command("lm", o, sizeof o) && strstr(o, "lm: on, 1 windows") && strstr(o, "#1 idle 46.1%"));
  // the gates' counts of a window: decoded, logged while on; a wrong length or version refused
  {
    std::vector<uint8_t> g = {0x2D, 1, mod::kLinkGates, 1, 5};
    for (uint32_t x : {1u, 3u, 0u, 0u, 6000u}) put(g, x);
    mod::LmGates d;
    CHECK(mod::lm_gates_decode(g.data() + 3, (int)g.size() - 3, &d) && d.seq == 1 && d.rin == 3 && d.idle == 6000);
    CHECK(!mod::lm_gates_decode(g.data() + 3, (int)g.size() - 4, &d));
    g_log.clear();
    rx(g);
    CHECK(g_log.find("lm   gates #1 entry 3 pm 0 pin 0 idle-skip 6000") != std::string::npos);
    CHECK(mod::lm_gates_last().idle == 6000 && mod::lm_windows() == 1);
    g[3] = 2;
    rx(g);
    CHECK(g_log.find("malformed 2D 01 61") != std::string::npos);
  }
  // a refusal (a Rytm build without the meter): logged once
  g_log.clear();
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  size_t p = g_log.find("refused 5A 60");
  CHECK(p != std::string::npos && g_log.find("refused 5A 60", p + 1) == std::string::npos);
  CHECK(mod::command("lm=off", o, sizeof o));
  CHECK(count(mod::kOpMeter, 0) == 1);
  int n = count(mod::kOpMeter, 1);
  run_ms(2500);
  CHECK(count(mod::kOpMeter, 1) == n);   // off: no lease
  CHECK(mod::command("lm=bogus", o, sizeof o) && strstr(o, "lm=test"));
  CHECK(!mod::command("lmx", o, sizeof o));
  printf("rytm meter: the lease, a window, a refusal\n");
}

// the last 10 s: a min/avg/max line every 20 windows while on, and first in "lm"
static void rolling() {
  char o[600];
  mod::lm_reset();
  CHECK(mod::command("lm", o, sizeof o) && !strstr(o, "10s"));
  CHECK(mod::command("lm=on", o, sizeof o) && strstr(o, "10 s"));
  g_log.clear();
  for (uint32_t i = 0; i < 19; ++i) rx(report(i + 1, 400 + i));
  CHECK(g_log.find("lm 10s") == std::string::npos);
  rx(report(20, 419));
  CHECK(g_log.find("lm 10s stop: idle 40.0/41.0/41.9% render 51.6/51.6/51.6% (max 348us)") != std::string::npos);
  CHECK(g_log.find("lm   ui 20.0/s gap max 50ms (min/avg/max of 20 windows)") != std::string::npos);
  CHECK(mod::command("lm", o, sizeof o) && strstr(o, "lm: on, 20 windows | 10s stop: idle 40.0/41.0/41.9%") &&
        strstr(o, " | last #20 idle 41.9%"));
  // a window more: the oldest leaves (401..420 now), no line until 20 more
  g_log.clear();
  rx(report(21, 420));
  CHECK(g_log.find("lm 10s") == std::string::npos);
  CHECK(mod::command("lm", o, sizeof o) && strstr(o, "10s stop: idle 40.1/41.1/42.0%"));
  CHECK(mod::command("lm=on", o, sizeof o) && mod::command("lm", o, sizeof o) && !strstr(o, "10s"));   // lm=on starts afresh
  CHECK(mod::command("lm=off", o, sizeof o));
  printf("rytm meter: the 10 s line\n");
}

static void test_steps() {
  char o[400];
  mod::lm_reset();
  g_tx.clear();
  CHECK(mod::command("lm=test:3", o, sizeof o) && strstr(o, "11 steps of 3 s") && strstr(o, "64 targets"));
  CHECK(mod::lm_testing() && mod::lm_step() == 0);
  CHECK(mod::command("lm=test", o, sizeof o) && strstr(o, "a test runs"));
  uint32_t seq = 0;
  size_t tx_at[12] = {};
  int st = 0;
  while (mod::lm_testing() && seq < 200) {
    for (int i = 0; i < 500; ++i) {   // (a step's first 04 goes in the tick it begins: booked to it)
      size_t was = g_tx.size();
      run_ms(1);
      if (mod::lm_step() != st && mod::lm_step() >= 0) tx_at[++st] = was;
    }
    rx(report(++seq, 400 + (uint32_t)mod::lm_step(), (uint32_t)mod::lm_step()));
  }
  CHECK(!mod::lm_testing() && st == 10);
  tx_at[11] = g_tx.size();
  auto ops = [&](int k, int op) {   // step k's 5A <op> messages, and the most records in one
    int n = 0, recs = 0;
    for (size_t i = tx_at[k]; i < tx_at[k + 1]; ++i) {
      const Msg& m = g_tx[i];
      if (m.size() >= 10 && m[4] == mod::kHostCmd && m[6] == op) ++n, recs = recs > m[9] ? recs : m[9];
    }
    return std::make_pair(n, recs);
  };
  CHECK(ops(0, mod::kOpOffset).first == 0);                // quiet
  CHECK(ops(1, mod::kOpOffset).second == 4);               // xy4
  CHECK(ops(8, mod::kOpOffset).first <= 3);                // page: lfo64's releases only
  CHECK(ops(2, mod::kOpOffset).first > 100);               // lfo1pan: the 5 ms grid's 04s
  CHECK(ops(7, mod::kOpOffset).second > ops(2, mod::kOpOffset).second);   // lfo64: more records a message
  CHECK(ops(10, mod::kOpOffset).first > 1000 && ops(10, mod::kOpOffset).second == 28);   // flood: every 2 ms, 28 each
  int open = 0;
  for (size_t i = tx_at[8]; i < tx_at[10]; ++i) open += g_tx[i].size() >= 7 && g_tx[i][4] == 0x3A;
  CHECK(open >= 2);   // page / page8: the host asked for the page (and closed it)
  // the table: 11 rows, the first window of each step left out (its idle 40.k% booked, k the step)
  CHECK(g_log.find("lm test: done") != std::string::npos && g_log.find("lm table") != std::string::npos);
  CHECK(g_log.find("lm quiet    idle 40.0%") != std::string::npos);
  CHECK(g_log.find("lm lfo64    idle 40.7%") != std::string::npos);
  CHECK(g_log.find("lm flood    idle 41.0%") != std::string::npos);
  CHECK(count(mod::kOpMeter, 0) >= 1);   // the lease let go
  g_log.clear();
  CHECK(mod::command("lm=table", o, sizeof o) && g_log.find("lm page8") != std::string::npos);
  // lm=stop mid-test: the loads released, the table logged
  CHECK(mod::command("lm=test:3", o, sizeof o));
  run_ms(7000);
  CHECK(mod::lm_step() == 2);
  g_log.clear();
  CHECK(mod::command("lm=stop", o, sizeof o) && !mod::lm_testing() && g_log.find("lm table") != std::string::npos);
  // a long step (review): 80 windows of 66 M counts past 32 bits; the row's percentages still right
  CHECK(mod::command("lm=test:60", o, sizeof o));
  for (int i = 0; i < 81; ++i) run_ms(500), rx(report(++seq, 461));
  CHECK(mod::lm_step() == 0);
  g_log.clear();
  CHECK(mod::command("lm=stop", o, sizeof o) && g_log.find("lm quiet    idle 46.1% render 51.6% (max 348us)") != std::string::npos);
  printf("rytm meter: the test's steps and table\n");
}

// the test ends as lm=stop does when the Rytm refuses the meter or the link drops; it never resumes
static void test_ends() {
  char o[400];
  mod::lm_reset();
  g_log.clear();
  CHECK(mod::command("lm=test:3", o, sizeof o) && mod::lm_testing());
  run_ms(1000);
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});   // a stock Rytm: refused
  CHECK(!mod::lm_testing() && mod::lm_step() == -1 && !mod::lm_on());
  CHECK(g_log.find("does not report the meter") != std::string::npos && g_log.find("idle-meter") == std::string::npos);
  size_t n = g_tx.size();
  run_ms(5000);
  CHECK(g_tx.size() == n);   // nothing more sent: no lease, no loads
  CHECK(mod::command("lm", o, sizeof o) && strstr(o, "REFUSED") && !strstr(o, "testing"));
  // lm=on after a refusal: a refused meter turns it off too
  CHECK(mod::command("lm=on", o, sizeof o));
  run_ms(100);
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  CHECK(!mod::lm_on());
  // the link drops mid-test: the test ends, and a reconnect does not resume it
  CHECK(mod::command("lm=test:3", o, sizeof o) && mod::lm_testing());
  run_ms(1000);
  mod::rp_link_lost();
  run_ms(20);
  CHECK(!mod::lm_testing() && mod::lm_step() == -1 && !mod::lm_on());
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  rx({0x2D, 1, 0x10, mod::kOpPerfTell, 1});   // (and the PERF macros')
  rx({0x2D, 1, 0x10, mod::kOpOwner, 1});   // (this Rytm refuses the shared voices' ask, as an older one does: it is not asked again)
  run_ms(10);
  size_t m = g_tx.size();
  run_ms(8000);
  CHECK(!mod::lm_testing() && count(mod::kOpMeter, 1) == count(mod::kOpMeter, 1) && g_tx.size() == m);
  printf("rytm meter: a test ends on a refusal and a link drop\n");
}

// the test's flood end does not CLEAR: an entry of the user's own stays on the books and is not wiped on the Rytm
static void user_entry() {
  char o[400];
  mod::lm_reset();
  mod::Tid user;   // RT7:ATK is not one of the test's targets
  CHECK(mod::parse("RT7:ATK", &user));
  mod::rp_offset(user, 10.0f);
  run_ms(300);
  int utr = 0, uw = 0;
  CHECK(mod::rytm_word(user, &utr, &uw) && mod::rp_view(utr, uw, nullptr));
  int live0 = mod::rp_live(), clear0 = count(mod::kOpClear);
  size_t at0 = g_tx.size();
  CHECK(mod::command("lm=test:3", o, sizeof o) && mod::lm_testing());
  uint32_t seq = 0;
  while (mod::lm_testing() && seq < 200) run_ms(500), rx(report(++seq, 400));
  CHECK(!mod::lm_testing());
  CHECK(count(mod::kOpClear) == clear0);   // no CLEAR, so the Rytm keeps the entry
  CHECK(mod::rp_live() == live0 && mod::rp_view(utr, uw, nullptr));
  int zeros = 0;   // the flood's own entries released: zero records, none for the user's (track 6, word of ATK)
  for (size_t i = at0; i < g_tx.size(); ++i) {
    const Msg& m = g_tx[i];
    if (m.size() > 14 && m[4] == mod::kHostCmd && m[6] == mod::kOpOffset && m[9] > 0)
      for (int r = 0; r < m[9]; ++r)
        if (m[10 + 4 * r] == utr && m[11 + 4 * r] == uw && m[12 + 4 * r] == 0 && m[13 + 4 * r] == 0) ++zeros;
  }
  CHECK(zeros == 0);
  mod::rp_release(user);
  run_ms(500);
  printf("rytm meter: the test leaves the user's entries\n");
}

static void lows() {
  char o[400];
  // lm=off sends 5A 60 0 only when the meter was on and the link is up
  mod::lm_reset();
  g_tx.clear();
  CHECK(mod::command("lm=off", o, sizeof o));
  CHECK(count(mod::kOpMeter) == 0);   // never on
  CHECK(mod::command("lm=on", o, sizeof o));
  run_ms(10);
  CHECK(count(mod::kOpMeter, 1) == 1);
  mod::rp_link_lost();
  CHECK(mod::command("lm=off", o, sizeof o));
  CHECK(count(mod::kOpMeter, 0) == 0);   // the link was down
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  // a malformed report: logged once, then once a second with the count
  mod::lm_reset();
  g_log.clear();
  for (int i = 0; i < 50; ++i) rx({0x2D, 1, mod::kLinkMeter, 1, 3, 0});
  size_t first = g_log.find("malformed 2D 01 60");
  CHECK(first != std::string::npos && g_log.find("malformed 2D 01 60", first + 1) == std::string::npos);
  run_ms(1100);
  rx({0x2D, 1, mod::kLinkMeter, 1, 3, 0});
  CHECK(g_log.find("(+49 more since)") != std::string::npos);
  // lm=test refuses with zero targets
  mod::lm_reset();
  mod::lm_test_max_targets(0);
  CHECK(mod::command("lm=test", o, sizeof o) && strstr(o, "no targets") && !mod::lm_testing());
  mod::lm_reset();
  // lm=on lets itself go after 10 minutes
  g_tx.clear();
  CHECK(mod::command("lm=on", o, sizeof o) && strstr(o, "10 minutes"));
  run_ms(10);
  CHECK(mod::lm_on());
  at(g_us + 599ull * 1000000);
  run_ms(2);
  CHECK(mod::lm_on());
  at(g_us + 2ull * 1000000);
  g_log.clear();
  run_ms(2);
  CHECK(!mod::lm_on() && g_log.find("lm=on lasts 10 minutes") != std::string::npos);
  CHECK(count(mod::kOpMeter, 0) == 1);
  printf("rytm meter: the LOWs\n");
}

int main() {
  char tmpl[] = "/tmp/core_rytmmeter_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system(("mkdir -p '" + std::string(tmpl) + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_set_log_sink(sink);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = ::out;
  mod::reset();
  g_fake.kit = 4, g_fake.us = g_us, g_fake.last_op_us = g_us;
  decode();
  {   // no param link yet: lm=test refuses
    char o[200];
    CHECK(mod::command("lm=test", o, sizeof o) && strstr(o, "no param link"));
  }
  rx({0x35, 1, 0, 40, 127});   // hello, caps 127 (bit 64: the param mod)
  rx({0x3B, 1, 4});            // kit 4
  rx({0x2D, 1, 0x10, mod::kOpPerfTell, 1});   // (this Rytm answers the asks of a hello, with a refusal: unanswered ones go on every 2 s)
  rx({0x2D, 1, 0x10, mod::kOpOwner, 1});
  run_ms(10);
  lease();
  rolling();
  test_steps();
  user_entry();
  test_ends();
  lows();
  printf("test_rytm_meter: PASS\n");
  return 0;
}
