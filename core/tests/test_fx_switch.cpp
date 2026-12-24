// core/tests/test_fx_switch.cpp - FX OFFLOAD's switch (core/mod/fx_switch.h) against the model Rytm (tests/rytm_model.h):
// the wire both ways through the engine, the clock faked. The switch's output (the stock return's target) is what these
// cases judge: when the Pi's pair may be heard, and that it never is while the Rytm's own effects run.
// The machine drives the output (X4.4): fx_switch_output() is AUDIBLE or RINGOUT as core 0 sees it. Each case returns its first
// failed assertion; none is red by design any more.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "host/core_port.h"
#include "mod/fx_switch.h"
#include "mod/mod.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "mod/rytm_retgain.h"
#include "mod/scmode.h"
#include "platform.h"
#include "rytm_model.h"
#include "seq/seq.h"
#include "ui/fx_gate.h"
#include "ui/remote.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static uint64_t g_us = 1000000;
static std::string g_log;
static RytmModel g_r;
static std::vector<Msg> g_tx;   // every message the Pi sent
static std::vector<uint32_t> g_tx_ms;   // and when
static bool g_lose_offs = false;   // the Pi's 0s are lost on the way to the Rytm
static void sink(const char* l, int n) { g_log.append(l, n).append("\n"); }
static void out(const uint8_t* m, int n) {
  g_tx.emplace_back(m, m + n), g_tx_ms.push_back(now_ms());
  if (g_lose_offs && RytmModel::is_fx_request(g_tx.back()) && g_tx.back()[7] == mod::kFxOff) return;
  g_r.from_pi(g_tx.back(), now_ms());
}
static void rx(std::vector<uint8_t> body) {
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
static bool g_reports = false;   // the model also reports (2D 01 6E) each second while its mode is on
static uint32_t g_t_rep = 0;
static uint8_t g_seq = 0;
static Msg report_msg(uint8_t seq, bool play) {
  Msg b = {0x2D, 1, 0x6E, 1, seq, (uint8_t)(play ? 1 : 0), 0, 0x75, 0x30};   // tempo 15000 (125 BPM)
  for (int i = 0; i < 18 + 1 + 36; ++i) b.push_back(0x20), b.push_back(0);
  return b;
}
// one millisecond: the engine's tick (4 x 250 us), then what the model sends by then
static bool g_stall = false;   // the Pi's control side stalled: its ticks do not run and it reads nothing (the clock and the
                               // model do), and only its UI's 3C keepalive goes out, every 250 ms
// the Pi's output stage, a ms of it (FillOut's scale + duck, rytm_retgain.h): g_pi_amp on USB 0..3 (the Pi's other audio:
// voices, loops; 0 silent), the lowest duck gain and when it first reached 0 kept for the x4-step cases
static int32_t g_pi_amp = 0;
static float g_min_duck = 1.0f;
static uint32_t g_t_duck0 = 0;
static void pi_out() {
  const int kF = 8, kC = 12;
  const uint8_t ch[4] = {0, 1, 2, 3};
  for (int b = 0; b < 6; ++b) {
    int32_t F[kF * kC] = {};
    for (int f = 0; f < kF; ++f)
      for (int c = 0; c < 4; ++c) F[f * kC + c] = g_pi_amp;
    const float sc = mod::retgain_out_scale();
    mod::retgain_scale_block(F, kF, kC, ch, sc);
    mod::retgain_duck_block(F, kF, kC, ch, sc);
  }
  g_min_duck = std::min(g_min_duck, mod::retgain_duck_gain());
  if (!g_t_duck0 && mod::retgain_duck_gain() == 0.0f) g_t_duck0 = now_ms();
}
static void step() {
  for (int i = 0; i < 4; ++i) {
    g_us += 250, host_fake_time(true, g_us);
    if (!g_stall) mod::tick(now_us());
  }
  pi_out();
  const uint32_t now = now_ms();
  if (g_stall && now % 250 == 0) g_r.from_pi({0xF0, 0x7D, 0x52, 0x54, 0x3C, 1, 0xF7}, now);
  for (auto& m : g_r.run(now))
    if (!g_stall) engine_sysex(m.data(), (int)m.size());   // (a stalled control side reads nothing: no answer, no report, no event)
  if (g_reports && !g_stall && g_r.port && g_r.mode != 0 && now - g_t_rep >= 1000) {
    g_t_rep = now;
    rx(report_msg(g_seq++ & 0x7F, g_r.playing));
  }
}
static void run_ms(int ms) {
  for (int i = 0; i < ms; ++i) step();
}
// run until `c` holds or `ms` pass; true when it held
template <class F> static bool until(int ms, F c) {
  for (int i = 0; i < ms; ++i) {
    if (c()) return true;
    step();
  }
  return c();
}
static void transport(int st) {
  g_r.playing = st != seq::kStop;
  rx({0x2D, 1, seq::kTransport, (uint8_t)st, 0, 0, 0, 0});
}
static int out1() { return mod::fx_switch_output(); }
static bool cmd(const char* c) {
  char o[300];
  return mod::command(c, o, sizeof o);
}
// a fresh link to a model Rytm with caps3 `caps3`, stopped, its mode 0, nothing wished
static void fresh(int caps3 = 25) {
  g_r = RytmModel();
  g_r.next_tick = now_ms() + 7;
  g_r.gate_build = (caps3 & 16) != 0;
  g_reports = false, g_lose_offs = false, g_stall = false;
  mod::fxr_reset();
  mod::fx_switch_config(true, false), mod::fx_switch_usb_mirror(false);   // (the Pi's boot guards: kept through the reset)
  transport(seq::kStop);
  rx({0x35, 1, 0, 40, 127, 63, 2, (uint8_t)caps3});
  g_tx.clear(), g_tx_ms.clear(), g_log.clear();
}
static bool is_6d(const Msg& m, int mode) {
  return m.size() == 9 && m[4] == mod::kHostCmd && m[6] == mod::kOpFx && m[7] == mode;
}
static int sent(int mode) {
  int n = 0;
  for (auto& m : g_tx) n += is_6d(m, mode);
  return n;
}
// the first and the last send of `mode` at or after `from` (ms; 0: none)
static uint32_t first_sent(int mode, uint32_t from) {
  for (size_t i = 0; i < g_tx.size(); ++i)
    if (is_6d(g_tx[i], mode) && g_tx_ms[i] >= from) return g_tx_ms[i];
  return 0;
}
static uint32_t last_sent(int mode) {
  for (size_t i = g_tx.size(); i-- > 0;)
    if (is_6d(g_tx[i], mode)) return g_tx_ms[i];
  return 0;
}
// the link lost (the model's port down too) and a new hello
static void unlink() {
  g_r.port = false;
  mod::fxr_link_lost(), mod::rp_link_lost();
}
static void hello() {
  g_r.port = true;
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});
  rx({0x3B, 1, 4});
}
// the ON wish; the model closes and the Pi has seen it (true: the link and the ON path work, whatever drives the output)
static bool on_closes(int within_ms = 1000) {
  CHECK(cmd("fx=on"));
  return until(within_ms, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); });
}
// AUDIBLE: the switch's output has reached 1 (after the ON path above has closed the Rytm)
static bool output_on(int within_ms = 1000) {
  return until(within_ms, [] { return out1() == 1; });
}

// ---- the cases: each returns the first assertion that failed (nullptr: all held) ----
#define EXPECT(c) \
  do {            \
    if (!(c)) return "line " CORE_STR_(__LINE__) ": " #c; \
  } while (0)
#define CORE_STR_(x) CORE_STR__(x)
#define CORE_STR__(x) #x

// the output is 1 only on a link with caps3 bit 4 whose Rytm answered A(1, 1). Control first: the model closes, the
// output follows within a tick of the answer; then a gate that stays open (0) and one that flushes (2) keep it at 0
static const char* gate_required() {
  for (int how = 0; how < 4; ++how) {   // the Rytm's gate not closed (0, 2) and the Pi's own guard (no stock pair): each takes it away
    fresh();
    EXPECT(on_closes());
    EXPECT(output_on());   // the control: closed, confirmed, the output follows
    if (how == 0 || how == 1) {
      g_r.gate = how == 0 ? 0 : 2;   // unasked A(1, 0 / 2): the gate is not closed
      g_r.answer(g_r.state_msg(), now_ms());
    } else if (how == 2) {
      mod::fx_switch_config(false, false);   // no stock pair: the wish is nothing, the Rytm is opened
    } else {
      mod::fx_switch_config(true, true), mod::fx_switch_usb_mirror(true);   // the 4x cannot be set
    }
    run_ms(2);
    if (how < 2) {
      EXPECT(out1() == 0);   // (the Rytm's own FX may come back: the Pi is silent within the tick)
    } else {   // the Pi's own guard: the 0 goes, the tail plays out (RINGOUT) and the output is 0 at its end
      EXPECT(sent(mod::kFxOff) == 1);
      run_ms((int)mod::kOffTailMs + (int)mod::kFadeMs);
      EXPECT(out1() == 0);
    }
  }
  fresh(9);   // no bit 4: nothing is sent, the Rytm stays as it was
  g_r.gate_build = false;
  CHECK(cmd("fx=on"));
  run_ms(3000);
  EXPECT(out1() == 0 && g_r.mode == 0 && sent(mod::kFxOn) == 0);
  return nullptr;
}

// ON: the target goes to 1 only at A(1, 1), never at the 1's send or at A(1, 0); the gate asked again 60 ms after
static const char* on_arming_render() {
  fresh();
  CHECK(cmd("fx=on"));
  bool early = false;
  const bool got = until(1000, [&] {
    if (out1() == 1 && !g_r.closed()) early = true;
    return out1() == 1;
  });
  EXPECT(g_r.closed() && mod::fxr_rytm_fx_stopped());   // (the ON path works: the claim below is the output alone)
  EXPECT(got);
  EXPECT(!early);
  return nullptr;
}

// OFF from AUDIBLE: the output stays 1 for the tail and is 0 by t_off + kOffTailMs + kFadeMs, whether the answer comes
// at once, 1.2 s late or never; a re-send of the 0 does not move t_off
static const char* off_ringout_anchor() {
  for (int how = 0; how < 3; ++how) {
    fresh();
    EXPECT(on_closes());
    EXPECT(output_on());
    if (how == 1) g_r.lat_ms = 1200;
    if (how == 2) g_r.deaf = true;
    CHECK(cmd("fx=off"));
    uint32_t t_off = 0;
    EXPECT(mod::fxr_off_anchor(&t_off));
    run_ms((int)mod::kOffTailMs - 20);
    EXPECT(out1() == 1);
    run_ms(20 + (int)mod::kFadeMs);
    EXPECT(out1() == 0);
    uint32_t t2 = 0;
    run_ms(2000);
    EXPECT(mod::fxr_off_anchor(&t2) && t2 == t_off);
  }
  return nullptr;
}

// review X4.4: the render flag (which kills the pair's tank) outlives the target by the fade and the Pi's latency, so core 0's fade is
// never cut short; and a usb switch to mirror with stockfx4x=1 while audible does not repeat the refused 4x (one log line, not a flood)
static int log_lines(const char* what);
static const char* render_outlives_fade() {
  fresh();
  EXPECT(on_closes());
  EXPECT(output_on());
  CHECK(cmd("fx=off"));
  run_ms((int)mod::kOffTailMs - 5);
  EXPECT(out1() == 1 && mod::fx_switch_render());
  run_ms(10);   // the tail is over: target 0, the pair still renders for the fade
  EXPECT(out1() == 0 && mod::fx_switch_render());
  run_ms((int)(mod::kFadeMs + mod::kPiOutLagMs) + 5);
  EXPECT(!mod::fx_switch_render());
  fresh();
  mod::fx_switch_config(true, true);
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  rx({0x5C, 1});
  EXPECT(until(100, [] { return out1() == 1; }));
  g_log.clear();
  mod::fx_switch_usb_mirror(true);
  run_ms(1500);
  EXPECT(log_lines("retgain: refused") <= 2);
  return nullptr;
}

