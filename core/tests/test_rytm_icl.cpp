// core/tests/test_rytm_icl.cpp - the Rytm's I-cache half lock, host side (core/mod/rytm_icl.h): the console sends
// 5A 01 64 <cmd> (on 1, off 0, state 4) only when asked and only with the link, the 2D 01 64 version 1 answer is decoded
// (and what is refused), a refusal (2D 01 10 64 1) is noted, the console line; and the load meter's lock flags
// (rytm_load.h kLoadLock / kLoadLockSwitch): a window with the lock switched goes to no summary, one with the lock on
// to the "+lock" summaries, which load=sum prints only once there is one.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "host/core_port.h"
#include "mod/mod.h"
#include "mod/rytm_icl.h"
#include "mod/rytm_load.h"
#include "mod/rytm_meter.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "pm_fake.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static pmfake::Rytm g_fake;
static std::vector<Msg> g_tx;
static uint64_t g_us = 1000000;
static std::string g_log;
static void sink(const char* l, int n) { g_log.append(l, n).append("\n"); }
static void rx(std::vector<uint8_t> body) {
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
static int count(int op, int arg = -1) {
  int n = 0;
  for (auto& m : g_tx)
    n += m.size() == 9 && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == op && (arg < 0 || m[7] == arg) && m[8] == 0xF7;
  return n;
}
// the frames with a table byte: 5A 01 64 <cmd> <table> (10 bytes)
static int count_table(int cmd, int table) {
  int n = 0;
  for (auto& m : g_tx)
    n += m.size() == 10 && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == mod::kOpIcl && m[7] == cmd && m[8] == table && m[9] == 0xF7;
  return n;
}
static int icl_frames() {   // every 5A 01 64 frame, with or without a table byte
  int n = 0;
  for (auto& m : g_tx) n += (m.size() == 9 || m.size() == 10) && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == mod::kOpIcl;
  return n;
}
static void put(std::vector<uint8_t>& b, uint32_t w) {
  b.push_back((uint8_t)(w >> 28 & 0x0F)), b.push_back((uint8_t)(w >> 21 & 0x7F)), b.push_back((uint8_t)(w >> 14 & 0x7F));
  b.push_back((uint8_t)(w >> 7 & 0x7F)), b.push_back((uint8_t)(w & 0x7F));
}
// an answer as 0026's icl_tick builds it
static Msg answer(uint32_t seq, uint32_t state, uint32_t applies, uint32_t offs, uint32_t cmd, uint32_t t_apply,
                  uint32_t caps = mod::kIclCapLock) {
  uint32_t w[mod::kIclWords] = {seq, caps, state, applies, offs, 74, 256, cmd, 0, t_apply, 0, 0, 0, 0};
  Msg b = {0x2D, 1, mod::kOpIcl, mod::kIclVer, (uint8_t)mod::kIclWords};
  for (uint32_t x : w) put(b, x);
  return b;
}
// a load meter window (as test_rytm_load's): 750 blocks, the mean block blk_us
constexpr uint32_t kT = 66000000;
static Msg report(uint32_t seq, uint32_t flags, uint32_t blk_us) {
  auto c = [](uint64_t us) { return (uint32_t)(us * 132u); };
  uint32_t w[mod::kLoadWords] = {seq, flags, kT, 750, 750, c((uint64_t)blk_us * 750u), c(blk_us + 20), c(667),
                                 kT / 2, 150, 10, c(50000), 1000};
  Msg b = {0x2D, 1, mod::kLinkMeter, mod::kLoadVer, (uint8_t)mod::kLoadWords};
  for (uint32_t x : w) put(b, x);
  return b;
}

static void decode() {
  Msg b = answer(5, 1, 2, 1, 1, 9240);   // 9240 counts: 70.0 us
  mod::IclAns a;
  CHECK(mod::icl_decode(b.data() + 3, (int)b.size() - 3, &a));
  CHECK(a.seq == 5 && a.caps == mod::kIclCapLock && a.state == 1 && a.applies == 2 && a.offs == 1);
  CHECK(a.tab_os == 74 && a.tab_n == 256 && a.cmd == 1 && a.t_apply == 9240 && a.spa == 0);
  CHECK(!mod::icl_decode(b.data() + 3, (int)b.size() - 4, &a));   // short
  Msg c = b;
  c[3] = 2;
  CHECK(!mod::icl_decode(c.data() + 3, (int)c.size() - 3, &a));   // another version
  c = b;
  c[4] = 13;
  CHECK(!mod::icl_decode(c.data() + 3, (int)c.size() - 3, &a));   // another word count
  printf("rytm icl: decode\n");
}

static void console() {
  char o[300];
  mod::icl_reset();
  g_tx.clear();
  run_ms(2000);
  CHECK(count(mod::kOpIcl) == 0);   // nothing unasked (off by default: the Rytm boots unlocked)
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, "icl: unknown") && !strstr(o, "nolink"));
  CHECK(count(mod::kOpIcl) == 0);   // "icl" only reads what the Rytm said
  CHECK(mod::command("icl=on", o, sizeof o) && strstr(o, "icl: asked (on)"));
  CHECK(count(mod::kOpIcl, mod::kIclOn) == 1 && count(mod::kOpIcl) == 1);
  run_ms(3000);
  CHECK(count(mod::kOpIcl) == 1);   // no lease, no repeat
  g_log.clear();
  rx(answer(1, 1, 1, 0, 1, 9240));
  CHECK(mod::icl_known() && mod::icl_last().state == 1);
  CHECK(strstr(g_log.c_str(), "icl: on applies 1 offs 0 table 74/256 apply 70.0us caps 1"));
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, "icl: on applies 1 offs 0 table 74/256 apply 70.0us"));
  CHECK(mod::command("icl=state", o, sizeof o) && count(mod::kOpIcl, mod::kIclState) == 1);
  CHECK(mod::command("icl=off", o, sizeof o) && count(mod::kOpIcl, mod::kIclOff) == 1);
  rx(answer(2, 0, 1, 1, 0, 30));
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, "icl: off applies 1 offs 1"));
  CHECK(mod::command("icl=bogus", o, sizeof o) && strstr(o, "icl | icl=on[:0|1] | icl=off | icl=state | icl=probe | icl=spa"));
  CHECK(count(mod::kOpIcl) == 3);
  // the SRAM probe: asked, then its answer (ran: both times; no: the vector)
  CHECK(mod::command("icl=probe", o, sizeof o) && count(mod::kOpIcl, mod::kIclProbe) == 1);
  {   // p_res 1, p_sram 1188 (9.0 us), p_ddr 1320 (10.0 us): words 10..12
    Msg b = {0x2D, 1, mod::kOpIcl, mod::kIclVer, (uint8_t)mod::kIclWords};
    uint32_t w[mod::kIclWords] = {9, 3, 0, 1, 1, 74, 256, 2, 1, 30, 1, 1188, 1320, 0};
    for (uint32_t x : w) put(b, x);
    rx(b);
  }
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, " probe sram 9.0us ddr 10.0us"));
  {
    Msg b = {0x2D, 1, mod::kOpIcl, mod::kIclVer, (uint8_t)mod::kIclWords};
    uint32_t w[mod::kIclWords] = {10, 3, 0, 1, 1, 74, 256, 2, 4, 30, 4 | 2 << 8, 0, 1320, 0};
    for (uint32_t x : w) put(b, x);
    rx(b);
  }
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, " probe no (vector 2) ddr 10.0us"));
  CHECK(count(mod::kOpIcl) == 4);
  // the cache-push check (cmd 3): asked, then its answer: A | B << 8 | 0x10000 (by set and way, by address); 0x20000
  // not run (the lock on). Read from A: once A's push put moveq #2 in memory, B can only be 2 or 3 (a set-and-way CPUSHL
  // reads B's address as way 0 of the same set), so A 2 is "by set and way" whatever B is; A 1 and B 3 "by address";
  // A 1 and B 1 neither; anything else cannot come from the check
  CHECK(mod::command("icl=spa", o, sizeof o) && strstr(o, "icl: asked (spa)") && count(mod::kOpIcl, mod::kIclSpa) == 1);
  const uint32_t spa_res[] = {0x10302, 0x10202, 0x10301, 0x10101, 0x10201, 0x10102, 0x20000};
  const char* spa_txt[] = {" push by set and way (set and way 2, address 3)", " push by set and way (set and way 2, address 2)",
                           " push by address (set and way 1, address 3)", " push neither (set and way 1, address 1)",
                           " push unexpected (set and way 1, address 2)", " push by set and way (set and way 2, address 1)",
                           " push not run (the lock on)"};
  const int n_spa = (int)(sizeof spa_res / sizeof spa_res[0]);
  for (int i = 0; i < n_spa; ++i) {
    Msg b = {0x2D, 1, mod::kOpIcl, mod::kIclVer, (uint8_t)mod::kIclWords};
    uint32_t w[mod::kIclWords] = {11, 7, 0, 1, 1, 74, 256, 3, spa_res[i], 30, 4 | 2 << 8, 0, 1320, spa_res[i]};
    for (uint32_t x : w) put(b, x);
    rx(b);
    CHECK(mod::icl_last().spa == spa_res[i]);
    CHECK(mod::command("icl", o, sizeof o));
    if (!strstr(o, spa_txt[i])) printf("  got: %s\n", o);
    CHECK(strstr(o, spa_txt[i]));
  }
  CHECK(count(mod::kOpIcl) == 5);
  CHECK(!mod::command("iclx", o, sizeof o));   // not ours
  // a malformed answer: logged, the last one kept
  g_log.clear();
  Msg bad = answer(3, 1, 9, 9, 1, 1);
  bad.pop_back();
  rx(bad);
  CHECK(strstr(g_log.c_str(), "icl: a malformed 2D 01 64") && mod::icl_last().applies == 1);
  // a refusal (a firmware without the lock): noted, the console says so
  g_log.clear();
  CHECK(mod::command("icl=on", o, sizeof o));
  rx({0x2D, 1, mod::kHostAck, mod::kOpIcl, 1});
  CHECK(mod::icl_refused() && strstr(g_log.c_str(), "icl: the Rytm refused icl 1 (1)"));
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, " refused"));
  rx({0x2D, 1, mod::kHostAck, mod::kOpIcl, 0});   // a 0 status is no refusal (and changes nothing)
  CHECK(mod::icl_refused());
  rx(answer(4, 0, 1, 1, 4, 0));                    // an answer clears it
  CHECK(!mod::icl_refused());
  // without the link: nothing sent
  mod::rp_link_lost();
  g_tx.clear();
  CHECK(mod::command("icl=on", o, sizeof o) && strstr(o, "icl: no Rytm link"));
  CHECK(count(mod::kOpIcl) == 0);
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  printf("rytm icl: console, answer, refusal, link\n");
}

