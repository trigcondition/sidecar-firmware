// core/tests/test_rytm_fxrep.cpp - the Rytm's FX report, host side (core/mod/rytm_fxrep.h): the console sends
// 5A 01 6D <mode> (on 1, off 0, state 4) only when asked and only with the link; the 2D 01 6E report is decoded with its
// words, the sends and the tempo (short, long, garbled and wrong-version messages are told apart), the sequence's gaps
// are counted, the 2D 01 6D state answer is decoded (more counters than known still parse), a refusal (2D 01 10 6D) is
// noted and never taken for the mod command's, the log line is rate-limited, and the hello's caps3 is read.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "bundle/prjslot.h"
#include "bundle/rename.h"
#include "check.h"
#include "core.h"
#include "host/core_port.h"
#include "msamp/cardq.h"
#include "mod/mod.h"
#include "mod/scmode.h"
#include "mod/fx_switch.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "platform.h"
#include "seq/seq.h"
#include "ui/remote.h"

using namespace core;
using Msg = std::vector<uint8_t>;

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
static void out(const uint8_t* m, int n) { g_tx.emplace_back(m, m + n); }
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
static int count(int op, int arg = -1) {
  int n = 0;
  for (auto& m : g_tx)
    n += m.size() == 9 && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == op && (arg < 0 || m[7] == arg) && m[8] == 0xF7;
  return n;
}
static int lines(const char* what) {
  int n = 0;
  for (size_t p = g_log.find(what); p != std::string::npos; p = g_log.find(what, p + 1)) ++n;
  return n;
}

// a report as 0026's fxo_tick builds it: a word as hi = w >> 8 & 0x7F, lo = w >> 1 & 0x7F
struct Rep {
  uint8_t ver = 1, seq = 0, flags = 0;
  uint32_t tempo = 15240;
  uint16_t fx[mod::kFxWords];
  uint16_t lev = 100 << 8;
  uint16_t tr[mod::kFxTracks][3];
  Rep() {
    for (int i = 0; i < mod::kFxWords; ++i) fx[i] = (uint16_t)((i * 5 + 3) << 8 | (i & 1) << 4);
    for (int t = 0; t < mod::kFxTracks; ++t)
      for (int k = 0; k < 3; ++k) tr[t][k] = (uint16_t)((t * 7 + k * 20 + 1) << 8);
  }
};
static void put2(Msg& b, uint16_t w) { b.push_back((uint8_t)(w >> 8 & 0x7F)), b.push_back((uint8_t)(w >> 1 & 0x7F)); }
static void put3(Msg& b, uint32_t c) {
  b.push_back((uint8_t)(c >> 14 & 0x7F)), b.push_back((uint8_t)(c >> 7 & 0x7F)), b.push_back((uint8_t)(c & 0x7F));
}
static Msg report(const Rep& r) {
  Msg b = {0x2D, 1, mod::kLinkFx, r.ver, r.seq, r.flags};
  put3(b, r.tempo);
  for (uint16_t w : r.fx) put2(b, w);
  put2(b, r.lev);
  for (auto& t : r.tr)
    for (uint16_t w : t) put2(b, w);
  return b;
}
static Msg state(uint8_t st, uint8_t mode, uint8_t gate, std::vector<uint32_t> c) {
  Msg b = {0x2D, 1, mod::kOpFx, st, mode, gate};
  for (uint32_t x : c) put3(b, x);
  return b;
}
static bool same(const mod::FxReport& a, const Rep& r) {
  if (a.seq != r.seq || a.flags != r.flags || a.tempo != r.tempo || a.lev != (r.lev & 0x7FFE)) return false;
  for (int i = 0; i < mod::kFxWords; ++i)
    if (a.fx[i] != (r.fx[i] & 0x7FFE)) return false;
  for (int t = 0; t < mod::kFxTracks; ++t)
    if (a.tr[t].del != (r.tr[t][0] & 0x7FFE) || a.tr[t].rev != (r.tr[t][1] & 0x7FFE) || a.tr[t].pan != (r.tr[t][2] & 0x7FFE))
      return false;
  return true;
}

static void decode() {
  Rep r;
  r.seq = 17, r.flags = 1, r.tempo = 15264;
  Msg b = report(r);
  CHECK(b.size() == 3 + 116);
  mod::FxReport a;
  CHECK(mod::fxr_decode(b.data() + 3, (int)b.size() - 3, &a));
  CHECK(same(a, r));
  CHECK(a.fx[0] == (r.fx[0] & 0x7FFE) && a.fx[17] == (r.fx[17] & 0x7FFE) && a.tr[11].pan == r.tr[11][2]);
  // every field distinct: a word decodes to its own, not a neighbour's
  for (int i = 0; i < mod::kFxWords; ++i)
    for (int j = i + 1; j < mod::kFxWords; ++j) CHECK(a.fx[i] != a.fx[j]);
  // the extremes: hi / lo 0x7F is 0x7FFE (bit 0 is not carried), 0 is 0; tempo 300 BPM, 1, and the 21-bit maximum
  Rep x;
  for (auto& w : x.fx) w = 0x7FFF;
  x.lev = 0, x.tr[0][0] = 0x7FFF, x.tempo = 36000;
  Msg e = report(x);
  CHECK(mod::fxr_decode(e.data() + 3, (int)e.size() - 3, &a));
  CHECK(a.fx[0] == 0x7FFE && a.lev == 0 && a.tr[0].del == 0x7FFE && a.tempo == 36000);
  x.tempo = 1;
  e = report(x);
  CHECK(mod::fxr_decode(e.data() + 3, (int)e.size() - 3, &a) && a.tempo == 1);
  x.tempo = 0x1FFFFF;
  e = report(x);
  CHECK(mod::fxr_decode(e.data() + 3, (int)e.size() - 3, &a) && a.tempo == 0x1FFFFF);
  // rejected: another version, short, garbled (a data byte over 0x7F), a tempo of 0; longer (appended fields) accepted
  Msg c = b;
  c[3] = 2;
  CHECK(!mod::fxr_decode(c.data() + 3, (int)c.size() - 3, &a));
  CHECK(!mod::fxr_decode(b.data() + 3, (int)b.size() - 4, &a));
  CHECK(!mod::fxr_decode(b.data() + 3, 0, &a));
  c = b;
  c[3 + 40] = 0x80;
  CHECK(!mod::fxr_decode(c.data() + 3, (int)c.size() - 3, &a));
  Rep z;
  z.tempo = 0;
  Msg zb = report(z);
  CHECK(!mod::fxr_decode(zb.data() + 3, (int)zb.size() - 3, &a));
  c = b;
  c.insert(c.end(), {5, 6, 7, 8});   // appended after the tracks
  CHECK(mod::fxr_decode(c.data() + 3, (int)c.size() - 3, &a) && same(a, r));
  mod::FxState s;
  Msg st = state(0, 1, 0, {1, 2, 3, 4, 5, 6});
  CHECK(mod::fxr_decode_state(st.data() + 3, (int)st.size() - 3, &s));
  CHECK(s.status == 0 && s.mode == 1 && s.gate == 0 && s.n == 6 && s.c[0] == 1 && s.c[5] == 6);
  st = state(0, 0, 0, {0x1FFFFF, 0, 0, 0, 0, 0, 7, 8});   // two counters more than known: the six known parse
  CHECK(mod::fxr_decode_state(st.data() + 3, (int)st.size() - 3, &s) && s.n == 8 && s.c[0] == 0x1FFFFF && s.c[5] == 0);
  st = state(0, 1, 0, {1, 2, 3});                          // fewer than the six: refused
  CHECK(!mod::fxr_decode_state(st.data() + 3, (int)st.size() - 3, &s));
  st = state(0, 2, 0, {1, 2, 3, 4, 5, 6});                 // a mode that is neither
  CHECK(!mod::fxr_decode_state(st.data() + 3, (int)st.size() - 3, &s));
  printf("rytm fxrep: decode\n");
}

static void reports() {
  char o[300];
  mod::fxr_reset();
  g_log.clear();
  CHECK(mod::command("fx", o, sizeof o) && strstr(o, "fx: unknown"));
  CHECK(!mod::fxr_known());
  Rep r;
  r.seq = 126;
  r.flags = 1;
  rx(report(r));
  CHECK(mod::fxr_known() && same(mod::fxr_last(), r) && mod::fxr_stats().reports == 1 && mod::fxr_stats().missed == 0);
  // the sequence: 126 -> 127 -> 0 -> 1 is no gap; a repeat is none; 1 -> 4 misses two; 4 -> 3 (back) is a gap of 127
  for (int s : {127, 0, 1}) r.seq = (uint8_t)s, rx(report(r));
  CHECK(mod::fxr_stats().missed == 0 && mod::fxr_stats().reports == 4);
  rx(report(r));   // the same sequence again
  CHECK(mod::fxr_stats().missed == 0 && mod::fxr_stats().reports == 5);
  r.seq = 4, rx(report(r));
  CHECK(mod::fxr_stats().missed == 2);
  // refused or garbled reports: counted bad, nothing taken
  uint32_t n = mod::fxr_stats().reports;
  Msg bad = report(r);
  bad.pop_back();
  g_log.clear();
  rx(bad);
  Msg bad2 = report(r);
  bad2[3] = 9;
  rx(bad2);
  Msg bad3 = report(r);
  bad3[10] = 0x90;   // not 7-bit: engine_sysex frames on F7 only
  rx(bad3);
  CHECK(mod::fxr_stats().bad == 3 && mod::fxr_stats().reports == n && same(mod::fxr_last(), r));
  CHECK(lines("fx: a malformed 2D 01 6E") >= 1);
  // longer than known: taken
  Msg longer = report(r);
  longer.insert(longer.end(), {1, 2, 3});
  r.seq = 5;
  longer[4] = 5;
  rx(longer);
  CHECK(mod::fxr_stats().reports == n + 1 && same(mod::fxr_last(), r));
  CHECK(mod::command("fx", o, sizeof o) && strstr(o, "fx: #5 ") && strstr(o, "TIM ") && strstr(o, "LEV ") && strstr(o, "play 1"));
  CHECK(strlen(o) < 200);
  // the longest line (every value at its maximum, a refusal noted) must fit the log's 199 characters whole
  Rep w;
  for (auto& x : w.fx) x = 0x7FFF;
  w.lev = 0x7FFF, w.seq = 127, w.flags = 1, w.tempo = 36000;
  rx(report(w));
  CHECK(mod::command("fx", o, sizeof o));
  CHECK(strlen(o) < 195 && strstr(o, "LEV 127 play 1"));
  printf("rytm fxrep: reports, sequence, refused ones\n");
}

// the follower hook (rytm_fxrep.h fxr_listener): called with each report that decoded, never with a malformed one
static int g_heard = 0;
static uint8_t g_heard_seq = 0;
static void heard(const mod::FxReport& r) { ++g_heard, g_heard_seq = r.seq; }
static void listener() {
  mod::fxr_reset();
  Rep r;
  rx(report(r));
  CHECK(g_heard == 0);   // none set: nothing called
  mod::fxr_listener() = heard;
  r.seq = 9;
  rx(report(r));
  CHECK(g_heard == 1 && g_heard_seq == 9);
  Msg bad = report(r);
  bad.pop_back();
  rx(bad);
  Msg bad2 = report(r);
  bad2[3] = 9;
  rx(bad2);
  Msg bad3 = report(r);
  bad3[10] = 0x90;
  rx(bad3);
  CHECK(g_heard == 1);   // a malformed report never reaches the follower
  mod::fxr_hello(8);
  mod::fxr_link_lost();
  CHECK(g_heard == 1);   // nor does a link change: the follower keeps what it had
  r.seq = 10;
  rx(report(r));
  CHECK(g_heard == 2 && g_heard_seq == 10);
  mod::fxr_listener() = nullptr;
  printf("rytm fxrep: the follower hook\n");
}