// table_walk (2.4's states x events, the cells a scripted model Rytm can reach; the cells the other cases cover in depth are only
// named there): each row sets a state up from fresh(), feeds ONE event, and expects the next state, the output and the bytes.
// Rows: [setup] event -> state, output class. (Output: 1 audible or ringing, 0 silent.) Deviations from the table are in x44-report.
struct Walk {
  const char* name;
  const char* (*run)();
};
static const char* tw_audible_to(const char* ev) {
  fresh();
  EXPECT(on_closes() && output_on());
  EXPECT(mod::fx_switch_state() == mod::kSwAudible);
  const uint32_t t0 = now_ms();
  (void)t0;
  if (!strcmp(ev, "L")) {
    unlink();
    run_ms(2);
    EXPECT(mod::fx_switch_state() == mod::kSwNoLink && out1() == 0);
  } else if (!strcmp(ev, "H")) {
    hello();
    run_ms(2);
    EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwSync);
  } else if (!strcmp(ev, "A0")) {   // not ours: the Rytm opened (a self-clear, another host)
    g_r.mode = 0, g_r.gate = 0;
    g_r.answer(g_r.state_msg(), now_ms());
    run_ms(5);
    EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwStock);
  } else if (!strcmp(ev, "A2")) {
    g_r.mode = 2, g_r.gate = 0;
    g_r.answer(g_r.state_msg(), now_ms());
    run_ms(5);
    EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwShadow);
  } else if (!strcmp(ev, "W0") || !strcmp(ev, "W2")) {
    CHECK(cmd(!strcmp(ev, "W0") ? "fx=off" : "fx=report"));
    run_ms(5);
    EXPECT(out1() == 1 && mod::fx_switch_state() == mod::kSwRingout);   // the tail plays, sends live
    run_ms((int)mod::kOffTailMs + 5);
    EXPECT(out1() == 0);
  } else if (!strcmp(ev, "S")) {   // no sign of life for kReportGapMs: fade, HOLD; an answer brings it back
    g_r.deaf = true;
    run_ms((int)mod::kReportGapMs + 20);
    EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwHold);
    g_r.deaf = false;
    EXPECT(until((int)mod::kFeedAskMs + 500, [] { return out1() == 1; }));
  } else if (!strcmp(ev, "G")) {   // HOLD past kHoldMaxMs: the safety 0, hold_fail
    g_r.deaf = true;
    run_ms((int)(mod::kReportGapMs + mod::kHoldMaxMs) + 200);
    EXPECT(mod::fx_switch_stats().hold_fail && sent(mod::kFxOff) >= 1 && out1() == 0);
  }
  return nullptr;
}
static const char* tw_audible_L() { return tw_audible_to("L"); }
static const char* tw_audible_H() { return tw_audible_to("H"); }
static const char* tw_audible_A0() { return tw_audible_to("A0"); }
static const char* tw_audible_A2() { return tw_audible_to("A2"); }
static const char* tw_audible_W0() { return tw_audible_to("W0"); }
static const char* tw_audible_W2() { return tw_audible_to("W2"); }
static const char* tw_audible_S() { return tw_audible_to("S"); }
static const char* tw_audible_G() { return tw_audible_to("G"); }
static const char* tw_stock() {   // STOCK: W1 -> the 1 goes (pending wish) and ARMING / AUDIBLE; H -> SYNC; L -> NOLINK
  fresh();
  CHECK(cmd("fx=off"));   // (no wish, no ask: P1 = B; the first word asks, the answer says mode 0)
  EXPECT(until(500, [] { return mod::fx_switch_state() == mod::kSwStock; }));
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return mod::fx_switch_state() == mod::kSwArming || mod::fx_switch_state() == mod::kSwAudible; }));
  EXPECT(until(1500, [] { return mod::fx_switch_state() == mod::kSwAudible; }));
  CHECK(cmd("fx=off"));
  EXPECT(until(3000, [] { return mod::fx_switch_state() == mod::kSwStock; }));
  EXPECT(out1() == 0);
  hello();
  run_ms(2);
  EXPECT(mod::fx_switch_state() == mod::kSwSync || mod::fx_switch_state() == mod::kSwStock);
  unlink();
  run_ms(2);
  EXPECT(mod::fx_switch_state() == mod::kSwNoLink && out1() == 0);
  return nullptr;
}
static const char* tw_arming() {   // ARMING: gate not closed (the Rytm still flushing / not yet): output 0; W0 at once; T gives up
  fresh();
  g_r.lat_ms = 0;
  CHECK(cmd("fx=on"));
  run_ms(2);
  g_r.gate = 2;   // the answer says mode 1 with the gate not closed: ARMING's gate asks
  g_r.answer(g_r.state_msg(), now_ms());
  run_ms(20);
  EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwArming);
  CHECK(cmd("fx=off"));
  run_ms(5);
  EXPECT(sent(mod::kFxOff) >= 1 && out1() == 0);   // W0 at once, nothing was heard
  return nullptr;
}
static const char* tw_ringout() {   // RINGOUT: E -> STOCK, output 0; H -> SYNC with the output 0 at once
  fresh();
  EXPECT(on_closes() && output_on());
  CHECK(cmd("fx=off"));
  run_ms(100);
  EXPECT(mod::fx_switch_state() == mod::kSwRingout && out1() == 1);
  hello();
  run_ms(2);
  EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwSync);   // fade at once, SYNC
  fresh();
  EXPECT(on_closes() && output_on());
  CHECK(cmd("fx=off"));
  run_ms((int)mod::kOffTailMs + (int)mod::kFadeMs + 50);   // E
  EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwStock);
  return nullptr;
}
static const char* tw_noop_cells() {   // cells whose table entry is "-" or "n/a": nothing sent, no state change
  fresh();
  EXPECT(on_closes() && output_on());
  const int ones = sent(mod::kFxOn), zeros = sent(mod::kFxOff);
  CHECK(cmd("fx=on"));   // W to 1 in AUDIBLE: nothing
  run_ms(50);
  EXPECT(sent(mod::kFxOn) == ones && sent(mod::kFxOff) == zeros && out1() == 1);
  transport(seq::kPlay);   // PLAY: nothing; AUDIBLE goes on (a 0 is never refused for playing, the feed continues)
  run_ms(3000);
  EXPECT(out1() == 1 && sent(mod::kFxOff) == zeros);
  transport(seq::kStop);
  return nullptr;
}

// ---- table_walk, the whole grid (2.4's states x events): every one of the 8 states x 8 events = 64 cells once (state set up from
// fresh(), a deaf model so nothing moves but the event, ONE event, 5 ms), then the cells again with an OFF still open (rev 3.4,
// N1: no ask, no mode-1 answer accepted). Events: L, H, W to 1 / 0 / 2, A(0, x), A(1, 1), A(1.., 2). Expected: the state after it, the
// output, and how many mode sends (1 / 0 / 2) and asks went out (a negative state expectation -1: not reachable, "n/a" in the table).
enum { kEvL, kEvH, kEvW1, kEvW0, kEvW2, kEvA0, kEvA11, kEvA2, kEvN };
static const char* const kStName[] = {"NOLINK", "SYNC", "STOCK", "ARMING", "AUDIBLE", "RINGOUT", "HOLD", "SHADOW"};
static const char* const kEvName[] = {"L", "H", "W1", "W0", "W2", "A(0,x)", "A(1,1)", "A(2,x)"};
static char g_walk_why[200];
static int g_walk_ms = 5;
static const char* walk_fail(int st, int ev, bool open, const char* what) {
  snprintf(g_walk_why, sizeof g_walk_why, "cell %s x %s%s: %s", kStName[st], kEvName[ev], open ? " (off_open)" : "", what);
  return g_walk_why;
}
// the state `st`, a deaf model; open: with the Pi's 0 sent and unanswered (off_open). false: this state has no such variant
static const char* walk_setup(int st, bool open, bool* reachable, bool wish1 = false) {
  *reachable = true;
  fresh();
  g_r.lat_ms = 0;
  switch (st) {
    case 0:
      if (open) return *reachable = false, nullptr;   // (an OFF open does not survive the loss in a way a cell can read)
      unlink(), run_ms(5);
      EXPECT(mod::fx_switch_state() == mod::kSwNoLink);
      break;
    case 1:
      g_r.deaf = true;
      hello(), run_ms(5);
      if (open) {   // a wish 0 with no answer for kSyncMaxMs: G, the safety 0 goes and stays open (sync_fail)
        CHECK(cmd("fx=off"));
        run_ms((int)mod::kSyncMaxMs + 300);
      }
      EXPECT(mod::fx_switch_state() == mod::kSwSync);
      break;
    case 2:
      if (open) return *reachable = false, nullptr;   // (mode 0 confirmed: no OFF to open)
      // wish1: the 1 wished while the Rytm plays (it waits for the stop): the table's STOCK column for the answers; else wish 0
      if (wish1) transport(seq::kPlay);
      CHECK(cmd(wish1 ? "fx=on" : "fx=off"));
      EXPECT(until(500, [] { return mod::fx_switch_state() == mod::kSwStock; }));
      break;
    case 3:
      CHECK(cmd("fx=on"));
      run_ms(2);
      g_r.gate = 2;
      g_r.answer(g_r.state_msg(), now_ms());
      run_ms(20);
      EXPECT(mod::fx_switch_state() == mod::kSwArming);
      g_r.deaf = true;
      if (open) { CHECK(cmd("fx=off")); run_ms(5); }
      break;
    case 4:
      if (open) return *reachable = false, nullptr;   // (a 0 from AUDIBLE is RINGOUT)
      EXPECT(on_closes() && output_on());
      EXPECT(mod::fx_switch_state() == mod::kSwAudible);
      break;
    case 5:
      EXPECT(on_closes() && output_on());
      if (open) g_r.deaf = true;
      CHECK(cmd("fx=off"));
      run_ms(100);
      EXPECT(mod::fx_switch_state() == mod::kSwRingout && out1() == 1);
      break;
    case 6:
      EXPECT(on_closes() && output_on());
      g_r.deaf = true;
      run_ms((int)mod::kReportGapMs + 20);
      EXPECT(mod::fx_switch_state() == mod::kSwHold);
      if (open) { CHECK(cmd("fx=off")); run_ms(5); }
      break;
    default:
      CHECK(cmd("fx=report"));
      EXPECT(until(1000, [] { return mod::fx_switch_state() == mod::kSwShadow; }));
      if (open) { g_r.deaf = true; CHECK(cmd("fx=off")); run_ms(5); }
      break;
  }
  if (!open) run_ms((int)mod::kRetryMs + 50);   // (a mode send within kRetryMs of the last one is paced: the cell is the event's)
  g_r.deaf = true;
  if (mod::fx_switch_stats().off_open != open) {
    snprintf(g_walk_why, sizeof g_walk_why, "setup %s%s: off_open is %d", kStName[st], open ? " (open)" : "", (int)mod::fx_switch_stats().off_open);
    return g_walk_why;
  }
  return nullptr;
}
static void walk_event(int ev) {
  auto inject = [](int mode, int gate) {
    g_r.deaf = false, g_r.mode = (uint8_t)mode, g_r.gate = (uint8_t)gate;
    g_r.answer(g_r.state_msg(), now_ms());
    g_r.deaf = true;
  };
  switch (ev) {
    case kEvL: unlink(); break;
    case kEvH: hello(); break;
    case kEvW1: CHECK(cmd("fx=on")); break;
    case kEvW0: CHECK(cmd("fx=off")); break;
    case kEvW2: CHECK(cmd("fx=report")); break;
    case kEvA0: inject(0, 0); break;
    case kEvA11: inject(1, 1); break;
    default: inject(2, 0); break;
  }
  run_ms(g_walk_ms);
}
// the table's cell: next state (-1: n/a), output, mode sends 1 / 0 / 2 in the 5 ms
struct Cell { int8_t st, out, s1, s0, s2; };
static const Cell kCells[8][kEvN] = {
    // NOLINK: L -, H SYNC, wishes kept (nothing sent), answers n/a
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {-1, 0, 0, 0, 0}, {-1, 0, 0, 0, 0}, {-1, 0, 0, 0, 0}},
    // SYNC: H -, wishes kept, A(0) STOCK, A(1,1) ARMING, A(2) SHADOW
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {2, 0, 0, 0, 0}, {3, 0, 0, 0, 0}, {7, 0, 0, 0, 0}},
    // STOCK: H SYNC, W1 the 1 (stopped), W0 -, W2 the 2, A(0) -, A(1,1) ARMING, A(2) SHADOW (the answers with the 1 wished, playing)
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {2, 0, 1, 0, 0}, {2, 0, 0, 0, 0}, {2, 0, 0, 0, 1}, {2, 0, 0, 0, 0}, {4, 1, 0, 0, 0}, {7, 0, 0, 0, 0}},
    // ARMING: H SYNC, W1 -, W0 the 0 at once, W2 the 2 at once, A(0) STOCK, A(1,1) AUDIBLE, A(2) SHADOW
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {3, 0, 0, 0, 0}, {3, 0, 0, 1, 0}, {3, 0, 0, 0, -1}, {2, 0, 1, 0, 0}, {4, 1, 0, 0, 0}, {7, 0, 1, 0, 0}},
    // AUDIBLE: H SYNC (fade at once), W1 -, W0 the 0 -> RINGOUT, W2 the 2 -> RINGOUT, A(0) STOCK, A(1,1) -, A(2) SHADOW
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {4, 1, 0, 0, 0}, {5, 1, 0, 1, 0}, {5, 1, 0, 0, 1}, {2, 0, -1, 0, 0}, {4, 1, 0, 0, 0}, {7, 0, -1, 0, 0}},
    // RINGOUT: H SYNC, W1 the re-ON (after the 0's answer: the model answered it), W0 -, W2 pending, A(0) -, A(1,1) -, A(2) -
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {5, 1, 1, 0, 0}, {5, 1, 0, 0, 0}, {5, 1, 0, 0, 1}, {5, 1, 0, 0, 0}, {5, 1, 0, 1, 0}, {5, 1, 0, 1, 0}},
    // HOLD: H -, W1 -, W0 the 0, W2 the 2, A(0) STOCK (+ the pending wish 1), A(1,1) AUDIBLE, A(2) SHADOW (+ the pending 1)
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {6, 0, 0, 0, 0}, {3, 0, 0, 1, 0}, {3, 0, 0, 0, -1}, {2, 0, 1, 0, 0}, {4, 1, 0, 0, 0}, {7, 0, 1, 0, 0}},
    // SHADOW: H SYNC, W1 the 1 (stopped), W0 the 0, W2 -, A(0) STOCK, A(1,1) ARMING, A(2) -
    {{0, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {7, 0, 1, 0, 0}, {2, 0, 0, 1, 0}, {7, 0, 0, 0, 0}, {2, 0, 0, 0, -1}, {4, 1, 0, 0, -1}, {7, 0, 0, 0, 0}},
};
// where the code names a state differently from 2.4's table (the output and the bytes are the table's): {state, event, the table's state}.
// All are labels: state_of() reads a cell whose OFF is out as the state the answer will bring (STOCK / ARMING), and a hello drops to SYNC
// (its ask) from AUDIBLE and HOLD, where the table keeps HOLD (the output is 0 either way)
struct Dev { int8_t st, ev, table; };
static const Dev kDev[] = {{4, kEvH, 6}, {6, kEvH, 6}, {6, kEvW0, 6}, {6, kEvW2, 6}, {7, kEvW0, 7}, {2, kEvA11, 3}, {7, kEvA11, 3}};
#define WF(...)                                              \
  do {                                                       \
    const char* w_ = walk_fail(__VA_ARGS__);                  \
    printf("test_fx_switch: %s (got state %s out %d, 1/0/2 sends %d/%d/%d)\n", w_, kStName[mod::fx_switch_state()], out1(), \
           sent(mod::kFxOn) - s1, sent(mod::kFxOff) - s0, sent(mod::kFxReportOnly) - s2);        \
    if (!first) first = w_;                                  \
  } while (0)