// The run-time table choice (the second table: caps bit 3, state 2): icl=on:1 sends 5A 01 64 1 1, icl=on:0 5A 01 64 1 0,
// a plain icl=on the old one-argument frame (an older firmware sees exactly what it always did); the line shows the table
// only when the Rytm says it has the switch
static void table_switch() {
  char o[300];
  mod::icl_reset();
  g_tx.clear();
  CHECK(mod::kIclCapTable == 8);
  CHECK(mod::command("icl=on", o, sizeof o) && count(mod::kOpIcl, mod::kIclOn) == 1 && count_table(1, 0) + count_table(1, 1) == 0);
  CHECK(mod::command("icl=on:1", o, sizeof o) && strstr(o, "icl: asked (on:1)") && count_table(1, 1) == 1);   // (no answer yet: sent)
  CHECK(mod::command("icl=on:0", o, sizeof o) && count_table(1, 0) == 1);
  CHECK(icl_frames() == 3);
  CHECK(mod::command("icl=on:2", o, sizeof o) && strstr(o, "icl | icl=on[:0|1] | icl=off"));
  CHECK(mod::command("icl=on:", o, sizeof o) && strstr(o, "icl | icl=on[:0|1]") && mod::command("icl=on:11", o, sizeof o) && strstr(o, "icl | icl=on[:0|1]"));
  CHECK(icl_frames() == 3);   // (the usage lines sent nothing)
  // an answer of a Rytm with the switch: caps 9, state 2 = on with table 1, state 1 = on with table 0
  g_log.clear();
  rx(answer(1, 2, 1, 0, 1, 9240, mod::kIclCapLock | mod::kIclCapTable));
  CHECK(mod::icl_last().state == 2 && mod::icl_last().caps == 9);
  CHECK(strstr(g_log.c_str(), "icl: on applies 1 offs 0 table 74/256 apply 70.0us caps 9 tbl 1"));
  g_log.clear();
  rx(answer(2, 1, 2, 0, 1, 9240, mod::kIclCapLock | mod::kIclCapTable));
  CHECK(strstr(g_log.c_str(), "caps 9 tbl 0"));
  g_log.clear();
  rx(answer(3, 0, 2, 1, 0, 30, mod::kIclCapLock | mod::kIclCapTable | mod::kIclCapProbe));
  CHECK(strstr(g_log.c_str(), "icl: off applies 2 offs 1") && strstr(g_log.c_str(), "caps 11") && !strstr(g_log.c_str(), "tbl"));   // (off: no table)
  g_tx.clear();
  CHECK(mod::command("icl=on:1", o, sizeof o) && count_table(1, 1) == 1);   // (the switch exists: sent)
  // a Rytm without it (caps 1, the released one): the line is the old one, a table byte is refused here and sends nothing
  g_log.clear();
  rx(answer(4, 1, 1, 0, 1, 9240));
  CHECK(strstr(g_log.c_str(), "icl: on applies 1 offs 0 table 74/256 apply 70.0us caps 1") && !strstr(g_log.c_str(), "tbl"));
  g_tx.clear();
  CHECK(mod::command("icl=on:1", o, sizeof o) && strstr(o, "icl: the Rytm has no table switch") && icl_frames() == 0);
  CHECK(mod::command("icl=on:0", o, sizeof o) && strstr(o, "no table switch") && icl_frames() == 0);
  CHECK(mod::command("icl=on", o, sizeof o) && count(mod::kOpIcl, mod::kIclOn) == 1);   // (the plain form still goes)
  // " refused" stays last after the table
  rx({0x2D, 1, mod::kHostAck, mod::kOpIcl, 1});
  rx(answer(5, 2, 1, 0, 1, 9240, mod::kIclCapLock | mod::kIclCapTable));
  rx({0x2D, 1, mod::kHostAck, mod::kOpIcl, 1});
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, "caps 9 tbl 1 refused"));
  printf("rytm icl: the table choice (5A 01 64 1 <table>, state 2, caps bit 3)\n");
}

