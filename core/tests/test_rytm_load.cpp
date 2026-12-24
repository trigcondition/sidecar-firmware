// core/tests/test_rytm_load.cpp - the Rytm's built-in load meter, host side (core/mod/rytm_load.h): the 2D 01 60
// version 2 decode and what it refuses, the lease (5A 01 60 2 every second while on, 0 when off, nothing without the
// link), a refusal (a Rytm firmware without the meter), each window sorted by state (stopped / playing / editing; the
// first window and a transport change go to none), the summary per state (mean block, longest block, longest gap, busy
// share and its peak, the UI's rate and gap), the console's lines the web page reads, and that a version 1 report
// still goes to the older meter's host.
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
#include "mod/rytm_load.h"
#include "mod/rytm_meter.h"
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
// a window as 0026's lm_close builds it: T counts over 750 blocks (132 MHz: 88000 counts a block), the mean block
// blk_us, the longest worst_us, the longest gap gap_us, busy in tenths of a percent, 10 UI ticks
constexpr uint32_t kT = 66000000;
static std::vector<uint8_t> report(uint32_t seq, uint32_t flags, uint32_t blk_us, uint32_t worst_us, uint32_t gap_us,
                                   uint32_t busy_pm, uint32_t ui_n = 10, uint32_t ui_gap_ms = 50) {
  auto c = [](uint64_t us) { return (uint32_t)(us * 132u); };   // us -> counts
  uint32_t w[mod::kLoadWords] = {seq, flags, kT, 750, 750, c((uint64_t)blk_us * 750u), c(worst_us), c(gap_us),
                                 kT / 1000 * (1000 - busy_pm), 150, ui_n, c((uint64_t)ui_gap_ms * 1000u), 1000};
  std::vector<uint8_t> b = {0x2D, 1, mod::kLinkMeter, mod::kLoadVer, (uint8_t)mod::kLoadWords};
  for (uint32_t x : w) put(b, x);
  return b;
}

static void decode() {
  std::vector<uint8_t> b = report(7, mod::kLoadPlaying, 600, 676, 677, 964);
  mod::LoadWin w;
  CHECK(mod::load_decode(b.data() + 3, (int)b.size() - 3, &w));
  CHECK(w.seq == 7 && w.flags == mod::kLoadPlaying && w.win_t == kT && w.win_blk == 750 && w.r_n == 750 && w.ui_n == 10);
  CHECK(mod::load_state(w) == mod::kLoadPlay);
  char l[200];
  mod::load_line(w, l, sizeof l);
  CHECK(strstr(l, "#7 playing blk 600.0us max 676us gap 677us busy 96.4% ui 20.0/s gap 50ms"));
  // refused: a short message, version 1, another word count
  CHECK(!mod::load_decode(b.data() + 3, (int)b.size() - 4, &w));
  std::vector<uint8_t> c = b;
  c[3] = 1;
  CHECK(!mod::load_decode(c.data() + 3, (int)c.size() - 3, &w));
  c = b;
  c[4] = 12;
  CHECK(!mod::load_decode(c.data() + 3, (int)c.size() - 3, &w));
  // the states
  auto st = [](uint32_t fl) {
    mod::LoadWin x = mod::LoadWin();
    x.flags = fl, x.win_t = kT, x.win_blk = 750, x.r_n = 750;
    return mod::load_state(x);
  };
  CHECK(st(0) == mod::kLoadStopped && st(mod::kLoadPlaying) == mod::kLoadPlay);
  CHECK(st(mod::kLoadPanel) == mod::kLoadEdit && st(mod::kLoadPanel | mod::kLoadPlaying) == mod::kLoadEdit);
  CHECK(st(mod::kLoadFirst) == mod::kLoadNone && st(mod::kLoadPlaying | mod::kLoadChanged) == mod::kLoadNone);
  CHECK(st(mod::kLoadNoVectors) == mod::kLoadNone && st(mod::kLoadNoBlocks) == mod::kLoadNone);
  printf("rytm load: decode, states\n");
}