static const char* table_walk_cells() {
  int walked = 0;
  const char* first = nullptr;
  for (int st = 0; st < 8; ++st)
    for (int ev = 0; ev < kEvN; ++ev) {
      const Cell& c = kCells[st][ev];
      if (c.st < 0) continue;   // n/a in the table: cannot happen
      bool ok;
      if (const char* why = walk_setup(st, false, &ok, st == 2 && ev >= kEvA0)) return why;
      const int s1 = sent(mod::kFxOn), s0 = sent(mod::kFxOff), s2 = sent(mod::kFxReportOnly);
      walk_event(ev);
      if (mod::fx_switch_state() != c.st) WF(st, ev, false, "state");
      if (out1() != c.out) WF(st, ev, false, "output");
      if (c.s1 >= 0 && sent(mod::kFxOn) - s1 != c.s1) WF(st, ev, false, "1 sends");
      if (c.s0 >= 0 && sent(mod::kFxOff) - s0 != c.s0) WF(st, ev, false, "0 sends");
      if (c.s2 >= 0 && sent(mod::kFxReportOnly) - s2 != c.s2) WF(st, ev, false, "2 sends");
      ++walked;
    }
  if (first) return first;
  EXPECT(walked == 61);   // (8 x 8 = 64 cells, minus 3 n/a: NOLINK x the three answers)
  for (const Dev& d : kDev) printf("test_fx_switch: table_walk deviation (label only): %s x %s is %s in the table, %s here\n", kStName[d.st], kEvName[d.ev], kStName[d.table], kStName[kCells[d.st][d.ev].st]);
  return nullptr;
}
// rev 3.4, N1: the same states with an OFF open (where one can be): no ask in any event, no A(1, x) moves the state or clears
// the OFF, the open 0 is not sent a second time within 5 ms, and a 1 is never sent
static const char* table_walk_off_open() {
  int walked = 0;
  const char* first = nullptr;
  for (int st = 0; st < 8; ++st) {
    bool ok;
    for (int ev = 0; ev < kEvN; ++ev) {
      if (ev == kEvL) continue;   // (L drops the link: nothing open reads through it; covered by replug_each_state)
      if (const char* why = walk_setup(st, true, &ok)) return why;
      if (!ok) break;
      const int s1 = sent(mod::kFxOn), asks = sent(mod::kFxState), s0 = sent(mod::kFxOff), s2 = sent(mod::kFxReportOnly);
      const uint32_t stale = mod::fx_switch_stats().stale;
      const int before = mod::fx_switch_state();
      walk_event(ev);
      ++walked;
      if (sent(mod::kFxState) != asks) WF(st, ev, true, "an ask went out with an OFF open");
      if (sent(mod::kFxOn) != s1) WF(st, ev, true, "a 1 went out with an OFF open");
      if (ev != kEvH && ev != kEvA0 && sent(mod::kFxOff) != s0) WF(st, ev, true, "the open 0 was sent again at once");
      if (ev == kEvA11 || ev == kEvA2) {
        if (!mod::fx_switch_stats().off_open) WF(st, ev, true, "an A(1/2, x) cleared the open OFF");
        // (A(1, x): ignored. A(2, x) is not one: it is taken as mode 2, and the cell reads STOCK while the 0 is open: a label, the
        // output stays 0 and nothing is asked or sent)
        if (ev == kEvA11 && mod::fx_switch_state() != before) WF(st, ev, true, "an A(1, 1) moved the state");
        if (ev == kEvA2 && mod::fx_switch_state() != before && mod::fx_switch_state() != mod::kSwStock && !(st == 1)) WF(st, ev, true, "an A(2, x) moved the state beyond the label");
      }
      if (out1() != 0 && st != 5) WF(st, ev, true, "the output is on with an OFF open");
      (void)stale;
    }
  }
  if (first) return first;
  EXPECT(walked >= 25);
  return nullptr;
}

// AUDIBLE and no report or answer for kReportGapMs: 0 within kFadeMs more; the next A(1, 1) brings it back. Control:
// reports every second keep it at 1
static const char* report_gap_fades() {
  fresh();
  g_reports = true;
  EXPECT(on_closes());
  EXPECT(output_on());
  run_ms(5000);
  EXPECT(out1() == 1);   // reports each second: held
  g_reports = false, g_r.deaf = true;
  run_ms((int)(mod::kReportGapMs + mod::kFadeMs) + 5);
  EXPECT(out1() == 0);
  g_r.deaf = false;
  EXPECT(until(3000, [] { return out1() == 1; }));
  return nullptr;
}

// the FX requests the Pi sent at or after `from`
static int requests_since(uint32_t from) {
  int n = 0;
  for (size_t i = 0; i < g_tx.size(); ++i) n += g_tx_ms[i] >= from && RytmModel::is_fx_request(g_tx[i]);
  return n;
}
// the longest gap between two FX requests the Pi sent at or after `from`, and from the last one to now
static uint32_t max_req_gap(uint32_t from) {
  uint32_t prev = from, gap = 0;
  for (size_t i = 0; i < g_tx.size(); ++i)
    if (g_tx_ms[i] >= from && RytmModel::is_fx_request(g_tx[i])) gap = std::max(gap, g_tx_ms[i] - prev), prev = g_tx_ms[i];
  return std::max(gap, now_ms() - prev);
}

// N9 (plan 2.4, unconditional): AUDIBLE's ask after silence is kAskQuietMs (1250, under kReportGapMs), whether or not the link has
// ever reported. Here the model never reports (g_reports off: answers only): with the feed's kFeedAskMs 2000 alone the asks are
// 2 s apart; with the quiet ask they are 1.25 s apart (the retry pace kRetryMs only bounds them), and the output stays 1
static const char* quiet_ask_without_reports() {
  fresh();
  g_reports = false;
  EXPECT(on_closes() && output_on());
  EXPECT(mod::fxr_report_age_ms() == 0xFFFFFFFFu);   // no report has come on this link
  run_ms(2000);
  const uint32_t t0 = now_ms();
  run_ms(10000);
  EXPECT(out1() == 1);
  EXPECT(max_req_gap(t0) <= mod::kAskQuietMs + 20);
  EXPECT(requests_since(t0) >= 7 && requests_since(t0) <= 10);
  EXPECT(sent(mod::kFxOff) == 0);
  return nullptr;
}

// a report-less link whose answers come 300 ms late (LOAD PROJECT, a busy UI): the quiet ask (1250 ms after the last sign) is answered at
// 1550 ms, after kReportGapMs: a pending ask whose answer is still within kAnswerMs keeps the output (last known state unchanged), so
// the output never fades or holds on a slow honest answer. Fails: fade + HOLD every cycle
static const char* slow_answer_keeps_output() {
  fresh();
  g_reports = false;
  EXPECT(on_closes() && output_on());
  g_r.ans_late_ms = 300;
  run_ms(3000);   // (the first late answer settles the clock)
  const uint32_t holds0 = mod::fx_switch_stats().holds;
  bool dropped = false;
  for (int i = 0; i < 12000; ++i) {
    step();
    if (out1() != 1) dropped = true;
  }
  EXPECT(!dropped && mod::fx_switch_stats().holds == holds0 && mod::fx_switch_state() == mod::kSwAudible);
  g_r.ans_late_ms = 0;
  return nullptr;
}

// with the 1 wished and the Rytm closed, the Pi asks at least every kFeedAskMs (stopped and playing), so the Rytm never
// clears itself: over 60 s the model's self-clear count stays 0 and its gate stays closed. Fails: no feed (the model
// clears itself after kRytmSelfClearMs)
static const char* feed_asks() {
  for (int play = 0; play < 2; ++play) {
    fresh();
    CHECK(cmd("fx=on"));
    run_ms(1000);
    EXPECT(g_r.closed());
    if (play) transport(seq::kPlay);
    const uint32_t t0 = now_ms();
    run_ms(60000);
    EXPECT(g_r.self_clears == 0 && g_r.closed());
    EXPECT(max_req_gap(t0) <= mod::kFeedAskMs + 1 && mod::fx_switch_stats().known_mode == mod::kFxOn);
    EXPECT(sent(mod::kFxOn) == 1 && sent(mod::kFxOff) == 0);   // asks only: the feed never sends a mode
  }
  return nullptr;
}

// no feed where nothing asks for it: the wish 0, the wish 2 (report only) and no wish (a Rytm left closed by a Pi that
// rebooted: nothing at all on 6D, it clears itself), and a link without the gate whose Rytm is in mode 1 (report only
// there): after the wish's own answer nothing goes on 6D for 30 s
static const char* feed_only_for_on() {
  EXPECT(!mod::kNoWishAsks);
  for (const char* w : {"fx=off", "fx=report"}) {
    fresh();
    CHECK(cmd(w));
    EXPECT(until(1000, [&] { return mod::fx_switch_stats().known_mode == (strcmp(w, "fx=off") ? 2 : 0); }));
    run_ms(100);
    const uint32_t t0 = now_ms();
    run_ms(30000);
    EXPECT(requests_since(t0) == 0);
  }
  fresh();
  g_r.mode = 1, g_r.gate = 1;   // closed by the last link's Pi, nothing wished on this one
  hello();
  run_ms(30000);
  EXPECT(requests_since(0) == 0 && g_r.self_clears == 1 && g_r.mode == 0);
  fresh(9);
  CHECK(cmd("fx=report"));
  EXPECT(until(1000, [] { return g_r.mode == 1 && mod::fx_switch_stats().known_mode == 1; }));
  run_ms(100);
  const uint32_t t0 = now_ms();
  run_ms(30000);
  EXPECT(requests_since(t0) == 0);
  return nullptr;
}

// the feed and the link: none while it is down; after the hello it goes on, whether the Rytm held its 1 through the drop
// (3 s: the hello's ask finds it closed, no 1 sent) or cleared itself (15 s: the wish goes again at the hello's answer),
// playing too, and the Rytm stays closed for 30 s after
static const char* feed_after_link_loss() {
  for (int down : {3000, 15000})
    for (int play = 0; play < 2; ++play) {
      fresh();
      CHECK(cmd("fx=on"));
      EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
      run_ms(5000);
      if (play) transport(seq::kPlay);
      unlink();
      run_ms(1);   // (a request of the step before the loss shares its millisecond)
      const uint32_t t_l = now_ms();
      run_ms(down);
      EXPECT(requests_since(t_l) == 0);   // nothing while the link is down
      const int ones = sent(mod::kFxOn);
      const uint32_t clears = g_r.self_clears;
      hello();
      if (play && down > 3000) {   // cleared and playing: the 1 again only at the stop
        run_ms(2000);
        transport(seq::kStop);
      }
      EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
      EXPECT(sent(mod::kFxOn) == ones + (down > 3000 ? 1 : 0));
      if (play) transport(seq::kPlay);
      const uint32_t t0 = now_ms();
      run_ms(30000);
      EXPECT(g_r.self_clears == clears && g_r.closed());
      EXPECT(max_req_gap(t0) <= mod::kFeedAskMs + 1);
    }
  return nullptr;
}

static int lines_with(const char* t) {
  int n = 0;
  for (size_t at = 0; (at = g_log.find(t, at)) != std::string::npos; ++at) ++n;
  return n;
}
// 0.6.1 (black box 2026-12-19): HOLD's enter and exit are logged, one line each, the enter with the confirmation's age
static const char* hold_logged() {
  fresh();
  EXPECT(on_closes());
  EXPECT(output_on());
  g_log.clear();
  for (int k = 1; k <= 2; ++k) {
    g_r.deaf = true;
    run_ms((int)mod::kReportGapMs + 20);
    EXPECT(out1() == 0 && mod::fx_switch_state() == mod::kSwHold);
    EXPECT(lines_with("fx: HOLD: the confirmation is ") == k && lines_with("fx: HOLD over") == k - 1);
    EXPECT(g_log.find(" ms old") != std::string::npos);
    run_ms(200);
    EXPECT(lines_with("fx: HOLD: ") == k);   // (once, not a line a tick)
    g_r.deaf = false;
    EXPECT(until((int)mod::kFeedAskMs + 500, [] { return out1() == 1; }));
    run_ms(50);
    EXPECT(lines_with("fx: HOLD over after ") == k && lines_with("fx: HOLD: ") == k);
  }
  return nullptr;
}

// F9 (0.6.1 review): a HOLD flapping for minutes logs a bounded number of lines (kHoldLogMax enters a minute, their
// exits), and a timed line says how many were not logged
static const char* hold_log_capped() {
  fresh();
  EXPECT(on_closes());
  EXPECT(output_on());
  g_log.clear();
  const uint32_t t0 = now_ms();
  int holds = 0;
  for (int k = 0; k < 60; ++k) {
    g_r.deaf = true;
    run_ms((int)mod::kReportGapMs + 20);
    if (mod::fx_switch_state() == mod::kSwHold) ++holds;
    g_r.deaf = false;
    EXPECT(until((int)mod::kFeedAskMs + 500, [] { return out1() == 1; }));
    run_ms(20);
  }
  run_ms(61000);   // (quiet: the summary comes by itself)
  const int minutes = (int)((now_ms() - t0) / 60000) + 1;
  EXPECT(holds == 60);
  EXPECT(lines_with("fx: HOLD: ") <= (int)mod::kHoldLogMax * minutes && lines_with("fx: HOLD over") <= lines_with("fx: HOLD: "));
  EXPECT(lines_with("HOLDs not logged") >= 1 && lines_with("fx: HOLD: ") + lines_with("HOLDs not logged") < 60);
  return nullptr;
}

// reports flow, the asks are not answered: HOLD (output 0) by kFeedLostMs after the last answered ask
static const char* feed_lost_fades() {
  fresh();
  g_reports = true;
  EXPECT(on_closes());
  EXPECT(output_on());
  g_r.deaf = true;   // (its reports still come: only the answers are lost; the model sends reports itself)
  const bool held = until((int)(mod::kFeedLostMs + mod::kFeedAskMs + mod::kFadeMs), [] { return out1() == 0; });
  EXPECT(held);
  return nullptr;
}

// HOLD with no answer for kHoldMaxMs: the safety 0 at once (G), while playing too; no ask after G; the 0 lost: again each
// kRetryMs, the output 0, and the Rytm's own FX back by G + 12.1 s (its self-clear: nothing reached it after the last
// ask). Delivered: the Rytm opens at the 0
static const char* hold_gives_up() {
  for (int lost = 0; lost < 2; ++lost) {
    fresh();
    EXPECT(on_closes());
    EXPECT(output_on());
    transport(seq::kPlay);
    g_r.deaf = true, g_lose_offs = lost;
    uint32_t t_hold = 0;
    for (int ms = 0; ms < (int)(mod::kFeedLostMs + mod::kFeedAskMs) && !t_hold; ++ms) {
      step();
      if (out1() == 0) t_hold = now_ms();
    }
    EXPECT(t_hold);   // HOLD (feed lost)
    const uint32_t t_g = t_hold + mod::kHoldMaxMs;
    run_ms((int)(t_g - now_ms()) - 50);
    EXPECT(first_sent(mod::kFxOff, t_hold) == 0);   // not before G
    run_ms(50 + (int)mod::kRytmTickMs);
    const uint32_t t0 = first_sent(mod::kFxOff, t_hold);
    EXPECT(t0 >= t_g && t0 <= t_g + mod::kRytmTickMs);   // G's 0, at once
    uint32_t t_stock = 0;
    for (int ms = 0; ms < 14000; ++ms) {
      step();
      if (out1()) return "line " CORE_STR_(__LINE__) ": the output 0 after G";
      if (!t_stock && g_r.stock_out()) t_stock = now_ms();
    }
    EXPECT(first_sent(mod::kFxState, t0) == 0);   // no ask after G
    uint32_t prev = t0;
    for (size_t i = 0; i < g_tx.size(); ++i)
      if (is_6d(g_tx[i], mod::kFxOff) && g_tx_ms[i] > t0) {
        EXPECT(g_tx_ms[i] - prev >= mod::kRetryMs && g_tx_ms[i] - prev <= mod::kRetryMs + 1);   // each kRetryMs
        prev = g_tx_ms[i];
      }
    EXPECT(t_stock && t_stock <= t0 + (lost ? 12100 : mod::kRytmFlushMinMs + 100));
  }
  return nullptr;
}

// AUDIBLE and an unasked A(0, x) (the Rytm cleared itself): the fade at once
static const char* selfclear_seen() {
  fresh();
  EXPECT(on_closes());
  EXPECT(output_on());
  g_r.mode = 0, g_r.gate = 2;
  g_r.answer(g_r.state_msg(), now_ms());
  run_ms(2 + (int)mod::kFadeMs);
  EXPECT(out1() == 0);
  return nullptr;
}