static void meter_flags() {
  char o[300];
  mod::load_reset();
  auto st = [](uint32_t fl) {
    mod::LoadWin x = mod::LoadWin();
    x.flags = fl, x.win_t = kT, x.win_blk = 750, x.r_n = 750;
    return mod::load_state(x);
  };
  CHECK(st(mod::kLoadLock) == mod::kLoadStopped && st(mod::kLoadLock | mod::kLoadPlaying) == mod::kLoadPlay);
  CHECK(st(mod::kLoadLockSwitch) == mod::kLoadNone && st(mod::kLoadLock | mod::kLoadLockSwitch) == mod::kLoadNone);
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  rx(report(1, mod::kLoadFirst, 500));
  rx(report(2, mod::kLoadPlaying, 600));
  rx(report(3, mod::kLoadPlaying, 600));
  rx(report(4, mod::kLoadPlaying | mod::kLoadLock | mod::kLoadLockSwitch, 900));   // the apply's window: none
  rx(report(5, mod::kLoadPlaying | mod::kLoadLock, 580));
  rx(report(6, mod::kLoadPlaying | mod::kLoadLockSwitch, 900));                     // the off's: none
  CHECK(mod::load_sum(mod::kLoadPlay).wins == 2 && mod::load_sum(mod::kLoadPlay).blk10 == 6000);
  CHECK(mod::load_sum(mod::kLoadPlay, true).wins == 1 && mod::load_sum(mod::kLoadPlay, true).blk10 == 5800);
  CHECK(mod::load_sum(mod::kLoadStopped, true).wins == 0);
  char l[200];
  mod::load_line(mod::load_last(), l, sizeof l);
  CHECK(strstr(l, "#6 lock-switch blk"));
  CHECK(mod::command("load", o, sizeof o));
  g_log.clear();
  CHECK(mod::command("load=sum", o, sizeof o) && strstr(o, "load sum end"));
  CHECK(strstr(g_log.c_str(), "load sum playing: n 2 blk 600.0us"));
  CHECK(strstr(g_log.c_str(), "load sum playing+lock: n 1 blk 580.0us"));
  CHECK(strstr(g_log.c_str(), "load sum stopped+lock: n 0"));
  // without a lock window: no "+lock" lines (a Rytm without the lock reads as before)
  mod::load_reset();
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  rx(report(1, mod::kLoadFirst, 500));
  rx(report(2, 0, 450));
  g_log.clear();
  CHECK(mod::command("load=sum", o, sizeof o));
  CHECK(strstr(g_log.c_str(), "load sum stopped: n 1") && !strstr(g_log.c_str(), "+lock"));
  CHECK(mod::command("load=off", o, sizeof o));
  printf("rytm icl: the load meter's lock flags\n");
}