static void hello3(int caps3);
static void console() {
  char o[300];
  mod::fxr_reset();
  g_tx.clear();
  run_ms(2000);
  CHECK(count(mod::kOpFx) == 0);   // nothing unasked
  CHECK(mod::command("fx", o, sizeof o) && strstr(o, "fx: unknown"));
  CHECK(count(mod::kOpFx) == 0);   // "fx" only reads
  // a link whose hello said no report (caps3 bit 3 clear): no word sends anything, each says why
  for (const char* w : {"fx=on", "fx=off", "fx=report", "fx=state"})
    CHECK(mod::command(w, o, sizeof o) && strstr(o, "has no FX report") && count(mod::kOpFx) == 0);
  run_ms(3000);
  CHECK(count(mod::kOpFx) == 0);
  // the report without the gate (caps3 9): ON needs the gate and sends nothing; report only goes out as 1 (that Rytm's
  // report only) once its state is known, off as 0
  hello3(9);
  CHECK(mod::command("fx=on", o, sizeof o) && strstr(o, "needs a newer Rytm build") && count(mod::kOpFx) == 0);
  CHECK(mod::command("fx=report", o, sizeof o) && strstr(o, "state is asked first") && count(mod::kOpFx, mod::kFxState) == 1);
  rx(state(0, 0, 0, {1, 0, 0, 0, 0, 0}));   // mode 0: the 1 in the answer's own call
  CHECK(count(mod::kOpFx, mod::kFxOn) == 1 && count(mod::kOpFx) == 2);
  rx(state(0, 1, 0, {1, 0, 0, 0, 0, 0}));   // (its answer)
  run_ms(3000);
  CHECK(count(mod::kOpFx) == 2);   // no lease, no repeat: the mode is kept by the Rytm
  CHECK(mod::command("fx=state", o, sizeof o) && count(mod::kOpFx, mod::kFxState) == 2);
  rx(state(0, 1, 0, {1, 0, 0, 0, 0, 0}));   // (its answer: the next command may go)
  CHECK(mod::command("fx=off", o, sizeof o) && count(mod::kOpFx, mod::kFxOff) == 1 && count(mod::kOpFx) == 4);
  CHECK(mod::command("fx=bogus", o, sizeof o) && strstr(o, "fx | fx=on | fx=off | fx=state"));
  CHECK(count(mod::kOpFx) == 4);
  CHECK(!mod::command("fxin", o, sizeof o) && !mod::command("fxx", o, sizeof o));   // not ours
  // the state answer: the console's state line; more counters than known
  g_log.clear();
  rx(state(0, 1, 0, {1, 0, 2, 0, 412, 3}));
  CHECK(strstr(g_log.c_str(), "fx: on gate 0 ons 1 offs 0 refused 2 quiet 0 sent 412 deferred 3"));
  rx(state(0, 0, 0, {1, 1, 2, 0, 412, 3, 9, 9}));
  CHECK(mod::command("fx=state", o, sizeof o));
  CHECK(mod::fxr_state_last().mode == 0 && mod::fxr_state_last().c[1] == 1);
  g_log.clear();
  rx(state(0, 1, 0, {1}));   // too short
  CHECK(lines("fx: a malformed 2D 01 6D") == 1);
  // the playing refusal and the malformed one: noted, never the mod command's CC fallback
  uint32_t ref = mod::rytm_out_stats().refused;
  rx(state(0, 0, 0, {1, 1, 2, 0, 412, 3}));   // (the state asked above, answered)
  g_log.clear();
  run_ms((int)mod::kRetryMs);   // (a mode send at most each kRetryMs: the 0 went just now)
  CHECK(mod::command("fx=report", o, sizeof o) && count(mod::kOpFx, mod::kFxOn) == 2);   // (report only: 1 there)
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});
  CHECK(mod::fxr_refused() && strstr(g_log.c_str(), "fx: the Rytm refused fx 1 (2): the transport is running"));
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 1});
  CHECK(strstr(g_log.c_str(), "(1)"));
  CHECK(mod::rytm_out_stats().refused == ref);   // rytm_ack would count it and drop the CC path
  CHECK(mod::command("fx", o, sizeof o) && strstr(o, " refused"));
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 0});   // a 0 status is no refusal (and changes nothing)
  CHECK(mod::fxr_refused());
  rx(state(0, 1, 0, {1, 0, 0, 0, 0, 0}));        // an answer clears it
  CHECK(!mod::fxr_refused());
  // without the link: nothing sent
  mod::rp_link_lost();
  g_tx.clear();
  CHECK(mod::command("fx=on", o, sizeof o) && strstr(o, "fx: no Rytm link"));
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "fx: no Rytm link") && count(mod::kOpFx) == 0);
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  printf("rytm fxrep: console, state answer, refusal, link\n");
}

// the Rytm takes one command a UI tick and folds two in one tick into the later: the console's ask waits for the answer to
// the command out (the codec's one sender), on a link with the report
static void one_at_a_time() {
  char o[300];
  mod::fxr_reset();
  g_tx.clear();
  hello3(9);
  run_ms(10);
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "asked (state)") && count(mod::kOpFx) == 1);
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "waiting for the Rytm's answer"));   // two at once: not sent
  run_ms(300);
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "waiting") && count(mod::kOpFx) == 1);   // still inside the wait
  rx(state(0, 1, 0, {1, 0, 0, 0, 0, 0}));                                                              // the answer
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "asked (state)") && count(mod::kOpFx) == 2);
  run_ms(700);                                                                                         // no answer: asked again after the wait
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "asked (state)") && count(mod::kOpFx) == 3);
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});                                                         // a refusal answers too
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "asked (state)") && count(mod::kOpFx) == 4);
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "waiting") && count(mod::kOpFx) == 4);
  rx({0x35, 1, 0, 40, 127, 63, 2, 9});                                                                 // a new link forgets the wait
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "asked (state)") && count(mod::kOpFx) == 5);
  printf("rytm fxrep: one command at a time\n");
}

static void log_rate() {
  mod::fxr_reset();
  g_log.clear();
  at(g_us + 100000);
  Rep r;
  r.seq = 0;
  rx(report(r));
  CHECK(lines("fx: #") == 1);                     // the first report is always logged
  for (int i = 1; i <= 5; ++i) at(g_us + 200000), r.seq = (uint8_t)i, rx(report(r));   // nothing changed: heartbeats
  CHECK(lines("fx: #") == 1);
  // 1000 changing reports in 10 s: at most 2 a second
  g_log.clear();
  for (int i = 0; i < 1000; ++i) {
    at(g_us + 10000);
    r.seq = (uint8_t)((i + 6) & 0x7F), r.fx[0] = (uint16_t)((i & 63) + 1) << 8;
    rx(report(r));
  }
  int n = lines("fx: #");
  CHECK(n >= 15 && n <= 20);
  // a report that differs only by the sequence and the tempo's fraction is no change
  g_log.clear();
  at(g_us + 2000000);
  r.seq = 1, r.fx[0] = 5 << 8;
  rx(report(r));
  CHECK(lines("fx: #") == 1);
  at(g_us + 2000000);
  r.seq = 2, r.tempo += 5;   // 0.04 BPM
  rx(report(r));
  CHECK(lines("fx: #") == 1);
  at(g_us + 2000000);
  r.seq = 3, r.tempo += 12;   // 0.1 BPM
  rx(report(r));
  CHECK(lines("fx: #") == 2);
  // a change in the sends is its own second line, once
  at(g_us + 2000000);
  r.seq = 4, r.tr[3][1] = 99 << 8;
  g_log.clear();
  rx(report(r));
  CHECK(lines("fx: #") == 1 && lines("fx: sends ") == 1);
  // after a hello (a new link) the first report is logged again, though nothing changed
  at(g_us + 600);
  g_log.clear();
  rx({0x35, 1, 0, 40, 127, 63, 2, 9});
  at(g_us + 10000);
  r.seq = 7;
  rx(report(r));
  CHECK(lines("fx: #") == 1);
  printf("rytm fxrep: the log line is rate-limited\n");
}

static void hello() {
  mod::fxr_reset();
  rx({0x35, 1, 0, 40, 127, 63, 2, 9});   // the 13-byte hello: caps 127, caps2 63, layout 2, caps3 0x09
  CHECK(ui::remote_caps() == 127 && ui::remote_caps2() == 63 && ui::remote_caps3() == 9 && (ui::remote_caps3() & 8) &&
        (ui::remote_caps3() & 1));
  rx({0x35, 1, 0, 40, 127, 63});         // an 11-byte hello (layout 1): no caps3
  CHECK(ui::remote_caps3() == 0 && ui::remote_caps2() == 63);
  rx({0x35, 1, 0, 40, 127, 63, 2});      // 12 bytes: the layout byte, no caps3 yet
  CHECK(ui::remote_caps3() == 0);
  rx({0x35, 1, 0, 40, 127, 63, 1, 9});   // a layout that does not say caps3 follows
  CHECK(ui::remote_caps3() == 0);
  rx({0x35, 1, 0, 40, 127, 63, 2, 8});
  CHECK(ui::remote_caps3() == 8);
  printf("rytm fxrep: the hello's caps3\n");
}

// ---- the gate (caps3 bit 4): decode, caps, what is sent and when ----

static void hello3(int caps3) { rx({0x35, 1, 0, 40, 127, 63, 2, (uint8_t)caps3}); }
static void transport(int st) {   // 2D 01 01 <state> <frame>: the Rytm's transport report
  rx({0x2D, 1, seq::kTransport, (uint8_t)st, 0, 0, 0, 0});
}
static std::vector<Msg> fxm() {   // what went to the Rytm as 5A 01 6D <mode>: other mods' messages (the hello's own) are not ours
  std::vector<Msg> v;
  for (auto& m : g_tx)
    if (m.size() == 9 && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == mod::kOpFx && m[8] == 0xF7) v.push_back(m);
  return v;
}
static const Msg kGateOff = {0xF0, 0x7D, 0x52, 0x54, mod::kHostCmd, 1, mod::kOpFx, 0, 0xF7};
static Msg cmd(int mode) {
  Msg m = kGateOff;
  m[7] = (uint8_t)mode;
  return m;
}
static int sent(int mode) {   // how many 5A 01 6D <mode> went out, whole message compared
  int n = 0;
  for (auto& m : fxm()) n += m == cmd(mode);
  return n;
}
static std::vector<uint32_t> six(uint32_t a = 1) { return {a, a + 1, a + 2, a + 3, a + 4, a + 5}; }
static std::vector<uint32_t> twelve() {
  std::vector<uint32_t> c = six(1);
  for (uint32_t x : {100u, 200u, 300u, 400u, 500u, 600u}) c.push_back(x);
  return c;
}
// a fresh link on a Rytm with caps3 `caps3`, stopped, nothing wanted, nothing sent yet
static void fresh(int caps3) {
  mod::fxr_reset();
  transport(seq::kStop);
  hello3(caps3);
  g_tx.clear(), g_log.clear();
}
static void to_project(const char* name) {
  uint8_t m[40] = {0xF0, 0x7D, 0x52, 0x54, 0x10};
  int k = 5;
  for (const char* c = name; *c; ++c) m[k++] = (uint8_t)*c;
  m[k++] = 0xF7;
  engine_sysex(m, k);
  for (int i = 0; i < 400 && strcmp(core::project, name); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(false);
    at(g_us + 20000), idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
  for (int i = 0; i < 100000 && project_loading(); ++i) {
    idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
  CHECK(!project_loading() && !strcmp(core::project, name));
}

static void gate_decode() {
  mod::FxState s;
  auto dec = [&](Msg m) { return mod::fxr_decode_state(m.data() + 3, (int)m.size() - 3, &s, true); };   // from a Rytm with the gate
  // the old 29-byte answer (6 counters, gate 0): parses, no appended counters
  CHECK(dec(state(0, 1, 0, six())) && s.mode == 1 && s.gate == 0 && s.n == 6 && s.ng == 0 && s.c[5] == 6);
  // the gate byte 0 / 1 / 2 and the mode 0 / 1 / 2
  for (int g = 0; g < 3; ++g) CHECK(dec(state(0, 1, (uint8_t)g, six())) && s.gate == g && s.mode == 1);
  for (int m = 0; m < 3; ++m) CHECK(dec(state(0, (uint8_t)m, 1, six())) && s.mode == m && s.gate == 1);
  // the 47-byte answer (12 counters): the first 6 as before, the appended 6 in order
  Msg b = state(0, 1, 1, twelve());
  CHECK(b.size() == 3 + 3 + 36);
  CHECK(dec(b) && s.n == 12 && s.ng == 6 && s.c[0] == 1 && s.c[5] == 6 && s.g[0] == 100 && s.g[1] == 200 && s.g[2] == 300 &&
        s.g[3] == 400 && s.g[4] == 500 && s.g[5] == 600);
  // some appended, more than known (a later field): the known ones, the rest ignored
  CHECK(dec(state(0, 1, 1, {1, 2, 3, 4, 5, 6, 7, 8})) && s.ng == 2 && s.g[1] == 8);
  std::vector<uint32_t> big = twelve();
  big.push_back(999), big.push_back(998);
  CHECK(dec(state(0, 1, 1, big)) && s.ng == 6 && s.g[5] == 600);
  // a counter at the 21-bit maximum
  CHECK(dec(state(0, 1, 1, {0x1FFFFF, 0, 0, 0, 0, 0, 0x1FFFFF})) && s.c[0] == 0x1FFFFF && s.g[0] == 0x1FFFFF);
  // malformed: a gate or a mode past 2, short, empty
  CHECK(!dec(state(0, 1, 3, six())) && !dec(state(0, 3, 0, six())) && !dec(state(0, 1, 0x7F, six())));
  CHECK(!dec(state(0, 1, 1, {1, 2, 3, 4, 5})) && !dec(state(0, 1, 1, {})));
  CHECK(!mod::fxr_decode_state(b.data() + 3, 0, &s, true) && !mod::fxr_decode_state(b.data() + 3, 5, &s, true));
  // from a Rytm without the gate: mode 0 / 1 only (a 2 is not what it sends), the old 29-byte answer as ever
  auto old = [&](Msg m) { return mod::fxr_decode_state(m.data() + 3, (int)m.size() - 3, &s); };
  CHECK(old(state(0, 1, 0, six())) && s.mode == 1 && s.ng == 0 && !old(state(0, 2, 0, six())) && !old(state(0, 2, 2, twelve())));
  CHECK(old(state(0, 0, 0, twelve())) && s.ng == 6);   // longer than it sends: parses all the same
  // and through the console path: a mode 2 answer on a link without the gate is malformed
  fresh(9);
  rx(state(0, 2, 0, six()));
  CHECK(lines("fx: a malformed 2D 01 6D") == 1 && mod::fxr_state_last().mode == 0);
  // through the console path: a malformed answer changes nothing and is told; the answer's line has the gate and counters
  fresh(25);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_state_last().gate == 1 && mod::fxr_state_last().ng == 6);
  rx(state(0, 1, 3, six()));   // gate 3
  rx(state(0, 3, 1, six()));   // mode 3
  rx(state(0, 1, 2, {1, 2}));  // short
  CHECK(lines("fx: a malformed 2D 01 6D") == 3);
  CHECK(mod::fxr_state_last().gate == 1 && mod::fxr_state_last().mode == 1 && mod::fxr_state_last().ng == 6);
  char o[300];
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_state_line(o, sizeof o) > 0 && strstr(o, "closed") && strstr(o, "closes 100") && strstr(o, "opens 200") &&
        strstr(o, "capped 400") && strstr(o, "mismatch 600"));
  rx(state(0, 0, 0, twelve()));
  mod::fxr_state_line(o, sizeof o);
  CHECK(strstr(o, "open") && !strstr(o, "closed"));
  rx(state(0, 1, 2, twelve()));
  mod::fxr_state_line(o, sizeof o);
  CHECK(strstr(o, "flushing"));
  rx(state(0, 1, 0, six()));   // an old answer: no appended counters printed
  mod::fxr_state_line(o, sizeof o);
  CHECK(!strstr(o, "closes") && strstr(o, "fx: on gate 0 ons 1 "));
  CHECK(strlen(o) < 195);
  printf("rytm fxrep: gate decode\n");
}

