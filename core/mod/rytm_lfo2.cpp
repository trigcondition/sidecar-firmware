// core/mod/rytm_lfo2.cpp - see rytm_lfo2.h. Control side only, cold. Integer printf only (sniprintf).
#include "mod/rytm_lfo2.h"

#if CORE_POLY
#include "mod/rytm_lfo2_dst.h"   // the DST table (generated from core/mod/lfo2_dst.json)
#include <string.h>

#include "hooks.h"
#include "lfo.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "platform.h"
#include "pool/pool.h"
#include "ui/remote.h"

namespace core {
namespace mod {

namespace {

constexpr int kWalkPerTick = 16;      // kits a tick looks at (from the RAM store: a line scan each)
constexpr uint32_t kRefuseLogMs = 1000;

Lf2Track g_t[kLf2Tracks];             // the active kit's (the kit of core/lfo.h's settings)
int g_kit = -1;                       // that kit, -1 unknown (the project's own file)
char g_proj[24] = "";                 // the project of the last load (a change: 00 and the walk again)
bool g_loaded = false;                // a load has run since the reset
bool g_link = false;                  // a hello since the link came (lf2_link_lost clears it)
int g_caps3 = 0;
// what is owed to the Rytm, sent one message a kLf2GapMs: 00 first, then the active kit (whole, or the edited track),
// then the walk over the project's other kits
bool g_off_due = false, g_full_due = false;
uint32_t g_edit = 0;                  // bit t: track t edited since the last send of the active kit
uint32_t g_rep = 0;                   // bit t: that edit is a report's resend (lf2_report's race), not a host edit
int g_walk = -1;                      // the next kit the walk looks at (-1 none; 128 done)
bool g_walk_sent = false;             // the walk sent a kit since it began (g_t_walk: when)
uint32_t g_t_walk = 0;
uint32_t g_t_walk_wait = 0;           // the walk ready to send and waiting on rp's credit since (kLf2WalkStarveMs)
bool g_walk_waiting = false;          // g_t_walk_wait is set: the walk's last tick found it ready with no credit
bool g_any_sent = false;
uint32_t g_t_sent = 0;
int g_kit_sent = -1;                  // the active kit's last 0D: its kit, its tracks, when (a report crossing it)
uint32_t g_tracks_sent = 0, g_t_active_sent = 0;
bool g_confirm = false;               // a 0D went out since the last 07: one ask to confirm it
uint32_t g_kits_on[4] = {};           // bit k: kit k (not the active one) has a track on, as its load or the walk saw it
bool g_more_said = false;             // this load logged a line's fields after the eight (once a load)
int16_t g_mach[12] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   // the sound tracks' machines at the last tick
bool g_mach_due = false;              // a machine changed under a track with LFO 2 on (at g_t_mach): the kit again
uint32_t g_t_mach = 0, g_t_mach_first = 0;   // the last change, the first since the kit was last sent for one
const Lf2DstTable* g_dst = &lf2dst::kTable;
uint32_t g_t_dst_log = 0;
bool g_dst_logged = false;
// 07: asked every kLf2PollMs; its answer read once per ask (a stop the host did not see: the kit again)
uint32_t g_t_poll = 0, g_t_ask = 0;
bool g_asked = false;
Lf2Status g_st;
bool g_st_known = false;
bool g_gate_was = false;              // the Rytm's FX stopped at the last tick (rytm_fxrep.h): its rise sends the kit
uint32_t g_t_refuse = 0;
bool g_refuse_logged = false;
uint32_t g_t_bad_rep = 0;             // a malformed 2D 01 17 logged at most once a kRefuseLogMs
bool g_bad_rep_logged = false;
uint32_t g_t_drop = 0;                // a host edit dropped for a report logged at most once a kRefuseLogMs
bool g_drop_logged = false;
// the rows listed in the log (rytm_lfo2.h kLf2RowsGapMs): one due at g_t_rows_at, the last one's time and signature
bool g_rows_due = false, g_rows_said = false;
bool g_rows_load = false;             // the listing due is a kit load's (", loaded from its file")
uint32_t g_t_rows_at = 0, g_t_rows = 0, g_rows_sig = 0;
int g_rows_had = -1;                  // the last listing had rows (1), none (0), unknown (-1: none yet since a hello)
int g_rows_next = -1, g_rows_kit = -1;   // a listing under way: the next track to write, its kit (kLf2RowsPerTick)
// the row changes logged (rytm_lfo2.h kLf2ChgGapMs): the active kit's line not yet written a track (bit t of g_chg_pend:
// its latest values, its kit, its source and the edits since the last line), each track's last line's time (g_chg_said)
struct Chg { Lf2Track s; int16_t kit; uint8_t src; uint16_t n; };
Chg g_chg[kLf2Tracks];
uint32_t g_chg_pend = 0, g_chg_said = 0;
uint32_t g_t_chg[kLf2Tracks] = {};
Lf2Src g_src = kL2SrcConsole;         // the console lines' source now (lf2_cmd_source)
uint32_t g_t_burst = 0, g_burst_drop = 0;   // another kit's lines: the window's start, those left out in it
int g_burst_n = 0;
bool g_burst_on = false;
// the project's default LFO file's "#LFO2" rows (never taken, rytm_lfo2.h): read at a load of a kit without its own
Lf2Track g_def_tab[kLf2Tracks];
uint32_t g_def_mask = 0;              // the project's (g_def_proj) rows on, as its last such load read them
bool g_def_read = false;              // this load read the default file (lf2_default_line)
char g_def_proj[24] = "";             // the project they were said for (once a project)
Lf2Stats g_stats;

const char* const kParamNames[kLf2Params] = {"MUL", "WAV", "MOD", "DST", "SPD", "FAD", "SPH", "DEP"};
const char* const kWaves[7] = {"TRI", "SIN", "SQR", "SAW", "EXP", "RMP", "RND"};
const char* const kModes[5] = {"FREE", "TRIG", "HOLD", "ONE", "HALF"};
const char* const kMuls[24] = {"x1",  "x2",  "x4",  "x8",  "x16",  "x32",  "x64",  "x128", "x256", "x512", "x1k", "x2k",
                               ".1",  ".2",  ".4",  ".8",  ".16",  ".32",  ".64",  ".128", ".256", ".512", ".1k", ".2k"};
const int kLo[kLf2Params] = {0, 0, 0, 0, -64, -64, 0, -64};
const int kHi[kLf2Params] = {23, 6, 4, kL2DstOff, 63, 63, 127, 63};

CORE_COLD bool is_signed(int p) { return p == kL2Spd || p == kL2Fad || p == kL2Dep; }
CORE_COLD char up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
CORE_COLD bool same_word(const char* a, int na, const char* b) {   // a[0..na) against b, any case
  int i = 0;
  for (; i < na && b[i]; ++i)
    if (up(a[i]) != b[i]) return false;
  return i == na && !b[i];
}
CORE_COLD const char* track_name(int t) {
  static const char* const n[kLf2Tracks] = {"T1", "T2", "T3", "T4", "T5", "T6", "T7", "T8", "T9", "T10", "T11", "T12", "FX"};
  return t >= 0 && t < kLf2Tracks ? n[t] : "";
}
// a signed decimal; *end past it (== p: none)
CORE_COLD long num(const char* p, const char** end) {
  const char* q = p;
  bool neg = *q == '-';
  if (neg) ++q;
  if (*q < '0' || *q > '9') {
    *end = p;
    return 0;
  }
  long v = 0;
  while (*q >= '0' && *q <= '9' && v < 100000) v = v * 10 + (*q++ - '0');
  *end = q;
  return neg ? -v : v;
}
CORE_COLD bool any_on(const Lf2Track* tab) {
  for (int t = 0; t < kLf2Tracks; ++t)
    if (tab[t].v[kL2Dst] <= kL2DstMax) return true;
  return false;
}
CORE_COLD int frame(uint8_t* out, int cap, const uint8_t* body, int n) {   // F0 7D 52 54 5A 01 <body> F7
  if (cap < n + 7) return 0;
  const uint8_t h[6] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1};
  memcpy(out, h, 6);
  memcpy(out + 6, body, (size_t)n);
  out[6 + n] = 0xF7;
  return n + 7;
}
// a track's 8 values on the wire: an off track's at the defaults (rytm_lfo2.h, 0.6.1: its words never stay on the Rytm)
CORE_COLD void put_track(uint8_t* p, const Lf2Track& in) {
  Lf2Track d;
  if (in.v[kL2Dst] > kL2DstMax) lf2_defaults(&d);
  const Lf2Track& s = in.v[kL2Dst] > kL2DstMax ? d : in;
  for (int k = 0; k < kLf2Params; ++k) {
    const uint16_t v = (uint16_t)(lf2_word(k, s.v[k]) >> 1);
    p[2 * k] = (uint8_t)(v >> 7 & 0x7F), p[2 * k + 1] = (uint8_t)(v & 0x7F);
  }
}
// a field of a "#LFO2" line: a signed decimal that ends at a space, a CR or the line's end (false: none, or not a number)
CORE_COLD bool field(const char*& p, int* v) {
  while (*p == ' ') ++p;
  const char* e;
  *v = (int)num(p, &e);
  if (e == p || (*e && *e != ' ' && *e != '\r')) return false;
  p = e;
  return true;
}
// the parse of one "#LFO2 T3 MUL WAV MOD DST SPD FAD SPH DEP" line into tab (false: not one). Tolerant (rytm_lfo2.h): the
// fields after the eight ignored (dropped when the kit is saved: logged once a load), a value out of range clamped, a DST
// no list of the track has off; a bad track, fewer than eight numbers: skipped. say: each logged (the active kit's load;
// the walk reads quietly)
CORE_COLD bool parse_line(const char* b, Lf2Track* tab, bool say) {
  if (strncmp(b, "#LFO2 ", 6) != 0) return false;
  const char* p = b + 6;
  const char* e;
  const int t = lf2_track_index(p, &e);
  bool ok = t >= 0 && *e == ' ';
  int v[kLf2Params];
  if (ok) p = e;
  for (int k = 0; ok && k < kLf2Params; ++k) ok = field(p, &v[k]);
  if (!ok) {
    if (say) {
      char l[28];
      int i = 0;
      for (const char* q = b + 6; *q && *q != '\r' && i < (int)sizeof l - 1; ++q) l[i++] = *q;
      l[i] = 0;
      log(CORE_STR("lf2: a #LFO2 line skipped (%s): a track T1..T12 or FX, then eight numbers"), l);
    }
    return false;
  }
  while (*p == ' ' || *p == '\r') ++p;
  if (*p && say && !g_more_said) {
    g_more_said = true;
    log(CORE_STR("lf2: #LFO2 %s: fields after the eight are not this build's: dropped when the kit is saved"), track_name(t));
  }
  Lf2Track s;
  for (int k = 0; k < kLf2Params; ++k) {
    int x = v[k];
    if (k == kL2Dst) {
      if (!lf2_dst_any(t, x)) {
        if (say) log(CORE_STR("lf2: #LFO2 %s: DST %d is in no list of the track: off"), track_name(t), x);
        x = kL2DstOff;
      }
    } else if (x < kLo[k] || x > kHi[k]) {
      const int c = x < kLo[k] ? kLo[k] : kHi[k];
      if (say) log(CORE_STR("lf2: #LFO2 %s: %s %d clamped to %d"), track_name(t), kParamNames[k], x, c);
      x = c;
    }
    s.v[k] = (int16_t)x;
  }
  tab[t] = s;
  return true;
}
// track t's "#LFO2" line of s with its "\n" (0: at the defaults, or no room)
CORE_COLD int line_of(int t, const Lf2Track& s, char* b, int cap) {
  if (cap <= 0) return 0;
  Lf2Track d;
  lf2_defaults(&d);
  if (!memcmp(&d, &s, sizeof d)) return 0;
  const int16_t* v = s.v;
  const int n = sniprintf(b, cap, "#LFO2 %s %d %d %d %d %d %d %d %d\n", track_name(t), v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
  return n > 0 && n < cap ? n : 0;
}
CORE_COLD void kit_on(int k, bool on) {   // g_kits_on
  if (k < 0 || k > 127) return;
  if (on) g_kits_on[k >> 5] |= 1u << (k & 31);
  else g_kits_on[k >> 5] &= ~(1u << (k & 31));
}
CORE_COLD bool kits_on() { return (g_kits_on[0] | g_kits_on[1] | g_kits_on[2] | g_kits_on[3]) != 0; }
// what goes to the Rytm of tab: a track whose DST is not in its list now as off (the active kit: its machine's list; a
// kit not active: any list the track can have), logged at most once a second and counted; in may be out. The tracks in
// keep go as they are (a report's resend: the Rytm's own values)
CORE_COLD void sendable(const Lf2Track* in, Lf2Track* out, bool active, uint32_t keep = 0) {
  for (int t = 0; t < kLf2Tracks; ++t) {
    out[t] = in[t];
    const int d = in[t].v[kL2Dst];
    if (d > kL2DstMax || (keep >> t & 1) || (active ? lf2_dst_ok(t, d) : lf2_dst_any(t, d))) continue;
    out[t].v[kL2Dst] = kL2DstOff;
    ++g_stats.dst_refused;
    const uint32_t ms = now_ms();
    if (g_dst_logged && ms - g_t_dst_log < kRefuseLogMs) continue;
    g_dst_logged = true, g_t_dst_log = ms;
    log(CORE_STR("lf2: %s DST %d is not in the track's list: not sent (the setting is kept)"), track_name(t), d);
  }
}
CORE_COLD void to_wire(const uint8_t* m, int n) {
  to_rytm(m, n);
  rp_link_charge(n);   // rp's cap is the link's (rytm_param.h): every 0D's bytes count there
  g_any_sent = true, g_t_sent = now_ms(), g_confirm = true;
  ++g_stats.msgs, g_stats.bytes += (uint32_t)n;
}
CORE_COLD void ask_status() {
  const uint8_t m[8] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpStatus, 0xF7};
  to_rytm(m, 8);
  rp_link_charge(8);
  g_asked = true, g_t_ask = now_ms(), g_confirm = false;
  ++g_stats.polls;
}
// the active kit (whole, or the one track edited); false: nothing to send (the kit unknown)
CORE_COLD bool send_active() {
  const uint32_t ed = g_edit, rep = g_rep & g_edit;
  const bool full = g_full_due;
  g_full_due = false, g_edit = 0, g_rep = 0;
  if (g_kit < 0) return false;
  Lf2Track tab[kLf2Tracks];
  sendable(g_t, tab, true, rep);   // a report's resend as the report (as the Rytm holds it when no 0D crossed it)
  uint8_t m[kLf2MsgMax];
  int n;
  if (!full && ed && !(ed & (ed - 1))) {
    int t = 0;
    while (!(ed >> t & 1)) ++t;
    n = lf2_msg_one(g_kit, t, tab[t], m, sizeof m);
    ++g_stats.ones;
  } else {
    n = lf2_msg_kit(g_kit, tab, m, sizeof m);
    ++g_stats.kits;
  }
  if (n > 0) to_wire(m, n), g_kit_sent = g_kit, g_tracks_sent = full || (ed & (ed - 1)) ? ~0u : ed, g_t_active_sent = g_t_sent;
  return n > 0;
}
// ---- the row changes logged (rytm_lfo2.h kLf2ChgGapMs)
CORE_COLD void chg_log(int kit, int t, const Lf2Track& s, int src, int from, int n) {
  static const char* const kSrc[] = {"console", "web", "Rytm page", "RELOAD KIT", "RESTORE KIT", "SAVE KIT"};
  char l[160], f[24] = "";
  const int16_t* v = s.v;
  int k = kit < 0 ? sniprintf(l, sizeof l, "lf2: kit unknown %s now ", track_name(t)) : sniprintf(l, sizeof l, "lf2: kit %d %s now ", kit + 1, track_name(t));
  if (v[kL2Dst] > kL2DstMax) {
    k += sniprintf(l + k, sizeof l - k, "off");
  } else {
    // the DST's name where the kit's machines are known here (the active kit's; the FX track's list is every kit's)
    const char* dn = kit == g_kit || t == 12 ? lf2_dst_name(t, v[kL2Dst]) : nullptr;
    k += sniprintf(l + k, sizeof l - k, "DST %d%s%s WAV %s MOD %s DEP %d MUL %s SPD %d FAD %d SPH %d", v[kL2Dst], dn ? " " : "", dn ? dn : "",
                   lf2_wave_name(v[kL2Wav]), lf2_mode_name(v[kL2Mod]), v[kL2Dep], lf2_mul_name(v[kL2Mul]), v[kL2Spd], v[kL2Fad], v[kL2Sph]);
  }
  if (src == kL2SrcSave && from >= 0) sniprintf(f, sizeof f, " from kit %d", from + 1);
  if (n > 1) log(CORE_STR("%s (%s%s, %d edits)"), l, kSrc[src], f, n);
  else log(CORE_STR("%s (%s%s)"), l, kSrc[src], f);
  ++g_stats.chg_logged;
}
CORE_COLD void chg_flush(int t) {   // the active kit's waiting line of track t
  if (!(g_chg_pend >> t & 1)) return;
  g_chg_pend &= ~(1u << t);
  chg_log(g_chg[t].kit, t, g_chg[t].s, g_chg[t].src, -1, g_chg[t].n);
  g_chg_said |= 1u << t, g_t_chg[t] = now_ms();
}
// kit's track t changed from before to after by src (an edit: the console, the web, the Rytm's page - of the active
// kit, or of another after the Rytm switched): at once when its last line is a kLf2ChgGapMs old, else it waits
// (chg_tick) with the latest values and the count; a line of another source or kit waiting goes first
CORE_COLD void chg_note(int kit, int t, const Lf2Track& before, const Lf2Track& after, Lf2Src src) {
  if (!memcmp(&before, &after, sizeof before)) return;
  const uint32_t bit = 1u << t;
  if ((g_chg_pend & bit) && (g_chg[t].kit != kit || g_chg[t].src != src)) chg_flush(t);
  if (!(g_chg_pend & bit)) g_chg[t].n = 0;
  g_chg[t].s = after, g_chg[t].kit = (int16_t)kit, g_chg[t].src = (uint8_t)src;
  if (g_chg[t].n < 0xFFFF) ++g_chg[t].n;
  g_chg_pend |= bit;
  if (!(g_chg_said & bit) || now_ms() - g_t_chg[t] >= kLf2ChgGapMs) chg_flush(t);
}
// another kit's change by the kits' ops (SAVE / RELOAD / RESTORE KIT, RELOAD ALL): at most kLf2ChgBurst lines a
// kLf2ChgGapMs, the rest counted (said at the window's end, chg_tick)
CORE_COLD void chg_burst_end(uint32_t ms) {
  if (!g_burst_on || ms - g_t_burst < kLf2ChgGapMs) return;
  if (g_burst_drop) log(CORE_STR("lf2: %u more row changes not logged (at most %d a second)"), (unsigned)g_burst_drop, kLf2ChgBurst);
  g_burst_on = false, g_burst_drop = 0, g_burst_n = 0;
}
CORE_COLD void chg_other(int kit, int t, const Lf2Track& s, Lf2Src src, int from) {
  const uint32_t ms = now_ms();
  chg_burst_end(ms);
  if (!g_burst_on) g_burst_on = true, g_t_burst = ms, g_burst_n = 0;
  if (g_burst_n >= kLf2ChgBurst) {
    ++g_burst_drop, ++g_stats.chg_dropped;
    return;
  }
  ++g_burst_n;
  chg_log(kit, t, s, src, from, 1);
}
CORE_COLD void chg_tick(uint32_t ms) {
  for (int t = 0; g_chg_pend && t < kLf2Tracks; ++t)
    if ((g_chg_pend >> t & 1) && ms - g_t_chg[t] >= kLf2ChgGapMs) chg_flush(t);
  chg_burst_end(ms);
}
// the walk: the project's next kit (not the active one) with a track on, from the RAM store; false: none sent this tick.
// Each kit read notes whether it has a track on (g_kits_on: the 07 poll's reason)
CORE_COLD bool walk_step() {
#if CORE_MSAMP
  for (int i = 0; i < kWalkPerTick && g_walk >= 0 && g_walk < 128; ++i) {
    const int k = g_walk;
    if (k == g_kit) {
      ++g_walk;
      continue;
    }
    const uint8_t* d;
    uint32_t n;
    bool own = false;
    const int r = lfo::kit_text(k, &d, &n, &own);
    if (r < 0) return false;   // the store not ready (a project filling, a rename): again at a later tick
    ++g_walk;
    Lf2Track tab[kLf2Tracks];
    const bool on = r == 1 && own && lf2_parse_text(d, n, tab);   // (0.6.1: never the project's default file's rows)
    kit_on(k, on);
    if (!on) continue;
    sendable(tab, tab, false);
    uint8_t m[kLf2MsgMax];
    const int len = lf2_msg_kit(k, tab, m, sizeof m);
    if (len <= 0) continue;
    to_wire(m, len);
    g_walk_sent = true, g_t_walk = now_ms();
    ++g_stats.kits, ++g_stats.walked;
    return true;
  }
#endif
  if (g_walk >= 128) g_walk = -1;
  return false;
}
CORE_COLD void owe_all() {   // a new link or a new project: 00, the active kit, the walk
  g_off_due = g_full_due = true, g_edit = 0, g_rep = 0, g_walk = 0, g_walk_sent = false, g_walk_waiting = false;
}
CORE_COLD int kit_word(char* o, int cap) {   // "kit 3" / "kit unknown" (the Rytm has not named it: no 3B yet)
  return g_kit < 0 ? sniprintf(o, cap, "kit unknown") : sniprintf(o, cap, "kit %d", g_kit + 1);
}
CORE_COLD int track_line(int t, char* o, int cap) {
  const Lf2Track& s = g_t[t];
  const int16_t* v = s.v;
  char d[40];
  const char* dn = lf2_dst_name(t, v[kL2Dst]);
  if (v[kL2Dst] <= kL2DstMax) sniprintf(d, sizeof d, "%d %s", v[kL2Dst], dn ? dn : "(not in the track's list now)");
  else sniprintf(d, sizeof d, "OFF");
  return sniprintf(o, cap, "%s %s %s %s DST %s SPD %d FAD %d SPH %d DEP %d", track_name(t), lf2_wave_name(v[kL2Wav]),
                   lf2_mul_name(v[kL2Mul]), lf2_mode_name(v[kL2Mod]), d, v[kL2Spd], v[kL2Fad], v[kL2Sph], v[kL2Dep]);
}
CORE_COLD int dst_words(int t, char* o, int cap) {   // "9 LEV 10 TUN ..." (the track's list now)
  int n = 0;
  if (cap > 0) o[0] = 0;
  const Lf2DstList* l = lf2_dst_list(t);
  for (int i = 0; l && i < l->n && n < cap - 1; ++i) {
    const int k = sniprintf(o + n, cap - n, "%s%d %s", n ? " " : "", l->w[i].word, l->w[i].name);
    if (k < 0 || k >= cap - n) {
      o[n] = 0;
      break;
    }
    n += k;
  }
  return n;
}
CORE_COLD int mask_names(uint32_t m, char* o, int cap) {
  int n = 0;
  if (cap > 0) o[0] = 0;
  for (int t = 0; t < kLf2Tracks && n < cap - 1; ++t)
    if (m >> t & 1) n += sniprintf(o + n, cap - n, "%s%s", n ? " " : "", track_name(t));
  return n;
}
CORE_COLD int rytm_state(char* o, int cap) {
  if (!g_link) return sniprintf(o, cap, "no Rytm link");
  if (!lf2_capable()) return sniprintf(o, cap, "this Rytm build has no LFO 2 (caps3 bit 5)");
  if (!g_st_known) return sniprintf(o, cap, "state unknown");
  const Lf2Status& s = g_st;
  char m[64];
  mask_names(s.mask, m, sizeof m);
  if (s.flags & 2) return sniprintf(o, cap, "refused at boot (why %d)", s.why);
  if (!(s.flags & 1)) return sniprintf(o, cap, "not in place (why %d)", s.why);
  if (s.flags & 16) return sniprintf(o, cap, "running %s%s", m, s.flags & 32 ? " (fading)" : "");
  if (s.flags & 32) return sniprintf(o, cap, "fading");
  if (!(s.flags & 4)) return sniprintf(o, cap, "off (waiting for a table)");
  if (!(s.flags & 8)) return sniprintf(o, cap, "on, waiting for its FX to stop (FX OFFLOAD)");
  return sniprintf(o, cap, "on, nothing to run in this kit");
}
// whether the rows run: 0 yes (the gate closed), 1 saved (FX OFFLOAD off), 2 saved (no Rytm with LFO 2 linked)
CORE_COLD int rows_state() { return !lf2_capable() ? 2 : fxr_rytm_fx_stopped() ? 0 : 1; }
// the listing's signature: the kit, whether they run, and every row on with its track's machine (the DST's name is the
// machine's: a 33 after the listing is no repeat; the same listing again within kLf2RowsSameMs: left out)
CORE_COLD uint32_t rows_sig() {
  uint32_t h = (2166136261u ^ (uint32_t)(g_kit + 1)) * 16777619u;
  h = (h ^ (uint32_t)rows_state()) * 16777619u;
  for (int t = 0; t < kLf2Tracks; ++t) {
    if (g_t[t].v[kL2Dst] > kL2DstMax) continue;
    h = (h ^ (uint32_t)(t + 1)) * 16777619u;
    if (t < 12) h = (h ^ (uint32_t)(ui::remote_track_rytm_machine(t) + 2)) * 16777619u;
    for (int k = 0; k < kLf2Params; ++k) h = (h ^ (uint32_t)(uint16_t)g_t[t].v[k]) * 16777619u;
  }
  return h;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------- the settings

CORE_COLD void lf2_defaults(Lf2Track* t) {
  for (int16_t& x : t->v) x = 0;
  t->v[kL2Mul] = 4, t->v[kL2Spd] = 48, t->v[kL2Dst] = kL2DstOff;   // the Rytm's: MUL 0x400 (x16), SPD 0x7000, DST 127
}
CORE_COLD bool lf2_valid(int p, int v) {
  if (p < 0 || p >= kLf2Params || v < kLo[p] || v > kHi[p]) return false;
  return p != kL2Dst || v <= kL2DstMax || v == kL2DstOff;
}
CORE_COLD const Lf2Track& lf2_get(int t) { return g_t[t >= 0 && t < kLf2Tracks ? t : 0]; }
CORE_COLD bool lf2_on(int t) { return t >= 0 && t < kLf2Tracks && g_t[t].v[kL2Dst] <= kL2DstMax; }
CORE_COLD uint32_t lf2_mask() {
  uint32_t m = 0;
  for (int t = 0; t < kLf2Tracks; ++t) m |= lf2_on(t) ? 1u << t : 0u;
  return m;
}
CORE_COLD bool lf2_set(int t, int p, int v) {
  if (g_kit < 0 || t < 0 || t >= kLf2Tracks || !lf2_valid(p, v) || (p == kL2Dst && !lf2_dst_ok(t, v))) return false;
  const Lf2Track before = g_t[t];
  g_t[t].v[p] = (int16_t)v;
  chg_note(g_kit, t, before, g_t[t], g_src);
  g_edit |= 1u << t, g_rep &= ~(1u << t);
  lfo::touch();   // the kit's LFO file holds the lines: saved a second later
  return true;
}
CORE_COLD int lf2_track_index(const char* s, const char** end) {
  const char* e = s;
  int t = -1;
  if (up(s[0]) == 'F' && up(s[1]) == 'X') t = 12, e = s + 2;
  else if (up(s[0]) == 'T' && s[1] >= '1' && s[1] <= '9') {
    int n = s[1] - '0';
    e = s + 2;
    if (*e >= '0' && *e <= '9') n = n * 10 + (*e++ - '0');
    t = n >= 1 && n <= 12 ? n - 1 : -1;
  }
  if ((*e >= '0' && *e <= '9') || (*e >= 'A' && *e <= 'Z') || (*e >= 'a' && *e <= 'z')) t = -1;
  if (end) *end = t >= 0 ? e : s;
  return t;
}
CORE_COLD const char* lf2_param_name(int p) { return p >= 0 && p < kLf2Params ? kParamNames[p] : ""; }
CORE_COLD int lf2_param_index(const char* s) {
  for (int p = 0; p < kLf2Params; ++p)
    if (same_word(s, (int)strlen(s), kParamNames[p])) return p;
  return -1;
}
CORE_COLD const char* lf2_wave_name(int w) { return w >= 0 && w < 7 ? kWaves[w] : "?"; }
CORE_COLD const char* lf2_mode_name(int m) { return m >= 0 && m < 5 ? kModes[m] : "?"; }
CORE_COLD const char* lf2_mul_name(int m) { return m >= 0 && m < 24 ? kMuls[m] : "?"; }

// ---------------------------------------------------------------------------------------------------- what is on, shown

CORE_COLD const char* lf2_dst_label(int t, int dst, char* b, int cap) {
  const char* n = lf2_dst_name(t, dst);
  if (n) return n;
  sniprintf(b, cap, "W%d", dst);
  return b;
}
CORE_COLD int lf2_row_text(int t, char* o, int cap) {
  if (cap > 0) o[0] = 0;
  if (!lf2_on(t)) return 0;
  const int16_t* v = g_t[t].v;
  char d[8];
  const int n = sniprintf(o, cap, "%s DST %s WAV %s MOD %s DEP %d MUL %s SPD %d FAD %d SPH %d", track_name(t), lf2_dst_label(t, v[kL2Dst], d, sizeof d),
                          lf2_wave_name(v[kL2Wav]), lf2_mode_name(v[kL2Mod]), v[kL2Dep], lf2_mul_name(v[kL2Mul]), v[kL2Spd], v[kL2Fad], v[kL2Sph]);
  return n > 0 && n < cap ? n : 0;
}
CORE_COLD int lf2_on_line(char* o, int cap, int width) {
  if (cap > 0) o[0] = 0;
  const uint32_t m = lf2_mask();
  if (!m || cap < 2) return 0;
  int n = sniprintf(o, cap, "LFO 2 ON:"), count = 0;
  bool fit = true;
  for (int t = 0; t < kLf2Tracks; ++t) {
    if (!(m >> t & 1)) continue;
    ++count;
    const int k = (int)strlen(track_name(t)) + 1;
    if (!fit || n + k > width || n + k >= cap) {
      fit = false;
      continue;
    }
    n += sniprintf(o + n, cap - n, " %s", track_name(t));
  }
  if (!fit) n = sniprintf(o, cap, "LFO 2 ON: %d TRACKS", count);
  return n > 0 && n < cap ? n : 0;
}

namespace {
// the listing due (rytm_lfo2.h kLf2RowsGapMs): a line saying whether the rows run, then one line a row on (at most
// kLf2RowsPerTick lines a tick); "no rows" with a Rytm that has LFO 2, only when it changes
CORE_COLD void rows_more(int lines) {
  char k[16], l[96];
  kit_word(k, sizeof k);
  for (; g_rows_next < kLf2Tracks && lines > 0; ++g_rows_next)
    if (lf2_row_text(g_rows_next, l, sizeof l)) log(CORE_STR("lf2: %s %s"), k, l), --lines;
  if (g_rows_next >= kLf2Tracks) g_rows_next = -1;
}
CORE_COLD void rows_tick(uint32_t ms) {
  if (g_rows_next >= 0) {   // a listing under way: its next lines (a kit loaded since: that one's listing comes)
    if (g_kit != g_rows_kit) g_rows_next = -1;
    else rows_more(kLf2RowsPerTick);
    return;
  }
  if (!g_rows_due || (int32_t)(ms - g_t_rows_at) < 0) return;
  if (g_rows_said && ms - g_t_rows < kLf2RowsGapMs) return;   // (waits: the last listing was just now)
  g_rows_due = false;
  const bool load = g_rows_load;
  g_rows_load = false;
  const uint32_t sig = rows_sig() ^ (load ? 0x9E3779B9u : 0u), m = lf2_mask();
  if (!m && (!lf2_capable() || g_rows_had == 0)) return;   // (nothing on and nothing to say, or "no rows" said already)
  if (g_rows_said && sig == g_rows_sig && ms - g_t_rows < kLf2RowsSameMs) {
    ++g_stats.rows_skipped;
    return;
  }
  g_rows_said = true, g_t_rows = ms, g_rows_sig = sig, g_rows_had = m ? 1 : 0;
  ++g_stats.rows_logged;
  char k[16];
  kit_word(k, sizeof k);
  if (!m) {
    log(CORE_STR("lf2: %s no rows"), k);
    return;
  }
  int n = 0;
  for (int t = 0; t < kLf2Tracks; ++t) n += m >> t & 1;
  static const char* const kState[3] = {"(running)", "(saved, FX OFFLOAD off)", "(saved, no LFO 2 link)"};
  // (a kit load's: the rows' source, the kit's own file - 0.6.1: the only one, never the project's default file)
  log(CORE_STR("lf2: %s %d row%s %s%s"), k, n, n == 1 ? "" : "s", kState[rows_state()], load && g_kit >= 0 ? ", loaded from its file" : "");
  g_rows_next = 0, g_rows_kit = g_kit;
  rows_more(kLf2RowsPerTick - 1);
}
CORE_COLD void rows_due(uint32_t delay, bool load = false) {
  const uint32_t at = now_ms() + delay;
  if (load) g_rows_load = true;   // (a gate's or a machine's listing before it is shown stays the load's)
  if (!g_rows_due || (int32_t)(at - g_t_rows_at) > 0) g_t_rows_at = at;
  g_rows_due = true;
}
}  // namespace

// ---------------------------------------------------------------------------------------------------- the DST table

namespace {
CORE_COLD const Lf2DstList* find_list(int machine) {
  for (int i = 0; i < g_dst->n; ++i)
    if (g_dst->lists[i].machine == machine) return &g_dst->lists[i];
  return nullptr;
}
CORE_COLD const Lf2DstWord* in_list(const Lf2DstList* l, int dst) {
  for (int i = 0; l && i < l->n; ++i)
    if (l->w[i].word == dst) return &l->w[i];
  return nullptr;
}
}  // namespace
CORE_COLD const Lf2DstTable& lf2_dst_table() { return *g_dst; }
CORE_COLD void lf2_dst_table_set(const Lf2DstTable* t) { g_dst = t ? t : &lf2dst::kTable; }
CORE_COLD const Lf2DstList* lf2_dst_list(int t) {
  if (t == 12) return find_list(kLf2DstFx);
  if (t < 0 || t > 12) return nullptr;
  const int m = ui::remote_track_rytm_machine(t);
  const Lf2DstList* l = m >= 0 ? find_list(m) : nullptr;
  return l ? l : find_list(kLf2DstUnknown);
}
CORE_COLD bool lf2_dst_ok(int t, int dst) {
  if (t < 0 || t >= kLf2Tracks) return false;
  return dst == kL2DstOff || in_list(lf2_dst_list(t), dst) != nullptr;
}
CORE_COLD bool lf2_dst_any(int t, int dst) {
  if (t < 0 || t >= kLf2Tracks) return false;
  if (dst == kL2DstOff) return true;
  if (t == 12) return in_list(find_list(kLf2DstFx), dst) != nullptr;
  for (int i = 0; i < g_dst->n; ++i)
    if (g_dst->lists[i].machine != kLf2DstFx && in_list(&g_dst->lists[i], dst)) return true;
  return false;
}
CORE_COLD const char* lf2_dst_name(int t, int dst) {
  const Lf2DstWord* w = in_list(lf2_dst_list(t), dst);
  return w ? w->name : nullptr;
}

// ---------------------------------------------------------------------------------------------------- the wire

CORE_COLD uint16_t lf2_word(int p, int v) {
  const int k = is_signed(p) ? v + 64 : v;
  return (uint16_t)((k & 0x7F) << 8);
}
CORE_COLD int lf2_msg_off(uint8_t* out, int cap) {
  const uint8_t b[2] = {kOpLfo2, 0};
  return frame(out, cap, b, 2);
}
CORE_COLD int lf2_msg_one(int kit, int t, const Lf2Track& s, uint8_t* out, int cap) {
  if (kit < 0 || kit > 127 || t < 0 || t >= kLf2Tracks) return 0;
  uint8_t b[4 + 16] = {kOpLfo2, 1, (uint8_t)kit, (uint8_t)t};
  put_track(b + 4, s);
  return frame(out, cap, b, (int)sizeof b);
}
CORE_COLD int lf2_msg_kit(int kit, const Lf2Track* tab, uint8_t* out, int cap) {
  if (kit < 0 || kit > 127) return 0;
  // 0.6.1: every track listed (the mask 7F 3F; the Rytm runs those with DST <= 41), so its off tracks' words are reset
  uint8_t b[5 + 16 * kLf2Tracks] = {kOpLfo2, 2, (uint8_t)kit, 0x7F, 0x3F};
  for (int t = 0; t < kLf2Tracks; ++t) put_track(b + 5 + 16 * t, tab[t]);
  return frame(out, cap, b, (int)sizeof b);
}
CORE_COLD bool lf2_decode_status(const uint8_t* b, int n, Lf2Status* out) {
  if (n < 12) return false;
  for (int i = 8; i < 12; ++i)
    if (b[i] > 0x7F) return false;
  out->flags = b[8], out->mask = (uint16_t)(b[9] | (b[10] & 0x3F) << 7), out->why = b[11];
  return true;
}

// ---------------------------------------------------------------------------------------------------- the kit's file

CORE_COLD void lf2_load_begin() {
  if (g_loaded && g_kit >= 0) kit_on(g_kit, any_on(g_t));   // the kit left: noted for the 07 poll (lf2_loaded: not a new project)
  for (int t = 0; t < kLf2Tracks; ++t) chg_flush(t);   // (the kit leaving: its row changes not yet logged, now)
  for (Lf2Track& t : g_t) lf2_defaults(&t);
  for (Lf2Track& t : g_def_tab) lf2_defaults(&t);
  g_def_read = false;
  g_more_said = false;
}
CORE_COLD bool lf2_line_in(const char* b) { return parse_line(b, g_t, true); }
CORE_COLD void lf2_default_line(const char* b) { g_def_read = true, parse_line(b, g_def_tab, false); }
CORE_COLD int lf2_line_out(int t, char* b, int cap) {
  if (t < 0 || t >= kLf2Tracks) return 0;
  return line_of(t, g_t[t], b, cap);
}
CORE_COLD void lf2_loaded(int kit) {
  const bool new_proj = !g_loaded || strcmp(g_proj, project) != 0;
  g_loaded = true;
  if (new_proj) {
    strncpy(g_proj, project, sizeof g_proj - 1);
    g_proj[sizeof g_proj - 1] = 0;
  }
  g_kit = kit;
  g_mach_due = false;            // (the send below checks the machines as they are now)
  if (new_proj) {
    for (uint32_t& w : g_kits_on) w = 0;
    owe_all();                   // the Rytm's tables are the old project's: 00, then this one's
  } else {
    g_full_due = true, g_edit = 0, g_rep = 0;
  }
  kit_on(kit, false);            // (the active kit's own: g_t)
  rows_due(kLf2RowsLoadMs, true);   // the log lists its rows (its machines' 33s first, for the DST names)
  // the project's default file's rows (read for a kit without its own, not taken): said once a project
  if (new_proj) g_def_mask = 0;
  uint32_t dm = 0;
  for (int t = 0; t < kLf2Tracks; ++t) dm |= g_def_tab[t].v[kL2Dst] <= kL2DstMax ? 1u << t : 0u;
  if (g_def_read) g_def_mask = dm;   // (the default file read again: its rows now, none too)
  if (dm) {
    if (strcmp(g_def_proj, project) != 0) {
      strncpy(g_def_proj, project, sizeof g_def_proj - 1);
      g_def_proj[sizeof g_def_proj - 1] = 0;
      char m[64];
      mask_names(dm, m, sizeof m);
      log(CORE_STR("lf2: the project's default LFO file has LFO 2 rows (%s): not taken - a kit takes LFO 2 only from its own file (0.6.1); set them on the kits that want them"), m);
    }
  }
}
CORE_COLD int lf2_default_note(char* o, int cap, int width) {
  if (cap > 0) o[0] = 0;
  if (!g_def_mask || strcmp(g_def_proj, project) != 0) return 0;
  const int n = sniprintf(o, cap, "DEFAULT LFO 2 ROWS: OFF");
  if (n <= 0 || n >= cap || n > width) {
    if (cap > 0) o[0] = 0;
    return 0;
  }
  return n;
}
CORE_COLD void lf2_rekey(const char* name) {
  strncpy(g_proj, name ? name : "", sizeof g_proj - 1);
  g_proj[sizeof g_proj - 1] = 0;
}
CORE_COLD bool lf2_parse_text(const uint8_t* d, uint32_t n, Lf2Track* tab) {
  for (int t = 0; t < kLf2Tracks; ++t) lf2_defaults(&tab[t]);
  char b[96];
  uint32_t i = 0;
  while (i < n) {
    uint32_t k = 0;
    while (i < n && d[i] != '\n') {
      if (k < sizeof b - 1) b[k++] = (char)d[i];
      ++i;
    }
    ++i;
    b[k] = 0;
    if (b[0] == '#') parse_line(b, tab, false);
  }
  return any_on(tab);
}

// ---------------------------------------------------------------------------------------------------- the link

CORE_COLD bool lf2_capable() { return g_link && (g_caps3 & kLf2CapsBit) != 0; }
CORE_COLD void lf2_hello(int caps3) {
  g_link = true, g_caps3 = caps3;
  g_st_known = false, g_asked = false, g_gate_was = false;
  g_rows_had = -1;   // (the log's "no rows" once again after a hello)
  g_t_poll = now_ms();
  if (lf2_capable()) {
    owe_all();
    char k[16];
    kit_word(k, sizeof k);
    log(CORE_STR("lf2: hello caps3 %d: LFO 2's tables (%s) again"), caps3, k);
  } else {
    g_off_due = g_full_due = false, g_edit = 0, g_walk = -1;
  }
}
CORE_COLD void lf2_link_lost() {
  g_link = false, g_caps3 = 0;
  g_off_due = g_full_due = false, g_edit = 0, g_walk = -1;
  g_st_known = false, g_asked = false, g_gate_was = false;
}
CORE_COLD void lf2_ack(int status) {
  if (!status) return;
  ++g_stats.refused;
  const uint32_t ms = now_ms();
  if (g_refuse_logged && ms - g_t_refuse < kRefuseLogMs) return;
  g_refuse_logged = true, g_t_refuse = ms;
  log(CORE_STR("lf2: the Rytm refused 0D (%d): %s"), status, status == 2 ? "LFO 2 is not available there" : "malformed");
}
CORE_COLD void lf2_status(const uint8_t* b, int n) {
  Lf2Status s;
  if (!lf2_decode_status(b, n, &s)) {
    g_st_known = false;
    return;
  }
  g_st = s, g_st_known = true;
  const bool ours = g_asked && (!g_any_sent || (int32_t)(g_t_ask - g_t_sent) > 0);   // asked after the last 0D went out
  g_asked = false;
  // stopped on the Rytm (a drop's or a hello's stop this side did not see) while it could run this kit's: the table again
  if (ours && lf2_capable() && (s.flags & 1) && !(s.flags & 4) && (s.flags & 8) && g_kit >= 0 && any_on(g_t)) {
    g_full_due = true;
    ++g_stats.heals;
    log(CORE_STR("lf2: the Rytm has LFO 2 off with its FX stopped: kit %d's table again"), g_kit + 1);
  }
}
CORE_COLD void lf2_report(const uint8_t* b, int n) {
  // <kit> <t> {<hi> <lo>} x 8: the 14-bit v = hi << 7 | lo, the word v << 1, the knob word >> 8 = hi (lo: a fine bit
  // the page does not set; DEP's lowest is not on the wire either way)
  Lf2Track s;
  const char* why = nullptr;
  if (n != 2 + 2 * kLf2Params) why = "length";
  else if (b[0] > 127 || b[1] >= kLf2Tracks) why = "kit or track";
  for (int k = 0; !why && k < kLf2Params; ++k) {
    const uint8_t hi = b[2 + 2 * k], lo = b[3 + 2 * k];
    const int v = is_signed(k) ? hi - 64 : hi;
    if (hi > 0x7F || lo > 0x7F || !lf2_valid(k, v)) why = "a value";
    else s.v[k] = (int16_t)v;
  }
  if (why) {
    ++g_stats.reports_bad;
    const uint32_t ms = now_ms();
    if (g_bad_rep_logged && ms - g_t_bad_rep < kRefuseLogMs) return;
    g_bad_rep_logged = true, g_t_bad_rep = ms;
    log(CORE_STR("lf2: a 2D 01 17 report ignored (%s, %d bytes)"), why, n);
    return;
  }
  const int kit = b[0], t = b[1];
  ++g_stats.reports;
  if (s.v[kL2Dst] <= kL2DstMax && !lf2_dst_any(t, s.v[kL2Dst]))   // (stock's list on the Rytm: the table is behind)
    log(CORE_STR("lf2: the Rytm's %s DST %d is in no list of the track here: shown here, but every full send and the next load make it off"), track_name(t),
        s.v[kL2Dst]);
  if (kit == g_kit) {
    // the host's own state from now on: the file saved, /status shows it; no 0D for it (the Rytm has it), and an edit
    // of the track not yet sent is older than this one. Unless it may have crossed a 0D of the track (the Rytm applies
    // that after its report went out) or dropped an edit not yet sent: then one 0D of it, both sides hold the report
    const uint32_t bit = 1u << t;
    const bool owed = g_edit & bit, host_owed = owed && !(g_rep & bit);   // (an earlier report's resend: no host edit)
    const bool crossed = g_kit_sent == kit && (g_tracks_sent & bit) && now_ms() - g_t_active_sent < kLf2RaceMs;
    const Lf2Track before = g_t[t];
    g_t[t] = s;
    chg_note(kit, t, before, s, kL2SrcPage);
    if (owed || crossed) g_edit |= bit, g_rep |= bit;
    else g_edit &= ~bit, g_rep &= ~bit;
    lfo::touch();
    if (host_owed) {
      const uint32_t ms = now_ms();
      if (!g_drop_logged || ms - g_t_drop >= kRefuseLogMs) {
        g_drop_logged = true, g_t_drop = ms;
        log(CORE_STR("lf2: a host edit of %s not yet sent dropped: the Rytm's page edit kept"), track_name(t));
      }
    }
    return;
  }
  // another kit (the Rytm switched before its report went out): into that kit's file
#if CORE_MSAMP
  char key[12], line[64];
  sniprintf(key, sizeof key, "#LFO2 %s ", track_name(t));
  if (line_of(t, s, line, sizeof line) <= 0) line[0] = 0;
  Lf2Track was[kLf2Tracks];   // the kit's rows before (its own file's), for the log
  {
    const uint8_t* d;
    uint32_t len;
    bool own = false;
    if (!(lfo::kit_text(kit, &d, &len, &own) == 1 && own)) for (Lf2Track& x : was) lf2_defaults(&x);
    else lf2_parse_text(d, len, was);
  }
  if (!lfo::put_kit_line(kit, key, line)) {
    log(CORE_STR("lf2: the Rytm's kit %d %s edit not kept (the store not ready, the kit loading, or its file unreadable)"), kit + 1, track_name(t));
    return;
  }
  const uint8_t* d;
  uint32_t len;
  Lf2Track tab[kLf2Tracks];
  if (lfo::kit_text(kit, &d, &len) == 1) kit_on(kit, lf2_parse_text(d, len, tab));
  chg_note(kit, t, was[t], s, kL2SrcPage);   // (a knob turned: one line a second, the latest kept)
#endif
}
CORE_COLD void lf2_tick(uint32_t ms) {
  chg_tick(ms);
  rows_tick(ms);
  if (!lf2_capable()) return;
  const bool gate = fxr_rytm_fx_stopped();
  if (gate && !g_gate_was) g_full_due = true, rows_due(0);   // the Rytm waits for a table after its FX ran (and runs a waiting one now); the log lists the rows
  g_gate_was = gate;
  for (int t = 0; t < 12; ++t) {   // a track's machine changed (its 33): its DST list too, the kit again (sendable)
    const int m = ui::remote_track_rytm_machine(t);
    if (m == g_mach[t]) continue;
    if (lf2_on(t)) {   // every change restarts the wait (a scrolled machine sends once), up to kLf2MachSettleCapMs
      if (!g_mach_due) g_t_mach_first = ms;
      g_mach_due = true, g_t_mach = ms;
    }
    g_mach[t] = (int16_t)m;
  }
  // ... once the machines have settled (kLf2MachSettleMs after the last change, kLf2MachSettleCapMs after the first)
  // and the Rytm's kit is the loaded one: a kit change's 33s can come before its 3B, or its load wait for the store -
  // the old kit's table is never checked against the new kit's machines (lf2_loaded: its own)
  if (g_mach_due && (ms - g_t_mach >= kLf2MachSettleMs || ms - g_t_mach_first >= kLf2MachSettleCapMs) && lfo::kit() == lfo::rytm_kit() && g_kit == lfo::kit())
    g_mach_due = false, g_full_due = true, rows_due(0);   // (the log lists the rows again: their DST names are the machines')
  // 07 only while a track of some kit has LFO 2 on, or to confirm a send (rytm_lfo2.h)
  if (ms - g_t_poll >= kLf2PollMs) {
    g_t_poll = ms;
    if (g_confirm || any_on(g_t) || kits_on()) ask_status();
  }
  if (g_any_sent && ms - g_t_sent < kLf2GapMs) {
    g_walk_waiting = false;
    return;
  }
  if (g_off_due) {
    uint8_t m[9];
    g_off_due = false;
    g_walk_waiting = false;   // (the early returns: the starvation wait counts from the first tick the walk is reached)
    to_wire(m, lf2_msg_off(m, sizeof m));
    ++g_stats.offs;
    return;
  }
  if ((g_full_due || g_edit) && send_active()) {
    g_walk_waiting = false;
    return;
  }
  // the walk: one kit a kLf2WalkGapMs while rp's cap has credit (the 0D bytes are charged there); one anyway after
  // kLf2WalkStarveMs without (rp's credit spent for long, a grid or a p-lock burst: the other kits still arrive)
  if (g_walk >= 0 && (!g_walk_sent || ms - g_t_walk >= kLf2WalkGapMs)) {
    if (rp_link_credit() < 0) {   // the wait counts from the first tick that found the walk ready and the credit spent
      if (!g_walk_waiting) g_walk_waiting = true, g_t_walk_wait = ms;
      if (ms - g_t_walk_wait < kLf2WalkStarveMs) return;
    }
    g_walk_waiting = false;
    walk_step();
  } else {
    g_walk_waiting = false;
  }
}

// ---------------------------------------------------------------------------------------------------- console, JSON

CORE_COLD bool lf2_command(const char* p, char* o, int cap) {
  if (strncmp(p, "lf2", 3) != 0 || (p[3] && p[3] != '=')) return false;
  if (cap <= 0) return true;
  o[0] = 0;
  char st[80], kw[16];
  rytm_state(st, sizeof st);
  kit_word(kw, sizeof kw);
  if (!p[3]) {
    int n = sniprintf(o, cap, "lf2: %s, sent %u, refused %u; Rytm: %s", kw, (unsigned)g_stats.msgs, (unsigned)g_stats.refused, st);
    bool any = false;
    for (int t = 0; t < kLf2Tracks && n < cap - 1; ++t) {
      if (!lf2_on(t)) continue;
      char l[96];
      track_line(t, l, sizeof l);
      int k = sniprintf(o + n, cap - n, "%s%s", any ? "; " : "; on: ", l);
      if (k < 0 || k >= cap - n) {
        if (cap - n > 4) memcpy(o + cap - 4, "...", 4);
        break;
      }
      n += k, any = true;
    }
    if (!any && n < cap - 1) sniprintf(o + n, cap - n, "; no track on");
    return true;
  }
  const char* a = p + 4;
  if (!strcmp(a, "send") || !strcmp(a, "status")) {
    if (!lf2_capable()) {
      sniprintf(o, cap, "lf2: %s; nothing sent", g_link ? "this Rytm build has no LFO 2 (caps3 bit 5)" : "no Rytm link");
      return true;
    }
    if (a[1] != 'e') ask_status(), sniprintf(o, cap, "lf2: asked (07); the answer shows in lf2");
    else if (g_kit < 0) sniprintf(o, cap, "lf2: the Rytm has not named its kit yet: nothing to send");
    else g_full_due = true, sniprintf(o, cap, "lf2: kit %d's table sent again", g_kit + 1);
    return true;
  }
  const char* e;
  const int t = lf2_track_index(a, &e);
  if (t < 0 && strchr(a, ':')) {
    sniprintf(o, cap, "lf2: cannot \"%s\": the track is T1..T12 or FX", p);
    return true;
  }
  if (t < 0) {
    sniprintf(o, cap, "lf2 | lf2=T3 | lf2=T3:KEY:VALUE (KEY mul wav mod dst spd fad sph dep; T1..T12, FX; dst a word of the track's list) | lf2=T3:off | lf2=send | lf2=status");
    return true;
  }
  if (!*e) {
    track_line(t, o, cap);
    return true;
  }
  int pi = -1, v = 0;
  bool ok = false;
  if (!strcmp(e, ":off")) {
    pi = kL2Dst, v = kL2DstOff, ok = true;
  } else if (*e == ':') {
    char key[8] = {0};
    const char* q = e + 1;
    int k = 0;
    while (*q && *q != ':' && k < 7) key[k++] = *q++;
    pi = *q == ':' ? lf2_param_index(key) : -1;
    if (pi >= 0) {
      const char* val = q + 1;
      const char* ve;
      const long x = num(val, &ve);
      if (ve != val && !*ve) v = (int)x, ok = true;
      else if (pi == kL2Dst && same_word(val, (int)strlen(val), "OFF")) v = kL2DstOff, ok = true;
      for (int w = 0; !ok && pi == kL2Wav && w < 7; ++w)
        if (same_word(val, (int)strlen(val), kWaves[w])) v = w, ok = true;
      for (int m = 0; !ok && pi == kL2Mod && m < 5; ++m)
        if (same_word(val, (int)strlen(val), kModes[m])) v = m, ok = true;
    }
  }
  if (ok && g_kit < 0) {   // (0.6.1: it would land in the project's default file, which no kit takes LFO 2 from)
    sniprintf(o, cap, "lf2: the Rytm has not named its kit yet: nothing set");
    return true;
  }
  if (ok && pi == kL2Dst && !lf2_dst_ok(t, v)) {   // the stock LFO's list of the track (its machine's now)
    char w[400];
    dst_words(t, w, sizeof w);
    sniprintf(o, cap, "lf2: cannot \"%s\": %s's DST is off or one of: %s", p, track_name(t), w);
    return true;
  }
  if (!ok || !lf2_set(t, pi, v)) {
    sniprintf(o, cap, "lf2: cannot \"%s\" (MUL 0..23, WAV 0..6, MOD 0..4, DST off or a word of the track's list, SPD FAD DEP -64..63, SPH 0..127)", p);
    return true;
  }
  char l[96];
  track_line(t, l, sizeof l);
  sniprintf(o, cap, "lf2: %s%s", l, lf2_capable() ? "" : g_link ? " (kept; this Rytm build has no LFO 2: nothing sent)" : " (kept; no Rytm link)");
  return true;
}

CORE_COLD int lf2_json(char* o, int cap) {
  int n = sniprintf(o, cap, "\"lf2\":{\"cap\":%d,\"kit\":%d,\"lk\":%d,\"gate\":%d,\"st\":{\"known\":%d,\"fl\":%d,\"run\":%d,\"why\":%d},\"refused\":%u,\"t\":[",
                    lf2_capable() ? 1 : 0, g_kit < 0 ? 0 : g_kit + 1, lfo::file_locked() ? 1 : 0, fxr_rytm_fx_stopped() ? 1 : 0, g_st_known ? 1 : 0,
                    g_st_known ? g_st.flags : 0, g_st_known ? g_st.mask : 0, g_st_known ? g_st.why : 0, (unsigned)g_stats.refused);
  for (int t = 0; t < kLf2Tracks && n > 0 && n < cap; ++t) {
    const int16_t* v = g_t[t].v;
    n += sniprintf(o + n, cap - n, "%s[%d,%d,%d,%d,%d,%d,%d,%d]", t ? "," : "", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
  }
  if (n > 0 && n < cap) n += sniprintf(o + n, cap - n, "],\"mach\":[");
  // a sound track's Rytm machine (-1 unknown): the web's DST list is that machine's (core/mod/lfo2_dst.json)
  for (int t = 0; t < 12 && n > 0 && n < cap; ++t) n += sniprintf(o + n, cap - n, "%s%d", t ? "," : "", ui::remote_track_rytm_machine(t));
  // the tracks on, each with its DST's name (the web's "LFO 2 active on T1 (VOL)")
  if (n > 0 && n < cap) n += sniprintf(o + n, cap - n, "],\"act\":[");
  bool first = true;
  for (int t = 0; t < kLf2Tracks && n > 0 && n < cap; ++t) {
    if (!lf2_on(t)) continue;
    char d[8];
    n += sniprintf(o + n, cap - n, "%s[%d,\"%s\"]", first ? "" : ",", t, lf2_dst_label(t, g_t[t].v[kL2Dst], d, sizeof d));
    first = false;
  }
  if (n > 0 && n < cap) n += sniprintf(o + n, cap - n, "]}");
  if (n <= 0 || n >= cap) {
    if (cap > 0) o[0] = 0;
    return 0;
  }
  return n;
}
CORE_COLD void lf2_cmd_source(Lf2Src s) { g_src = s <= kL2SrcWeb ? s : kL2SrcConsole; }
CORE_COLD void lf2_rows_changed(int kit, const Lf2Track* before, const Lf2Track* after, Lf2Src src, int from) {
  if (kit < 0 || kit > 127) return;
  for (int t = 0; t < kLf2Tracks; ++t)
    if (memcmp(&before[t], &after[t], sizeof after[t])) chg_other(kit, t, after[t], src, from);
}
CORE_COLD const Lf2Stats& lf2_stats() { return g_stats; }
CORE_COLD void lf2_reset() {
  for (Lf2Track& t : g_t) lf2_defaults(&t);
  g_kit = -1, g_proj[0] = 0, g_loaded = false;
  g_link = false, g_caps3 = 0;
  g_off_due = g_full_due = false, g_edit = g_rep = 0, g_walk = -1, g_walk_sent = false, g_t_walk = 0, g_t_walk_wait = 0, g_walk_waiting = false;
  g_any_sent = false, g_t_sent = 0, g_confirm = false, g_kit_sent = -1, g_tracks_sent = 0, g_t_active_sent = 0;
  for (uint32_t& w : g_kits_on) w = 0;
  for (int16_t& m : g_mach) m = -1;
  g_mach_due = false, g_t_mach = g_t_mach_first = 0, g_more_said = false;
  g_t_dst_log = 0, g_dst_logged = false;
  g_t_poll = g_t_ask = 0, g_asked = false;
  g_st = Lf2Status(), g_st_known = false, g_gate_was = false;
  g_t_refuse = 0, g_refuse_logged = false;
  g_t_bad_rep = 0, g_bad_rep_logged = false;
  g_t_drop = 0, g_drop_logged = false;
  g_rows_due = g_rows_said = false, g_t_rows_at = g_t_rows = g_rows_sig = 0;
  g_rows_had = -1, g_rows_next = g_rows_kit = -1, g_rows_load = false;
  g_chg_pend = g_chg_said = 0, g_src = kL2SrcConsole;
  for (uint32_t& x : g_t_chg) x = 0;
  g_t_burst = g_burst_drop = 0, g_burst_n = 0, g_burst_on = false;
  for (Lf2Track& t : g_def_tab) lf2_defaults(&t);
  g_def_mask = 0, g_def_proj[0] = 0, g_def_read = false;
  g_stats = Lf2Stats();
}

}  // namespace mod
}  // namespace core
#endif