// a hello while AUDIBLE (stopped and playing): 0 within kFadeMs; back after the new link's A(1, 1)
static const char* rehello_resync() {
  for (int play = 0; play < 2; ++play) {
    fresh();
    EXPECT(on_closes());
    EXPECT(output_on());
    if (play) transport(seq::kPlay);
    rx({0x35, 1, 0, 40, 127, 63, 2, 25});
    run_ms((int)mod::kFadeMs);
    EXPECT(out1() == 0);
    EXPECT(until(2000, [] { return out1() == 1; }));
    transport(seq::kStop);
  }
  return nullptr;
}

// caps3 bit 3 only (the report, no gate): FX OFFLOAD's ON sends nothing (that Rytm cannot stop its own effects) and says
// so; fx=report sends mode 1 there (its report only), fx=off then the 0. Control: with bit 4, ON sends 1 and report 2.
// No report at all (bit 3 clear): no word sends anything, each says why; nothing goes after a hello either
static const char* x2_only() {
  fresh();
  CHECK(cmd("fx=on"));
  run_ms(500);
  EXPECT(sent(1) == 1);
  CHECK(cmd("fx=off"));
  run_ms(3000);
  CHECK(cmd("fx=report"));
  run_ms(500);
  EXPECT(sent(2) == 1 && g_r.mode == 2);   // the control
  fresh(9);
  char o[300];
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(500);
  EXPECT(sent(1) == 0 && strstr(o, "needs a newer Rytm build"));
  CHECK(cmd("fx=report"));
  run_ms(500);
  EXPECT(sent(1) == 1 && sent(2) == 0 && g_r.mode == 1 && g_r.malformed == 0);
  CHECK(cmd("fx=off"));
  run_ms(500);
  EXPECT(sent(0) == 1 && g_r.mode == 0);
  for (int caps : {0, 1}) {
    fresh(caps);
    for (const char* w : {"fx=on", "fx=off", "fx=report", "fx=state"}) {
      CHECK(mod::command(w, o, sizeof o));
      EXPECT(strstr(o, "no FX report") != nullptr);
    }
    rx({0x35, 1, 0, 40, 127, 63, 2, (uint8_t)caps});
    run_ms(3000);
    EXPECT(g_tx.empty() || std::none_of(g_tx.begin(), g_tx.end(), [](const Msg& m) { return RytmModel::is_fx_request(m); }));
  }
  return nullptr;
}

// ON then OFF against the model, compared at MAIN with the Pi's output lag: never a millisecond with both the Rytm's own
// return (its gate open) and the Pi's (output 1, delayed kPiOutLagMs). Control: the Pi's output lag at 300 ms must
// show an overlap (at 100 ms only some 10 ms of it, and only when the model takes the 0 on its earliest tick)
static const char* off_no_overlap() {
  for (int lag : {300, (int)mod::kPiOutLagMs}) {   // (the control first)
    fresh();
    std::vector<int> pi;   // the Pi's output, a sample a ms
    int both = 0, n = 0;
    bool closed = false;
    CHECK(cmd("fx=on"));
    for (int ms = 0; ms < 12000; ++ms) {
      if (ms == 3000) {
        closed = g_r.closed() && mod::fxr_rytm_fx_stopped();
        CHECK(cmd("fx=off"));
      }
      if (ms == 8000) CHECK(cmd("fx=on"));
      step();
      pi.push_back(out1());
      const int at_main = (int)pi.size() - 1 - lag;
      if (at_main >= 0 && pi[(size_t)at_main] && g_r.stock_out()) ++both;
      n += pi.back();
    }
    if (lag == 300) EXPECT(closed);   // (the ON path works: the claim below is the output)
    if (lag == 300) EXPECT(n > 0 && both > 0);   // the control (n: the output never reaches 1)
    else EXPECT(n > 0 && both == 0);
  }
  return nullptr;
}

// the Rytm closed, then its answers dead (the Rytm -> Pi direction cut) and a hello: the Pi asks and nothing answers.
// Whatever words, hellos and link losses come meanwhile, at any rate, the asks end kSyncMaxMs after the first ask since
// the last answer, the safety 0 goes (again each kRetryMs, no ask), and the Rytm's own FX are back within 16.1 s of that
// ask (the 0 delivered: after its flush; every 0 lost: the Pi's last request is that ask, so by the self-clear). When the
// answers come back, the Rytm's word is followed again and the wish goes
static const char* silent_pi_never_feeds_forever() {
  struct Way { int every_ms, what, dur_ms; bool lose_offs; };   // what: 0 fx=on, 1 fx=off / fx=on in turn, 2 a hello, 3 a link loss and a hello
  static const Way kWays[] = {{1000, 0, 60000, false}, {2000, 0, 60000, true},  {3000, 1, 60000, false},
                              {1000, 1, 60000, true},  {3000, 2, 60000, true},  {9000, 2, 60000, false},
                              {3000, 3, 60000, true},  {1000, 0, 600000, true}, {3000, 1, 600000, false}};
  constexpr uint32_t kStockBoundMs = 16100;   // 4.0 + 12.075 s after the first ask since the last answer
  for (const Way& w : kWays) {
    fresh();
    CHECK(cmd("fx=on"));
    EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));   // the control: the link works
    g_r.deaf = true, g_lose_offs = w.lose_offs;
    const uint32_t t0 = now_ms();
    rx({0x35, 1, 0, 40, 127, 63, 2, 25});   // a hello: the state is unknown again
    const uint32_t t_a = first_sent(mod::kFxState, t0);
    EXPECT(t_a != 0);
    uint32_t t_stock = 0;
    bool on = true;
    for (int ms = 1; ms <= w.dur_ms; ++ms) {
      step();
      if (ms % w.every_ms == 0) {
        if (w.what == 0) {
          CHECK(cmd("fx=on"));
        } else if (w.what == 1) {
          on = !on;
          CHECK(cmd(on ? "fx=on" : "fx=off"));
        } else {
          if (w.what == 3) mod::fxr_link_lost(), mod::rp_link_lost();
          rx({0x35, 1, 0, 40, 127, 63, 2, 25});
          if (w.what == 3) rx({0x3B, 1, 4});
        }
      }
      if (!t_stock && g_r.stock_out()) t_stock = now_ms();
    }
    EXPECT(last_sent(mod::kFxState) < t_a + mod::kSyncMaxMs);   // the asks end at the give-up
    const uint32_t t_0 = first_sent(mod::kFxOff, t_a);
    EXPECT(t_0 && t_0 <= t_a + mod::kSyncMaxMs + mod::kRytmTickMs);   // the safety 0
    EXPECT(t_stock && t_stock - t_a <= kStockBoundMs && g_r.stock_out() && !g_r.closed());
    EXPECT(!w.lose_offs || g_r.self_clears == 1);
    // the answers come back (and the 0s get through): the Rytm's word is followed, the wish goes
    g_r.deaf = false, g_lose_offs = false;
    const bool want_on = mod::fxr_wanted() == mod::kFxOn;
    EXPECT(until(4000, [&] {
      return want_on ? g_r.closed() && mod::fxr_rytm_fx_stopped() : mod::fx_switch_stats().known_mode == mod::kFxOff;
    }));
  }
  return nullptr;
}

// the harness itself (guard): the wish 1 reaches the model, it closes, the Pi confirms it; the wish 0 opens it again
static const char* model_link() {
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  CHECK(cmd("fx=off"));
  EXPECT(until(1000, [] { return g_r.mode == 0 && !mod::fxr_rytm_fx_stopped(); }));
  EXPECT(until((int)mod::kRytmFlushMaxMs, [] { return g_r.stock_out(); }));
  EXPECT(out1() == 0);
  return nullptr;
}

// a stale answer after an OFF: the Rytm closed, the wish 1; the 0 goes (fx=off), the wish 1 again 10 ms later, and an
// A(1, 1) the Rytm composed before it took the 0 arrives 30 ms after it. It is ignored and counted; the 1 waits for the
// 0's own A(0, x) (the 0 delivered) or does not go at all (the 0 lost: it goes again kRetryMs after, with no ask); never a
// millisecond with both returns. Then the Pi's tail: its output 1 from the OFF's send until kOffTailMs (no machine yet)
static const char* ringout_stale_on_answer() {
  bool tail = true;
  for (int lost = 0; lost < 2; ++lost) {
    fresh();
    CHECK(cmd("fx=on"));
    EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
    run_ms(500);
    const Msg held = g_r.state_msg();   // A(1, 1), composed before the 0 is taken
    g_lose_offs = lost;
    const int ones = sent(mod::kFxOn);
    const uint32_t t_off = now_ms();
    CHECK(cmd("fx=off"));
    EXPECT(first_sent(mod::kFxOff, t_off) == t_off);
    std::vector<int> pi;
    int both = 0;
    uint32_t t_known0 = 0;
    bool tail_here = false;
    for (int ms = 1; ms <= 5000; ++ms) {
      if (ms == 10) CHECK(cmd("fx=on"));
      if (ms == 30) engine_sysex(held.data(), (int)held.size());
      step();
      if (!t_known0 && mod::fx_switch_stats().known_mode == mod::kFxOff) t_known0 = now_ms();
      pi.push_back(out1());
      if (ms < (int)mod::kOffTailMs && pi.back()) tail_here = true;
      const int at_main = (int)pi.size() - 1 - (int)mod::kPiOutLagMs;
      if (at_main >= 0 && pi[(size_t)at_main] && g_r.stock_out()) ++both;
    }
    tail = tail && tail_here;
    EXPECT(mod::fx_switch_stats().stale >= 1 && both == 0);
    if (lost) {
      EXPECT(sent(mod::kFxOn) == ones && first_sent(mod::kFxState, t_off) == 0 && !t_known0);
      const uint32_t t2 = first_sent(mod::kFxOff, t_off + 1);
      EXPECT(t2 >= t_off + mod::kRetryMs && t2 <= t_off + mod::kRetryMs + 1);
    } else {
      // the 1 only after the 0's own answer; the Rytm, flushing, closes again at once
      EXPECT(sent(mod::kFxOn) == ones + 1 && t_known0 && first_sent(mod::kFxOn, t_off) >= t_known0 && g_r.closed());
    }
  }
  EXPECT(tail);
  return nullptr;
}

// the link lost and back (L, then H 3 s or 15 s later), from each state the Rytm can be left in (mode 0, closed, report
// only, an OFF still open), stopped and playing: nothing is kept from the old link (no confirmation, no known mode); at
// the hello the ask goes at once in any transport state (an OFF still open: the 0 again, no ask); the Rytm's word is then
// followed: closed after 3 s (the wish 1 kept, nothing sent), cleared by itself after 15 s (the 1 again only stopped).
// Then (no machine yet) AUDIBLE again 0.1-0.2 s after the closed Rytm's A(1, 1)
static const char* replug_each_state() {
  bool back_audible = true;
  for (int st = 0; st < 4; ++st)
    for (int down : {3000, 15000})
      for (int play = 0; play < 2; ++play) {
        fresh();
        static const char* const kWord[] = {"fx=off", "fx=on", "fx=report", "fx=on"};
        CHECK(cmd(kWord[st]));
        EXPECT(until(1000, [&] { return mod::fx_switch_stats().known_mode == (st == 2 ? 2 : st == 0 ? 0 : 1); }));
        run_ms(500);
        if (st == 3) {   // an OFF sent into a deaf link: still open at the loss
          g_r.deaf = true;
          CHECK(cmd("fx=off"));
          run_ms(100);
          EXPECT(mod::fx_switch_stats().off_open);
        }
        if (play) transport(seq::kPlay);
        unlink();
        EXPECT(out1() == 0 && !mod::fxr_rytm_fx_stopped() && mod::fx_switch_stats().known_mode < 0);
        run_ms(down);
        g_r.deaf = false;
        const uint32_t t_h = now_ms();
        hello();
        EXPECT(st == 3 ? first_sent(mod::kFxOff, t_h) == t_h && first_sent(mod::kFxState, t_h) == 0
                       : first_sent(mod::kFxState, t_h) == t_h);
        EXPECT(until(1000, [] { return mod::fx_switch_stats().known_mode == g_r.mode; }));
        const int wish = st == 3 ? 0 : st == 0 ? 0 : st == 1 ? 1 : 2;
        if (wish == 1 && down == 3000) {
          EXPECT(g_r.closed() && first_sent(mod::kFxOn, t_h) == 0 && first_sent(mod::kFxOff, t_h) == 0);
          if (!until(200, [] { return out1() == 1; })) back_audible = false;
        } else if (wish == 1) {   // it cleared itself meanwhile: the 1 again only stopped
          EXPECT(g_r.self_clears == 1);
          run_ms(2000);
          EXPECT(play ? first_sent(mod::kFxOn, t_h) == 0 : g_r.closed());
          if (play) {
            transport(seq::kStop);
            EXPECT(until(1000, [] { return g_r.closed(); }));
          }
        } else {
          run_ms(2000);
          EXPECT(g_r.mode == wish && first_sent(mod::kFxOn, t_h) == 0);
        }
      }
  EXPECT(back_audible);
  return nullptr;
}

// HOLD's give-up and then the user's words: answers dead, fx=on every 5 s: no 1 and no ask after G, only the 0
static const char* hold_fail_rearm_bounded() {
  fresh();
  EXPECT(on_closes());
  EXPECT(output_on());
  g_r.deaf = true;
  run_ms((int)(mod::kFeedLostMs + mod::kHoldMaxMs + mod::kFeedAskMs));
  const uint32_t t0 = last_sent(mod::kFxOff);
  EXPECT(t0 && mod::fx_switch_stats().off_open);
  for (int i = 0; i < 12; ++i) {
    CHECK(cmd("fx=on"));
    run_ms(5000);
  }
  EXPECT(first_sent(mod::kFxOn, t0) == 0 && first_sent(mod::kFxState, t0) == 0 && last_sent(mod::kFxOff) > t0);
  return nullptr;
}

// the Rytm cleared itself while the link was down; the hello comes while it plays: one ask, its A(0, x), no 1 while it
// plays, the 1 at the stop, nothing else. Then the feed holds it closed: at most one close each kRytmSelfClearMs, never
// a loop
static const char* back_after_selfclear() {
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  unlink();
  run_ms(12000);
  EXPECT(g_r.self_clears == 1 && g_r.mode == 0);
  transport(seq::kPlay);
  const uint32_t t_h = now_ms();
  const size_t n0 = g_tx.size();
  hello();
  run_ms(5000);
  int asks = 0, others = 0;
  for (size_t i = n0; i < g_tx.size(); ++i)
    if (RytmModel::is_fx_request(g_tx[i])) (is_6d(g_tx[i], mod::kFxState) ? asks : others)++;
  EXPECT(asks == 1 && others == 0 && mod::fx_switch_stats().known_mode == mod::kFxOff);
  transport(seq::kStop);
  EXPECT(until((int)mod::kRytmTickMs * 3, [] { return g_r.closed(); }));
  EXPECT(sent(mod::kFxOn) - 1 == 1 && first_sent(mod::kFxOn, t_h) > t_h);   // (one 1 before the loss)
  const uint32_t closes = g_r.closes;
  run_ms(30000);
  EXPECT(g_r.closes - closes <= 3);
  return nullptr;
}