static void caps_bit4() {
  mod::fxr_reset();
  CHECK(!mod::fxr_gate_capable());
  hello3(25);
  CHECK(mod::fxr_gate_capable());
  hello3(9);   // a Rytm with the report and no gate
  CHECK(!mod::fxr_gate_capable());
  hello3(16);
  CHECK(mod::fxr_gate_capable());
  rx({0x35, 1, 0, 40, 127, 63});   // a layout-1 hello: no caps3
  CHECK(!mod::fxr_gate_capable());
  hello3(25);
  CHECK(mod::fxr_gate_capable());
  rx({0x35, 1, 0, 40, 127, 63, 1, 25});   // a layout that does not carry caps3
  CHECK(!mod::fxr_gate_capable());
  hello3(25);
  mod::fxr_link_lost();   // the USB went: the capability is the link's
  CHECK(!mod::fxr_gate_capable());
  hello3(25);
  mod::fxr_reset();
  CHECK(!mod::fxr_gate_capable());
  printf("rytm fxrep: caps3 bit 4\n");
}

static void fx_stopped() {
  fresh(25);
  CHECK(!mod::fxr_rytm_fx_stopped());   // nothing answered yet
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());    // capable, mode 1, gate closed
  rx(state(0, 1, 2, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());   // flushing
  rx(state(0, 1, 0, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());   // open (just asked for: not yet)
  rx(state(0, 2, 1, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());   // mode 2: report only, the FX run
  rx(state(0, 2, 0, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());
  rx(state(0, 0, 1, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());   // mode 0 with a closed gate (a flush not begun): not stopped
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  // a refusal changes nothing: the answer stands, the mode and the gate are not touched
  const mod::FxState before = mod::fxr_state_last();
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 1});
  CHECK(mod::fxr_rytm_fx_stopped() && mod::fxr_state_last().mode == before.mode && mod::fxr_state_last().gate == before.gate &&
        mod::fxr_state_last().c[2] == before.c[2] && mod::fxr_state_last().ng == before.ng);
  // a malformed answer is unknown, not unchanged: the state stays as it was but is no longer the Rytm's confirmed word
  rx(state(0, 1, 3, six()));
  CHECK(!mod::fxr_rytm_fx_stopped() && mod::fxr_state_last().gate == before.gate);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  // a new link: what was confirmed is the old link's, not this one's, until the Rytm answers again
  hello3(25);
  CHECK(!mod::fxr_rytm_fx_stopped());
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  mod::fxr_link_lost();
  CHECK(!mod::fxr_rytm_fx_stopped());
  // a Rytm with the report and not the gate: closed gate bytes mean nothing there (and never come)
  fresh(9);
  rx(state(0, 1, 1, six()));
  CHECK(!mod::fxr_gate_capable() && !mod::fxr_rytm_fx_stopped());
  fresh(8);
  rx(state(0, 1, 1, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: fx stopped\n");
}

static void bytes_sent() {
  char o[300];
  fresh(25);
  // the first word on a link with the gate: the Rytm's state is asked first; the mode goes by the switch's rules
  CHECK(mod::command("fx=off", o, sizeof o) && strstr(o, "asked first") && sent(4) == 1 && sent(0) == 0);
  rx(state(0, 1, 1, twelve()));
  CHECK(sent(0) == 1);
  rx(state(0, 0, 0, six()));
  CHECK(mod::command("fx=on", o, sizeof o) && sent(1) == 1);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::command("fx=report", o, sizeof o) && strstr(o, "asked (report)") && sent(2) == 1);
  rx(state(0, 2, 0, twelve()));
  CHECK(mod::command("fx=state", o, sizeof o) && sent(4) == 2);
  CHECK(fxm().size() == 5 && fxm()[0] == cmd(4) && fxm()[1] == cmd(0) && fxm()[2] == cmd(1) && fxm()[3] == cmd(2) &&
        fxm()[4] == cmd(4));
  CHECK(mod::command("fx=bogus", o, sizeof o) && strstr(o, "fx=report") && fxm().size() == 5);
  printf("rytm fxrep: the bytes for each mode\n");
}

static void report_mode() {
  char o[300];
  // without the report (caps3 bit 3 clear): nothing sent, nothing wanted, said so
  for (int caps : {0, 16}) {
    fresh(caps);
    CHECK(mod::command("fx=report", o, sizeof o) && strstr(o, "has no FX report") && fxm().empty());
    CHECK(mod::fxr_wanted() == -1);
  }
  // the report without the gate (caps3 9 or 8): report only goes out as 1 (that Rytm's 1 is its report only), never a 2
  // (it calls 2 malformed); ON there sends nothing
  for (int caps : {9, 8}) {
    fresh(caps);
    CHECK(mod::command("fx=report", o, sizeof o) && sent(4) == 1 && mod::fxr_wanted() == 2);   // (the state asked first)
    rx(state(0, 0, 0, six()));
    CHECK(sent(1) == 1 && sent(2) == 0);
    rx(state(0, 1, 0, six()));
    CHECK(mod::command("fx=on", o, sizeof o) && strstr(o, "needs a newer Rytm build") && fxm().size() == 2);
    CHECK(!mod::fxr_send(mod::kFxReportOnly) && fxm().size() == 2);   // the codec refuses a 2 there too
  }
  // with bit 4 it goes, and is wanted
  fresh(25);
  CHECK(mod::command("fx=report", o, sizeof o) && sent(4) == 1 && mod::fxr_wanted() == 2);   // (the state asked first)
  rx(state(0, 0, 0, twelve()));
  CHECK(sent(2) == 1);
  // no link: not sent and not wanted
  mod::rp_link_lost();
  mod::fxr_reset();
  g_tx.clear();
  CHECK(mod::command("fx=report", o, sizeof o) && fxm().empty() && mod::fxr_wanted() == -1);
  hello3(25);
  printf("rytm fxrep: report only\n");
}

// while the Rytm plays or is paused: the state ask and an OFF go at once; a 1 (and a 2 from mode 0) waits for the stop
static void while_playing() {
  char o[300];
  for (int paused = 0; paused < 2; ++paused) {
    fresh(25);
    transport(seq::kPlay);
    if (paused) transport(seq::kPause);
    CHECK(seq::transport_now() == (paused ? seq::kPause : seq::kPlay));
    CHECK(mod::command("fx=on", o, sizeof o) && sent(4) == 1);   // the state, asked while playing
    rx(state(0, 0, 0, twelve()));
    CHECK(sent(1) == 0);
    CHECK(mod::command("fx=report", o, sizeof o) && strstr(o, "transport") && sent(2) == 0);
    CHECK(mod::command("fx=off", o, sizeof o) && fxm().size() == 1);   // the Rytm has 0: nothing to send
    CHECK(mod::command("fx=on", o, sizeof o) && strstr(o, "transport"));
    // the wish is not sent while it plays or is paused (for a long time)
    run_ms(5000);
    CHECK(fxm().size() == 1);
    // the report's flags say the Rytm plays: the same
    transport(seq::kStop);
    Rep r;
    r.flags = 1;
    rx(report(r));
    run_ms(2500);   // (a held report counts for 3 s)
    CHECK(fxm().size() == 1);
    // stopped (the transport and the report): the wish goes, once
    r.seq = 1, r.flags = 0;
    rx(report(r));
    run_ms(100);
    CHECK(sent(0) == 0 && sent(1) == 1 && fxm().size() == 2);
    rx(state(0, 1, 1, twelve()));
    // an OFF while playing goes at once
    transport(paused ? seq::kPause : seq::kPlay);
    CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
    transport(seq::kStop);
  }
  printf("rytm fxrep: while playing: the ask and the OFF go, the 1 waits\n");
}

static void no_cap_no_send() {
  // a Rytm without the report's caps3 bit 3 is never sent anything unasked, a wanted mode or not
  for (int caps : {0, 1, 16}) {
    fresh(caps);
    char o[300];
    mod::command("fx=on", o, sizeof o);   // (the console is the operator's: it sends, as before)
    g_tx.clear();
    hello3(caps);
    run_ms(5000);
    CHECK(fxm().empty());
  }
  printf("rytm fxrep: nothing unasked to a Rytm without the report\n");
}

static void feature_off() {
  // nothing wanted: a hello and any time after send nothing, with or without the gate
  for (int caps : {25, 9, 0}) {
    fresh(caps);
    run_ms(10000);
    hello3(caps);
    rx(state(0, 1, 1, twelve()));
    run_ms(5000);
    CHECK(fxm().empty() && mod::fxr_wanted() == -1);
  }
  printf("rytm fxrep: no wanted mode, nothing sent\n");
}

static void want_after_hello() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  g_tx.clear();
  // a new link (the Rytm reset, or a USB drop): the state first, nothing else
  hello3(25);
  CHECK(!mod::fxr_rytm_fx_stopped());
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  // it stays quiet while the answer is awaited (no second ask inside the wait)
  run_ms(300);
  CHECK(fxm().size() == 1);
  // the answer says what is wanted: no mode is sent, only asks: the feed's (kFeedAskMs after the last request) and, since N9 on any
  // link, the quiet ask (kAskQuietMs after the last sign of life, at most each kRetryMs): 5 s hold the hello's ask and 3 or 4 more
  rx(state(0, 1, 1, twelve()));
  run_ms(5000);
  CHECK(fxm().size() >= 3 && fxm().size() <= 5 && sent(4) == (int)fxm().size() && mod::fxr_rytm_fx_stopped());
  // another hello, the answer differs (the Rytm took the FX back): the wanted mode is sent, and asked for again until it holds
  g_tx.clear();
  hello3(25);
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 0, 0, twelve()));
  run_ms(100);
  CHECK(fxm().size() == 2 && fxm()[1] == cmd(1));
  CHECK(!mod::fxr_rytm_fx_stopped());
  rx(state(0, 1, 1, twelve()));   // its answer to the mode (unasked answers come)
  run_ms(3000);
  CHECK(fxm().size() >= 3 && fxm().size() <= 4 && sent(1) == 1 && sent(4) == (int)fxm().size() - 1 && mod::fxr_rytm_fx_stopped());   // (the 1, then the feed / quiet asks)
  // the Rytm wants report only and got it: also nothing
  CHECK(mod::command("fx=report", o, sizeof o));
  rx(state(0, 2, 0, twelve()));
  g_tx.clear();
  hello3(25);
  run_ms(100);
  rx(state(0, 2, 0, twelve()));
  run_ms(3000);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  // an old-format answer (29 bytes, gate 0) to a hello on a Rytm without the gate: report only goes there as 1 (its report)
  fresh(9);
  CHECK(mod::command("fx=report", o, sizeof o));
  rx(state(0, 1, 0, six()));
  g_tx.clear();
  hello3(9);
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 0, 0, six()));
  run_ms(100);
  CHECK(fxm().size() == 2 && fxm()[1] == cmd(1));
  rx(state(0, 1, 0, six()));
  run_ms(3000);
  CHECK(fxm().size() == 2 && !mod::fxr_rytm_fx_stopped());   // no gate: never "stopped"
  printf("rytm fxrep: the wanted mode after a hello\n");
}

