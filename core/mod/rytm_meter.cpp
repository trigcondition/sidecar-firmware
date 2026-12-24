// core/mod/rytm_meter.cpp - see rytm_meter.h. Control side only, cold. Integer printf only (sniprintf, tenths).
#include "mod/rytm_meter.h"

#if CORE_POLY
#include <stdlib.h>
#include <string.h>

#include "hooks.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "mod/target.h"
#include "platform.h"
#include "seq/seq.h"
#include "ui/remote.h"

namespace core {
namespace mod {

namespace {

constexpr uint32_t kLeaseMs = 1000;   // a 5A 60 1 this often while on (the Rytm's lease: 3 s)
constexpr uint32_t kOnMaxMs = 600000;   // lm=on lets itself go after this long (10 minutes), so it cannot log for ever
constexpr uint32_t kBadMs = 1000;       // a malformed report is logged this often at most (with the count between)
constexpr uint32_t kFloodMs = 2;      // the flood: a 28-record 04 this often
enum Load : uint8_t { kQuiet, kSlow, kLfo, kPage, kPageLfo, kFlood };
struct Step { const char* name; Load load; int n; };
constexpr Step kSteps[] = {
    {"quiet", kQuiet, 0},  {"xy4", kSlow, 4},     {"lfo1pan", kLfo, 1}, {"lfo3", kLfo, 3},   {"lfo8", kLfo, 8},
    {"lfo16", kLfo, 16},   {"lfo32", kLfo, 32},   {"lfo64", kLfo, 64},  {"page", kPage, 0}, {"page8", kPageLfo, 8},
    {"flood", kFlood, 64},
};
constexpr int kNSteps = (int)(sizeof kSteps / sizeof kSteps[0]);
constexpr int kNTargets = 64;
constexpr int kNTargetsAll = kNTargets;
const char* const kParams[] = {"PAN", "FRQ", "RES", "VOL", "DEC", "ATK"};   // RT<t>:<p>, track-first (PAN on all 12 first)

// a step's sums (the windows after its first)
struct Sum {
  uint32_t wins, win_blk, r_max, s_max, x_max, x_calls, x_bytes, ui_n, ui_gap, u_bytes, sw_n;
  uint64_t win_t, r_sum, s_sum, x_sum;   // counts (66 M a window: 32 bits wrap past ~65 windows; review)
  uint64_t idle, ui, midi, other;      // the tasks' net time (acc - isr)
  uint32_t link_bytes, link_ms, rp_msgs;   // the host's: to_rytm's bytes, the param link's messages over the step
};

LmWin g_last;
LmGates g_gates;
int g_wins = 0;
bool g_on = false;              // lm=on: each window logged
uint32_t g_lease_ms = 0;
bool g_lease_sent = false;
bool g_refused = false;
uint32_t g_on_ms = 0;           // when lm=on began
uint32_t g_bad_ms[2] = {0, 0}, g_bad_held[2] = {0, 0};   // per report kind (60, 61): the last log, the ones held back
bool g_bad_any[2] = {false, false};
int g_max_targets = kNTargetsAll;
// the test
int g_step = -1;                // running step, -1 none
uint32_t g_step_ms = 0, g_step_len = 8000;
int g_skip = 0;                 // reports still to leave out in this step
bool g_page_was = false, g_page_ours = false;
Tid g_tid[kNTargets];
uint8_t g_tt[kNTargets], g_tw[kNTargets];   // the flood's (track, word)
int g_ntid = 0;
uint32_t g_flood_ms = 0, g_flood_n = 0;
uint32_t g_link0 = 0, g_msgs0 = 0, g_link_t0 = 0;   // the host's counts at the step's first booked window
Sum g_sum[kNSteps];
bool g_have_table = false;
uint32_t g_now_ms = 0;
// the last 10 s (20 windows), for "headroom now": each window's idle and render (tenths of a percent), its longest
// render and UI gap (us), its UI ticks and blocks, and the transport (seq::kStop / kPlay / kPause) when it came
constexpr int kRoll = 20;
struct Roll { uint32_t idle, render, r_max_us, gap_us, ui_n, win_blk; int tr; };
Roll g_roll[kRoll];
int g_roll_n = 0, g_roll_at = 0;

CORE_COLD uint32_t word(const uint8_t* p) {
  return (uint32_t)(p[0] & 0x0F) << 28 | (uint32_t)p[1] << 21 | (uint32_t)p[2] << 14 | (uint32_t)p[3] << 7 | p[4];
}
// x of t in tenths of a percent
CORE_COLD uint32_t pm(uint64_t x, uint64_t t) { return t ? (uint32_t)((x * 1000u + t / 2) / t) : 0; }
// DTCN0 counts as us: the window's counts over its blocks give the clock (1500 blocks a second)
CORE_COLD uint32_t us_of(uint64_t c, uint64_t win_t, uint64_t win_blk) {
  return win_t ? (uint32_t)((c * win_blk * 2000u + win_t * 3u / 2) / (win_t * 3u)) : 0;
}
CORE_COLD const char* tr_name(int tr) { return tr == seq::kPlay ? "play" : tr == seq::kPause ? "pause" : "stop"; }
// a window's idle (net of the render) and the tasks' other parts, as tenths of its time
CORE_COLD void shares(const LmWin& w, uint32_t* idle, uint32_t* ui, uint32_t* midi, uint32_t* oth) {
  uint64_t a = 0, u = 0, m = 0, o = w.sw_other;
  for (uint32_t i = 0; i < w.nt; ++i) {
    const LmWin::Task& t = w.task[i];
    uint32_t net = t.acc > t.isr ? t.acc - t.isr : 0;
    (t.role == 1 ? a : t.role == 2 ? u : t.role == 3 ? m : o) += net;
  }
  *idle = pm(a, w.win_t), *ui = pm(u, w.win_t), *midi = pm(m, w.win_t), *oth = pm(o, w.win_t);
}
CORE_COLD void roll_add(const LmWin& w) {
  Roll& r = g_roll[g_roll_at];
  uint32_t ui, midi, oth;
  shares(w, &r.idle, &ui, &midi, &oth);
  r.render = pm(w.r_sum, w.win_t);
  r.r_max_us = us_of(w.r_max, w.win_t, w.win_blk), r.gap_us = us_of(w.ui_gap, w.win_t, w.win_blk);
  r.ui_n = w.ui_n, r.win_blk = w.win_blk, r.tr = seq::transport_now();
  g_roll_at = (g_roll_at + 1) % kRoll;
  if (g_roll_n < kRoll) ++g_roll_n;
}
// the last 10 s in one line: "10s stop: idle min/avg/max ... render ... | ui N/s gap max Mms (n windows)"
CORE_COLD int roll_line(char* b, int cap) {
  if (!g_roll_n) return sniprintf(b, cap, "10s: no windows yet");
  uint32_t imin = ~0u, imax = 0, isum = 0, rmin = ~0u, rmax = 0, rsum = 0, rmus = 0, gap = 0, uin = 0, blk = 0;
  int tr = g_roll[0].tr;
  bool mixed = false;
  for (int i = 0; i < g_roll_n; ++i) {
    const Roll& r = g_roll[i];
    imin = r.idle < imin ? r.idle : imin, imax = r.idle > imax ? r.idle : imax, isum += r.idle;
    rmin = r.render < rmin ? r.render : rmin, rmax = r.render > rmax ? r.render : rmax, rsum += r.render;
    rmus = r.r_max_us > rmus ? r.r_max_us : rmus, gap = r.gap_us > gap ? r.gap_us : gap;
    uin += r.ui_n, blk += r.win_blk;
    mixed |= r.tr != tr;
  }
  uint32_t n = (uint32_t)g_roll_n, iavg = (isum + n / 2) / n, ravg = (rsum + n / 2) / n;
  uint32_t ups = blk ? uin * 15000u / blk : 0;   // UI ticks a second, in tenths (1500 blocks a second)
  return sniprintf(b, cap,
                   "10s %s: idle %u.%u/%u.%u/%u.%u%% render %u.%u/%u.%u/%u.%u%% (max %uus) | ui %u.%u/s gap max %ums"
                   " (min/avg/max of %u windows)",
                   mixed ? "mixed" : tr_name(tr), imin / 10, imin % 10, iavg / 10, iavg % 10, imax / 10, imax % 10,
                   rmin / 10, rmin % 10, ravg / 10, ravg % 10, rmax / 10, rmax % 10, rmus, ups / 10, ups % 10, gap / 1000u,
                   (unsigned)n);
}
CORE_COLD void roll_reset() { g_roll_n = 0, g_roll_at = 0; }
CORE_COLD void send_on(int on) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpMeter, (uint8_t)on, 0xF7};
  to_rytm(m, (int)sizeof m);
}
CORE_COLD bool want() { return g_on || g_step >= 0; }
// 5A 60 0, only when the meter was asked for (a lease went out) and the param link is up
CORE_COLD void lease_off() {
  if (g_lease_sent && rp_on()) send_on(0);
  g_lease_sent = false;
}
// a malformed report of kind k (0: 60, 1: 61): the first is logged, then one a second with the count held back
CORE_COLD void log_bad(int k, int n) {
  uint32_t ms = now_ms();
  if (g_bad_any[k] && ms - g_bad_ms[k] < kBadMs) {
    ++g_bad_held[k];
    return;
  }
  if (g_bad_held[k])
    log(CORE_STR("lm: a malformed 2D 01 %02X (%d bytes) (+%u more since)"), 0x60 + k, n, (unsigned)g_bad_held[k]);
  else
    log(CORE_STR("lm: a malformed 2D 01 %02X (%d bytes)"), 0x60 + k, n);
  g_bad_any[k] = true, g_bad_ms[k] = ms, g_bad_held[k] = 0;
}

CORE_COLD void targets() {
  g_ntid = 0;
  for (int i = 0; i < kNTargets && i < g_max_targets; ++i) {
    char nm[16];
    sniprintf(nm, sizeof nm, "RT%d:%s", i % 12 + 1, kParams[i / 12 % 6]);
    Tid t;
    int tr, w;
    if (!parse(nm, &t) || !rytm_word(t, &tr, &w)) continue;
    g_tid[g_ntid] = t, g_tt[g_ntid] = (uint8_t)tr, g_tw[g_ntid] = (uint8_t)w;
    ++g_ntid;
  }
}
CORE_COLD void release_all() {
  for (int i = 0; i < g_ntid; ++i) rp_release(g_tid[i]);
}
// a triangle -1..1 of period per_ms at t_ms
CORE_COLD float tri(uint32_t t_ms, uint32_t per_ms) {
  float ph = (float)(t_ms % per_ms) / (float)per_ms;
  return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
}
CORE_COLD void load_tick(const Step& s, uint32_t ms) {
  uint32_t t = ms - g_step_ms;
  if (s.load == kSlow || s.load == kLfo || s.load == kPageLfo) {
    uint32_t per = s.load == kSlow ? 2000 : 500;
    float depth = s.load == kSlow ? 16.0f : 32.0f;
    for (int i = 0; i < s.n && i < g_ntid; ++i) rp_offset(g_tid[i], depth * tri(t + (uint32_t)i * 37u, per));
  } else if (s.load == kFlood) {
    int kit = rp_kit_now();
    if (kit < 0 || ms - g_flood_ms < kFloodMs) return;
    g_flood_ms = ms;
    uint8_t m[8 + 4 + 28 * 4] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpOffset, (uint8_t)kit, 3, 28};
    int k = 10;
    for (int r = 0; r < 28; ++r) {
      int i = (int)((g_flood_n * 28u + (uint32_t)r) % (uint32_t)(g_ntid ? g_ntid : 1));
      int v = (int)(tri(t + (uint32_t)r * 11u, 500) * 2048.0f) & 0x3FFF;   // +-32 steps in 1/64
      m[k++] = g_tt[i], m[k++] = g_tw[i], m[k++] = (uint8_t)(v >> 7), m[k++] = (uint8_t)(v & 0x7F);
    }
    m[k++] = 0xF7;
    to_rytm(m, k);
    ++g_flood_n;
  }
}
// the flood's raw entries on the Rytm: a zero offset for each (track, word) the sender's books do not hold; the Rytm
// lets an entry that is not renewed go on its own. No CLEAR: the user's own entries (the books') stay, and the sender's
// refresh puts back one the flood overwrote
CORE_COLD void flood_end() {
  int kit = rp_kit_now();
  if (!rp_on() || kit < 0) return;
  int idx[kNTargets], n = 0;
  for (int i = 0; i < g_ntid; ++i)
    if (!rp_view(g_tt[i], g_tw[i], nullptr)) idx[n++] = i;
  for (int a = 0; a < n; a += 28) {
    int c = n - a < 28 ? n - a : 28;
    uint8_t m[8 + 4 + 28 * 4] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpOffset, (uint8_t)kit, 3, (uint8_t)c};
    int k = 10;
    for (int r = 0; r < c; ++r) m[k++] = g_tt[idx[a + r]], m[k++] = g_tw[idx[a + r]], m[k++] = 0, m[k++] = 0;
    m[k++] = 0xF7;
    to_rytm(m, k);
  }
}
CORE_COLD void step_end(const Step& s) {
  Sum& u = g_sum[g_step];
  u.link_bytes = to_rytm_bytes() - g_link0;
  u.rp_msgs = rp_stats().msgs - g_msgs0;
  u.link_ms = g_now_ms - g_link_t0;   // (from the first booked window: the Rytm's sums' time base)
  if (s.load == kFlood) flood_end();
  else release_all();
  if ((s.load == kPage || s.load == kPageLfo) && g_page_ours && !g_page_was) ui::remote_request(false), g_page_ours = false;
}
CORE_COLD void step_begin(int k, uint32_t ms) {
  g_step = k, g_step_ms = ms, g_skip = 1;
  g_sum[k] = Sum();
  g_link0 = to_rytm_bytes(), g_msgs0 = rp_stats().msgs, g_link_t0 = ms;
  g_flood_n = 0, g_flood_ms = ms;
  const Step& s = kSteps[k];
  if ((s.load == kPage || s.load == kPageLfo) && !ui::remote_open()) ui::remote_request(true), g_page_ours = true;
  log(CORE_STR("lm test: step %d/%d %s (%u s)"), k + 1, kNSteps, s.name, (unsigned)(g_step_len / 1000));
}
CORE_COLD void book(const LmWin& w) {
  Sum& u = g_sum[g_step];
  ++u.wins;
  u.win_t += w.win_t, u.win_blk += w.win_blk, u.r_sum += w.r_sum, u.s_sum += w.s_sum, u.x_sum += w.x_sum;
  u.x_calls += w.x_calls, u.x_bytes += w.x_bytes, u.ui_n += w.ui_n, u.u_bytes += w.u_bytes, u.sw_n += w.sw_n;
  if (w.r_max > u.r_max) u.r_max = w.r_max;
  if (w.s_max > u.s_max) u.s_max = w.s_max;
  if (w.x_max > u.x_max) u.x_max = w.x_max;
  if (w.ui_gap > u.ui_gap) u.ui_gap = w.ui_gap;
  for (uint32_t i = 0; i < w.nt; ++i) {
    const LmWin::Task& t = w.task[i];
    uint32_t net = t.acc > t.isr ? t.acc - t.isr : 0;
    (t.role == 1 ? u.idle : t.role == 2 ? u.ui : t.role == 3 ? u.midi : u.other) += net;
  }
  u.other += w.sw_other;
}
CORE_COLD int row(const char* name, const Sum& u, char* b, int cap) {
  if (!u.wins) return sniprintf(b, cap, "%-8s no windows", name);
  uint32_t idle = pm(u.idle, u.win_t), rs = pm(u.r_sum, u.win_t), ss = pm(u.s_sum, u.win_t);
  uint32_t mid = pm(u.midi, u.win_t), ui = pm(u.ui, u.win_t), oth = pm(u.other, u.win_t);
  uint32_t secs10 = u.win_blk ? u.win_blk / 150u : 1;   // the windows' length in tenths of a second
  if (!secs10) secs10 = 1;
  uint32_t lms = u.link_ms ? u.link_ms : 1;
  return sniprintf(b, cap,
                   "%-8s idle %u.%u%% render %u.%u%% (max %uus) S %u.%u%% (max %uus) midi %u.%u%% ui %u.%u%% other %u.%u%%"
                   " | ui %u.%u/s gap %ums | sysex %u/s %uB/s uart %uB/s sw %u/s | link %uB/s rp %u/s",
                   name, idle / 10, idle % 10, rs / 10, rs % 10, us_of(u.r_max, u.win_t, u.win_blk), ss / 10, ss % 10,
                   us_of(u.s_max, u.win_t, u.win_blk), mid / 10, mid % 10, ui / 10, ui % 10, oth / 10, oth % 10,
                   u.ui_n * 100u / secs10 / 10u, u.ui_n * 100u / secs10 % 10u, us_of(u.ui_gap, u.win_t, u.win_blk) / 1000u,
                   u.x_calls * 10u / secs10, u.x_bytes * 10u / secs10, u.u_bytes * 10u / secs10, u.sw_n * 10u / secs10,
                   (unsigned)((uint64_t)u.link_bytes * 1000u / lms), (unsigned)((uint64_t)u.rp_msgs * 1000u / lms));
}
// a line in two (the Pi's log lines end at 200 bytes): its CPU part, then the rest after the first " | "
CORE_COLD void log_split(const char* b) {
  const char* bar = strstr(b, " | ");
  if (!bar) {
    log(CORE_STR("lm %s"), b);
    return;
  }
  log(CORE_STR("lm %.*s"), (int)(bar - b), b);
  log(CORE_STR("lm   %s"), bar + 3);
}
CORE_COLD void table() {
  char b[400];
  log(CORE_STR("lm table (Rytm CPU per step; idle = headroom, net of the render; render = the audio interrupt's digital path)"));
  for (int k = 0; k < kNSteps; ++k) {
    row(kSteps[k].name, g_sum[k], b, sizeof b);
    log_split(b);
  }
}

}  // namespace