// the Rytm's FX back after a fault while AUDIBLE, never both: the Pi -> Rytm direction lost, the Rytm -> Pi direction
// lost, both, and the Pi's control side stalled with its UI's 3C every 250 ms (no FX request: the Rytm must clear); each
// gap with neither within its bound (7.1 s, 12.1 s, 7.1 s after the Pi's fade; the stall: the Rytm's FX back within
// 14.1 s of the Pi's last FX request)
static const char* selfclear_no_overlap() {
  for (int fault = 0; fault < 4; ++fault) {
    fresh();
    g_reports = true;
    EXPECT(on_closes());
    EXPECT(output_on());
    if (fault == 0 || fault == 2) g_r.drop_requests = 1 << 30;
    if (fault == 1 || fault == 2) g_r.deaf = true;
    if (fault == 3) g_stall = true;
    const uint32_t t_fault = now_ms();
    std::vector<int> pi;
    int both = 0;
    uint32_t t_fade = 0, t_stock = 0;
    for (int ms = 0; ms < 30000; ++ms) {
      step();
      pi.push_back(out1());
      const int at_main = (int)pi.size() - 1 - (int)mod::kPiOutLagMs;
      if (at_main >= 0 && pi[(size_t)at_main] && g_r.stock_out()) ++both;
      if (!t_fade && !pi.back()) t_fade = now_ms();
      if (!t_stock && g_r.stock_out()) t_stock = now_ms();
    }
    EXPECT(both == 0 && t_stock);
    if (fault == 3) EXPECT(t_stock - t_fault <= 14100);
    else EXPECT(t_fade && t_stock - t_fade <= (fault == 1 ? 12100u : 7100u));
  }
  return nullptr;
}

// a Rytm slow to answer after a hello (4.5 s, longer than kSyncMaxMs): G's 0, the late answer clears sync_fail, the 0's
// answer brings the 1 with no user word (stopped at once; playing at the stop). Answers always 4.5 s late: per hello one
// close, the 1s all inside T of the first (an old 0's late answer can look like the answer to the 1's ask, so the 1 may
// go twice), at most one flush on a Rytm open at the hello (two on a closed one: the give-up's 0 and T's), and no loop
// (nothing goes for the last 10 s before the next hello); the 0 and the 1 each at most every kRetryMs, so their number is
// bounded by the retry rule (the 0 goes again each kRetryMs until its answer: not once per hello)
static const char* slow_rytm_sync() {
  for (int play = 0; play < 2; ++play) {
    fresh();
    CHECK(cmd("fx=on"));
    EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
    if (play) transport(seq::kPlay);
    g_r.ans_late_ms = 4500;
    const uint32_t t_h = now_ms();
    hello();
    run_ms((int)mod::kSyncMaxMs + 1);
    g_r.ans_late_ms = 0;   // (later answers on time)
    const uint32_t t0 = first_sent(mod::kFxOff, t_h);
    EXPECT(t0 >= t_h + mod::kSyncMaxMs && t0 <= t_h + mod::kSyncMaxMs + 1);
    // the three asks' late answers (stale: the 0 is open), then the 0's own answer behind them
    EXPECT(until(6000, [] { return mod::fx_switch_stats().known_mode == mod::kFxOff; }));
    EXPECT(!mod::fx_switch_stats().sync_fail && mod::fx_switch_stats().stale >= 1);
    if (play) {
      EXPECT(first_sent(mod::kFxOn, t_h) == 0);
      transport(seq::kStop);
    }
    EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
    EXPECT(first_sent(mod::kFxOn, t_h) != 0);
  }
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  g_r.ans_late_ms = 4500;
  for (int h = 0; h < 3; ++h) {
    const uint32_t t_h = now_ms(), closes = g_r.closes, flushes = g_r.flush_starts;
    const bool was_open = g_r.mode == 0;
    hello();
    run_ms(30000);
    uint32_t t_last = 0, t_one = 0, t_one_last = 0, t_zero_last = 0;
    for (size_t i = 0; i < g_tx.size(); ++i)
      if (g_tx_ms[i] >= t_h && RytmModel::is_fx_request(g_tx[i])) {
        t_last = g_tx_ms[i];
        if (is_6d(g_tx[i], mod::kFxOn)) {
          EXPECT(!t_one_last || g_tx_ms[i] - t_one_last >= mod::kRetryMs);   // the retry rule: a 1 at most each kRetryMs
          t_one_last = g_tx_ms[i], t_one = t_one ? t_one : g_tx_ms[i];
        }
        if (is_6d(g_tx[i], mod::kFxOff)) {
          EXPECT(!t_zero_last || g_tx_ms[i] - t_zero_last >= mod::kRetryMs);   // and a 0 the same
          t_zero_last = g_tx_ms[i];
        }
      }
    // one close; the flushes: the give-up's 0 (on a closed Rytm) and T's; every 1 inside T of the first
    EXPECT(g_r.closes - closes <= 1 && g_r.flush_starts - flushes <= (was_open ? 1u : 2u));
    EXPECT(t_one && t_one_last - t_one < mod::kArmTimeoutMs);
    EXPECT(t_last && now_ms() - t_last >= 10000);   // quiet at the end: no loop
  }
  return nullptr;
}

// a 1 refused (the Rytm plays while the Pi's mirror says stopped): the state kept (mode 0 known, the confirmation as it
// was); not again until the Pi sees a stop, then at most one each kRetryMs; once the Rytm stops it takes the 1
static const char* refusal_keeps_state() {
  fresh();
  g_r.playing = true;
  CHECK(cmd("fx=on"));
  run_ms(1000);
  EXPECT(sent(mod::kFxOn) == 1 && g_r.refused == 1);
  EXPECT(mod::fx_switch_stats().known_mode == mod::kFxOff && !mod::fxr_rytm_fx_stopped() &&
         mod::fxr_confirm_age_ms() != 0xFFFFFFFFu);
  run_ms(5000);
  EXPECT(sent(mod::kFxOn) == 1);   // no stop seen: not again
  for (int i = 0; i < 20; ++i) {   // the Pi sees play / stop every 150 ms, the Rytm still plays
    rx({0x2D, 1, seq::kTransport, seq::kPlay, 0, 0, 0, 0});
    run_ms(75);
    rx({0x2D, 1, seq::kTransport, seq::kStop, 0, 0, 0, 0});
    run_ms(75);
  }
  uint32_t prev = 0;
  int ones = 0;
  for (size_t i = 0; i < g_tx.size(); ++i)
    if (is_6d(g_tx[i], mod::kFxOn)) {
      EXPECT(!prev || g_tx_ms[i] - prev >= mod::kRetryMs);
      prev = g_tx_ms[i], ++ones;
    }
  EXPECT(ones >= 2 && mod::fx_switch_stats().known_mode == mod::kFxOff);
  transport(seq::kStop);
  EXPECT(until((int)mod::kRetryMs + 200, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  return nullptr;
}

// a link with the report but without the gate (caps3 9), the answers dead for 120 s: a mode send nobody answers is not
// repeated for ever. Wish `report` then `off` (the 0 open on a Rytm in mode 1), and `report` alone on a Rytm in mode 0
// (the 1, the ask, the 1 again): at most 6 requests in all and none in the last 60 s, a log line count to match. Then the
// answers come back: a word or a hello brings the Rytm's state and the wish goes
static int log_lines(const char* what) {
  int n = 0;
  for (size_t p = g_log.find(what); p != std::string::npos; p = g_log.find(what, p + 1)) ++n;
  return n;
}
static const char* no_gate_dead_answers() {
  for (int how = 0; how < 2; ++how) {
    fresh(9);
    if (how == 0) {
      CHECK(cmd("fx=report"));
      EXPECT(until(1000, [] { return g_r.mode == 1 && mod::fx_switch_stats().known_mode == 1; }));
    }
    g_r.deaf = true;
    g_tx.clear(), g_tx_ms.clear(), g_log.clear();
    const uint32_t t0 = now_ms();
    CHECK(cmd(how == 0 ? "fx=off" : "fx=report"));
    run_ms(120000);
    EXPECT(requests_since(t0) <= 6);
    EXPECT(requests_since(t0 + 60000) == 0);
    EXPECT(log_lines("fx: ") <= 20);
    // answers return, then a word: the state is asked again and the wish goes
    g_r.deaf = false;
    CHECK(cmd(how == 0 ? "fx=off" : "fx=report"));
    EXPECT(until(4000, [&] { return g_r.mode == (how == 0 ? 0 : 1) && mod::fx_switch_stats().known_mode == g_r.mode; }));
    // and by a hello: the Rytm's mode is lost (cleared), the wish goes again
    g_r.deaf = true;
    CHECK(cmd(how == 0 ? "fx=report" : "fx=off"));
    run_ms(20000);
    g_r.deaf = false;
    rx({0x35, 1, 0, 40, 127, 63, 2, 9});
    rx({0x3B, 1, 4});
    EXPECT(until(4000, [&] { return mod::fx_switch_stats().known_mode == g_r.mode && g_r.mode == (how == 0 ? 1 : 0); }));
  }
  return nullptr;
}

// a stale answer (an A(1, x) composed before the 0 was taken) while the safety 0 is lost: the answer path lives, so the
// give-up's flag is cleared and the 0 stays open and goes again; nothing else is asked or sent meanwhile
static const char* stale_answer_clears_give_up() {
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  g_r.ans_late_ms = 4500, g_lose_offs = true;   // every answer late: the asks' answers come after the give-up's 0
  hello();
  run_ms((int)mod::kSyncMaxMs + 100);
  EXPECT(mod::fx_switch_stats().sync_fail && mod::fx_switch_stats().off_open);
  g_r.ans_late_ms = 0;
  EXPECT(until(1000, [] { return mod::fx_switch_stats().stale >= 1; }));
  EXPECT(!mod::fx_switch_stats().sync_fail && mod::fx_switch_stats().off_open && mod::fx_switch_stats().known_mode < 0);
  return nullptr;
}

// the anchor of the ring-out is the first send of an OFF since the last confirmed 1: ON, OFF, ON confirmed, OFF again:
// the second OFF's own first send, not the first one's
static const char* off_anchor_second_off() {
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  const uint32_t t1 = now_ms();
  CHECK(cmd("fx=off"));
  uint32_t a = 0;
  EXPECT(mod::fxr_off_anchor(&a) && a == t1);
  EXPECT(until(1000, [] { return g_r.mode == 0; }));
  run_ms((int)mod::kRytmFlushMaxMs + 100);
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  run_ms(500);
  const uint32_t t2 = now_ms();
  CHECK(cmd("fx=off"));
  EXPECT(mod::fxr_off_anchor(&a) && a == t2);
  return nullptr;
}

// a wish 1 kept from a gate link when the hello shows a Rytm without the gate: nothing at all is sent (the Rytm cannot
// stop its own effects), and the hello says why
static const char* kept_on_wish_no_gate() {
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  g_r = RytmModel();   // the Rytm is replaced by an older build, mode 0
  g_r.gate_build = false, g_r.next_tick = now_ms() + 7;
  g_tx.clear(), g_tx_ms.clear(), g_log.clear();
  rx({0x35, 1, 0, 40, 127, 63, 2, 9});
  rx({0x3B, 1, 4});
  run_ms(5000);
  EXPECT(mod::fx_switch_wish() == -1 && mod::fxr_wanted() == mod::kFxOn);
  EXPECT(requests_since(0) == 0 && g_r.mode == 0);   // no wish to carry out: not even an ask
  EXPECT(g_log.find("needs a newer Rytm build") != std::string::npos);
  return nullptr;
}

// the Pi's transport paused counts as playing: no 1 goes (the ask does); at the stop it goes
static const char* paused_is_playing() {
  fresh();
  transport(seq::kPause);
  CHECK(cmd("fx=on"));
  run_ms(3000);
  EXPECT(sent(mod::kFxState) == 1 && sent(mod::kFxOn) == 0 && g_r.refused == 0);
  transport(seq::kStop);
  EXPECT(until(500, [] { return g_r.closed(); }));
  return nullptr;
}

// X4.3: the SHADOW state (the wish 2 confirmed by the Rytm: mode 2 on a link with the gate, mode 1 = report only on one
// without it): the flag is up, the listener hears each change once, and the switch's output stays 0 throughout. Controls in
// the same case: the wish 1 closes the Rytm and is no shadow; the wish 0 ends it; a link loss ends it and a hello with the
// wish kept brings it back
static int g_shadow_calls = 0;
static bool g_shadow_last = false;
static void shadow_listener(bool on) { ++g_shadow_calls, g_shadow_last = on; }
static const char* shadow_state() {
  mod::fx_switch_shadow_listener() = shadow_listener;
  g_shadow_calls = 0, g_shadow_last = false;
  fresh();
  EXPECT(!mod::fx_switch_shadow());
  CHECK(cmd("fx=report"));
  EXPECT(until(1500, [] { return mod::fx_switch_shadow(); }));
  EXPECT(g_r.mode == 2 && !g_r.closed() && g_shadow_calls == 1 && g_shadow_last);
  for (int i = 0; i < 3000; ++i) {   // 3 s: never audible, the flag stays up, no new call
    step();
    if (out1() != 0 || !mod::fx_switch_shadow()) return "line shadow: the output left 0 or the flag dropped";
  }
  EXPECT(g_shadow_calls == 1);
  unlink();
  EXPECT(!mod::fx_switch_shadow() && g_shadow_calls == 2 && !g_shadow_last);
  hello();
  EXPECT(until(3000, [] { return mod::fx_switch_shadow(); }));
  EXPECT(g_shadow_calls == 3 && g_shadow_last && out1() == 0);
  CHECK(cmd("fx=off"));
  EXPECT(!mod::fx_switch_shadow() && g_shadow_calls == 4 && !g_shadow_last);   // (the wish going ends it at once, not at the Rytm's answer)
  EXPECT(until(1500, [] { return g_r.mode == 0; }));
  // the control: the wish 1 closes the Rytm (mode 1, gate closed) and that is not the shadow
  EXPECT(on_closes());
  run_ms(500);
  EXPECT(!mod::fx_switch_shadow() && g_shadow_calls == 4);
  // from mode 1 the wish 2 goes as a 2: the shadow once the Rytm answers mode 2
  CHECK(cmd("fx=report"));
  EXPECT(until(1500, [] { return mod::fx_switch_shadow(); }));
  EXPECT(g_r.mode == 2 && g_shadow_calls == 5);
  // a link without the gate: report only is mode 1 there, and that is the shadow; the wish 1 sends nothing there
  fresh(9);
  EXPECT(g_shadow_calls == 6 && !g_shadow_last);   // (fresh's reset ended the last one)
  char o[300];
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(600);
  EXPECT(!mod::fx_switch_shadow() && g_r.mode == 0);
  CHECK(cmd("fx=report"));
  EXPECT(until(1500, [] { return mod::fx_switch_shadow(); }));
  EXPECT(g_r.mode == 1 && sent(2) == 0 && g_shadow_calls == 7 && g_shadow_last);
  CHECK(cmd("fx=off"));
  EXPECT(until(1500, [] { return !mod::fx_switch_shadow(); }));
  mod::fx_switch_shadow_listener() = nullptr;
  return nullptr;
}

// X4.3 review: a hello on a live link while the shadow is up (the Rytm re-hellos mid-take) must not cut the take's tails: the
// flag holds through the unknown state and the answer brings it back with no call at all; a Rytm that never answers ends
// it after kShadowHoldMs
static const char* shadow_hello_hold() {
  mod::fx_switch_shadow_listener() = shadow_listener;
  g_shadow_calls = 0, g_shadow_last = false;
  fresh();
  CHECK(cmd("fx=report"));
  EXPECT(until(1500, [] { return mod::fx_switch_shadow(); }));
  EXPECT(g_shadow_calls == 1);
  hello();   // (the link stays up: a re-hello)
  EXPECT(mod::fx_switch_shadow() && g_shadow_calls == 1);
  run_ms(3000);   // the Rytm answers the ask
  EXPECT(mod::fx_switch_shadow() && g_shadow_calls == 1 && g_r.mode == 2);
  g_r.deaf = true;
  hello();
  EXPECT(mod::fx_switch_shadow() && g_shadow_calls == 1);
  run_ms(mod::kShadowHoldMs - 100);
  EXPECT(mod::fx_switch_shadow() && g_shadow_calls == 1);
  run_ms(300);   // the hold is over and nothing answered
  EXPECT(!mod::fx_switch_shadow() && g_shadow_calls == 2 && !g_shadow_last);
  g_r.deaf = false;
  mod::fx_switch_shadow_listener() = nullptr;
  return nullptr;
}


// no decision made at boot: a first hello 0.1 s, 30 s or 10 minutes after the start, the wish given with it or 2 s
// later, gives the same trace (the FX requests and their times from the hello on, the Rytm's state at the end)
static const char* late_link_same_trace() {
  for (int late_wish = 0; late_wish < 2; ++late_wish) {
    std::string first;
    for (int d : {100, 30000, 600000}) {
      fresh();
      unlink();
      mod::fxr_reset();
      g_r = RytmModel();
      g_r.port = false;
      g_tx.clear(), g_tx_ms.clear();
      run_ms(d);
      g_r.next_tick = now_ms() + 7;
      const uint32_t t_h = now_ms();
      hello();
      if (late_wish) run_ms(2000);
      CHECK(cmd("fx=on"));
      run_ms(3000);
      std::string tr;
      for (size_t i = 0; i < g_tx.size(); ++i)
        if (RytmModel::is_fx_request(g_tx[i])) tr += std::to_string(g_tx_ms[i] - t_h) + ":" + std::to_string(g_tx[i][7]) + " ";
      tr += "mode " + std::to_string(g_r.mode) + " gate " + std::to_string(g_r.gate);
      if (first.empty()) first = tr;
      EXPECT(tr == first);
      EXPECT(g_r.closed());
    }
  }
  return nullptr;
}

// the model itself (guard): only FX requests fold and only well-formed ones feed its self-clear count, each on arrival.
// (a) a 4 and the UI's 3C in one tick, every 9 s: the 4 is answered, no self-clear; (b) the 3C alone every 250 ms: the
// self-clear 10 s after the last FX request; (c) a 4 and a malformed request in one tick, every 9 s: the fold takes the
// malformed one, the 4 still fed the count, no self-clear
static const char* model_folds_fx_only() {
  const Msg ask = {0xF0, 0x7D, 0x52, 0x54, mod::kHostCmd, 1, mod::kOpFx, mod::kFxState, 0xF7};
  const Msg bad = {0xF0, 0x7D, 0x52, 0x54, mod::kHostCmd, 1, mod::kOpFx, 3, 0xF7};
  const Msg keep = {0xF0, 0x7D, 0x52, 0x54, 0x3C, 1, 0xF7};
  for (int c = 0; c < 3; ++c) {
    RytmModel r;
    r.mode = 1, r.gate = 1;
    int answers = 0;
    for (uint32_t t = 0; t < 60000; ++t) {
      if (c != 1 && t % 9000 == 5) r.from_pi(ask, t), r.from_pi(c == 0 ? keep : bad, t);
      if (c == 1 && t % 250 == 5) r.from_pi(keep, t);
      for (auto& m : r.run(t)) answers += m.size() > 7 && m[6] == mod::kOpFx;
    }
    if (c == 0) EXPECT(r.self_clears == 0 && r.closed() && answers == 7);
    if (c == 1) EXPECT(r.self_clears == 1 && r.mode == 0);
    if (c == 2) EXPECT(r.self_clears == 0 && r.closed() && r.malformed == 7);
  }
  return nullptr;
}

// a hello with a wish (guard): the Pi's own hello traffic (other kinds) goes out in the same tick as its ask; the ask is
// answered within kAnswerMs all the same
static const char* hello_traffic_ask_answered() {
  fresh();
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  run_ms(500);
  const size_t n0 = g_tx.size();
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});
  run_ms(1);
  int other = 0, asks = 0;
  for (size_t i = n0; i < g_tx.size(); ++i) other += !RytmModel::is_fx_request(g_tx[i]), asks += is_6d(g_tx[i], mod::kFxState);
  EXPECT(asks == 1 && other >= 1);   // the control: other kinds in the same tick as the ask
  EXPECT(until((int)mod::kAnswerMs, [] { return mod::fx_switch_stats().known_mode == mod::kFxOn; }));
  EXPECT(g_log.find("no answer to ask") == std::string::npos);
  return nullptr;
}