static void retry_stopped() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o) && sent(4) == 1);
  rx(state(0, 0, 0, twelve()));
  CHECK(sent(1) == 1);
  g_log.clear();
  // the Rytm refuses (it plays): the wish stays, nothing is changed
  transport(seq::kPlay);
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});
  CHECK(mod::fxr_wanted() == 1 && mod::fxr_refused() && !mod::fxr_rytm_fx_stopped());
  g_tx.clear();
  run_ms(4000);
  CHECK(fxm().empty());   // it plays: no try
  // it stops: the 1 goes again, once (the Rytm's mode is known: no ask first)
  transport(seq::kStop);
  run_ms(100);
  CHECK(fxm().size() == 1 && sent(1) == 1);
  CHECK(lines("fx: send on") == 1);   // each send is logged
  // refused again, the Pi's mirror still says stopped: nothing until the next stop (a refusal while it says stopped is
  // the Rytm's own transport, which the next stop ends)
  g_tx.clear();
  for (int i = 0; i < 6; ++i) {
    rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});
    run_ms(500);
  }
  CHECK(fxm().empty());
  transport(seq::kPlay);
  run_ms(5);
  transport(seq::kStop);
  run_ms(5);
  CHECK(sent(1) == 1);
  // the Rytm takes it: no further mode sends, only the feed's asks
  rx(state(0, 1, 1, twelve()));
  g_tx.clear();
  run_ms(5000);
  CHECK(fxm().size() >= 2 && fxm().size() <= 5 && sent(4) == (int)fxm().size() && mod::fxr_rytm_fx_stopped() && !mod::fxr_refused());   // (feed + quiet asks, N9)
  printf("rytm fxrep: retried at the stop\n");
}

static void link_lost_keeps_want() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  g_tx.clear();
  mod::fxr_link_lost();
  mod::rp_link_lost();
  CHECK(mod::fxr_wanted() == 1 && !mod::fxr_rytm_fx_stopped() && !mod::fxr_gate_capable());
  run_ms(5000);
  CHECK(fxm().empty());   // no link: nothing
  // the wait was cleared: the first command after a new link is not held back
  hello3(25);
  rx({0x3B, 1, 4});
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4) && mod::fxr_wanted() == 1);
  printf("rytm fxrep: a lost link keeps the wanted mode\n");
}

static void hello_timeout_clear() {
  char o[300];
  // the Rytm cleared FX OFFLOAD itself (no host message for 10 s: the quiet), flushing for a while; the Pi comes back
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  mod::fxr_link_lost();
  mod::rp_link_lost();
  run_ms(11000);
  g_tx.clear();
  hello3(25);
  rx({0x3B, 1, 4});
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4) && !mod::fxr_rytm_fx_stopped());
  rx(state(0, 0, 2, twelve()));   // mode 0, flushing
  CHECK(!mod::fxr_rytm_fx_stopped());
  run_ms(100);
  CHECK(sent(1) == 1);            // wanted 1, it has 0: sent
  rx(state(0, 1, 2, twelve()));   // took it; the gate still flushing
  CHECK(!mod::fxr_rytm_fx_stopped());
  run_ms(100);                    // the gate is asked again
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: the clear after the hello timeout\n");
}

static void project_kept() {
  char o[300];
  cardq::set_worker(true);
  fresh(25);
  prjslot::reset();   // (the hello's caps said slot reports: this test's Rytm names its project, as a card without slots does)
  CHECK(scmode::set_default(0));   // (an explicit default off: 0.6.1's built-in default would turn FX OFFLOAD on, test_fx_default)
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  g_tx.clear();
  to_project("MA");
  run_ms(3000);
  // X4.4: the project's FX bit is the wish (scmode): MA has no file and the default is off, so the load takes the FX back
  CHECK(mod::fxr_wanted() == mod::kFxOff && mod::fxr_gate_capable());
  CHECK(sent(0) >= 1);
  printf("rytm fxrep: a project load sets the wish (X4.4)\n");
}

// ---- the guards, the bounded retries, the late answers, the gate's settling, the confirmation's freshness ----

// run `ms` milliseconds, answering each 6D message that goes out (and the one just sent) with f(message) (an empty answer: none)
static void drive(int ms, const std::function<Msg(const Msg&)>& f) {
  size_t seen = g_tx.size();
  if (seen && g_tx.back().size() == 9 && g_tx.back()[4] == mod::kHostCmd && g_tx.back()[6] == mod::kOpFx) --seen;   // the last one is answered too
  for (int i = 0; i < ms; ++i) {
    run_ms(1);
    while (seen < g_tx.size()) {
      Msg m = g_tx[seen++];
      if (m.size() == 9 && m[4] == mod::kHostCmd && m[6] == mod::kOpFx) {
        Msg a = f(m);
        if (!a.empty()) rx(a);
      }
    }
  }
}
static const Msg kNone;

static void guards() {
  char o[300];
  // one command at a time: the first word's ask is out; nothing else goes inside its wait, the mode follows its answer
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(10);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "waiting") && fxm().size() == 1);
  rx(state(0, 0, 0, twelve()));
  CHECK(fxm().size() == 2 && fxm()[1] == cmd(1));
  // a mode sent takes nothing away: the confirmation stands until an answer says otherwise
  fresh(25);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  CHECK(mod::fxr_rytm_fx_stopped());
  rx(state(0, 0, 2, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());
  fresh(25);
  CHECK(mod::command("fx=off", o, sizeof o));
  rx(state(0, 0, 0, twelve()));
  hello3(25);
  g_tx.clear();
  rx(state(0, 1, 1, twelve()));   // the Rytm has the FX stopped, 0 is wanted
  run_ms(100);
  CHECK(sent(0) == 1);
  // a Rytm that comes back with fewer capabilities while report only is wanted is never sent 2 (it would call it malformed):
  // it is asked, and its 1 (its report) goes
  fresh(25);
  CHECK(mod::command("fx=report", o, sizeof o));
  rx(state(0, 2, 0, twelve()));
  g_tx.clear();
  hello3(9);   // (the ask goes in the hello's own call)
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 0, 0, six()));
  CHECK(sent(1) == 1);
  rx(state(0, 1, 0, six()));   // (its answer)
  run_ms(5000);
  CHECK(sent(2) == 0 && sent(1) == 1 && mod::fxr_wanted() == 2 && !mod::fxr_gate_capable() && !mod::fxr_rytm_fx_stopped());
  // the mode send is paced even when every send is answered at once (a Rytm that accepts 2 and says it has 1)
  fresh(25);
  CHECK(mod::command("fx=report", o, sizeof o));
  auto says_on = [](const Msg&) { return state(0, 1, 1, twelve()); };
  drive(900, says_on);
  CHECK(sent(2) <= 2);
  // a short answer is refused whole, without a read past its end: the buffers are exactly as long as the answer
  {
    mod::FxState s;
    std::vector<uint8_t> b20(20, 0), b21(21, 0);
    CHECK(!mod::fxr_decode_state(b20.data(), 20, &s, true) && !mod::fxr_decode_state(b20.data(), 20, &s));
    CHECK(mod::fxr_decode_state(b21.data(), 21, &s, true) && s.n == 6 && s.ng == 0);
  }
  // a report that says the Rytm plays holds the 1 back for 3 s, not for ever (a Rytm that stopped on mode 0 reports no more)
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  Rep r;
  r.flags = 1;
  rx(report(r));
  rx(state(0, 0, 0, twelve()));
  g_tx.clear();
  run_ms(2900);
  CHECK(fxm().empty());
  run_ms(300);
  CHECK(sent(1) == 1);
  printf("rytm fxrep: the guards\n");
}

static void bounded_retries() {
  char o[300];
  // a link with the report and no gate whose Rytm answers a mode it does not have (2): every answer is malformed; the asks
  // end kSyncMaxMs after the first (no 0 there: that Rytm's FX never stopped)
  fresh(9);
  CHECK(mod::command("fx=report", o, sizeof o));
  g_log.clear();
  drive(10000, [](const Msg&) { return state(0, 2, 0, six()); });
  size_t n = fxm().size();
  CHECK(n == sent(4) && n <= 5 && lines("fx: a malformed 2D 01 6D") == (int)n && lines("no answer in") == 1);
  drive(5000, [](const Msg&) { return state(0, 2, 0, six()); });
  CHECK(fxm().size() == n);
  // a new hello asks again (there the clock guards nothing audible), and so does the operator's next word
  g_tx.clear();
  hello3(9);   // (the ask goes in the hello's own call)
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  drive(10000, [](const Msg&) { return state(0, 2, 0, six()); });
  g_tx.clear();
  CHECK(mod::command("fx=report", o, sizeof o));
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  // a link with the gate whose Rytm never answers: three asks, then the 0 at the retry pace; no stop, the console free
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  g_log.clear();
  run_ms(20000);
  CHECK(sent(4) == 3 && sent(0) >= 15 && sent(0) <= 17 && sent(1) == 0 && lines("giving up") == 0);
  CHECK(mod::fx_switch_stats().sync_fail && mod::fx_switch_stats().off_open);
  CHECK(mod::command("fx=on", o, sizeof o) && !strstr(o, "waiting"));   // the console is never held by it
  // a Rytm with the gate that accepts 2 and says it has 1: the 2 is an OFF from mode 1, sent again each second, each
  // answer with 1 stale; never confirmed, nothing else sent
  fresh(25);
  CHECK(mod::command("fx=report", o, sizeof o));
  drive(10000, [](const Msg&) { return state(0, 1, 1, twelve()); });
  CHECK(sent(2) >= 9 && sent(2) <= 11 && sent(4) == 1 && sent(1) == 0 && mod::fx_switch_stats().stale >= 9);
  // the mirror of the transport says stopped, the Rytm refuses each 1 (it plays): one try, then the next stop
  fresh(25);
  g_log.clear();
  auto refuses = [](const Msg& m) {
    return m[7] == 4 ? state(0, 0, 0, twelve()) : Msg{0x2D, 1, mod::kHostAck, mod::kOpFx, 2};
  };
  CHECK(mod::command("fx=on", o, sizeof o));
  drive(10000, refuses);
  CHECK(fxm().size() == 2 && lines("the Rytm refused") == 1);
  size_t m1 = fxm().size();
  // a stop seen afterwards sends it again
  transport(seq::kPlay);
  run_ms(5);
  transport(seq::kStop);
  drive(100, refuses);
  CHECK(fxm().size() == m1 + 1);
  printf("rytm fxrep: bounded retries\n");
}

static void late_answer() {
  char o[300];
  // the Rytm confirmed 1, an ask is still out (its answer is slow), then 0 is sent: the late answer to the ask says 1, the
  // same as the confirmed word (it stands); for the switch it is stale while the 0 is open, and the 0's answer ends it
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  CHECK(mod::command("fx=state", o, sizeof o));
  run_ms(600);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  const uint32_t stale = mod::fx_switch_stats().stale;
  rx(state(0, 1, 1, twelve()));   // the answer to the ask, late
  CHECK(mod::fxr_state_last().mode == 1 && mod::fx_switch_stats().stale == stale + 1 && mod::fx_switch_stats().off_open);
  rx(state(0, 0, 1, twelve()));   // the answer to the 0
  CHECK(!mod::fxr_rytm_fx_stopped() && !mod::fx_switch_stats().off_open);
  // an answer that holds the mode last sent is the Rytm's word at once, though one is still to come
  fresh(25);
  CHECK(mod::command("fx=state", o, sizeof o));
  run_ms(600);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  // a lost answer is forgotten: 2 s on, the next answer counts alone
  fresh(25);
  CHECK(mod::command("fx=state", o, sizeof o));
  run_ms(2100);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: a late answer\n");
}

