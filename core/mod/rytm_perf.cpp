// core/mod/rytm_perf.cpp - see rytm_perf.h. Integer printf only (sniprintf), no libc but memcpy / strcmp.
#include "mod/rytm_perf.h"

#include <math.h>
#include <string.h>

#include "hooks.h"
#include "mod/mod.h"
#include "mod/rytm_out.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

constexpr float kTop = 127.99609375f;    // stock's 0x7fff
constexpr float kPole = 4.5689e-5f;      // -ln(1 - 0.03) x 1500 / 1e6: stock's 3 % a block, for a microsecond
constexpr int kKits = 128, kStage = 14;

struct Ent { uint8_t track, field, macro; int8_t depth; };
struct Table { uint8_t num, known, n; Ent e[kPfEntries]; };
Table g_tab[kKits];                      // 25 KB: every kit's depths, ahead of its change
Table g_rx;                              // the one that comes in
int g_rx_kit = -1;

struct Play {                            // the kit that plays
  int kit = -1;
  uint8_t num = 0, n = 0;
  bool lack = false;                     // its table is not here yet (asked for)
  Ent e[kPfEntries];
  Tid t[kPfEntries];
  uint8_t next[kPfEntries], first[kPfEntries];   // the same target's next entry + 1; the first entry of each target
} g_play;
uint32_t g_lack_ms = 0;

int16_t g_to[12];                        // the amounts told, 14 bits
float g_at[12];                          // and as they play (the pole)
bool g_any = false, g_mute = false;      // a first message came
bool g_want = true, g_up = false, g_refused = false, g_told = false;
bool g_answered = false; // the ask of this hello was answered. Messages alone do not say so: a Rytm whose switch is still on sends them unasked, and goes off 4 s
                         // after a hello whose ask it did not get
int g_asks = 0, g_lacks = 0;
uint32_t g_ask_ms = 0;
PfStats g_st;

bool g_hold = false;
int g_hold_kit = 0;
uint8_t g_hold_num = 0;
uint32_t g_hold_ms = 0;
struct Kept { uint8_t len, d[20]; } g_kept[kStage];   // the 0x20s of a kit change, one a track, in the order they came
int g_nkept = 0;

CORE_COLD void send(uint8_t mode) {
  const uint8_t m[9] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpPerfTell, mode, 0xF7};
  to_rytm(m, 9);
}
CORE_COLD void ask() { send(1), ++g_asks, g_ask_ms = now_ms(); }

CORE_COLD Tid target(const Ent& e) {
  if (e.track == 12) return e.field < 8 ? tid(kFx, (e.field & 3) >> 1, (e.field & 1) * 2 + (e.field >> 2)) : 0;
  return e.track < 12 && e.field < 2 ? tid(kSnd, e.track, e.field) : 0;
}

// the depths of `t` (null: none known) are the ones that play from now on
CORE_COLD void play(int kit, uint8_t num, const Table* t) {
  Play& p = g_play;
  const bool same = kit == p.kit;
  p.kit = kit, p.num = num, p.lack = !t && num != 0;
  if (p.lack && same) {   // new depths of the kit that plays, named before they are here (or lost on the way): the old ones until they come
    g_lack_ms = now_ms(), g_lacks = 0;
    return;
  }
  p.n = t ? t->n : 0;
  if (p.lack) g_lack_ms = now_ms(), g_lacks = 0;
  for (int i = 0; i < p.n; ++i) {
    p.e[i] = t->e[i], p.t[i] = target(p.e[i]), p.next[i] = 0, p.first[i] = 1;
    for (int j = i - 1; j >= 0; --j)
      if (p.t[j] == p.t[i]) {
        p.next[j] = (uint8_t)(i + 1), p.first[i] = 0;
        break;
      }
  }
  perf_moved();   // (every live entry of the layer: its chain in the new kit)
  pf_run(0);      // and the targets it has and the old one had not: entries now, so a 0x20 that follows is their base
}

CORE_COLD void take_kit(int kit, uint8_t num) {
  Table& t = g_tab[kit];
  if (num == 0) t.known = 1, t.num = 0, t.n = 0;
  if (kit == g_play.kit && num == g_play.num && !g_play.lack) return;
  play(kit, num, t.known && t.num == num ? &t : nullptr);
}

CORE_COLD void release_hold(int kit, uint8_t num) {
  g_hold = false;
  take_kit(kit, num);
  for (int i = 0; i < g_nkept; ++i)
    if (pf_replay) pf_replay(g_kept[i].d, g_kept[i].len);
  g_nkept = 0;
}

CORE_COLD void forget() {                // nothing of PERF plays: the bases
  g_play = Play();
  for (int m = 0; m < 12; ++m) g_to[m] = 0, g_at[m] = 0.0f;
  g_any = g_mute = false, g_rx_kit = -1;
  perf_moved();
}

}  // namespace