// the guards (x4-plan 2.4, X4.4): the stock pair's memory not reserved (stockfx=1 missing): ON sends nothing and says so; with
// the 4x (stockfx4x=1) and usb=mirror the 4x cannot be set: ON sends nothing and says so. Controls in the same case: with the
// memory it goes, and the mirror without the 4x does not matter. Fails: no guard (ON is sent)
static const char* no_mem_no_mode() {
  char o[300];
  fresh();
  mod::fx_switch_config(false, false);
  EXPECT(mod::fx_switch_refusal() && strstr(mod::fx_switch_refusal(), "stockfx=1"));
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(1500);
  EXPECT(sent(mod::kFxOn) == 0 && g_r.mode == 0 && strstr(o, "needs stockfx=1"));
  mod::fx_switch_config(true, false);   // the control
  EXPECT(!mod::fx_switch_refusal());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed(); }));
  fresh();
  mod::fx_switch_config(true, true), mod::fx_switch_usb_mirror(true);
  EXPECT(mod::fx_switch_refusal() && strstr(mod::fx_switch_refusal(), "usb not mirror"));
  CHECK(mod::command("fx=on", o, sizeof o));
  run_ms(1500);
  EXPECT(sent(mod::kFxOn) == 0 && g_r.mode == 0 && strstr(o, "needs usb not mirror"));
  mod::fx_switch_config(true, false);   // (no 4x: the mirror does not matter)
  EXPECT(!mod::fx_switch_refusal());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed(); }));
  return nullptr;
}

// stockfx4x: 5B 01 goes in the tick of the 1; no fade-in before the Rytm's 5C 01; 5B 00 at the end of the ring-out (not before:
// the 1/4 stays while the tail plays). Fails: no 4x
static const char* on_with_4x() {
  fresh();
  mod::fx_switch_config(true, true);
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  auto sent5b = [](int v, uint32_t from) {
    for (size_t i = 0; i < g_tx.size(); ++i)
      if (g_tx[i].size() == 7 && g_tx[i][4] == 0x5B && g_tx[i][5] == v && g_tx_ms[i] >= from) return g_tx_ms[i];
    return (uint32_t)0;
  };
  const uint32_t t1 = first_sent(mod::kFxOn, 0), t5 = sent5b(1, 0);
  EXPECT(t5 && t1 && t5 >= t1 && t5 <= t1 + 1);   // the same tick (the retgain tick is a millisecond's)
  run_ms(300);
  EXPECT(out1() == 0);   // A(1, 1) is in, 5C 01 is not: no fade-in
  rx({0x5C, 1});
  EXPECT(until(100, [] { return out1() == 1; }));
  CHECK(cmd("fx=off"));
  const uint32_t t_off = now_ms();
  run_ms((int)mod::kOffTailMs - 20);
  EXPECT(sent5b(0, t_off) == 0 && out1() == 1);   // (the tail plays at the 1/4)
  run_ms(200);
  EXPECT(sent5b(0, t_off) >= t_off + mod::kOffTailMs - 5 && out1() == 0);
  return nullptr;
}

// stockfx4x=2 (auto) and the other values: 5B bytes with value v from `from` on (the first one's ms, 0: none)
static uint32_t first_5b(int v, uint32_t from) {
  for (size_t i = 0; i < g_tx.size(); ++i)
    if (g_tx[i].size() == 7 && g_tx[i][4] == 0x5B && g_tx[i][5] == v && g_tx_ms[i] >= from) return g_tx_ms[i] ? g_tx_ms[i] : 1;
  return 0;
}
// a fresh link with the retgain state reset too (it outlives fxr_reset), the guards x4 / mirror set as the Pi's kernel does (both flags)
static void fresh4(int x4, bool mirror) {
  mod::retgain_reset();
  fresh();
  mod::fx_switch_config(true, x4), mod::fx_switch_usb_mirror(mirror), mod::retgain_mirror(mirror);
}
// auto, usb not mirror: the 4x as with strict (5B 01 with the 1, no fade-in before 5C 01, 5B 00 at the end of the ring-out).
// Fails: auto without the 4x
static const char* auto_normal() {
  fresh4(2, false);
  EXPECT(!mod::fx_switch_refusal());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  EXPECT(first_5b(1, 0));
  run_ms(300);
  EXPECT(out1() == 0);   // 5C 01 not in yet: no fade-in
  rx({0x5C, 1});
  EXPECT(until(100, [] { return out1() == 1; }));
  CHECK(cmd("fx=off"));
  const uint32_t t_off = now_ms();
  run_ms((int)mod::kOffTailMs - 20);
  EXPECT(!first_5b(0, t_off) && out1() == 1);
  run_ms(200);
  EXPECT(first_5b(0, t_off) && out1() == 0);
  return nullptr;
}
// auto, usb=mirror: ON is allowed (no refusal), runs at stock gain: no 5B at all, audible without waiting for 5C.
// Fails: auto refused like strict, or a 5B 01 sent in mirror
static const char* auto_mirror() {
  fresh4(2, true);
  EXPECT(!mod::fx_switch_refusal());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  EXPECT(until(200, [] { return out1() == 1; }));   // not held for a 4x that is never asked
  run_ms(500);
  EXPECT(!first_5b(1, 0) && !first_5b(0, 0) && !mod::retgain_want() && out1() == 1);
  CHECK(cmd("fx=off"));
  run_ms((int)mod::kOffTailMs + 200);
  EXPECT(out1() == 0 && !first_5b(1, 0));
  mod::retgain_mirror(false);
  return nullptr;
}
// auto, a live usb switch to mirror while audible at 4x: the 4x is withdrawn (5B 00), the return keeps playing, and once the Rytm
// answers 5C 00 the Pi's 1/4 is gone (scale 1) and the return is still audible at stock. Fails: 4x kept in mirror (12 dB hot)
static const char* auto_live_mirror() {
  fresh4(2, false);
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  EXPECT(first_5b(1, 0));
  rx({0x5C, 1});
  EXPECT(until(100, [] { return out1() == 1; }));
  const uint32_t t_sw = now_ms();
  mod::retgain_mirror(true), mod::fx_switch_usb_mirror(true);   // (the kernel's order)
  EXPECT(until(300, [] { return first_5b(0, 0) != 0; }));
  EXPECT(first_5b(0, t_sw) && !mod::retgain_want());
  run_ms(200);
  EXPECT(out1() == 1 && mod::retgain_out_scale() < 0.3f);   // (the 1/4 stays until the Rytm's 5C 00)
  rx({0x5C, 0});
  run_ms(20);
  EXPECT(mod::retgain_out_scale() == 1.0f && !mod::retgain_on());
  run_ms(500);
  EXPECT(out1() == 1 && !mod::fx_switch_refusal());   // FX OFFLOAD stays on (strict would have refused it), at stock gain
  mod::retgain_mirror(false);
  return nullptr;
}
// auto, ON in mirror (stock gain), then out of mirror while audible: the return keeps playing (no re-ask mid-ON: no 5B 01, no
// fade-out, no HOLD, scale 1); the NEXT ON asks for the 4x again. Fails: the return muted until 5C 01 (and a false HOLD)
static const char* auto_leave_mirror() {
  fresh4(2, true);
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  EXPECT(until(200, [] { return out1() == 1; }));
  mod::retgain_mirror(false), mod::fx_switch_usb_mirror(false);
  for (int i = 0; i < 60; ++i) {
    run_ms(10);
    EXPECT(out1() == 1 && mod::fx_switch_state() == mod::kSwAudible);
  }
  EXPECT(!first_5b(1, 0) && !mod::retgain_want() && mod::retgain_out_scale() == 1.0f);
  EXPECT(log_lines("HOLD") == 0);
  CHECK(cmd("fx=off"));
  run_ms((int)mod::kOffTailMs + (int)mod::kFadeMs + (int)mod::kPiOutLagMs + 50);
  EXPECT(out1() == 0 && !mod::fx_switch_render());
  EXPECT(until(3000, [] { return mod::fx_switch_state() == mod::kSwStock; }));
  CHECK(cmd("fx=on"));   // the next ON: the 4x again
  EXPECT(until(1500, [] { return first_5b(1, 0) != 0; }));
  return nullptr;
}
// stockfx4x above 2 acts as 1 (strict, the old non-zero meaning): refused in mirror (no flood of retgain refusals), the 4x in
// normal mode. Fails: 3 treated as an unknown "on" that mutes FX OFFLOAD in mirror
static const char* x4_clamped() {
  fresh4(3, true);
  EXPECT(mod::fx_switch_refusal() && strstr(mod::fx_switch_refusal(), "usb not mirror"));
  CHECK(cmd("fx=on"));
  run_ms(2000);
  EXPECT(log_lines("retgain: refused") <= 2 && !first_5b(1, 0));
  mod::retgain_mirror(false);
  fresh4(7, false);
  EXPECT(!mod::fx_switch_refusal());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  EXPECT(first_5b(1, 0));
  return nullptr;
}
// the console's retgain=1 is not undone by the machine while it has no wish of its own to change. Fails: the next tick's 0
static const char* console_retgain_kept() {
  fresh4(2, false);
  CHECK(cmd("retgain=1"));
  run_ms(50);
  EXPECT(mod::retgain_want());
  return nullptr;
}
// 0 (off) is as before: no 5B in normal or in mirror, ON allowed in both. Strict (1) in mirror: refused (no_mem_no_mode).
static const char* x4_off_unchanged() {
  for (int mirror = 0; mirror < 2; ++mirror) {
    fresh4(0, mirror != 0);
    EXPECT(!mod::fx_switch_refusal());
    CHECK(cmd("fx=on"));
    EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
    EXPECT(until(200, [] { return out1() == 1; }));
    run_ms(300);
    EXPECT(!first_5b(1, 0) && !first_5b(0, 0));
  }
  fresh4(1, false);   // strict, not mirror: 4x as before (the same bytes as auto)
  EXPECT(!mod::fx_switch_refusal());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  EXPECT(first_5b(1, 0));
  mod::fx_switch_usb_mirror(true), mod::retgain_mirror(true);   // strict: a switch to mirror refuses FX OFFLOAD
  EXPECT(mod::fx_switch_refusal() && strstr(mod::fx_switch_refusal(), "usb not mirror"));
  mod::retgain_mirror(false);
  return nullptr;
}