// the meter's flag 512 (kLoadIclCaps): the Rytm's firmware has the lock for its OS. "icl" (read only) says "lockable"
// while the last window carried it, so a page can ask icl=state only of a Rytm that has the lock (a release Rytm is never
// asked, and logs no refusal); nothing is sent by itself
static void meter_caps() {
  char o[300];
  mod::load_reset();
  mod::icl_reset();
  g_tx.clear();
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, "icl: unknown") && !strstr(o, "lockable"));
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  rx(report(1, mod::kLoadFirst, 500));   // a release Rytm's meter: no 512
  rx(report(2, 0, 450));
  CHECK(mod::command("icl", o, sizeof o) && !strstr(o, "lockable"));
  rx(report(3, mod::kLoadIclCaps, 450));
  CHECK(mod::command("icl", o, sizeof o) && strstr(o, "icl: unknown lockable"));
  rx(report(4, mod::kLoadIclCaps | mod::kLoadPlaying, 600));
  CHECK(mod::load_sum(mod::kLoadPlay).wins == 1 && mod::load_sum(mod::kLoadStopped).wins == 2);   // 512 books as usual
  CHECK(count(mod::kOpIcl) == 0);   // the Pi asks nothing by itself
  rx(report(5, 0, 450));            // (another firmware now): no longer
  CHECK(mod::command("icl", o, sizeof o) && !strstr(o, "lockable"));
  CHECK(mod::command("load=off", o, sizeof o));
  printf("rytm icl: the meter's lock caps\n");
}

int main() {
  char tmpl[] = "/tmp/core_rytmicl_XXXXXX";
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
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  console();
  table_switch();
  meter_flags();
  meter_caps();
  printf("test_rytm_icl: PASS\n");
  return 0;
}