CORE_COLD PfState pf_state() {
  return !g_want ? kPfOff : !g_up ? kPfNoLink : g_refused ? kPfRefused : g_told ? kPfOn : g_asks >= kPfAsks ? kPfSilent : kPfAsking;
}
CORE_COLD void pf_want(bool on) {
  if (on == g_want) return;
  g_want = on, g_told = g_answered = false, g_asks = 0;
  if (g_hold) release_hold(g_hold_kit, g_hold_num);
  if (!on) forget();
  if (!g_up || g_refused) return;
  if (on) ask();
  else send(0);
}
CORE_COLD void pf_hello(bool host_cmd) {
  g_up = host_cmd, g_refused = g_told = g_answered = false, g_asks = 0;
  if (g_hold) release_hold(g_hold_kit, g_hold_num);
  for (Table& t : g_tab) t.known = 0;    // (it may be another Rytm, or one that started again: its numbers too. What plays goes on until it tells)
  if (!host_cmd) forget();
  else if (g_want) ask();
  else send(0);
}
CORE_COLD void pf_link_lost() {
  if (g_hold) release_hold(g_hold_kit, g_hold_num);
  g_up = g_refused = g_told = g_answered = false, g_asks = 0, g_rx_kit = -1;
}
CORE_COLD void pf_ack(int status) {
  if (!g_up) return;
  g_answered = true;
  if (!status) return;
  if (!g_refused) log(CORE_STR("perfin: this Rytm does not tell its PERF macros: they do not move the sends and the send FX"));
  g_refused = true;
  forget();
}

CORE_COLD void pf_amounts(const uint8_t* b, int n) {
  if (!g_want) return;
  const int mask = n >= 4 ? (b[2] & 0x1F) << 7 | b[3] : 0;
  int k = 0;
  for (int m = 0; m < 12; ++m) k += mask >> m & 1;
  if (n < 4 || n < 4 + 2 * k) {
    ++g_st.bad;
    return;
  }
  ++g_st.amounts;
  if (!g_told && g_up) log(CORE_STR("perfin: the Rytm tells its PERF macros"));
  g_told = true, g_refused = false;
  if (!g_hold) g_mute = b[1] & 1;        // (in a kit change its end says)
  for (int m = 0, o = 4; m < 12; ++m)
    if (mask >> m & 1) {
      g_to[m] = (int16_t)((b[o] & 0x7F) << 7 | (b[o + 1] & 0x7F)), o += 2;
      if (!g_any) g_at[m] = g_to[m];     // the first word since boot: an amount that stands plays at once, no sweep
    }
  g_any = true;
}

CORE_COLD void pf_table(const uint8_t* b, int n) {
  if (!g_want) return;
  if (n < 4 || b[0] >= kKits || b[3] > 10 || n < 4 + 4 * b[3]) {
    ++g_st.bad, g_rx_kit = -1;
    return;
  }
  if (b[2] & 1) g_rx.n = 0, g_rx.num = b[1], g_rx_kit = b[0];
  if (g_rx_kit != b[0] || g_rx.num != b[1]) return;   // (a part whose first one was lost)
  for (int i = 0; i < b[3]; ++i) {
    const uint8_t* q = b + 4 + 4 * i;
    Ent e = {q[0], (uint8_t)(q[1] & 0x3F), q[2], (int8_t)(q[1] & 0x40 ? -q[3] : q[3])};
    if (g_rx.n < kPfEntries && target(e) && e.macro < 12) g_rx.e[g_rx.n++] = e;
  }
  if (!(b[2] & 2)) return;
  ++g_st.tables;
  g_rx.known = 1;
  g_tab[g_rx_kit] = g_rx;
  if (!g_hold && g_rx_kit == g_play.kit) play(g_rx_kit, g_rx.num, &g_tab[g_rx_kit]);
  g_rx_kit = -1;
}

CORE_COLD void pf_kit(const uint8_t* b, int n) {
  if (!g_want) return;
  if (n < 3 || b[0] >= kKits) {
    ++g_st.bad;
    return;
  }
  const uint8_t f = b[2];
  if (f & 4) {                           // a state, from another part of the Rytm: a change under way has its own end
    if (!g_hold) g_mute = f >> 1 & 1, take_kit(b[0], b[1]);
    return;
  }
  if (!(f & 1)) {                        // the begin (another one before the end: that kit instead; what is kept stays, the newest a track)
    if (!g_hold) g_hold_ms = now_ms(), ++g_st.holds;
    g_hold = true, g_hold_kit = b[0], g_hold_num = b[1];
    return;
  }
  ++g_st.kits;
  g_mute = f >> 1 & 1;
  release_hold(b[0], b[1]);
}