// ---- x4-step: the duck around the 4x switch (rytm_retgain.h "THE DUCK") through the machine ----
static void pi_sounding(bool on) {   // the Pi's other audio on USB 0..3 at -12 dBFS (or silent), 30 ms of it, the trace cleared
  g_pi_amp = on ? 1 << 29 : 0;
  run_ms(30);
  g_min_duck = 1.0f, g_t_duck0 = 0;
}
// auto, a Pi voice sounding: the ON's 5B 01 waits until USB 0..3 is ducked to 0 (+ the lead), comes back up after the 5C 01;
// the OFF's 5B 00 (after the ring-out) the same. Fails: the 5B at once (the 12 dB step on the Pi's voice)
static const char* x4_duck_auto() {
  fresh4(2, false);
  pi_sounding(true);
  EXPECT(!mod::retgain_pi_quiet());
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return first_5b(1, 0) != 0; }));
  EXPECT(g_t_duck0 && first_5b(1, 0) >= g_t_duck0 + mod::kDuckLeadMs && mod::retgain_duck_gain() == 0.0f);
  run_ms(30);
  EXPECT(mod::retgain_duck_gain() == 0.0f && out1() == 0);   // the 5C not in: still down
  rx({0x5C, 1});
  EXPECT(until(20, [] { return mod::retgain_duck_gain() == 1.0f; }));
  EXPECT(mod::retgain_out_scale() == 0.25f);
  EXPECT(until(200, [] { return out1() == 1; }));
  g_min_duck = 1.0f, g_t_duck0 = 0;
  const uint32_t t_off = now_ms();
  CHECK(cmd("fx=off"));
  EXPECT(until((int)mod::kOffTailMs + 500, [&] { return first_5b(0, t_off) != 0; }));
  EXPECT(g_t_duck0 && first_5b(0, t_off) >= g_t_duck0 + mod::kDuckLeadMs);
  run_ms(10);
  EXPECT(mod::retgain_duck_gain() == 0.0f && mod::retgain_out_scale() == 0.25f);   // the 1/4 and the 0 until the 5C 00
  rx({0x5C, 0});
  EXPECT(until(20, [] { return mod::retgain_duck_gain() == 1.0f; }));
  EXPECT(mod::retgain_out_scale() == 1.0f);
  pi_sounding(false);
  return nullptr;
}
// stockfx4x 0 (normal and mirror) and auto in mirror, a Pi voice sounding: no 5B, no duck at all (the switch is as before).
// (A guard: nothing of the duck may reach these; it passes with and without the fix.)
static const char* x4_duck_unchanged() {
  for (int k = 0; k < 3; ++k) {
    fresh4(k == 2 ? 2 : 0, k != 0);
    pi_sounding(true);
    CHECK(cmd("fx=on"));
    EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
    EXPECT(until(200, [] { return out1() == 1; }));
    run_ms(300);
    CHECK(cmd("fx=off"));
    run_ms((int)mod::kOffTailMs + 500);
    EXPECT(!first_5b(1, 0) && !first_5b(0, 0) && g_min_duck == 1.0f && !mod::retgain_pi_quiet());
    mod::retgain_mirror(false);
  }
  pi_sounding(false);
  return nullptr;
}
// auto, a Pi voice sounding, the ON's duck cut short: by an OFF in the fade, by an OFF while the 5C is awaited, by a hello (the
// Rytm's gate open again) while it is awaited, and no 5C ever: the duck back up, never a stuck mute. Fails: stuck at 0
static const char* x4_duck_cut_short() {
  for (int k = 0; k < 3; ++k) {
    fresh4(2, false);
    pi_sounding(true);
    CHECK(cmd("fx=on"));
    if (k == 0) EXPECT(until(1000, [] { return mod::retgain_duck_gain() < 1.0f; }));
    else EXPECT(until(1000, [] { return first_5b(1, 0) != 0; }));
    EXPECT(mod::retgain_duck_gain() < 1.0f);
    if (k < 2) CHECK(cmd("fx=off"));
    else rx({0x35, 1, 0, 40, 127, 63, 2, 25});   // a hello: the Rytm reset itself
    EXPECT(until(mod::kDuckCapMs + 20, [] { return mod::retgain_duck_gain() == 1.0f; }));
    if (k < 2) {
      run_ms(3000);
      EXPECT(mod::retgain_duck_gain() == 1.0f && mod::retgain_out_scale() == 1.0f);
    }
  }
  pi_sounding(false);
  return nullptr;
}

// the pair renders from the closed Rytm on until the ring-out ends, and not otherwise (the stock return's sends live through the
// ring-out, 2.4): false stopped / STOCK; true from A(1, x) through AUDIBLE and the ring-out; false from its end (E); false after
// a hello. The state's name follows. Fails: no machine
static const char* render_flag() {
  fresh();
  EXPECT(!mod::fx_switch_render() && mod::fx_switch_state() == mod::kSwSync);
  CHECK(cmd("fx=on"));
  EXPECT(until(1000, [] { return g_r.mode == 1; }));
  EXPECT(until(100, [] { return mod::fx_switch_render(); }));   // ARMING / AUDIBLE
  EXPECT(until(1000, [] { return mod::fx_switch_state() == mod::kSwAudible; }));
  CHECK(cmd("fx=off"));
  run_ms((int)mod::kOffTailMs - 20);
  EXPECT(mod::fx_switch_render() && mod::fx_switch_state() == mod::kSwRingout);   // (a hit now still reaches the pair)
  run_ms(20 + (int)mod::kFadeMs + 5);
  EXPECT(out1() == 0);
  run_ms((int)mod::kPiOutLagMs + 5);   // (the render outlives the fade: render_outlives_fade)
  EXPECT(!mod::fx_switch_render());
  EXPECT(until(3000, [] { return mod::fx_switch_state() == mod::kSwStock; }));
  EXPECT(!mod::fx_switch_render());
  CHECK(cmd("fx=on"));
  EXPECT(until(1500, [] { return mod::fx_switch_state() == mod::kSwAudible; }));
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});
  run_ms(1);
  EXPECT(out1() == 0);   // the fade starts at once; the pair renders on for its length, then stops
  run_ms((int)(mod::kFadeMs + mod::kPiOutLagMs) + 5);
  EXPECT(!mod::fx_switch_render());
  return nullptr;
}

// the project load to OFF while the Rytm plays (the project's bit is the wish, fxr_set_wish): the 0 goes at once, the tail from
// that send; to ON while playing: nothing until the stop, then the 1 and AUDIBLE. Fails: no machine (the tail)
static const char* projload_playing() {
  fresh();
  EXPECT(on_closes());
  EXPECT(output_on());
  transport(seq::kPlay);
  run_ms(200);
  mod::fxr_set_wish(mod::kFxOff);
  const uint32_t t0 = now_ms();
  EXPECT(until(30, [] { return sent(mod::kFxOff) == 1; }));
  EXPECT(first_sent(mod::kFxOff, 0) <= t0 + 5);
  run_ms((int)mod::kOffTailMs - 60);
  EXPECT(out1() == 1);
  run_ms(60 + (int)mod::kFadeMs);
  EXPECT(out1() == 0);
  EXPECT(until(3000, [] { return g_r.stock_out(); }));
  fresh();
  transport(seq::kPlay);
  mod::fxr_set_wish(mod::kFxOn);
  run_ms(3000);
  EXPECT(sent(mod::kFxOn) == 0 && out1() == 0 && !g_r.closed());   // (playing: stock FX meanwhile, nothing sent)
  transport(seq::kStop);
  EXPECT(until(1000, [] { return g_r.closed(); }));
  EXPECT(output_on());
  return nullptr;
}

// ---- X5: "FX OFFLOAD is on now" (fx_room, design notes x5-gate.md section 3): the wish 1 and the Rytm's last answer on the
// link mode 1 with the gate closed; latched through a drop and a re-hello's unknown state until the next answer ----
// on once the Rytm answered (1, closed); not before (the wish alone, the 1 sent, the gate not closed yet)
static const char* room_on_closed() {
  fresh();
  EXPECT(!mod::fx_room());
  CHECK(cmd("fx=on"));
  EXPECT(!mod::fx_room());   // (the wish alone)
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  run_ms(1);
  EXPECT(mod::fx_room());
  return nullptr;
}
// a drop keeps it (the Rytm keeps its mode at a drop): through the link loss and the re-hello's unknown state; the new
// link's answer (1, closed) keeps it; and the Pi's own output (the stock return) is off meanwhile: features stop because
// the link is gone, not because the state went
static const char* room_kept_at_drop() {
  fresh();
  EXPECT(on_closes());
  run_ms(1);
  EXPECT(mod::fx_room());
  unlink();
  run_ms(3000);
  EXPECT(mod::fx_room() && mod::fx_switch_state() == mod::kSwNoLink && out1() == 0);
  hello();
  EXPECT(mod::fx_switch_stats().known_mode < 0 && mod::fx_room());   // (the hello: the state unknown, the latch kept)
  EXPECT(until(1000, [] { return mod::fx_switch_stats().known_mode == mod::kFxOn; }));
  EXPECT(mod::fx_room());
  run_ms(20000);
  EXPECT(mod::fx_room() && g_r.closed());   // (fed again)
  return nullptr;
}
// the Rytm cleared itself during a long drop: the new link's answer (0) clears it
static const char* room_cleared_by_selfclear() {
  fresh();
  EXPECT(on_closes());
  unlink();
  run_ms(12000);
  EXPECT(g_r.self_clears == 1 && mod::fx_room());   // (the Pi cannot know yet)
  transport(seq::kPlay);   // (playing: the 1 waits for the stop, so the answer 0 stands)
  hello();
  EXPECT(until(1000, [] { return mod::fx_switch_stats().known_mode == mod::kFxOff; }));
  EXPECT(!mod::fx_room());
  return nullptr;
}
// cleared at once by: the wish 0 (an OFF open), the wish 2 (report only), the project's bit 0, an unasked answer 0 (the
// Rytm's own self-clear on a live link); never on with a Rytm without the gate
static const char* room_cleared() {
  for (const char* w : {"fx=off", "fx=report"}) {
    fresh();
    EXPECT(on_closes());
    run_ms(1);
    EXPECT(mod::fx_room());
    CHECK(cmd(w));
    EXPECT(!mod::fx_room());
  }
  fresh();
  EXPECT(on_closes());
  run_ms(1);
  mod::fxr_set_wish(mod::kFxOff);
  EXPECT(!mod::fx_room());
  fresh();
  EXPECT(on_closes());
  run_ms(1);
  g_r.mode = 0, g_r.gate = 2;
  g_r.answer(g_r.state_msg(), now_ms());
  run_ms(2 + (int)g_r.lat_ms);
  EXPECT(!mod::fx_room());
  fresh(9);   // caps3 bit 3 only: no gate
  CHECK(cmd("fx=on"));
  run_ms(3000);
  EXPECT(!mod::fx_room());
  return nullptr;
}
// the give-up: the Rytm answers nothing after a hello (deaf) while the latch is set: the unknown state's give-up (sync_fail)
// clears it
static const char* room_cleared_by_give_up() {
  fresh();
  EXPECT(on_closes());
  run_ms(1);
  EXPECT(mod::fx_room());
  g_r.deaf = true;
  hello();
  EXPECT(mod::fx_room());
  run_ms((int)mod::kSyncMaxMs + 100);
  EXPECT(mod::fx_switch_stats().sync_fail && !mod::fx_room());
  return nullptr;
}

// review M1: the latch set, the link lost, then a hello from a Rytm without the gate (caps3 9: bit 3 only, the gate's
// self-check failed) or without the FX report at all (caps3 1: stock-like): cleared at that hello (no answer can come)
static const char* room_cleared_by_gateless_hello() {
  for (int caps : {9, 1}) {
    fresh();
    EXPECT(on_closes());
    run_ms(1);
    EXPECT(mod::fx_room());
    unlink();
    run_ms(100);
    EXPECT(mod::fx_room());
    g_r.port = true;
    rx({0x35, 1, 0, 40, 127, 63, 2, (uint8_t)caps});
    run_ms(1);
    EXPECT(!mod::fx_room());
  }
  return nullptr;
}
// review M2: the gate condition: an answer mode 1 with the gate not closed (flushing, open) never sets it, and an unasked
// one clears a set latch
static const char* room_needs_gate_closed() {
  fresh();
  EXPECT(on_closes());
  run_ms(1);
  EXPECT(mod::fx_room());
  for (int gate : {2, 0}) {
    g_r.gate = gate;
    g_r.answer(g_r.state_msg(), now_ms());
    run_ms(1);
    EXPECT(!mod::fx_room());
    g_r.gate = 1;
    g_r.answer(g_r.state_msg(), now_ms());
    EXPECT(until(500, [] { return mod::fx_room(); }));
  }
  return nullptr;
}
// scmode::extras() is X5's state with the project's FX bit (only FX OFFLOAD unlocks extras, 2026-12-04): SAMPLE OFFLOAD off
static const char* extras_fx_only() {
  fresh();
  CHECK(scmode::set(0));
  EXPECT(!scmode::extras());
  CHECK(scmode::set(scmode::kFx));
  EXPECT(!scmode::extras());   // (the wish alone)
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  run_ms(1);
  EXPECT(scmode::extras() && !(scmode::bits() & scmode::kSamples));
  CHECK(scmode::set(0));
  EXPECT(!scmode::extras());
  return nullptr;
}
// the stand-in gated control (a Sidecar page's, ui/fx_gate.h): while FX OFFLOAD is off it does nothing and its note says
// NEEDS FX OFFLOAD; on, it acts and leaves the note alone
static int g_standin = 0;
static bool standin_press(char* note, unsigned cap) {
  if (!ui::fx_gate(note, cap)) return false;
  ++g_standin;
  return true;
}
static const char* gate_standin() {
  fresh();
  CHECK(scmode::set(0));
  char note[32] = "";
  g_standin = 0;
  EXPECT(!standin_press(note, sizeof note) && g_standin == 0 && !strcmp(note, "NEEDS FX OFFLOAD"));
  CHECK(cmd("fx=on"));   // (the console's wish alone, the project's bit off: still gated)
  EXPECT(until(1000, [] { return g_r.closed() && mod::fxr_rytm_fx_stopped(); }));
  note[0] = 0;
  EXPECT(!standin_press(note, sizeof note) && g_standin == 0 && !strcmp(note, "NEEDS FX OFFLOAD"));
  CHECK(scmode::set(scmode::kFx));
  run_ms(1);
  note[0] = 0;
  EXPECT(standin_press(note, sizeof note) && g_standin == 1 && !note[0]);
  CHECK(scmode::set(0));
  note[0] = 0;
  EXPECT(!standin_press(note, sizeof note) && g_standin == 1 && !strcmp(note, "NEEDS FX OFFLOAD"));
  return nullptr;
}


