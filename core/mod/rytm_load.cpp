// core/mod/rytm_load.cpp - see rytm_load.h. Control side only, cold. Integer printf only (sniprintf, tenths).
#include "mod/rytm_load.h"

#if CORE_POLY
#include <string.h>

#include "hooks.h"
#include "mod/rytm_meter.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

constexpr uint32_t kLeaseMs = 1000;     // a 5A 01 60 2 this often while on (the Rytm's lease: 3 s)
constexpr uint32_t kOnMaxMs = 600000;   // load=on lets itself go after 10 minutes
constexpr uint32_t kBadMs = 1000;       // a malformed report is logged this often at most
const char* const kNames[kLoadStates] = {"stopped", "playing", "editing"};

struct Acc {
  uint32_t wins, worst, gap, busy_peak, ui_n, ui_gap;
  uint64_t win_t, win_blk, r_sum, r_n, idle;   // counts: 64 bits (66 M a window)
};

LoadWin g_last;
Acc g_acc[2][kLoadStates];   // [the I-cache lock on][state]
int g_wins = 0;
bool g_on = false, g_lease_sent = false, g_refused = false, g_warned = false;
uint32_t g_lease_ms = 0, g_on_ms = 0, g_bad_ms = 0, g_bad_held = 0;
bool g_bad_any = false;

CORE_COLD uint32_t word(const uint8_t* p) {
  return (uint32_t)(p[0] & 0x0F) << 28 | (uint32_t)p[1] << 21 | (uint32_t)p[2] << 14 | (uint32_t)p[3] << 7 | p[4];
}
// x of t in tenths of a percent
CORE_COLD uint32_t pm(uint64_t x, uint64_t t) { return t ? (uint32_t)((x * 1000u + t / 2) / t) : 0; }
// (a * b + d / 2) / d without overflow: the per-state sums are 64-bit and their products are not (review HIGH-1: the
// mean block of 46 windows wrapped). 128-bit where the compiler has it (the Pi 4 / 5's and the host's), else long double
CORE_COLD uint64_t muldiv(uint64_t a, uint64_t b, uint64_t d) {
  if (!d) return 0;
#if defined(__SIZEOF_INT128__)
  unsigned __int128 r = ((unsigned __int128)a * b + d / 2) / d;
  return r > UINT32_MAX ? UINT32_MAX : (uint64_t)r;
#else
  long double r = ((long double)a * (long double)b + (long double)(d / 2)) / (long double)d;
  return r > (long double)UINT32_MAX ? UINT32_MAX : (uint64_t)r;
#endif
}
// the Rytm's clock counts as us x mul: the window's counts over its blocks give the clock (1500 blocks a second).
// Saturates at 2^32 - 1
CORE_COLD uint32_t us_of(uint64_t c, uint64_t win_t, uint64_t win_blk, uint32_t mul = 1) {
  return win_t ? (uint32_t)muldiv(c, win_blk * 2000u * mul, win_t * 3u) : 0;
}
// the mean block in tenths of a us: the sum over the blocks, averaged in the same product (never a sum's us first)
CORE_COLD uint32_t blk10_of(uint64_t r_sum, uint64_t r_n, uint64_t win_t, uint64_t win_blk) {
  return r_n && win_t ? (uint32_t)muldiv(r_sum, win_blk * 20000u, win_t * 3u * r_n) : 0;
}
CORE_COLD void send_mode(int mode) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpMeter, (uint8_t)mode, 0xF7};
  to_rytm(m, (int)sizeof m);
}
CORE_COLD void lease_off() {
  if (g_lease_sent && rp_on()) send_mode(0);
  g_lease_sent = false;
}
CORE_COLD void sums_reset() {
  for (auto& l : g_acc)
    for (Acc& a : l) a = Acc();
}
CORE_COLD bool any_lock() {
  for (const Acc& a : g_acc[1])
    if (a.wins) return true;
  return false;
}
CORE_COLD void book(const LoadWin& w) {
  LoadState s = load_state(w);
  if (s == kLoadNone) return;
  Acc& a = g_acc[w.flags & kLoadLock ? 1 : 0][s];
  ++a.wins;
  a.win_t += w.win_t, a.win_blk += w.win_blk, a.r_sum += w.r_sum, a.r_n += w.r_n, a.idle += w.idle, a.ui_n += w.ui_n;
  uint32_t worst = us_of(w.r_max, w.win_t, w.win_blk), gap = us_of(w.g_max, w.win_t, w.win_blk);
  uint32_t uig = us_of(w.ui_gap, w.win_t, w.win_blk), idle = pm(w.idle, w.win_t), busy = idle > 1000 ? 0 : 1000 - idle;
  if (worst > a.worst) a.worst = worst;
  if (gap > a.gap) a.gap = gap;
  if (uig > a.ui_gap) a.ui_gap = uig;
  if (busy > a.busy_peak) a.busy_peak = busy;
}

}  // namespace