CORE_COLD bool lm_decode(const uint8_t* b, int n, LmWin* out) {
  if (n < 2 || b[0] != 1 || n != 2 + 5 * b[1] || b[1] < 24) return false;
  uint32_t w[24];
  for (int i = 0; i < 24; ++i) w[i] = word(b + 2 + 5 * i);
  uint32_t nt = w[23];
  if (nt > (uint32_t)kLmMaxTasks || b[1] != 24 + 3 * nt) return false;
  LmWin& o = *out;
  uint32_t* f[24] = {&o.seq, &o.win_t, &o.win_blk, &o.r_sum, &o.r_max, &o.r_n, &o.r_other, &o.s_sum, &o.s_max, &o.x_sum,
                     &o.x_max, &o.x_calls, &o.x_bytes, &o.ui_n, &o.ui_gap, &o.ui_rui, &o.u_bytes, &o.sw_n, &o.sw_other,
                     &o.pm_used, &o.pm_recs, &o.tx_ok, &o.tx_busy, &o.nt};
  for (int i = 0; i < 24; ++i) *f[i] = w[i];
  for (uint32_t i = 0; i < nt; ++i) {
    const uint8_t* p = b + 2 + 5 * (24 + 3 * (int)i);
    uint32_t id = word(p);
    o.task[i] = {(uint8_t)(id >> 24), id & 0xFFFFFFu, word(p + 5), word(p + 10)};
  }
  return true;
}