CORE_COLD bool pf_hold(const uint8_t* d, int len) {
  if (!g_hold || len < 8 || len > (int)sizeof g_kept[0].d || d[6] >= kStage) return false;
  int i = 0;
  while (i < g_nkept && g_kept[i].d[6] != d[6]) ++i;
  if (i < g_nkept) {                     // the newest of a track, at the end
    for (; i + 1 < g_nkept; ++i) g_kept[i] = g_kept[i + 1];
  } else {
    ++g_nkept;                           // (one a track: kStage are enough)
  }
  memcpy(g_kept[i].d, d, (size_t)len);
  g_kept[i].len = (uint8_t)len;
  return true;
}

CORE_COLD void pf_tick(uint32_t ms) {
  if (g_hold && ms - g_hold_ms >= kPfHoldMs) ++g_st.lost_end, release_hold(g_hold_kit, g_hold_num);
  if (!g_want || !g_up || g_refused) return;
  if (!g_answered && ms - g_ask_ms >= (g_asks < kPfAsks ? kPfAskMs : kPfSlowMs)) ask();
  if (g_told && g_play.lack && g_lacks < kPfAsks && ms - g_lack_ms >= (g_lacks ? 4 * kPfLackMs : kPfLackMs)) {
    ++g_lacks, ++g_st.asks, g_lack_ms = ms;
    send(4);
  }
}

void pf_run(uint32_t dus) {
  if (!g_any) return;
  uint32_t on = 0;
  float a = 0.0f;
  for (int m = 0; m < 12; ++m) {
    const float to = g_to[m], d = to - g_at[m];
    if (d != 0.0f) {
      if (a == 0.0f) a = 1.0f - expf(-kPole * (float)dus);
      g_at[m] = d < 1.0f && d > -1.0f ? to : g_at[m] + a * d;   // (a step of the 14 bits: 1/128 of the knob's at a full depth)
    }
    if (g_at[m] != 0.0f) on |= 1u << m;
  }
  if (!on || g_mute) return;
  const Play& p = g_play;
  for (int i = 0; i < p.n; ++i) {
    if (!p.first[i]) continue;
    for (int j = i + 1; j; j = p.next[j - 1])
      if (on >> p.e[j - 1].macro & 1 && p.e[j - 1].depth) {
        perf(p.t[i], i + 1);
        break;
      }
  }
}

float pf_apply(int chain, float v) {
  if (g_mute) return v;
  const Play& p = g_play;
  for (int j = chain; j; j = p.next[j - 1]) {
    v += (float)p.e[j - 1].depth * g_at[p.e[j - 1].macro] * (1.0f / 16384.0f);
    v = v < 0.0f ? 0.0f : v > kTop ? kTop : v;
  }
  return v;
}

int pf_chain(Tid t) {
  for (int i = 0; i < g_play.n; ++i)
    if (g_play.t[i] == t) return i + 1;
  return 0;
}

CORE_COLD const PfStats& pf_stats() { return g_st; }
CORE_COLD void pf_reset() {
  g_want = true, g_up = g_refused = g_told = g_answered = false, g_asks = g_lacks = 0;
  g_hold = false, g_nkept = 0, g_st = PfStats();
  for (Table& t : g_tab) t.known = 0;
  forget();
}

CORE_COLD bool pf_command(const char* p, char* o, int cap) {
  if (strncmp(p, "perfin", 6) != 0 || (p[6] && p[6] != '=')) return false;
  if (cap <= 0) return true;
  if (p[6] == '=') {
    if (!strcmp(p + 7, "on")) pf_want(true);
    else if (!strcmp(p + 7, "off")) pf_want(false);
    else {
      sniprintf(o, cap, CORE_STR("perfin=on|off"));
      return true;
    }
  }
  static const char* const kNames[] = {"off", "no link", "asking", "on", "not told by this Rytm", "asked, nothing came"};
  int n = sniprintf(o, cap, CORE_STR("perfin: %s%s, kit %d: %d depths (table %d%s), amounts"), kNames[pf_state()], g_mute ? ", muted" : "", g_play.kit + 1,
                    g_play.n, g_play.num, g_play.lack ? ", not here" : "");
  for (int m = 0; m < 12 && n > 0 && n < cap; ++m) n += sniprintf(o + n, cap - n, " %d", g_to[m] >> 7);
  if (n > 0 && n < cap)
    sniprintf(o + n, cap - n, CORE_STR(", messages %u tables %u kits %u, ends lost %u, asked again %u, bad %u"), (unsigned)g_st.amounts, (unsigned)g_st.tables,
              (unsigned)g_st.kits, (unsigned)g_st.lost_end, (unsigned)g_st.asks, (unsigned)g_st.bad);
  return true;
}

}  // namespace mod
}  // namespace core