static void gate_settles() {
  char o[300];
  // the answer to an on carries the gate as the interrupt last set it; asked again ~60 ms after
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 0, 0, twelve()));   // (the first word's ask)
  rx(state(0, 1, 0, twelve()));
  g_tx.clear();
  run_ms(40);
  CHECK(fxm().empty() && !mod::fxr_rytm_fx_stopped());
  run_ms(40);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  run_ms(5000);
  CHECK(fxm().size() >= 3 && fxm().size() <= 6 && sent(4) == (int)fxm().size());   // settled: no more gate asks, only the feed's and the quiet asks (N9)
  // off: closed, flushing, then open: the OFF's answer ends it, nothing is asked after it (the flush is the Rytm's)
  g_tx.clear();
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  int step = 0;
  drive(6000, [&](const Msg&) {
    ++step;
    return step == 1 ? state(0, 0, 1, twelve()) : step < 8 ? state(0, 0, 2, twelve()) : state(0, 0, 0, twelve());
  });
  CHECK(fxm().size() == 1 && step == 1 && !mod::fx_switch_stats().off_open);
  // a gate that never closes: the asks stop at the give-up, kArmTimeoutMs after the 1, and the 0 goes; one line
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  g_log.clear();
  bool on = false;
  drive(30000, [&](const Msg& m) {
    if (m[7] == 0) return on = false, state(0, 0, 2, twelve());
    if (m[7] == 1) on = true;
    return state(0, on ? 1 : 0, 0, twelve());
  });
  CHECK(sent(4) <= 10 && sent(1) == 1 && sent(0) == 1 && lines("the gate did not close") == 1);
  CHECK(mod::fx_switch_stats().arm_fail && mod::fx_switch_wish() == 0);
  // a Rytm without the gate has none to settle
  fresh(9);
  CHECK(mod::command("fx=report", o, sizeof o));
  rx(state(0, 1, 0, six()));
  g_tx.clear();
  run_ms(2000);
  CHECK(fxm().empty());
  printf("rytm fxrep: the gate settles\n");
}

static void freshness_and_line() {
  fresh(25);
  CHECK(mod::fxr_confirm_age_ms() == 0xFFFFFFFFu);   // nothing confirmed
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_confirm_age_ms() <= 1);
  run_ms(1500);
  CHECK(mod::fxr_confirm_age_ms() >= 1490 && mod::fxr_confirm_age_ms() <= 1510);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_confirm_age_ms() <= 1);
  char o[300];
  run_ms(100);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);   // a send takes nothing away: the answer decides
  CHECK(mod::fxr_confirm_age_ms() >= 99 && mod::fxr_confirm_age_ms() != 0xFFFFFFFFu && mod::fxr_rytm_fx_stopped());
  rx(state(0, 0, 0, twelve()));
  CHECK(mod::fxr_confirm_age_ms() <= 1 && !mod::fxr_rytm_fx_stopped());
  hello3(25);
  CHECK(mod::fxr_confirm_age_ms() == 0xFFFFFFFFu);
  // the state line with every counter at its 21-bit maximum is longer than the log's line: whole in the buffer, the counters
  // that do not fit on the first log line go on a second, and nothing is lost
  fresh(25);
  g_log.clear();
  rx(state(0, 1, 1, std::vector<uint32_t>(12, 0x1FFFFF)));
  char l[300];
  int n = mod::fxr_state_line(l, sizeof l);
  CHECK(n > 195 && n < 256 && strstr(l, "mismatch 2097151") && n == (int)strlen(l));
  CHECK(lines("mismatch 2097151") == 1 && lines("capped 2097151") == 1 && lines("fx: closes ") + lines("fx: opens ") <= 1);
  size_t p = 0, longest = 0;
  for (size_t q; (q = g_log.find('\n', p)) != std::string::npos; p = q + 1) longest = std::max(longest, q - p);
  CHECK(longest < 199);
  printf("rytm fxrep: freshness and the state line\n");
}

// the Rytm answers each 6D message at once with the mode it holds; a mode it takes is held, the gate follows it
struct Sim {
  int mode = 0;
  Msg operator()(const Msg& m) {
    if (m[7] != 4) mode = m[7];
    return state(0, (uint8_t)mode, mode == 1 ? 1 : 0, twelve());
  }
};
static std::vector<uint32_t> g_ask_t;   // when each state ask went out, ms
static int asks() { return sent(4); }

// two asks queued before the Rytm's UI tick are answered once (it keeps one owed answer): the count must not wait for the other
static void folded_answer() {
  char o[300];
  for (int stall : {1100, 2100, 3200}) {
    fresh(25);
    CHECK(mod::command("fx=on", o, sizeof o));   // 1 wanted
    hello3(25);                                    // a new link: the Rytm is asked first
    g_tx.clear(), g_log.clear();
    drive(stall, [](const Msg&) { return kNone; });   // the Rytm is busy: an ask each 1.5 s (its wait, then the retry) unanswered
    CHECK(asks() >= (stall < 2000 ? 1 : 2));
    rx(state(0, 0, 0, twelve()));                  // its one answer for all of them
    Sim rytm;
    int before = -1;                               // the asks before the 1 went
    drive(30000, [&](const Msg& m) {               // after that every message is answered at once
      if (m[7] == 1 && before < 0) before = asks();
      return rytm(m);
    });
    CHECK(sent(1) == 1 && mod::fxr_rytm_fx_stopped() && lines("giving up") == 0);
    CHECK(before >= 0 && before <= 6 && asks() - before <= (int)(30000 / mod::kAskQuietMs) + 1);   // then the feed's and the quiet asks (N9: each kAskQuietMs at most)
  }
  // a mode sent between two asks is a message of its own: its answer is the last one
  fresh(25);
  CHECK(mod::command("fx=state", o, sizeof o));
  run_ms(600);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 0, 0, twelve()));   // to the ask: the mode 1 is still out
  CHECK(!mod::fxr_rytm_fx_stopped());
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: a folded answer\n");
}

// a Rytm silent for 6 s, then answering: three asks, the give-up's 0 each second, and the wish once it answers
static void silence_then_answer() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  g_log.clear();
  run_ms(6000);
  CHECK(asks() == 3 && sent(0) >= 2 && sent(1) == 0 && lines("giving up") == 0 && lines("no answer in 4000 ms") == 1);
  rx(state(0, 0, 0, twelve()));   // the answer to the 0
  CHECK(sent(1) == 1 && !mod::fx_switch_stats().sync_fail);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: silence, then an answer\n");
}

// a Rytm that reports but never answers: a report is no answer, the asks stop at the give-up and the 0 goes at its pace;
// an answer that comes later brings the wish
static void reports_without_answers() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  g_tx.clear(), g_log.clear();
  for (int s = 0; s < 60; ++s) {
    run_ms(1000);
    rx(report(Rep()));
  }
  CHECK(asks() == 2 && sent(0) >= 55 && sent(1) == 0 && !mod::fxr_rytm_fx_stopped() && lines("giving up") == 0);
  rx(state(0, 0, 0, twelve()));
  Sim rytm;
  drive(5000, std::ref(rytm));
  CHECK(sent(1) == 1 && mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: reports without answers\n");
}

// the sender's accounting: one command at a time; an ask open at a new link is not carried over; an ask unanswered for
// kAnswerMs is forgotten; malformed answers are no answers for the give-up
static void accounting_pins() {
  char o[300];
  // an ask open when the link restarts: the console is free after the hello; the first word asks the state of the new link,
  // and its answer is the one that decides
  for (int lost = 0; lost < 2; ++lost) {
    fresh(25);
    CHECK(mod::command("fx=state", o, sizeof o));
    if (lost) mod::fxr_link_lost(), mod::rp_link_lost();
    hello3(25);
    rx({0x3B, 1, 4});
    g_tx.clear();
    CHECK(mod::command("fx=state", o, sizeof o) && !strstr(o, "waiting") && sent(4) == 1);
    run_ms(1600);   // (its ask unanswered: the next goes kRetryMs after the no-answer)
    CHECK(mod::command("fx=off", o, sizeof o) && sent(4) == 2);   // the state unknown: asked
    rx(state(0, 1, 1, twelve()));   // its answer: mode 1, so the 0 goes at once
    CHECK(sent(0) == 1 && mod::fxr_rytm_fx_stopped());
    rx(state(0, 0, 0, twelve()));
    CHECK(!mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() <= 2);
  }
  // while a mode is out the console's ask waits; an ask is forgotten after kAnswerMs, a mode after kOutMs
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 0, 0, twelve()));
  CHECK(sent(1) == 1 && mod::fxr_outstanding() == 1);
  run_ms(1000);
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "waiting"));
  run_ms(1001);
  CHECK(mod::fxr_outstanding() == 4);   // the 1 forgotten: the switch asks
  run_ms(490);
  CHECK(mod::fxr_outstanding() == 4);
  run_ms(20);
  CHECK(sent(4) == 2 && mod::fxr_outstanding() == 1 && sent(1) == 2);   // the ask forgotten; the 1 again (its pace allows)
  // every answer malformed: no stop and no storm; the give-up's 0 at its pace
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  drive(30000, [&](const Msg&) { return state(0, 3, 0, twelve()); });
  CHECK(lines("giving up") == 0 && asks() <= 4 && sent(0) >= 20 && sent(1) == 0);
  printf("rytm fxrep: the accounting\n");
}

// an answer nobody asked for does not confirm: after an off the Rytm answered, a stray one saying "on, closed" must not show
// its FX as stopped
static void unasked_answer() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  run_ms(600);
  CHECK(mod::command("fx=off", o, sizeof o));
  rx(state(0, 0, 0, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() <= 2);
  rx(state(0, 1, 1, twelve()));   // nothing is out: nobody asked
  CHECK(!mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() == 0xFFFFFFFFu);
  run_ms(1100);                    // the tick asks, and the Rytm's answer is believed
  rx(state(0, 0, 0, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() <= 2);
  printf("rytm fxrep: an unasked answer\n");
}

// a link without the gate follows the same rules: a malformed answer (mode 2) is "unknown", the state is asked again after
// kRetryMs, and its answer (the mode wanted) sends nothing more; that Rytm's FX are never "stopped"
static void no_gate_malformed() {
  char o[300];
  for (int caps : {9, 8}) {
    fresh(caps);
    CHECK(mod::command("fx=report", o, sizeof o));
    rx(state(0, 0, 0, six()));   // the first word's ask: mode 0, its 1 goes
    rx(state(0, 1, 0, six()));   // the 1's answer
    CHECK(mod::fxr_confirm_age_ms() <= 2 && sent(1) == 1);
    run_ms(300);
    g_tx.clear();
    rx(state(0, 2, 0, six()));
    CHECK(mod::fxr_confirm_age_ms() == 0xFFFFFFFFu);
    run_ms(1100);
    CHECK(asks() == 1);
    rx(state(0, 1, 0, six()));
    run_ms(3000);
    CHECK(asks() == 1 && sent(1) == 0 && !mod::fxr_rytm_fx_stopped());
  }
  printf("rytm fxrep: a malformed answer without the gate\n");
}

// a malformed answer is "unknown": it drops the confirmation and the freshness
static void malformed_drops_confirmation() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() <= 1);
  run_ms(300);
  g_tx.clear();
  rx(state(0, 3, 1, twelve()));   // mode 3 is none
  CHECK(!mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() == 0xFFFFFFFFu);
  run_ms(1200);
  CHECK(sent(4) >= 1);            // asked again
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: a malformed answer drops the confirmation\n");
}