CORE_COLD int lm_line(const LmWin& w, char* b, int cap) {
  uint32_t a, u, m, o;
  shares(w, &a, &u, &m, &o);
  uint32_t r = pm(w.r_sum, w.win_t), s = pm(w.s_sum, w.win_t);
  return sniprintf(b, cap,
                   "#%u idle %u.%u%% render %u.%u%% (max %uus) S %u.%u%% midi %u.%u%% ui %u.%u%% other %u.%u%% | ui %u ticks"
                   " gap %ums | sysex %u %uB uart %uB sw %u | pm %u live %u recs | tx %u/%u",
                   (unsigned)w.seq, a / 10, a % 10, r / 10, r % 10, us_of(w.r_max, w.win_t, w.win_blk), s / 10, s % 10,
                   m / 10, m % 10, u / 10, u % 10, o / 10, o % 10, (unsigned)w.ui_n,
                   us_of(w.ui_gap, w.win_t, w.win_blk) / 1000u, (unsigned)w.x_calls, (unsigned)w.x_bytes,
                   (unsigned)w.u_bytes, (unsigned)w.sw_n, (unsigned)w.pm_used, (unsigned)w.pm_recs, (unsigned)w.tx_ok,
                   (unsigned)w.tx_busy);
}

CORE_COLD void lm_report(const uint8_t* b, int n) {
  LmWin w;
  if (!lm_decode(b, n, &w)) {
    log_bad(0, n);
    return;
  }
  g_last = w;
  ++g_wins;
  roll_add(w);
  if (g_on) {
    char l[300];
    int k = sniprintf(l, sizeof l, "%s ", tr_name(seq::transport_now()));   // the transport as the window came
    lm_line(w, l + k, (int)sizeof l - k);
    log_split(l);
    if (g_roll_n == kRoll && !g_roll_at) {   // every 10 s: the rolling line
      roll_line(l, sizeof l);
      log_split(l);
    }
  }
  if (g_step >= 0) {
    if (g_skip > 0) {
      if (!--g_skip) g_link0 = to_rytm_bytes(), g_msgs0 = rp_stats().msgs, g_link_t0 = now_ms();
    } else {
      book(w);
    }
  }
}