// UX phase 1 item 1b: every change of the FX engine the Pi sees (scmode::extras(): the project's FX bit and the Rytm's
// confirmed closed gate) puts one status pop-up on the Rytm, in the words of ui/fx_words.h; none for the state the Pi finds
// at boot, none again for a repeat, none for a flicker shorter than the settle time
static void run_ui(int ms) {
  for (int i = 0; i < ms; ++i) step(), ui::remote_tick(now_ms());
}
static const char* engine_popup() {
  fresh();
  // review 1: a real boot - the switches start at 0 and the project's come in after the Rytm's hello (the store's
  // fill): no pop-up for what the project's load sets, before the watch arms on a settled state. Always
  // run (a boot again: no project's switches loaded), never skipped by an earlier case's load
  scmode::loaded_reset();
  CHECK(!scmode::loaded());
  {
    CHECK(scmode::set(0));
    ui::remote_reset();
    rx({0x35, 1, 0, 40, 127, 63, 2, 25});
    run_ui(6000);
    CHECK(scmode::set(scmode::kFx));   // (the gate closes before the project's switches are in)
    run_ui(4000);
    EXPECT(ui::remote_popups() == 0);
    scmode::project_changed();          // the project's switches: FX offload
    CHECK(scmode::set(scmode::kFx));
    run_ui(6000);
    EXPECT(scmode::extras() && ui::remote_popups() == 0);
    CHECK(scmode::set(0));
    run_ui(3000);
    EXPECT(ui::remote_popups() == 1 && !strcmp(ui::remote_popup_text(), "FX ENGINE: RYTM"));
  }
  CHECK(scmode::loaded());
  CHECK(scmode::set(0));
  ui::remote_reset();
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});   // (the remote's hello: it can draw pop-ups)
  run_ui(6000);   // (the connect splash ends)
  const uint32_t p0 = ui::remote_popups();
  EXPECT(!scmode::extras());
  CHECK(scmode::set(scmode::kFx));
  EXPECT(until(1000, [] { return scmode::extras(); }));
  run_ui(3000);
  EXPECT(ui::remote_popups() == p0 + 1 && !strcmp(ui::remote_popup_text(), "FX ENGINE: SIDECAR"));
  run_ui(5000);
  EXPECT(ui::remote_popups() == p0 + 1);   // (no repeat)
  CHECK(scmode::set(0));
  run_ui(3000);
  EXPECT(!scmode::extras() && ui::remote_popups() == p0 + 2 && !strcmp(ui::remote_popup_text(), "FX ENGINE: RYTM"));
  // a flicker (off and on again within the settle time): nothing
  CHECK(scmode::set(scmode::kFx));
  run_ui(3000);
  EXPECT(scmode::extras() && ui::remote_popups() == p0 + 3);
  CHECK(scmode::set(0));
  run_ui(1);
  CHECK(scmode::set(scmode::kFx));
  run_ui(3000);
  EXPECT(scmode::extras() && ui::remote_popups() == p0 + 3);
  // boot: the state the Pi finds (the Sidecar playing them already) is no change
  ui::remote_reset();
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});
  run_ui(8000);
  EXPECT(scmode::extras() && ui::remote_popups() == 0);
  CHECK(scmode::set(0));
  run_ui(3000);
  EXPECT(ui::remote_popups() == 1 && !strcmp(ui::remote_popup_text(), "FX ENGINE: RYTM"));
  return nullptr;
}

// review (fix round): a Rytm power cycle with FX OFFLOAD on. The link drops, the room (the Rytm's confirmed closed gate) is gone for
// about 2 s, then the gate closes again: the watch must not say "FX ENGINE: RYTM" and then "FX ENGINE: SIDECAR" for a state the
// project never left
static const char* engine_popup_powercycle() {
  fresh();
  CHECK(scmode::set(0));
  ui::remote_reset();
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});
  scmode::project_changed();   // (a project's switches in: the watch can arm)
  CHECK(scmode::set(0));
  run_ui(6000);
  CHECK(scmode::loaded());
  const uint32_t p00 = ui::remote_popups();
  CHECK(scmode::set(scmode::kFx));
  EXPECT(until(1000, [] { return scmode::extras(); }));
  run_ui(3000);
  const uint32_t p0 = ui::remote_popups();
  EXPECT(scmode::extras() && p0 == p00 + 1 && !strcmp(ui::remote_popup_text(), "FX ENGINE: SIDECAR"));
  ui::remote_link_lost();   // the Rytm is switched off: the link goes, its gate state is gone
  mod::fx_room_clear();
  g_stall = true;   // (nobody answers for 2 s)
  run_ui(2000);
  EXPECT(!scmode::extras());
  g_stall = false;
  rx({0x35, 1, 0, 40, 127, 63, 2, 25});   // it is back: hello, then the Sidecar asks and the gate closes again
  EXPECT(until(1000, [] { return scmode::extras(); }));
  run_ui(6000);
  EXPECT(scmode::extras() && ui::remote_popups() == p0);   // (no false "RYTM" and no second "SIDECAR")
  return nullptr;
}

// The touchscreen's OFFLOAD tab and header badge (pi/ui/sidecar_ui.c; scmode::ui_view): the project's switches, the Rytm's
// gate in words (closed / open / asking), why FX OFFLOAD cannot go on, stopped, and the S5 sample capability (caps3 bit 1,
// s5-plan 2.3), each as the console and the PROJECT page see it
static const char* offload_view() {
  fresh();
  CHECK(scmode::set(0));
  scmode::UiView v = scmode::ui_view(ui::remote_caps3());
  EXPECT(v.fx == 0 && v.samples == 0 && v.gate == scmode::kUiGateOpen && v.why == scmode::kWhyNone && v.stopped && !v.scap);
  EXPECT(v.locked == (scmode::locked() ? 1 : 0));   // (an earlier case may leave a newer build's file loaded)
  CHECK(scmode::set(scmode::kFx));
  v = scmode::ui_view(ui::remote_caps3());
  EXPECT(v.fx == 1 && v.gate == scmode::kUiGateAsking);   // (the wish is out, the Rytm has not closed yet)
  EXPECT(until(1000, [] { return scmode::extras(); }));
  EXPECT(scmode::ui_view(ui::remote_caps3()).gate == scmode::kUiGateClosed);
  // OFF: asking until the Rytm answers that its FX run again, then open
  CHECK(scmode::set(0));
  EXPECT(mod::fxr_rytm_fx_stopped() && scmode::ui_view(ui::remote_caps3()).gate == scmode::kUiGateAsking);
  EXPECT(until(1000, [] { return !mod::fxr_rytm_fx_stopped(); }));
  EXPECT(scmode::ui_view(ui::remote_caps3()).gate == scmode::kUiGateOpen);
  CHECK(scmode::set(scmode::kFx));
  EXPECT(until(1000, [] { return scmode::extras(); }));
  transport(seq::kPlay);
  EXPECT(!scmode::ui_view(ui::remote_caps3()).stopped);
  transport(seq::kStop);
  EXPECT(scmode::ui_view(ui::remote_caps3()).stopped);
  CHECK(scmode::set(scmode::kFx | scmode::kSamples));
  EXPECT(scmode::ui_view(ui::remote_caps3()).samples == 1);
  CHECK(scmode::set(0));
  // the refusals, in the PROJECT page's order: the gate, the stock pair's memory, the usb mode
  mod::fx_switch_config(false, false);
  EXPECT(scmode::ui_view(ui::remote_caps3()).why == scmode::kWhyStockfx);
  mod::fx_switch_config(true, true), mod::fx_switch_usb_mirror(true);
  EXPECT(scmode::ui_view(ui::remote_caps3()).why == scmode::kWhyUsb);
  CHECK(scmode::set(scmode::kFx));
  v = scmode::ui_view(ui::remote_caps3());
  EXPECT(v.fx == 1 && v.gate == scmode::kUiGateOpen);   // (refused: no asking, the Rytm keeps its FX)
  CHECK(scmode::set(0));
  mod::fx_switch_config(true, false), mod::fx_switch_usb_mirror(false);
  fresh(9);   // a Rytm without the gate (caps3 bit 4)
  EXPECT(scmode::ui_view(ui::remote_caps3()).why == scmode::kWhyBuild);
  // the S5 capability: caps3 bit 1 (no Rytm mod sets it yet)
  EXPECT(!scmode::ui_view(25).scap && scmode::ui_view(25 | scmode::kCaps3Samples).scap);
  fresh();
  return nullptr;
}

// ---- the run ----
struct Case {
  const char* name;
  const char* (*f)();
};
static const Case kCases[] = {
    {"model_link", model_link},           {"model_folds_fx_only", model_folds_fx_only},
    {"hello_traffic_ask_answered", hello_traffic_ask_answered},
    {"table_audible_L", tw_audible_L}, {"table_audible_H", tw_audible_H}, {"table_audible_A0", tw_audible_A0},
    {"table_audible_A2", tw_audible_A2}, {"table_audible_W0", tw_audible_W0}, {"table_audible_W2", tw_audible_W2},
    {"table_audible_S", tw_audible_S}, {"table_audible_G", tw_audible_G}, {"table_stock", tw_stock},
    {"table_arming", tw_arming}, {"table_ringout", tw_ringout}, {"table_noop_cells", tw_noop_cells}, {"table_walk_cells", table_walk_cells}, {"table_walk_off_open", table_walk_off_open},
    {"gate_required", gate_required},     {"on_arming_render", on_arming_render}, {"off_ringout_anchor", off_ringout_anchor}, {"render_outlives_fade", render_outlives_fade},
    {"report_gap_fades", report_gap_fades}, {"feed_asks", feed_asks}, {"quiet_ask_without_reports", quiet_ask_without_reports}, {"slow_answer_keeps_output", slow_answer_keeps_output},           {"feed_only_for_on", feed_only_for_on},
    {"feed_after_link_loss", feed_after_link_loss}, {"feed_lost_fades", feed_lost_fades},
    {"hold_gives_up", hold_gives_up},     {"selfclear_seen", selfclear_seen},     {"rehello_resync", rehello_resync},
    {"x2_only", x2_only},                 {"off_no_overlap", off_no_overlap},
    {"silent_pi_never_feeds_forever", silent_pi_never_feeds_forever},
    {"ringout_stale_on_answer", ringout_stale_on_answer},
    {"replug_each_state", replug_each_state},
    {"hold_fail_rearm_bounded", hold_fail_rearm_bounded},
    {"back_after_selfclear", back_after_selfclear}, {"engine_popup", engine_popup}, {"engine_popup_powercycle", engine_popup_powercycle}, {"offload_view", offload_view},
    {"selfclear_no_overlap", selfclear_no_overlap},
    {"slow_rytm_sync", slow_rytm_sync},
    {"refusal_keeps_state", refusal_keeps_state},
    {"no_gate_dead_answers", no_gate_dead_answers},
    {"stale_answer_clears_give_up", stale_answer_clears_give_up},
    {"off_anchor_second_off", off_anchor_second_off},
    {"kept_on_wish_no_gate", kept_on_wish_no_gate},
    {"paused_is_playing", paused_is_playing},
    {"late_link_same_trace", late_link_same_trace},
    {"shadow_state", shadow_state},
    {"shadow_hello_hold", shadow_hello_hold},
    {"no_mem_no_mode", no_mem_no_mode},
    {"on_with_4x", on_with_4x},
    {"auto_normal", auto_normal},
    {"auto_mirror", auto_mirror},
    {"auto_live_mirror", auto_live_mirror},
    {"auto_leave_mirror", auto_leave_mirror},
    {"x4_clamped", x4_clamped},
    {"console_retgain_kept", console_retgain_kept},
    {"x4_off_unchanged", x4_off_unchanged},
    {"x4_duck_auto", x4_duck_auto},
    {"x4_duck_unchanged", x4_duck_unchanged},
    {"x4_duck_cut_short", x4_duck_cut_short},
    {"render_flag", render_flag},
    {"projload_playing", projload_playing},
    {"room_on_closed", room_on_closed},
    {"room_kept_at_drop", room_kept_at_drop},
    {"room_cleared_by_selfclear", room_cleared_by_selfclear},
    {"room_cleared", room_cleared},
    {"room_cleared_by_give_up", room_cleared_by_give_up},
    {"room_cleared_by_gateless_hello", room_cleared_by_gateless_hello},
    {"room_needs_gate_closed", room_needs_gate_closed},
    {"extras_fx_only", extras_fx_only},
    {"hold_logged", hold_logged}, {"hold_log_capped", hold_log_capped},
    {"gate_standin", gate_standin},
};

int main(int argc, char** argv) {
  const char* only = argc > 1 ? argv[1] : nullptr;
  char tmpl[] = "/tmp/core_fxswitch_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system(("mkdir -p '" + std::string(tmpl) + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_set_log_sink(sink);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = ::out;
  mod::reset();
  rx({0x35, 1, 0, 40, 127});
  rx({0x3B, 1, 4});
  run_ms(10);
  int bad = 0, ran = 0;
  for (const Case& c : kCases) {
    if (only && strcmp(only, c.name)) continue;
    ++ran;
    const char* why = c.f();
    if (why) ++bad, printf("test_fx_switch: FAIL %s: %s\n", c.name, why);
    else printf("test_fx_switch: ok %s\n", c.name);
  }
  printf("test_fx_switch: %d cases, %d failing\n", ran, bad);
  if (!ran) printf("test_fx_switch: no case named %s\n", only);
  if (bad || !ran) return 1;
  printf("test_fx_switch: PASS\n");
  return 0;
}