CORE_COLD bool load_decode(const uint8_t* b, int n, LoadWin* out) {
  if (n != 2 + 5 * kLoadWords || b[0] != kLoadVer || b[1] != kLoadWords) return false;
  uint32_t w[kLoadWords];
  for (int i = 0; i < kLoadWords; ++i) w[i] = word(b + 2 + 5 * i);
  LoadWin& o = *out;
  o.seq = w[0], o.flags = w[1], o.win_t = w[2], o.win_blk = w[3], o.r_n = w[4], o.r_sum = w[5], o.r_max = w[6];
  o.g_max = w[7], o.idle = w[8], o.sw_n = w[9], o.ui_n = w[10], o.ui_gap = w[11], o.ui_own = w[12];
  return true;
}

CORE_COLD LoadState load_state(const LoadWin& w) {
  if (w.flags & (kLoadFirst | kLoadChanged | kLoadNoVectors | kLoadNoBlocks | kLoadLong | kLoadLockSwitch)) return kLoadNone;
  if (!w.win_t || !w.win_blk || !w.r_n) return kLoadNone;
  if (w.flags & kLoadPanel) return kLoadEdit;
  return w.flags & kLoadPlaying ? kLoadPlay : kLoadStopped;
}

CORE_COLD LoadSum load_sum(LoadState s, bool lock) {
  LoadSum o = LoadSum();
  if (s < 0 || s >= kLoadStates) return o;
  const Acc& a = g_acc[lock ? 1 : 0][s];
  o.wins = a.wins;
  if (!a.wins) return o;
  o.blk10 = blk10_of(a.r_sum, a.r_n, a.win_t, a.win_blk);
  o.render = pm(a.r_sum, a.win_t);
  uint32_t idle = pm(a.idle, a.win_t);
  o.busy = idle > 1000 ? 0 : 1000 - idle;
  o.worst = a.worst, o.gap = a.gap, o.busy_peak = a.busy_peak;
  o.ui10 = a.win_blk ? (uint32_t)((uint64_t)a.ui_n * 15000u / a.win_blk) : 0;
  o.ui_gap_ms = (a.ui_gap + 500u) / 1000u;
  return o;
}

CORE_COLD int load_line(const LoadWin& w, char* b, int cap) {
  LoadState s = load_state(w);
  uint32_t blk10 = blk10_of(w.r_sum, w.r_n, w.win_t, w.win_blk);
  uint32_t idle = pm(w.idle, w.win_t), busy = idle > 1000 ? 0 : 1000 - idle, ui10 = w.win_blk ? w.ui_n * 15000u / w.win_blk : 0;
  return sniprintf(b, cap, "#%u %s%s blk %u.%uus max %uus gap %uus busy %u.%u%% ui %u.%u/s gap %ums",
                   (unsigned)w.seq,
                   w.flags & kLoadNoVectors ? "no-vectors" : w.flags & kLoadNoBlocks ? "no-blocks"
                   : w.flags & kLoadLong ? "long" : w.flags & kLoadLockSwitch ? "lock-switch"
                   : s == kLoadNone ? (w.flags & kLoadFirst ? "first" : "changing") : kNames[s],
                   w.flags & kLoadLock ? "+lock" : "",
                   blk10 / 10, blk10 % 10, us_of(w.r_max, w.win_t, w.win_blk), us_of(w.g_max, w.win_t, w.win_blk),
                   busy / 10, busy % 10, ui10 / 10, ui10 % 10, (us_of(w.ui_gap, w.win_t, w.win_blk) + 500u) / 1000u);
}

CORE_COLD int load_sum_line(LoadState s, char* b, int cap, bool lock) {
  if (s < 0 || s >= kLoadStates) return 0;
  LoadSum u = load_sum(s, lock);
  const char* tag = lock ? "+lock" : "";
  if (!u.wins) return sniprintf(b, cap, "%s%s: n 0", kNames[s], tag);
  return sniprintf(b, cap, "%s%s: n %u blk %u.%uus render %u.%u%% max %uus gap %uus busy %u.%u%% peak %u.%u%% ui %u.%u/s uigap %ums",
                   kNames[s], tag, (unsigned)u.wins, u.blk10 / 10, u.blk10 % 10, u.render / 10, u.render % 10, (unsigned)u.worst,
                   (unsigned)u.gap, u.busy / 10, u.busy % 10, u.busy_peak / 10, u.busy_peak % 10, u.ui10 / 10, u.ui10 % 10,
                   (unsigned)u.ui_gap_ms);
}