CORE_COLD bool lm_gates_decode(const uint8_t* b, int n, LmGates* out) {
  if (n != 2 + 5 * 5 || b[0] != 1 || b[1] != 5) return false;
  *out = {word(b + 2), word(b + 7), word(b + 12), word(b + 17), word(b + 22)};
  return true;
}

CORE_COLD void lm_gates(const uint8_t* b, int n) {
  LmGates g;
  if (!lm_gates_decode(b, n, &g)) {
    log_bad(1, n);
    return;
  }
  g_gates = g;
  if (g_on)
    log(CORE_STR("lm   gates #%u entry %u pm %u pin %u idle-skip %u"), (unsigned)g.seq, (unsigned)g.rin, (unsigned)g.pmo,
        (unsigned)g.pin, (unsigned)g.idle);
}

CORE_COLD const LmGates& lm_gates_last() { return g_gates; }

// a test that ends without a table (the Rytm refuses the meter, or the link dropped): as lm=stop, the loads released
CORE_COLD void test_abort(const char* why) {
  step_end(kSteps[g_step]);
  g_step = -1;
  log(CORE_STR("lm test: ended (%s)"), why);
  if (!g_on && !g_refused) lease_off();
  g_lease_sent = g_lease_sent && g_on;
}
CORE_COLD void lm_ack(int status) {
  if (!status || !want()) return;   // (not asking: the refusal is the built-in load meter's, rytm_load.h)
  if (!g_refused) log(CORE_STR("lm: the Rytm refused 5A 60 (%d): the Rytm firmware does not report the meter"), status);
  g_refused = true;
  g_on = false;                  // as lm=stop does: nothing more is asked for (lm=on tries again)
  if (g_step >= 0) test_abort("the Rytm firmware does not report the meter");
}