static void lease() {
  char o[400];
  mod::load_reset();
  g_tx.clear();
  run_ms(3000);
  CHECK(count(mod::kOpMeter) == 0);   // off: nothing
  CHECK(mod::command("load", o, sizeof o) && strstr(o, "load: off w 0"));
  CHECK(mod::command("load=on", o, sizeof o) && strstr(o, "load: on for 10 minutes"));
  run_ms(10);
  CHECK(count(mod::kOpMeter, mod::kLoadMode) == 1 && count(mod::kOpMeter, 1) == 0);   // mode 2, never the old 1
  run_ms(1000);
  CHECK(count(mod::kOpMeter, mod::kLoadMode) == 2);   // every second
  run_ms(2000);
  CHECK(count(mod::kOpMeter, mod::kLoadMode) == 4);
  CHECK(mod::command("load=off", o, sizeof o) && strstr(o, "load: off"));
  CHECK(count(mod::kOpMeter, 0) == 1);
  int n = count(mod::kOpMeter, mod::kLoadMode);
  run_ms(2500);
  CHECK(count(mod::kOpMeter, mod::kLoadMode) == n);   // off: no lease
  // without the link: nothing sent, and off sends no 0
  mod::rp_link_lost();
  g_tx.clear();
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(1500);
  CHECK(count(mod::kOpMeter) == 0);
  CHECK(mod::command("load", o, sizeof o) && strstr(o, "load: on nolink"));
  CHECK(mod::command("load=off", o, sizeof o));
  CHECK(count(mod::kOpMeter) == 0);
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  // 10 minutes, then it lets go
  g_tx.clear();
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  at(g_us + 599ull * 1000000);
  run_ms(2);
  CHECK(mod::load_on());
  at(g_us + 2ull * 1000000);
  g_log.clear();
  run_ms(2);
  CHECK(!mod::load_on() && g_log.find("load=on lasts 10 minutes") != std::string::npos);
  CHECK(count(mod::kOpMeter, 0) == 1);
  printf("rytm load: the lease\n");
}

static void refusal() {
  char o[400];
  mod::load_reset();
  mod::lm_reset();
  g_tx.clear(), g_log.clear();
  // a refusal while nobody asks is nobody's
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  CHECK(!mod::load_refused() && g_log.find("refused") == std::string::npos);
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});   // a Rytm firmware without the meter
  CHECK(mod::load_refused() && !mod::load_on());
  CHECK(g_log.find("load: the Rytm refused the meter (1): its firmware has no load meter") != std::string::npos);
  CHECK(g_log.find("lm:") == std::string::npos);   // the older meter's host was not asking: it says nothing
  int n = count(mod::kOpMeter, mod::kLoadMode);
  run_ms(2500);
  CHECK(count(mod::kOpMeter, mod::kLoadMode) == n && count(mod::kOpMeter, 0) == 0);   // nothing more asked, no off either
  CHECK(mod::command("load", o, sizeof o) && strstr(o, "load: off refused"));
  // load=on tries again
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  CHECK(!mod::load_refused() && count(mod::kOpMeter, mod::kLoadMode) == n + 1);
  CHECK(mod::command("load=off", o, sizeof o));
  printf("rytm load: a refusal\n");
}