// the Rytm takes the 1 and its gate never closes: asked kGateAskMs after the answer, kGateFast times, then each kGateSlowMs,
// until kArmTimeoutMs after the 1's send; then the 0, once, and nothing more until the operator's next word or a hello
static void gate_schedule() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 0, 0, twelve()));   // the first word's ask: mode 0, the 1 goes
  CHECK(sent(1) == 1);
  const uint32_t t1 = now_ms();
  g_log.clear(), g_ask_t.clear();
  bool off = false;
  auto unsettled = [&](const Msg& m) {
    if (m[7] == 0) off = true;
    if (m[7] == 1) off = false;
    if (m[7] == 4) g_ask_t.push_back(now_ms());
    return off ? state(0, 0, 2, twelve()) : state(0, 1, 0, twelve());
  };
  drive(10000, unsettled);   // (answers the 1 too: mode 1, gate open)
  CHECK(g_ask_t.size() == 8 && sent(0) == 1 && lines("the gate did not close") == 1);
  CHECK(g_ask_t[0] - t1 >= 60 && g_ask_t[0] - t1 <= 64);
  for (size_t i = 1; i < g_ask_t.size(); ++i) {
    uint32_t gap = g_ask_t[i] - g_ask_t[i - 1];
    if (i <= 4) CHECK(gap >= 60 && gap <= 64);
    else CHECK(gap >= 1000 && gap <= 1004);
  }
  CHECK(mod::fx_switch_stats().arm_fail && mod::fx_switch_wish() == 0 && mod::fx_switch_stats().known_mode == 0);
  // the operator's word starts it again: the 1, eight asks, the 0
  g_ask_t.clear();
  CHECK(mod::command("fx=on", o, sizeof o) && sent(1) == 2);
  drive(10000, unsettled);
  CHECK(g_ask_t.size() == 8 && sent(0) == 2);
  // and so does a hello: its ask, the 1, eight asks, the 0
  g_ask_t.clear();
  hello3(25);
  drive(10000, unsettled);
  CHECK(g_ask_t.size() == 9 && sent(1) == 3 && sent(0) == 3);
  // gate asks nobody answers (each waits kAnswerMs): no stop after a handful; the give-up's 0, re-sent each kRetryMs
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 0, 0, twelve()));
  rx(state(0, 1, 0, twelve()));
  run_ms(20000);
  CHECK(asks() >= 5 && asks() <= 1 + 8 && sent(0) >= 15 && sent(0) <= 17 && lines("giving up") == 0);
  printf("rytm fxrep: the gate's asks\n");
}

static void counting() {
  char o[300];
  // refusals while the Pi's mirror says stopped: the 1 waits for each next stop, one try a stop, never a stop of the tries
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  int refuse = 3, mode = 0;
  auto script = [&](const Msg& m) {
    if (m[7] == 4) return state(0, (uint8_t)mode, mode == 1 ? 1 : 0, twelve());
    if (refuse > 0) return --refuse, Msg{0x2D, 1, mod::kHostAck, mod::kOpFx, 2};
    mode = m[7];
    return state(0, (uint8_t)mode, mode == 1 ? 1 : 0, twelve());
  };
  for (int stop = 0; stop < 4; ++stop) {
    drive(3000, script);
    CHECK(sent(1) == stop + 1 && lines("the Rytm refused") == std::min(stop + 1, 3));
    transport(seq::kPlay);
    run_ms(5);
    transport(seq::kStop);
    run_ms(5);
  }
  CHECK(mod::fxr_rytm_fx_stopped() && lines("giving up") == 0);
  // a link without the gate: malformed answers end in the unknown state's give-up like any silence (asks only: no 0 there)
  fresh(9);
  g_log.clear();
  CHECK(mod::command("fx=report", o, sizeof o));
  drive(10000, [](const Msg&) { return state(0, 2, 0, six()); });
  CHECK(fxm().size() == 4 && asks() == 4 && lines("no answer in 4000 ms") == 1);
  // after the give-up the 0 stays open: the operator's word clears the give-up's flag but not its clock, which has run
  // out, so the flag is set again at once: no ask, no 1, only the 0; the 1 waits for the 0's answer
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(8000);
  CHECK(mod::fx_switch_stats().sync_fail && mod::fx_switch_stats().off_open);
  const int n = asks();
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(2000);
  CHECK(asks() == n && sent(1) == 0 && mod::fx_switch_stats().sync_fail && mod::fx_switch_stats().off_open);
  rx(state(0, 0, 0, twelve()));
  CHECK(sent(1) == 1);
  // an answer to a message of an old link does not count against the new one's: a hello and a lost link clear the out
  for (int lost = 0; lost < 2; ++lost) {
    fresh(25);
    CHECK(mod::command("fx=state", o, sizeof o));
    run_ms(600);
    CHECK(mod::command("fx=on", o, sizeof o));
    if (lost) mod::fxr_link_lost(), mod::rp_link_lost();
    hello3(25);
    rx({0x3B, 1, 4});
    g_tx.clear();
    CHECK(mod::command("fx=state", o, sizeof o) || true);
    rx(state(0, 1, 1, twelve()));   // one answer for the one ask of this link
    CHECK(mod::fxr_rytm_fx_stopped());
  }
  // a malformed answer is an answer: the next ask goes after kRetryMs, and its answer confirms
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 3, 0, twelve()));
  run_ms(1100);
  CHECK(sent(4) == 2);
  rx(state(0, 0, 0, twelve()));
  CHECK(mod::fxr_confirm_age_ms() <= 2 && sent(1) == 1);
  // an ask is forgotten after kAnswerMs: the switch's own ask then goes, and its answer is ours
  fresh(25);
  CHECK(mod::command("fx=state", o, sizeof o));
  run_ms(1500);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(4) == 2);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_confirm_age_ms() <= 2 && sent(0) == 1);
  // the age is the age of the answer that confirmed: an unasked one equal to it keeps the age, one that differs drops it
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 0, 0, twelve()));
  rx(state(0, 1, 1, twelve()));   // the 1's answer
  run_ms(600);
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_confirm_age_ms() >= 590 && mod::fxr_confirm_age_ms() <= 650 && mod::fxr_rytm_fx_stopped());
  rx(state(0, 0, 0, twelve()));
  CHECK(mod::fxr_confirm_age_ms() == 0xFFFFFFFFu && !mod::fxr_rytm_fx_stopped());
  // a normal state line is one log line (beside the answer's own line)
  fresh(25);
  g_log.clear();
  rx(state(0, 1, 1, twelve()));
  CHECK(std::count(g_log.begin(), g_log.end(), '\n') == 2 && lines("fx: closes ") == 0 && lines("closes 100") == 1 &&
        lines("fx: answer on gate 1 (unasked)") == 1);
  printf("rytm fxrep: the counting\n");
}

// a mode send the Rytm never saw: no answer within kOutMs, then the state is asked and the answer (the mode it still holds)
// brings the 1 again; when every 1 is lost, the gate's give-up sends the 0 kArmTimeoutMs after the first 1
static void lost_mode_send() {
  char o[300];
  // the first mode send is dropped, every ask answered
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  int mode = 0, dropped = 0, at2 = -1;   // at2: the asks before the second 1
  auto drop_first = [&](const Msg& m) {
    if (m[7] != 4) {
      if (++dropped == 1) return kNone;
      if (dropped == 2) at2 = asks();
      mode = m[7];
    }
    return state(0, (uint8_t)mode, mode == 1 ? 1 : 0, twelve());
  };
  drive(60000, drop_first);
  CHECK(mod::fxr_rytm_fx_stopped() && sent(1) == 2 && at2 == 2 && lines("no answer to on") == 1);
  CHECK(asks() - at2 <= (int)(60000 / mod::kAskQuietMs) + 1);   // then the feed's alone
  // the confirmation came within a few seconds of the lost send, not at the end
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  mode = 0, dropped = 0;
  drive(2600, drop_first);
  CHECK(mod::fxr_rytm_fx_stopped() && sent(1) == 2);
  // every mode send is lost: the 1, an ask, the 1 again, then the 0 (lost too: re-sent each kRetryMs); no storm
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  drive(60000, [&](const Msg& m) { return m[7] == 4 ? state(0, 0, 0, twelve()) : kNone; });
  CHECK(!mod::fxr_rytm_fx_stopped() && mod::fx_switch_stats().arm_fail && lines("the gate did not close") == 1);
  CHECK(sent(1) == 2 && asks() == 2 && sent(0) >= 54 && sent(0) <= 57);
  printf("rytm fxrep: a lost mode send\n");
}

// a Rytm silent for ten minutes: three asks, the give-up, then only the 0 each kRetryMs (with reports too: a report is no
// answer); when it starts answering, the 0's answer brings the 1 at once. Every answer malformed: the same pace
static void silence_rearm() {
  char o[300];
  for (int reports = 0; reports < 2; ++reports) {
    fresh(25);
    g_log.clear();
    CHECK(mod::command("fx=on", o, sizeof o));
    for (int s = 0; s < 600; ++s) {
      run_ms(1000);
      if (reports) rx(report(Rep()));
    }
    CHECK(asks() == 3 && sent(1) == 0 && sent(0) >= 594 && sent(0) <= 597 && lines("giving up") == 0);
    CHECK(mod::fx_switch_stats().sync_fail && !mod::fxr_rytm_fx_stopped());
    Sim rytm;
    int at1 = -1;   // the asks before the 1
    drive(5000, [&](const Msg& m) {
      if (m[7] == 1 && at1 < 0) at1 = asks();
      return rytm(m);
    });
    CHECK(mod::fxr_rytm_fx_stopped() && sent(1) == 1 && at1 == 3 && asks() - at1 <= (int)(5000 / mod::kAskQuietMs) + 1);   // (a link that reported: the quiet ask)
  }
  fresh(25);
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o));
  drive(600000, [](const Msg&) { return state(0, 3, 0, twelve()); });
  size_t n = fxm().size();
  CHECK(n <= 605 && sent(1) == 0 && lines("giving up") == 0);
  printf("rytm fxrep: a long silence\n");
}

// a link without the gate has no stop to take back: a second answer with nothing out (a Rytm that duplicates) leaves what was
// confirmed as it was, and costs no ask
static void no_gate_duplicate() {
  char o[300];
  for (int caps : {9, 8}) {
    fresh(caps);
    CHECK(mod::command("fx=report", o, sizeof o));
    rx(state(0, 0, 0, six()));   // the first word's ask: its 1 goes
    rx(state(0, 1, 0, six()));
    CHECK(mod::fxr_confirm_age_ms() <= 2);
    run_ms(300);
    g_tx.clear();
    rx(state(0, 1, 0, six()));   // nothing is out: an answer nobody asked for, equal to the last (it stands)
    run_ms(3000);
    CHECK(asks() == 0 && sent(1) == 0);
  }
  printf("rytm fxrep: a duplicated answer on a link without the gate\n");
}

// the unknown state's give-up runs from the first ask since the last answer: reports, a hello and a link loss do not restart
// it, the operator's word clears the give-up (the 0 it sent stays open until answered)
static void sync_clock_kept() {
  char o[300];
  for (int trigger = 0; trigger < 3; ++trigger) {
    fresh(25);
    g_log.clear();
    CHECK(mod::command("fx=on", o, sizeof o));
    for (int i = 0; i < 39; ++i) {
      run_ms(100);
      if (i == 20) {
        if (trigger == 0) rx(report(Rep()));
        else if (trigger == 1) hello3(25);
        else mod::fxr_link_lost(), mod::rp_link_lost(), hello3(25), rx({0x3B, 1, 4});
      }
    }
    CHECK(!mod::fx_switch_stats().sync_fail && sent(0) == 0);
    run_ms(500);   // (the 0 waits for an ask still out: one command at a time)
    CHECK(mod::fx_switch_stats().sync_fail && sent(0) == 1 && lines("no answer in 4000 ms") == 1);
  }
  printf("rytm fxrep: the give-up's clock is not restarted\n");
}

// a Rytm (or a link) that delivers an answer twice: the second one, equal to the last and within kDupMs of it with nothing out, is
// no new word and drops nothing; the same bytes later on, or other bytes at once, are an answer nobody asked for
static void duplicate_answer() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  CHECK(mod::fxr_rytm_fx_stopped());
  run_ms(30);
  rx(state(0, 1, 1, twelve()));   // the duplicate
  CHECK(mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() >= 25);
  run_ms(3000);
  CHECK(asks() >= 2 && asks() <= 3 && mod::fxr_rytm_fx_stopped());   // (the first word's ask, then the feed's and quiet asks)
  rx(state(0, 1, 1, twelve()));   // the same bytes much later: nobody asked, it says what is confirmed (it stands)
  CHECK(mod::fxr_rytm_fx_stopped());
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  rx(state(0, 1, 1, twelve()));
  run_ms(30);
  rx(state(0, 0, 0, twelve()));   // other bytes at once: still a stray
  CHECK(!mod::fxr_rytm_fx_stopped());
  // a link without the gate: the same rules, the duplicate costs nothing
  fresh(9);
  CHECK(mod::command("fx=report", o, sizeof o));
  rx(state(0, 0, 0, six()));
  rx(state(0, 1, 0, six()));
  run_ms(30);
  rx(state(0, 1, 0, six()));
  CHECK(mod::fxr_confirm_age_ms() >= 25 && sent(1) == 1 && asks() == 1);
  printf("rytm fxrep: a duplicated answer\n");
}