CORE_COLD void lm_tick(uint32_t us) {
  (void)us;
  uint32_t ms = now_ms();
  g_now_ms = ms;
  if (g_step >= 0 && (g_refused || !rp_on())) {   // a test does not outlive the meter or the link, nor resume on a reconnect
    test_abort(g_refused ? "the Rytm firmware does not report the meter" : "the link dropped");
  }
  if (g_on && ms - g_on_ms >= kOnMaxMs) {
    g_on = false;
    log(CORE_STR("lm: off (lm=on lasts 10 minutes)"));
    if (g_step < 0) lease_off();
  }
  if (!want()) return;
  if (!rp_on()) { g_lease_sent = false; return; }   // no Rytm (or no 0.5.0 mod) yet
  if (!g_lease_sent || ms - g_lease_ms >= kLeaseMs) send_on(1), g_lease_ms = ms, g_lease_sent = true;
  if (g_step < 0) return;
  const Step& s = kSteps[g_step];
  if (ms - g_step_ms >= g_step_len) {
    step_end(s);
    if (g_step + 1 < kNSteps) {
      step_begin(g_step + 1, ms);
    } else {
      g_step = -1, g_have_table = true;
      log(CORE_STR("lm test: done"));
      table();
      if (!g_on) lease_off();
      return;
    }
  }
  load_tick(kSteps[g_step], ms);
}