static void summary() {
  char o[400];
  mod::load_reset();
  g_log.clear();
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  auto send = [](std::vector<uint8_t> b) { rx(b); };
  send(report(0, mod::kLoadFirst, 900, 900, 900, 990));                       // first: in no summary
  send(report(1, 0, 440, 510, 669, 700));                                     // stopped
  send(report(2, 0, 442, 520, 671, 720));
  send(report(3, mod::kLoadPlaying | mod::kLoadChanged | mod::kLoadPanel, 999, 999, 999, 999));   // PLAY's window: none
  send(report(4, mod::kLoadPlaying, 600, 676, 677, 964, 10, 51));             // playing
  send(report(5, mod::kLoadPlaying, 602, 690, 1340, 970, 9, 84));             // (a late block: the gap two blocks)
  send(report(6, mod::kLoadPlaying, 604, 660, 670, 960));
  send(report(7, mod::kLoadPlaying | mod::kLoadPanel, 620, 700, 680, 999, 4, 310));   // editing while playing
  send(report(8, mod::kLoadPanel, 450, 530, 670, 800));                       // editing while stopped
  CHECK(mod::load_windows() == 9 && mod::load_last().seq == 8);
  mod::LoadSum s = mod::load_sum(mod::kLoadStopped), p = mod::load_sum(mod::kLoadPlay), e = mod::load_sum(mod::kLoadEdit);
  CHECK(s.wins == 2 && s.blk10 == 4410 && s.worst == 520 && s.gap == 671 && s.busy == 710 && s.busy_peak == 720);
  CHECK(s.render >= 661 && s.render <= 662 && s.ui10 == 200 && s.ui_gap_ms == 50);   // 441 us of a 666.7 us block
  CHECK(p.wins == 3 && p.blk10 == 6020 && p.worst == 690 && p.gap == 1340 && p.busy == 965 && p.busy_peak == 970);
  CHECK(p.ui10 == 193 && p.ui_gap_ms == 84);
  CHECK(e.wins == 2 && e.worst == 700 && e.busy_peak == 999 && e.ui_gap_ms == 310);
  char l[200];
  mod::load_sum_line(mod::kLoadPlay, l, sizeof l);
  CHECK(strstr(l, "playing: n 3 blk 602.0us render "));
  CHECK(strstr(l, " max 690us gap 1340us busy 96.5% peak 97.0% ui 19.3/s uigap 84ms"));
  CHECK((int)strlen(l) < 190);   // (a log line ends at 200 bytes)
  // the console's lines, as the page reads them
  g_log.clear();
  CHECK(mod::command("load=sum", o, sizeof o) && !strcmp(o, "load sum end"));
  CHECK(g_log.find("load sum stopped: n 2 blk 441.0us") != std::string::npos);
  CHECK(g_log.find("load sum playing: n 3 blk 602.0us") != std::string::npos);
  CHECK(g_log.find("load sum editing: n 2 blk 535.0us") != std::string::npos);
  CHECK(mod::command("load", o, sizeof o) && strstr(o, "load: on w 9 | #8 editing blk 450.0us max 530us"));
  // reset: the summary only
  CHECK(mod::command("load=reset", o, sizeof o));
  CHECK(mod::load_sum(mod::kLoadPlay).wins == 0 && mod::load_windows() == 9);
  mod::load_sum_line(mod::kLoadPlay, l, sizeof l);
  CHECK(!strcmp(l, "playing: n 0"));
  // a window the Rytm could not measure: said once, in no summary
  g_log.clear();
  send(report(9, mod::kLoadNoVectors, 0, 0, 0, 0));
  send(report(10, mod::kLoadNoVectors, 0, 0, 0, 0));
  size_t f = g_log.find("load: the Rytm could not measure");
  CHECK(f != std::string::npos && g_log.find("load: the Rytm could not measure", f + 1) == std::string::npos);
  CHECK(mod::load_sum(mod::kLoadStopped).wins == 0);
  // off: reports that still arrive are not booked
  CHECK(mod::command("load=off", o, sizeof o));
  send(report(11, 0, 440, 510, 669, 700));
  CHECK(mod::load_sum(mod::kLoadStopped).wins == 0 && mod::load_windows() == 12);
  printf("rytm load: the summary per state\n");
}

// review HIGH-1: the mean block of a state's summary after many windows (the per-state sums are 64-bit: the mean
// must not overflow in the conversion), and one window with counts near the 32-bit wrap (a UI stall of 30 s)
static std::vector<uint8_t> raw(uint32_t seq, uint32_t flags, uint32_t win_t, uint32_t blk, uint32_t r_sum,
                                uint32_t r_max, uint32_t idle) {
  uint32_t w[mod::kLoadWords] = {seq, flags, win_t, blk, blk, r_sum, r_max, r_max, idle, 150, 10, 6600000, 1000};
  std::vector<uint8_t> b = {0x2D, 1, mod::kLinkMeter, mod::kLoadVer, (uint8_t)mod::kLoadWords};
  for (uint32_t x : w) put(b, x);
  return b;
}
static void summary_long() {
  char o[400], l[200];
  mod::load_reset();
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  for (uint32_t i = 0; i < 1200; ++i) rx(report(i + 1, mod::kLoadPlaying, 600, 676, 677, 964));   // 10 minutes
  mod::LoadSum p = mod::load_sum(mod::kLoadPlay);
  CHECK(p.wins == 1200 && p.blk10 == 6000 && p.worst == 676 && p.gap == 677 && p.busy == 964);
  CHECK(p.render >= 899 && p.render <= 901 && p.ui10 == 200);
  mod::load_sum_line(mod::kLoadPlay, l, sizeof l);
  CHECK(strstr(l, "playing: n 1200 blk 600.0us render 90.0% max 676us gap 677us busy 96.4%"));
  // 100 windows of another state: the same
  for (uint32_t i = 0; i < 100; ++i) rx(report(2000 + i, 0, 440, 510, 669, 700));
  mod::LoadSum s = mod::load_sum(mod::kLoadStopped);
  CHECK(s.wins == 100 && s.blk10 == 4400 && s.worst == 510);
  // one window near the wrap: 30 s (3.96e9 counts, 45000 blocks of 600 us)
  mod::load_reset();
  CHECK(mod::command("load=on", o, sizeof o));
  run_ms(10);
  constexpr uint32_t T30 = 3960000000u, B30 = 45000;
  std::vector<uint8_t> b = raw(1, mod::kLoadPlaying, T30, B30, 600u * 132u * B30, 676u * 132u, T30 / 1000u * 36u);
  rx(b);
  mod::load_line(mod::load_last(), l, sizeof l);
  CHECK(strstr(l, "#1 playing blk 600.0us max 676us gap 676us busy 96.4%"));
  p = mod::load_sum(mod::kLoadPlay);
  CHECK(p.wins == 1 && p.blk10 == 6000 && p.worst == 676 && p.busy == 964);
  // review LOW-2: a window the Rytm marks long (its UI stalled over 10 s; its words saturated past the wrap): in no
  // summary, said in its line
  rx(raw(2, mod::kLoadPlaying | mod::kLoadLong, 0xFFFFFFFFu, 60000, 0xFFFFFFFFu, 676u * 132u, 0xFFFFFFFFu));
  CHECK(mod::load_state(mod::load_last()) == mod::kLoadNone && mod::load_sum(mod::kLoadPlay).wins == 1);
  mod::load_line(mod::load_last(), l, sizeof l);
  CHECK(strstr(l, "#2 long "));
  CHECK(mod::command("load=off", o, sizeof o));
  printf("rytm load: the summary over 10 minutes, a window near the wrap, a long window\n");
}