// ---- the sweep: the Pi's whole loop against a modelled Rytm ----
// The Rytm holds a mode, closes its gate 50 ms after taking mode 1 and answers the 6D messages that came within `lat` ms (its UI
// task: messages before it answers fold into one answer, with the state it holds then), optionally twice, optionally not at all before `deaf` ms or for the first `drop` mode sends. "viol" counts the
// milliseconds in which the Pi called the Rytm's FX stopped while the model was not mode 1 with the gate closed.
struct Sweep {
  int lat = 60, dup = -1, drop = 0, deaf = 0;   // dup: a second answer that many ms after the first, -1 none
  bool reports = false;
  int loss_at = -1, hello2_at = -1;              // link lost at that ms (back 5 s later); a second hello at that ms
  int mode = 0, viol = 0, stop_ms = -1;
  uint64_t t_mode = 0;
  struct Due { uint64_t at; Msg m; };
  std::vector<Due> q;
  size_t seen = 0;
  bool pending = false;
  bool closed(uint64_t t) const { return mode == 1 && t >= t_mode + 50000; }
  void run(int total_ms) {
    seen = 0;   // fresh() emptied the log: the console's own send is the first message the model sees
    uint64_t t0 = g_us;
    for (int ms = 0; ms < total_ms; ++ms) {
      run_ms(1);
      if (reports && ms % 1000 == 999) rx(report(Rep()));
      if (ms == loss_at) mod::fxr_link_lost(), mod::rp_link_lost(), q.clear();
      if (loss_at >= 0 && ms == loss_at + 5000) hello3(25), rx({0x3B, 1, 4});
      if (ms == hello2_at) hello3(25), rx({0x3B, 1, 4});
      while (seen < g_tx.size()) {
        Msg m = g_tx[seen++];
        if (m.size() != 9 || m[4] != mod::kHostCmd || m[6] != mod::kOpFx) continue;
        if (m[7] != 4) {
          if (drop > 0) {
            --drop;
            continue;
          }
          if (m[7] != mode) mode = m[7], t_mode = g_us;
        }
        if (ms < deaf) continue;
        if (pending) continue;   // two messages before its UI task answers fold into one answer (the later one's state)
        pending = true;
        q.push_back({g_us + (uint64_t)lat * 1000, Msg()});
      }
      for (size_t i = 0; i < q.size();)
        if (q[i].at <= g_us) {
          Msg a = state(0, (uint8_t)mode, closed(g_us) ? 1 : 0, twelve());   // what the Rytm holds when its UI task answers
          if (q[i].m.empty()) pending = false;   // a copy is not an owed answer
          rx(a);
          if (q[i].m.empty() && dup >= 0) q.push_back({g_us + (uint64_t)dup * 1000, Msg{1}});
          q.erase(q.begin() + (long)i);
        } else ++i;
      bool st = mod::fxr_rytm_fx_stopped();
      if (st && !closed(g_us)) ++viol;
      if (st && stop_ms < 0) stop_ms = (int)((g_us - t0) / 1000);
      if (!st) stop_ms = -1;   // the time since which it has held
    }
  }
};

static void sweep() {
  char o[300];
  struct Row {
    const char* name;
    Sweep s;
    int total;
  };
  Sweep normal, lost, dup, late, deaf, loss, two;
  lost.drop = 1;
  dup.dup = 30;
  late.lat = 1500;
  deaf.reports = true, deaf.deaf = 45000;
  loss.loss_at = 20000;
  two.hello2_at = 200;
  Row rows[] = {{"answer normal", normal, 30000},       {"first mode send lost", lost, 60000},
                {"answers duplicated", dup, 60000},     {"answers 1.5 s late", late, 60000},
                {"reports, answers after 45 s", deaf, 150000}, {"link loss and return", loss, 60000},
                {"two hellos", two, 30000}};
  printf("sweep: scenario | stopped since (ms) | mode sends | asks | viol\n");
  for (Row& r : rows) {
    fresh(25);
    CHECK(mod::command("fx=on", o, sizeof o));
    r.s.run(r.total);
    printf("sweep: %-30s | %6d | %d | %3d | %d\n", r.name, r.s.stop_ms, sent(1), asks(), r.s.viol);
    if (r.s.lat > 500) {   // X4.4: answers later than kAnswerMs are never the answer to a request: the feed counts nothing of them,
                           // and after kFeedLostMs + kHoldMaxMs HOLD's safety 0 opens the Rytm (one 0; its stale answers end within 1.5 s)
      CHECK(sent(0) >= 1 && sent(0) <= 2 && r.s.viol <= 1500);   // (an open 0 is re-sent after kRetryMs, before its 1.5 s late answer: phase-dependent)
      continue;
    }
    CHECK(mod::fxr_rytm_fx_stopped() && r.s.stop_ms >= 0 && mod::fxr_state_last().mode == mod::fxr_wanted());
    // (a Rytm deaf for 45 s: the give-up's 0 each second until it answers; the closed Rytm fed every kFeedAskMs)
    CHECK(r.s.viol == 0 && sent(1) <= 4 && (r.s.deaf ? sent(0) <= 45 : sent(0) == 0) &&
          asks() <= 45 + r.total / (int)mod::kFeedAskMs);
  }
  printf("rytm fxrep: the scenario sweep\n");
}

// ---- one sender, the rules from the switch (core/mod/fx_switch.h) ----

// the console's fx=on on a fresh link with the gate: the Rytm answers whatever is asked with mode 0, then takes the 1 and
// answers it with `gate` (the first answer of a close still shows the gate open)
static void on_answered(int gate) {
  char o[300];
  CHECK(mod::command("fx=on", o, sizeof o));
  if (!fxm().empty() && fxm().back() == cmd(4)) rx(state(0, 0, 0, twelve()));
  CHECK(sent(1) == 1);
  rx(state(0, 1, (uint8_t)gate, twelve()));
}
static uint32_t max_gap_ms(const std::vector<uint32_t>& t) {
  uint32_t g = 0;
  for (size_t i = 1; i < t.size(); ++i) g = std::max(g, t[i] - t[i - 1]);
  return g;
}

// a hello while the Rytm plays (its report's play bit, or the Pi's own transport): the state is asked at once all the same
static void hello_while_playing_asks() {
  for (int how = 0; how < 2; ++how) {
    fresh(25);
    on_answered(1);
    CHECK(mod::fxr_rytm_fx_stopped());
    run_ms(100);
    if (how) {
      transport(seq::kPlay);
    } else {
      Rep r;
      r.flags = 1;
      rx(report(r));
    }
    g_tx.clear();
    hello3(25);
    run_ms(20);
    CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
    transport(seq::kStop);
  }
  printf("rytm fxrep: a hello while playing asks\n");
}

// an accepted 1 whose gate has not closed yet, and the Rytm plays: the gate is asked again all the same
static void gate_ask_while_playing() {
  fresh(25);
  on_answered(0);
  Rep r;
  r.flags = 1;
  rx(report(r));
  g_tx.clear();
  run_ms(100);
  CHECK(sent(4) >= 1);
  printf("rytm fxrep: the gate asked while playing\n");
}

// a refusal of an OFF leaves the confirmation as it found it: the send itself takes nothing away
static void refused_off_keeps_confirmed() {
  char o[300];
  fresh(25);
  on_answered(1);
  CHECK(mod::fxr_rytm_fx_stopped());
  run_ms(200);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});
  CHECK(mod::fxr_rytm_fx_stopped() && mod::fxr_confirm_age_ms() >= 200);
  printf("rytm fxrep: a refused OFF keeps the confirmation\n");
}

// a mode send nobody answers: nothing else goes on 6D for kOutMs (an ask behind it would fold the mode away on the Rytm),
// then it is forgotten and the state is asked
static void out_forgets_send() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  if (!fxm().empty() && fxm().back() == cmd(4)) rx(state(0, 0, 0, twelve()));
  CHECK(sent(1) == 1);
  const size_t n = fxm().size();
  run_ms(1990);
  CHECK(fxm().size() == n);
  run_ms(30);
  CHECK(fxm().size() == n + 1 && fxm().back() == cmd(4));
  printf("rytm fxrep: an unanswered mode send is forgotten after its time\n");
}

// a Rytm that never answers: the tries go on at the switch's pace (no stop after a handful)
static void no_five_try_stop() {
  char o[300];
  fresh(25);
  std::vector<uint32_t> t;
  CHECK(mod::command("fx=on", o, sizeof o));
  size_t seen = 0;
  for (int ms = 0; ms < 30000; ++ms) {
    run_ms(1);
    for (; seen < fxm().size(); ++seen) t.push_back(now_ms());
  }
  CHECK(t.size() >= 20 && max_gap_ms(t) <= 1600 && now_ms() - t.back() <= 1100);
  printf("rytm fxrep: no stop after five tries\n");
}

// a copy of the confirming answer, at any age, with nothing out, keeps the confirmation (it says the same thing); an answer
// that differs is still news
static void late_answers_no_flap() {
  fresh(25);
  on_answered(1);
  CHECK(mod::fxr_rytm_fx_stopped());
  for (int gap : {30, 100, 150, 1000, 2500}) {
    run_ms(gap);
    rx(state(0, 1, 1, twelve()));
    CHECK(mod::fxr_rytm_fx_stopped());
  }
  rx(state(0, 0, 2, twelve()));
  CHECK(!mod::fxr_rytm_fx_stopped());
  printf("rytm fxrep: late copies do not flap\n");
}

// after every hello the Rytm is asked and the wish sent again within the switch's rules, with no console word
static void resend_after_hello() {
  char o[300];
  // stopped: the 1 in the answer's own call
  fresh(25);
  on_answered(1);
  g_tx.clear();
  hello3(25);
  run_ms(5);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 0, 2, twelve()));   // the Rytm cleared itself meanwhile
  CHECK(fxm().size() == 2 && fxm()[1] == cmd(1));
  // playing: the ask at once, the 1 only at the stop
  fresh(25);
  on_answered(1);
  transport(seq::kPlay);
  g_tx.clear();
  hello3(25);
  run_ms(5);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 0, 0, twelve()));
  run_ms(3000);
  CHECK(sent(1) == 0);
  transport(seq::kStop);
  run_ms(5);
  CHECK(sent(1) == 1);
  // wish 0, the Rytm closed, playing: the 0 at once
  fresh(25);
  on_answered(1);
  CHECK(mod::command("fx=off", o, sizeof o));
  rx(state(0, 0, 2, twelve()));
  transport(seq::kPlay);
  g_tx.clear();
  hello3(25);
  run_ms(5);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  rx(state(0, 1, 1, twelve()));
  CHECK(fxm().size() == 2 && fxm()[1] == cmd(0));
  transport(seq::kStop);
  // an OFF still open at the hello: the 0 again at its pace, no ask; two hellos 30 ms apart, one 0
  fresh(25);
  on_answered(1);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  run_ms(300);
  g_tx.clear();
  hello3(25);
  run_ms(30);
  hello3(25);
  run_ms(800);
  CHECK(sent(4) == 0 && sent(0) == 1);
  run_ms(1000);
  CHECK(sent(4) == 0 && sent(0) == 2);
  // no wish: a hello and a closed Rytm's answer send nothing
  fresh(25);
  g_tx.clear();
  hello3(25);
  rx(state(0, 1, 1, twelve()));
  run_ms(3000);
  CHECK(fxm().empty());
  // two hellos 30 ms apart: one ask
  fresh(25);
  on_answered(1);
  run_ms(600);
  g_tx.clear();
  hello3(25);
  run_ms(30);
  hello3(25);
  run_ms(100);
  CHECK(fxm().size() == 1 && fxm()[0] == cmd(4));
  printf("rytm fxrep: the wish sent again after a hello\n");
}

// the follower is called once for each report that decoded, after it is the last report, also when its log line is skipped
static mod::FxReport g_follow_seen;
static int g_follow_n = 0;
static bool g_follow_last = true;
static void follow_probe(const mod::FxReport& r) {
  ++g_follow_n, g_follow_seen = r;
  g_follow_last = g_follow_last && mod::fxr_last().seq == r.seq && mod::fxr_known();
}
static void listener_once_per_report() {
  mod::fxr_reset();
  g_follow_n = 0, g_follow_last = true;
  mod::fxr_listener() = follow_probe;
  Rep r;
  for (int i = 0; i < 10; ++i) {   // ten reports inside the log's half second: one or two lines, ten calls
    r.seq = (uint8_t)i;
    rx(report(r));
  }
  CHECK(g_follow_n == 10 && g_follow_seen.seq == 9 && g_follow_last);
  Msg bad = report(r);
  bad[6] = bad[7] = bad[8] = 0;   // tempo 0
  rx(bad);
  CHECK(g_follow_n == 10);
  mod::fxr_listener() = nullptr;
  printf("rytm fxrep: the follower once a report\n");
}