CORE_COLD bool lm_command(const char* p, char* out, int cap) {
  if (strncmp(p, "lm", 2) != 0 || (p[2] && p[2] != '=')) return false;
  if (cap <= 0) return true;
  out[0] = 0;
  const char* a = p[2] ? p + 3 : "";
  if (!*a) {
    int n = sniprintf(out, cap, "lm: %s%s, %d windows%s", g_on ? "on" : "off",
                      g_step >= 0 ? ", testing" : "", g_wins, g_refused ? ", REFUSED (the Rytm firmware does not report the meter)" : "");
    if (g_step >= 0 && n < cap) n += sniprintf(out + n, cap - n, ", step %d/%d %s", g_step + 1, kNSteps, kSteps[g_step].name);
    if (g_roll_n && n < cap) {   // the last 10 s first: "headroom now"
      n += sniprintf(out + n, cap - n, " | ");
      if (n < cap) n += roll_line(out + n, cap - n);
    }
    if (g_wins && n < cap) {
      n += sniprintf(out + n, cap - n, " | last ");
      if (n < cap) lm_line(g_last, out + n, cap - n);
    }
    return true;
  }
  if (!strcmp(a, "on")) {
    g_on = true, g_lease_sent = false, g_refused = false, g_on_ms = now_ms();
    roll_reset();
    sniprintf(out, cap, "lm: on for 10 minutes (a line a window in the log, a 10 s min/avg/max line every 10 s; lm=off stops)");
  } else if (!strcmp(a, "off")) {
    g_on = false;
    if (g_step < 0) lease_off();
    sniprintf(out, cap, "lm: off");
  } else if (!strncmp(a, "test", 4) && (!a[4] || a[4] == ':')) {
    if (g_step >= 0) { sniprintf(out, cap, "lm: a test runs (lm=stop)"); return true; }
    if (!rp_on() || rp_kit_now() < 0) { sniprintf(out, cap, "lm: no param link (the Rytm's 0.5.0 mod, its hello and kit)"); return true; }
    int secs = a[4] == ':' ? atoi(a + 5) : 8;
    g_step_len = (uint32_t)(secs < 3 ? 3 : secs > 60 ? 60 : secs) * 1000u;
    targets();
    if (!g_ntid) { sniprintf(out, cap, "lm: no targets (the Rytm's words are not known here)"); return true; }
    g_page_was = ui::remote_open(), g_page_ours = false, g_refused = false, g_lease_sent = false;
    for (Sum& u : g_sum) u = Sum();
    g_have_table = false;
    step_begin(0, now_ms());
    sniprintf(out, cap, "lm: test started: %d steps of %u s, %d targets (it moves RT1..12 PAN FRQ RES VOL DEC ATK and"
              " the flood's entries are released after it (yours stay); do not change the kit meanwhile; the table comes in the log; lm=stop ends it)",
              kNSteps, (unsigned)(g_step_len / 1000), g_ntid);
  } else if (!strcmp(a, "stop")) {
    if (g_step >= 0) {
      step_end(kSteps[g_step]);
      g_step = -1, g_have_table = true;
      if (!g_on) lease_off();
      table();
    }
    sniprintf(out, cap, "lm: stopped");
  } else if (!strcmp(a, "table")) {
    if (g_have_table) table();
    sniprintf(out, cap, g_have_table ? "lm: the table is in the log" : "lm: no test yet (lm=test)");
  } else {
    sniprintf(out, cap, "lm | lm=on | lm=off | lm=test[:SECS] | lm=stop | lm=table");
  }
  return true;
}

CORE_COLD bool lm_on() { return want(); }
CORE_COLD int lm_windows() { return g_wins; }
CORE_COLD const LmWin& lm_last() { return g_last; }
CORE_COLD bool lm_testing() { return g_step >= 0; }
CORE_COLD int lm_step() { return g_step; }
CORE_COLD void lm_test_max_targets(int n) { g_max_targets = n; }
CORE_COLD void lm_reset() {
  g_last = LmWin();
  g_gates = LmGates();
  g_max_targets = kNTargetsAll, g_on_ms = 0;
  for (int k = 0; k < 2; ++k) g_bad_ms[k] = g_bad_held[k] = 0, g_bad_any[k] = false;
  g_wins = 0, g_on = false, g_lease_ms = 0, g_lease_sent = false, g_refused = false;
  g_step = -1, g_skip = 0, g_page_was = g_page_ours = false, g_ntid = 0, g_have_table = false;
  for (Sum& u : g_sum) u = Sum();
  roll_reset();
}

}  // namespace mod
}  // namespace core
#endif