static void versions() {
  char o[400];
  mod::load_reset();
  mod::lm_reset();
  g_log.clear();
  // a malformed version 2 report: logged once, then once a second with the count
  for (int i = 0; i < 50; ++i) rx({0x2D, 1, mod::kLinkMeter, mod::kLoadVer, 3, 0});
  size_t first = g_log.find("load: a malformed 2D 01 60");
  CHECK(first != std::string::npos && g_log.find("load: a malformed 2D 01 60", first + 1) == std::string::npos);
  CHECK(g_log.find("lm:") == std::string::npos);
  // a version 1 report goes to the older meter's host, not here
  g_log.clear();
  rx({0x2D, 1, mod::kLinkMeter, 1, 3, 0});
  CHECK(g_log.find("lm: a malformed 2D 01 60") != std::string::npos && mod::load_windows() == 0);
  // the older meter still asks with mode 1 and takes its own refusal
  g_tx.clear(), g_log.clear();
  CHECK(mod::command("lm=on", o, sizeof o));
  run_ms(10);
  CHECK(count(mod::kOpMeter, 1) == 1 && count(mod::kOpMeter, mod::kLoadMode) == 0);
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  CHECK(g_log.find("lm: the Rytm refused 5A 60") != std::string::npos && g_log.find("load:") == std::string::npos);
  CHECK(!mod::lm_on() && !mod::load_refused());
  // review LOW-1: lm=on (mode 1) and load=on (mode 2) both asking: a refusal names no mode, so it is the older
  // meter's (a Rytm with the load meter refuses mode 1); the load meter stays on and asks again
  mod::lm_reset();
  g_tx.clear(), g_log.clear();
  CHECK(mod::command("lm=on", o, sizeof o) && mod::command("load=on", o, sizeof o));
  run_ms(10);
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  CHECK(!mod::lm_on() && mod::load_on() && !mod::load_refused());
  CHECK(g_log.find("load: the Rytm refused") == std::string::npos);
  int n = count(mod::kOpMeter, mod::kLoadMode);
  run_ms(1100);
  CHECK(count(mod::kOpMeter, mod::kLoadMode) > n);
  // the next refusal comes while the load meter alone asks: a Rytm without the meter; now it is the load meter's
  rx({0x2D, 1, 0x10, mod::kOpMeter, 1});
  CHECK(!mod::load_on() && mod::load_refused());
  mod::lm_reset();
  mod::load_reset();
  printf("rytm load: versions\n");
}

int main() {
  char tmpl[] = "/tmp/core_rytmload_XXXXXX";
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
  rx({0x35, 1, 0, 40, 127});   // hello, caps 127 (bit 64: the param mod)
  rx({0x3B, 1, 4});            // kit 4
  run_ms(10);
  lease();
  refusal();
  summary();
  summary_long();
  versions();
  printf("test_rytm_load: PASS\n");
  return 0;
}