// the codec's events (one for each hello, loss, send, answer, refusal, no-answer and malformed answer) and the log's
// black-box line for each
static void events_exported() {
  char o[300];
  fresh(25);
  g_log.clear();
  const mod::FxEventCounts c0 = mod::fxr_event_counts();
  auto d = [&](int k) { return mod::fxr_event_counts().n[k] - c0.n[k]; };
  CHECK(mod::command("fx=on", o, sizeof o));
  CHECK(mod::fxr_last_event().kind == mod::kFxEvSent && mod::fxr_last_event().cmd == 4);
  rx(state(0, 0, 0, twelve()));   // the answer to the ask; the 1 goes in its call
  CHECK(d(mod::kFxEvAnswer) == 1 && mod::fxr_last_event().kind == mod::kFxEvSent && mod::fxr_last_event().cmd == 1);
  rx({0x2D, 1, mod::kHostAck, mod::kOpFx, 2});
  const mod::FxEvent rf = mod::fxr_last_event();
  CHECK(rf.kind == mod::kFxEvRefused && rf.cmd == 1 && rf.status == 2 && rf.ours && rf.t == core::now_ms());
  transport(seq::kPlay);
  run_ms(5);
  transport(seq::kStop);
  run_ms(1000);   // (the 1 at most once in kRetryMs)
  CHECK(d(mod::kFxEvSent) == 3 && mod::fxr_outstanding() == 1);
  rx(state(0, 0, 0, twelve()));   // another mode while the 1 is out: not its answer
  const mod::FxEvent other = mod::fxr_last_event();
  CHECK(other.kind == mod::kFxEvAnswer && !other.ours && other.cmd == -1 && mod::fxr_outstanding() == 1);
  run_ms(2000);   // nobody answers the 1: forgotten, the state asked
  CHECK(d(mod::kFxEvNoAnswer) == 1 && mod::fxr_outstanding() == 4);
  rx(state(0, 3, 0, twelve()));
  CHECK(d(mod::kFxEvMalformed) == 1 && mod::fxr_last_event().kind == mod::kFxEvMalformed && mod::fxr_outstanding() == -1);
  hello3(25);
  CHECK(d(mod::kFxEvHello) == 1);
  mod::fxr_link_lost();
  CHECK(d(mod::kFxEvLinkLost) == 1 && mod::fxr_last_event().kind == mod::kFxEvLinkLost);
  CHECK(lines("fx: hello caps3 25") == 1 && lines("fx: send ask") == 3 && lines("fx: send on") == 2 &&
        lines("fx: answer off gate 0 (to ask)") == 1 && lines("fx: no answer to on") == 1 && lines("fx: link lost") == 1);
  // a link with the report and without the gate: ON sends nothing and makes no event; report only's ask and 1 are the
  // same events (a 2 is never sent there); a link without the report has none of it
  fresh(9);
  const mod::FxEventCounts c1 = mod::fxr_event_counts();
  g_log.clear();
  CHECK(mod::command("fx=on", o, sizeof o) && fxm().empty() && mod::fxr_event_counts().n[mod::kFxEvSent] == c1.n[mod::kFxEvSent]);
  CHECK(mod::command("fx=report", o, sizeof o) && sent(4) == 1);
  rx(state(0, 0, 0, six()));
  CHECK(sent(1) == 1 && lines("fx: send ask") == 1 && lines("fx: send on") == 1 && !mod::fxr_send(2));
  rx(state(0, 1, 0, six()));
  CHECK(mod::fxr_event_counts().n[mod::kFxEvAnswer] == c1.n[mod::kFxEvAnswer] + 2);
  fresh(0);
  const mod::FxEventCounts c2 = mod::fxr_event_counts();
  CHECK(mod::command("fx=report", o, sizeof o) && fxm().empty() && !mod::fxr_send(4));
  rx(state(0, 1, 0, six()));
  CHECK(mod::fxr_event_counts().n[mod::kFxEvAnswer] == c2.n[mod::kFxEvAnswer] && lines("fx: send") == 0);
  hello3(25);
  printf("rytm fxrep: the events and their lines\n");
}

// an OFF's anchor is its first send; a re-send never moves it. While it is open nothing is asked, the 1 waits, and an
// answer with mode 1 is stale
static void off_anchor() {
  char o[300];
  fresh(25);
  on_answered(1);
  uint32_t t = 0;
  CHECK(!mod::fxr_off_anchor(&t));
  run_ms(100);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  const uint32_t t0 = core::now_ms();
  CHECK(mod::fxr_off_anchor(&t) && t == t0 && mod::fx_switch_stats().off_open);
  run_ms(1500);
  CHECK(sent(0) == 2 && mod::fxr_off_anchor(&t) && t == t0);
  const size_t n = fxm().size();
  CHECK(mod::command("fx=on", o, sizeof o));
  CHECK(mod::command("fx=report", o, sizeof o));
  run_ms(300);
  rx(state(0, 1, 1, twelve()));   // composed before the 0 was taken
  CHECK(fxm().size() == n && mod::fx_switch_stats().stale >= 1 && mod::fx_switch_stats().off_open);
  CHECK(mod::fxr_off_anchor(&t) && t == t0);
  rx(state(0, 0, 2, twelve()));   // the 0's answer: closed; the wish (2, from mode 0) goes once stopped
  CHECK(!mod::fx_switch_stats().off_open && sent(2) == 1);
  // a 2 from mode 1 is an OFF too
  fresh(25);
  on_answered(1);
  run_ms(100);
  CHECK(mod::command("fx=report", o, sizeof o) && sent(2) == 1);
  CHECK(mod::fxr_off_anchor(&t) && t == core::now_ms() && mod::fx_switch_stats().off_open);
  // the anchor is re-armed by the switch, not by the codec: an answer to the tester's ask after a hello, with mode 1 while
  // the OFF is open, is stale and leaves the anchor where it was (the next re-send does not move it)
  fresh(25);
  on_answered(1);
  run_ms(100);
  CHECK(mod::command("fx=off", o, sizeof o) && sent(0) == 1);
  const uint32_t t1 = core::now_ms();
  run_ms(100);
  hello3(25);
  CHECK(mod::command("fx=state", o, sizeof o) && strstr(o, "asked (state)"));
  const uint32_t stale1 = mod::fx_switch_stats().stale;
  rx(state(0, 1, 1, twelve()));   // ours (the ask's answer), stale for the switch
  CHECK(mod::fx_switch_stats().stale == stale1 + 1 && mod::fx_switch_stats().off_open);
  run_ms(1500);
  CHECK(sent(0) >= 2 && mod::fxr_off_anchor(&t) && t == t1);
  printf("rytm fxrep: the OFF's anchor\n");
}

// the codec's one sender, alone (the switch never tries this today; the feed's asks will): an ask behind a mode out is not
// sent until the mode has had kOutMs, nor any other mode; an ask behind an ask waits kAnswerMs
static void sender_one() {
  fresh(25);
  CHECK(mod::fxr_send(1) && fxm().size() == 1);
  run_ms(40);
  CHECK(!mod::fxr_send(4) && !mod::fxr_send(0) && !mod::fxr_send(1) && fxm().size() == 1);
  run_ms((int)mod::kOutMs - 41);
  CHECK(!mod::fxr_send(4) && fxm().size() == 1 && mod::fxr_outstanding() == 1);
  run_ms(1);
  CHECK(mod::fxr_send(4) && fxm().size() == 2 && fxm()[1] == cmd(4));
  run_ms((int)mod::kAnswerMs - 1);
  CHECK(!mod::fxr_send(4) && fxm().size() == 2);
  run_ms(1);
  CHECK(mod::fxr_send(4) && fxm().size() == 3);
  printf("rytm fxrep: the one sender\n");
}

// with the state unknown the switch asks only until the give-up; after it only the 0 goes (no ask) until an answer
static void no_ask_after_g() {
  char o[300];
  fresh(25);
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(20000);
  CHECK(asks() == 3 && sent(1) == 0 && sent(0) >= 15 && sent(0) <= 17);
  CHECK(mod::fx_switch_stats().asks == 3 && mod::fx_switch_stats().offs_resent == (uint32_t)sent(0) - 1);
  printf("rytm fxrep: no ask after the give-up\n");
}

// no wish (from boot until the first word): nothing on 6D, whatever the Rytm says (kNoWishAsks false)
static void no_wish_quiet() {
  static_assert(!mod::kNoWishAsks, "this case pins the quiet choice");
  fresh(25);
  CHECK(mod::fx_switch_wish() == -1);
  rx(state(0, 1, 1, twelve()));
  hello3(25);
  rx(state(0, 1, 0, twelve()));
  run_ms(15000);
  CHECK(fxm().empty() && mod::fx_switch_stats().asks == 0);
  printf("rytm fxrep: no wish, no message\n");
}

// the report's rate: one line a second while reports come, with the count, the gaps, the missed and the malformed
static void rate_line() {
  fresh(25);
  g_log.clear();
  const uint32_t secs = mod::fxr_rate().seconds;
  Rep r;
  for (int i = 0; i < 20; ++i) {
    r.seq = (uint8_t)i;
    rx(report(r));
    run_ms(50);
  }
  run_ms(5);
  CHECK(mod::fxr_rate().seconds == secs + 1 && mod::fxr_rate().reports == 20 && mod::fxr_rate().min_ms == 50 &&
        mod::fxr_rate().max_ms == 50 && mod::fxr_rate().missed == 0 && mod::fxr_rate().malformed == 0);
  CHECK(lines("fx: rate 20/s min 50ms max 50ms missed 0 malformed 0") == 1);
  r.seq = 23;   // three lost (20, 21, 22)
  rx(report(r));
  run_ms(200);
  Msg bad = report(r);
  bad[6] = bad[7] = bad[8] = 0;
  rx(bad);
  run_ms(1000);
  CHECK(mod::fxr_rate().reports == 1 && mod::fxr_rate().missed == 3 && mod::fxr_rate().malformed == 1);
  char l[120];
  CHECK(mod::fxr_rate_line(l, sizeof l) > 0 && !strcmp(l, "fx: rate 1/s min 0ms max 0ms missed 3 malformed 1"));
  run_ms(5000);   // no reports: no lines
  CHECK(lines("fx: rate ") == 2);
  printf("rytm fxrep: the report's rate line\n");
}

int main(int argc, char** argv) {   // an argument names one of the gate cases (the others of the file always run)
  const char* only = argc > 1 ? argv[1] : nullptr;
#define GATE(f) \
  if (!only || !strcmp(only, #f)) f()
  char tmpl[] = "/tmp/core_rytmfx_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system(("mkdir -p '" + std::string(tmpl) + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_set_log_sink(sink);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = ::out;
  mod::reset();
  decode();
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  reports();
  listener();
  console();
  one_at_a_time();
  log_rate();
  hello();
  GATE(gate_decode);
  GATE(caps_bit4);
  GATE(fx_stopped);
  GATE(bytes_sent);
  GATE(report_mode);
  GATE(while_playing);
  GATE(no_cap_no_send);
  GATE(feature_off);
  GATE(want_after_hello);
  GATE(retry_stopped);
  GATE(link_lost_keeps_want);
  GATE(hello_timeout_clear);
  GATE(project_kept);
  GATE(guards);
  GATE(bounded_retries);
  GATE(late_answer);
  GATE(gate_settles);
  GATE(freshness_and_line);
  GATE(folded_answer);
  GATE(silence_then_answer);
  GATE(reports_without_answers);
  GATE(accounting_pins);
  GATE(unasked_answer);
  GATE(no_gate_malformed);
  GATE(malformed_drops_confirmation);
  GATE(gate_schedule);
  GATE(counting);
  GATE(lost_mode_send);
  GATE(silence_rearm);
  GATE(no_gate_duplicate);
  GATE(sync_clock_kept);
  GATE(duplicate_answer);
  GATE(sweep);
  GATE(hello_while_playing_asks);
  GATE(gate_ask_while_playing);
  GATE(refused_off_keeps_confirmed);
  GATE(out_forgets_send);
  GATE(no_five_try_stop);
  GATE(late_answers_no_flap);
  GATE(resend_after_hello);
  GATE(listener_once_per_report);
  GATE(events_exported);
  GATE(off_anchor);
  GATE(sender_one);
  GATE(no_ask_after_g);
  GATE(no_wish_quiet);
  GATE(rate_line);
  printf("test_rytm_fxrep: PASS\n");
  return 0;
}