CORE_COLD void load_report(const uint8_t* b, int n) {
  LoadWin w;
  if (!load_decode(b, n, &w)) {
    uint32_t ms = now_ms();
    if (g_bad_any && ms - g_bad_ms < kBadMs) {
      ++g_bad_held;
      return;
    }
    log(CORE_STR("load: a malformed 2D 01 60 (%d bytes) (+%u more since)"), n, (unsigned)g_bad_held);
    g_bad_any = true, g_bad_ms = ms, g_bad_held = 0;
    return;
  }
  g_last = w;
  ++g_wins;
  if ((w.flags & (kLoadNoVectors | kLoadNoBlocks)) && !g_warned) {
    g_warned = true;
    log(CORE_STR("load: the Rytm could not measure (%s)"),
        w.flags & kLoadNoVectors ? "its interrupt vectors are not the ones this meter knows" : "no audio block seen");
  }
  if (g_on) book(w);
}

CORE_COLD void load_ack(int status, bool lm_asking) {
  if (!status || !g_on || lm_asking) return;
  if (!g_refused) log(CORE_STR("load: the Rytm refused the meter (%d): its firmware has no load meter"), status);
  g_refused = true;
  g_on = false, g_lease_sent = false;
}

CORE_COLD void load_tick(uint32_t us) {
  (void)us;
  uint32_t ms = now_ms();
  if (g_on && ms - g_on_ms >= kOnMaxMs) {
    g_on = false;
    log(CORE_STR("load: off (load=on lasts 10 minutes)"));
    lease_off();
  }
  if (!g_on) return;
  if (!rp_on()) { g_lease_sent = false; return; }   // no Rytm (or no mod) yet
  if (!g_lease_sent || ms - g_lease_ms >= kLeaseMs) send_mode(kLoadMode), g_lease_ms = ms, g_lease_sent = true;
}

CORE_COLD bool load_command(const char* p, char* out, int cap) {
  if (strncmp(p, "load", 4) != 0 || (p[4] && p[4] != '=')) return false;
  if (cap <= 0) return true;
  out[0] = 0;
  const char* a = p[4] ? p + 5 : "";
  if (!*a) {
    int n = sniprintf(out, cap, "load: %s%s w %d", g_on ? "on" : "off", g_refused ? " refused" : !rp_on() ? " nolink" : "", g_wins);
    if (g_wins && n < cap) {
      n += sniprintf(out + n, cap - n, " | ");
      if (n < cap) load_line(g_last, out + n, cap - n);
    }
  } else if (!strcmp(a, "on")) {
    if (!g_on) g_lease_sent = false;
    g_on = true, g_refused = false, g_warned = false, g_on_ms = now_ms();
    sniprintf(out, cap, "load: on for 10 minutes");
  } else if (!strcmp(a, "off")) {
    g_on = false;
    lease_off();
    sniprintf(out, cap, "load: off");
  } else if (!strcmp(a, "reset")) {
    sums_reset();
    sniprintf(out, cap, "load: summary cleared");
  } else if (!strcmp(a, "sum")) {
    char l[200];
    for (int s = 0; s < kLoadStates; ++s) {
      load_sum_line((LoadState)s, l, sizeof l);
      log(CORE_STR("load sum %s"), l);
    }
    for (int s = 0; any_lock() && s < kLoadStates; ++s) {   // (the I-cache lock's windows, rytm_icl.h)
      load_sum_line((LoadState)s, l, sizeof l, true);
      log(CORE_STR("load sum %s"), l);
    }
    sniprintf(out, cap, "load sum end");
  } else {
    sniprintf(out, cap, "load | load=on | load=off | load=sum | load=reset");
  }
  return true;
}

CORE_COLD bool load_on() { return g_on; }
CORE_COLD bool load_refused() { return g_refused; }
CORE_COLD int load_windows() { return g_wins; }
CORE_COLD const LoadWin& load_last() { return g_last; }
CORE_COLD void load_reset() {
  g_last = LoadWin();
  sums_reset();
  g_wins = 0, g_on = g_lease_sent = g_refused = g_warned = false;
  g_lease_ms = g_on_ms = g_bad_ms = g_bad_held = 0, g_bad_any = false;
}

}  // namespace mod
}  // namespace core
#endif
