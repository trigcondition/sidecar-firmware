// core/mod/rytm_fxrep.cpp - see rytm_fxrep.h. Control side only, cold. Integer printf only (sniprintf).
#include "mod/rytm_fxrep.h"

#if CORE_POLY
#include <string.h>

#include "hooks.h"
#include "mod/fx_switch.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "platform.h"
#include "seq/seq.h"

namespace core {
namespace mod {

namespace {

constexpr uint32_t kLogGapMs = 500;     // two report lines a second at most
constexpr uint32_t kBadLogMs = 1000;    // and one "malformed" line a second
constexpr uint32_t kRateMs = 1000;      // the report's rate line, once a second while reports come

FxReport g_last, g_logged;              // the last report taken; the last one logged (the line is on a change of that)
FxState g_state;
FxStats g_st;
bool g_known = false, g_state_known = false, g_refused = false, g_have_seq = false, g_have_logged = false;
bool g_first = true;                    // the next report is the first of a link: always logged
uint8_t g_seq = 0;
uint32_t g_t_last = 0, g_t_log = 0, g_t_bad = 0, g_t_state = 0;
int g_asked = -1;                       // the last command sent (-1: none), for the refusal's log line
bool g_badlog_any = false;
int g_caps3 = 0;                        // the hello's caps3 of this link (0: none, or the link is gone)
int g_want = -1;                        // the mode the console asked last (-1 none): kept through a project load and a link loss
bool g_confirmed = false;               // g_state is an answer of this link that confirms: the Rytm's own word
uint32_t g_t_conf = 0;                  // the last answer that confirmed
// the report's rate, a line a second (count, the shortest and longest interval, missed and malformed in that second)
uint32_t g_rate_t0 = 0, g_rate_n = 0, g_rate_min = 0, g_rate_max = 0, g_rate_missed = 0, g_rate_bad = 0;
bool g_rate_any = false;
FxRate g_rate;                          // the last full second's figures

// ---- a link with the report (caps3 bit 3; the gate, bit 4, or not): one command at a time, and the events ----
int g_cmd = -1;                         // the command out and not answered yet (-1 none): nothing else goes meanwhile
uint32_t g_t_cmd = 0;                   // its (last) send
bool g_mode_sent = false;               // a mode went out on this link
bool g_off_anchored = false;            // the first send of an OFF since the last confirmed mode 1 is g_t_off
uint32_t g_t_off = 0;
FxEvent g_ev;
FxEventCounts g_evn;

CORE_COLD uint16_t word(const uint8_t* p) { return (uint16_t)((p[0] & 0x7F) << 8 | (p[1] & 0x7F) << 1); }
CORE_COLD uint32_t c21(const uint8_t* p) { return (uint32_t)p[0] << 14 | (uint32_t)p[1] << 7 | p[2]; }
CORE_COLD bool seven_bit(const uint8_t* b, int n) {
  for (int i = 0; i < n; ++i)
    if (b[i] > 0x7F) return false;
  return true;
}
CORE_COLD void to_wire(int cmd) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpFx, (uint8_t)cmd, 0xF7};
  to_rytm(m, (int)sizeof m);
}
CORE_COLD void event(uint8_t kind, int cmd, const FxState* s, bool ours, int status = 0) {
  FxEvent e;
  e.kind = kind, e.cmd = (int8_t)cmd, e.ours = ours, e.status = (uint8_t)status, e.t = now_ms();
  e.mode = s ? s->mode : 0, e.gate = s ? s->gate : 0;
  g_ev = e;
  ++g_evn.n[kind < kFxEvKinds ? kind : 0];
}
// the black box: one line for each hello, ask, answer, send and no-answer on a link with the report
CORE_COLD const char* cmd_name(int c) {
  return c == kFxState ? "ask" : c == kFxOn ? "on" : c == kFxOff ? "off" : c == kFxReportOnly ? "report" : "none";
}

// ---- the link with the report ----
CORE_COLD bool switch_out_due(uint32_t now) {   // the command out has had its time
  return g_cmd >= 0 && now - g_t_cmd >= (g_cmd == kFxState ? kAnswerMs : kOutMs);
}
CORE_COLD void switch_reset() {
  g_cmd = -1, g_mode_sent = false;
}
// an answer on a link with the gate: ours when it answers the command out (an ask: any answer; a mode: that mode). An
// answer that is not ours and equals the confirmed one keeps the confirmation, at any age (it says the same thing); one
// that differs is the Rytm's word only while no mode was sent on this link (before that nothing it says can be stale)
CORE_COLD void switch_state(const FxState& s, bool ok, int n) {
  const uint32_t now = now_ms();
  if (!ok) {
    const int c = g_cmd;
    g_cmd = -1, g_confirmed = false;
    log(CORE_STR("fx: a malformed 2D 01 6D (%d bytes)"), n);
    event(kFxEvMalformed, c, nullptr, c >= 0);
    fx_switch_event(g_ev);
    return;
  }
  const bool ours = g_cmd >= 0 && (g_cmd == kFxState || s.mode == g_cmd);
  const int c = ours ? g_cmd : -1;
  const bool same = g_state_known && s.mode == g_state.mode && s.gate == g_state.gate;
  // a copy of the last answer (counters and all) within kDupMs with nothing out is the same answer delivered twice: no event
  const bool copy = !ours && g_confirmed && g_state_known && now - g_t_state < kDupMs && same && s.status == g_state.status && s.n == g_state.n &&
                    !memcmp(s.c, g_state.c, sizeof s.c) && !memcmp(s.g, g_state.g, sizeof s.g);
  if (copy) return;
  if (ours) g_cmd = -1, g_confirmed = true, g_t_conf = now;
  else if (!g_mode_sent) g_confirmed = true, g_t_conf = now;
  else if (!(same && g_confirmed)) g_confirmed = false;
  g_state = s, g_state_known = true, g_refused = false, g_t_state = now;
  log(CORE_STR("fx: answer %s gate %u (%s%s)"), s.mode == kFxReportOnly ? "report" : s.mode ? "on" : "off", (unsigned)s.gate,
      ours ? "to " : "unasked", ours ? cmd_name(c) : "");
  event(kFxEvAnswer, c, &s, ours);
  g_ev.confirms = ours || !g_mode_sent;
  fx_switch_event(g_ev);
}
// a link without the report: an answer is decoded and kept for the console's line, nothing more (nothing is sent there)
CORE_COLD void plain_state(const FxState& s, bool ok, int n) {
  if (!ok) {
    log(CORE_STR("fx: a malformed 2D 01 6D (%d bytes)"), n);
    return;
  }
  g_state = s, g_state_known = true, g_refused = false, g_t_state = now_ms();
}
CORE_COLD void switch_ack(int status) {
  const int c = g_cmd;
  g_cmd = -1;
  if (status) g_refused = true;
  event(kFxEvRefused, c, nullptr, c >= 0, status);
  if (status) fx_switch_event(g_ev);
}

// a stop seen on the transport and the report: the Rytm refuses on, off and report only while its transport plays or is
// paused (paused counts as playing: the pattern is still there). Its own report says so while it comes (a flag, each second
// with the mode on); the Pi's mirror of the transport is the other word
CORE_COLD bool playing_now(uint32_t ms) {
  if (seq::transport_now() != seq::kStop) return true;
  return g_known && (g_last.flags & 1) && ms - g_t_last < kHeldMs;
}
// a knob value and the delay time as two decimals of a note step (the word is 1/256 of one)
CORE_COLD bool changed(const FxReport& a, const FxReport& b) {
  if (a.flags != b.flags || a.lev != b.lev || a.tempo / 12 != b.tempo / 12) return true;
  for (int i = 0; i < kFxWords; ++i)
    if (a.fx[i] != b.fx[i]) return true;
  for (int t = 0; t < kFxTracks; ++t)
    if (a.tr[t].del != b.tr[t].del || a.tr[t].rev != b.tr[t].rev || a.tr[t].pan != b.tr[t].pan) return true;
  return false;
}
CORE_COLD bool sends_changed(const FxReport& a, const FxReport& b) {
  for (int t = 0; t < kFxTracks; ++t)
    if (a.tr[t].del != b.tr[t].del || a.tr[t].rev != b.tr[t].rev || a.tr[t].pan != b.tr[t].pan) return true;
  return false;
}
// the rate line's second: closed when a second has passed since it began (at a report, or at the tick)
CORE_COLD void rate_close(uint32_t now) {
  if (!g_rate_any || now - g_rate_t0 < kRateMs) return;
  g_rate.reports = g_rate_n, g_rate.min_ms = g_rate_min == 0xFFFFFFFFu ? 0 : g_rate_min, g_rate.max_ms = g_rate_max;
  g_rate.missed = g_rate_missed;
  g_rate.malformed = g_rate_bad, g_rate.seconds += 1;
  char l[120];
  fxr_rate_line(l, sizeof l);
  log(CORE_STR("%s"), l);
  g_rate_any = false, g_rate_n = g_rate_min = g_rate_max = g_rate_missed = g_rate_bad = 0;
}
CORE_COLD void rate_open(uint32_t now) {
  if (!g_rate_any) g_rate_any = true, g_rate_t0 = now, g_rate_min = 0xFFFFFFFFu;
}

}  // namespace

CORE_COLD bool fxr_decode(const uint8_t* b, int n, FxReport* out) {
  if (n < kFxBytes || b[0] != kFxVer || !seven_bit(b, n)) return false;
  FxReport r;
  r.seq = b[1], r.flags = b[2], r.tempo = c21(b + 3);
  if (r.tempo == 0) return false;
  for (int i = 0; i < kFxWords; ++i) r.fx[i] = word(b + 6 + 2 * i);
  r.lev = word(b + 42);
  for (int t = 0; t < kFxTracks; ++t) {
    const uint8_t* p = b + 44 + 6 * t;
    r.tr[t].del = word(p), r.tr[t].rev = word(p + 2), r.tr[t].pan = word(p + 4);
  }
  *out = r;
  return true;
}

CORE_COLD bool fxr_decode_state(const uint8_t* b, int n, FxState* out, bool gate) {
  if (n < 3 + 3 * kFxCounters || !seven_bit(b, n) || b[1] > (gate ? kFxReportOnly : kFxOn) || (gate && b[2] > kGateFlushing))
    return false;
  FxState s;
  s.status = b[0], s.mode = b[1], s.gate = b[2];
  s.n = (n - 3) / 3;
  s.ng = s.n - kFxCounters < 0 ? 0 : s.n - kFxCounters > kFxGateCounters ? kFxGateCounters : s.n - kFxCounters;
  for (int i = 0; i < kFxGateCounters; ++i) s.g[i] = i < s.ng ? c21(b + 3 + 3 * (kFxCounters + i)) : 0;
  for (int i = 0; i < kFxCounters; ++i) s.c[i] = c21(b + 3 + 3 * i);
  *out = s;
  return true;
}

CORE_COLD void fxr_report(const uint8_t* b, int n) {
  FxReport r;
  uint32_t now = now_ms();
  rate_close(now);
  if (!fxr_decode(b, n, &r)) {
    ++g_st.bad;
    rate_open(now), ++g_rate_bad;
    if (!g_badlog_any || now - g_t_bad >= kBadLogMs) {
      g_badlog_any = true, g_t_bad = now;
      log(CORE_STR("fx: a malformed 2D 01 6E (%d bytes)"), n);
    }
    return;
  }
  if (g_have_seq) {   // the sequence counts the reports the Rytm sent: a gap is reports lost, a repeat is none
    uint32_t d = (uint32_t)(r.seq - g_seq) & 0x7F;
    if (d > 1) g_st.missed += d - 1, g_rate_missed += d - 1;
  }
  if (g_known && g_rate_any) {   // the interval since the last report, within this second
    const uint32_t gap = now - g_t_last;
    if (gap < g_rate_min) g_rate_min = gap;
    if (gap > g_rate_max) g_rate_max = gap;
  }
  rate_open(now), ++g_rate_n;
  g_seq = r.seq, g_have_seq = true;
  g_last = r, g_known = true, g_t_last = now;
  ++g_st.reports;
  if (fxr_listener()) fxr_listener()(r);
  bool first = g_first || !g_have_logged;
  if (!first && now - g_t_log < kLogGapMs) return;
  if (!first && !changed(r, g_logged)) return;
  char l[200];
  fxr_line(l, sizeof l);
  log(CORE_STR("%s"), l);
  if (first || sends_changed(r, g_logged)) {
    fxr_sends_line(l, sizeof l);
    log(CORE_STR("%s"), l);
  }
  g_logged = r, g_have_logged = true, g_first = false, g_t_log = now;
  ++g_st.lines;
}

CORE_COLD void fxr_state(const uint8_t* b, int n) {
  FxState s;
  const bool ok = fxr_decode_state(b, n, &s, fxr_gate_capable());
  if (fxr_switch_link()) switch_state(s, ok, n);
  else plain_state(s, ok, n);
  if (!ok) return;
  ++g_st.states;
  char l[256];
  int n2 = fxr_state_line(l, sizeof l);
  // the log's line is 199 characters: the appended counters go on a line of their own when the whole is longer
  char* gc = n2 > 195 ? strstr(l, " closes ") : nullptr;
  if (gc) {
    log(CORE_STR("%.*s"), (int)(gc - l), l);
    log(CORE_STR("fx:%s"), gc);
  } else {
    log(CORE_STR("%s"), l);
  }
}

CORE_COLD void fxr_ack(int status) {
  const int asked = fxr_switch_link() ? g_cmd : g_asked;
  if (fxr_switch_link()) switch_ack(status);
  else if (status) g_refused = true;
  if (!status) return;
  log(CORE_STR("fx: the Rytm refused fx %d (%d): %s"), asked, status,
      status == 2 ? "the transport is running" : status == 1 ? "a request its firmware does not take" : "not now");
}

// a new link: the sequence's count and the log's first line start over; what the Rytm last answered is the old link's
// (a hello resets nothing on the Rytm, but it may have cleared itself meanwhile): asked again before anything is sent
CORE_COLD void fxr_hello(int caps3) {
  g_have_seq = false, g_first = true;
  g_caps3 = caps3, g_confirmed = false;
  switch_reset();
  event(kFxEvHello, -1, nullptr, false);
  if (fxr_switch_link()) log(CORE_STR("fx: hello caps3 %d"), caps3), fx_switch_after_hello();
  if (!fxr_gate_capable()) fx_room_clear();   // X5: a Rytm without the gate never answers (1, closed): no room
}
// its USB gone: the wanted mode stays (the Rytm keeps its gate closed through a drop), the capability and the answer go
CORE_COLD void fxr_link_lost() {
  const bool sw = fxr_switch_link();
  g_have_seq = false, g_first = true;
  g_caps3 = 0, g_confirmed = false;
  switch_reset();
  event(kFxEvLinkLost, -1, nullptr, false);
  if (sw) log(CORE_STR("fx: link lost")), fx_switch_link_lost();
  if (fxr_link_listener()) fxr_link_listener()();
}

CORE_COLD bool fxr_send(int cmd) {
  if (!fxr_switch_link() || !rp_on() || cmd < 0 || cmd == 3 || cmd > kFxState) return false;
  if (cmd == kFxReportOnly && !fxr_gate_capable()) return false;   // a Rytm without the gate calls 2 malformed
  const uint32_t now = now_ms();
  if (g_cmd >= 0 && !switch_out_due(now)) {
    // the one exception to one at a time: an open OFF sent again kRetryMs after its last send (a repeated OFF changes nothing
    // on the Rytm, and an accepted one is answered unasked)
    const bool off = cmd == kFxOff || (cmd == kFxReportOnly && g_cmd == kFxReportOnly);
    // and (X4.4) a 0 behind a state ask at once: the Rytm takes the later of two requests in one UI tick, so the 0 stands, and an
    // OFF must not wait out an ask's kAnswerMs (the ring-out's anchor, HOLD's safety 0). The late answer to the ask is stale
    const bool over_ask = cmd == kFxOff && g_cmd == kFxState && fxr_gate_capable();
    if (!over_ask && !(off && cmd == g_cmd && now - g_t_cmd >= kRetryMs)) return false;
  }
  const bool off = cmd == kFxOff || (cmd == kFxReportOnly && g_state_known && g_state.mode == kFxOn);
  if (off && !g_off_anchored) g_off_anchored = true, g_t_off = now;
  if (cmd != kFxState) g_mode_sent = true;
  to_wire(cmd);
  g_cmd = cmd, g_t_cmd = now, g_asked = cmd;
  event(kFxEvSent, cmd, nullptr, true);
  log(CORE_STR("fx: send %s"), cmd_name(cmd));
  return true;
}
CORE_COLD bool fxr_sender_free() { return fxr_switch_link() && rp_on() && (g_cmd < 0 || switch_out_due(now_ms())); }
CORE_COLD int fxr_outstanding() { return g_cmd; }
CORE_COLD void fxr_off_rearm() { g_off_anchored = false; }
CORE_COLD bool fxr_off_anchor(uint32_t* t) {
  if (g_off_anchored && t) *t = g_t_off;
  return g_off_anchored;
}
CORE_COLD const FxEvent& fxr_last_event() { return g_ev; }
CORE_COLD const FxEventCounts& fxr_event_counts() { return g_evn; }
CORE_COLD bool fxr_switch_link() { return (g_caps3 & kFxCapsBit) != 0; }
CORE_COLD bool fxr_rytm_playing(uint32_t ms) { return playing_now(ms); }

CORE_COLD int fxr_line(char* b, int cap) {
  if (!g_known) return sniprintf(b, cap, "fx: unknown%s%s", g_refused ? " refused" : "", !rp_on() ? " nolink" : "");
  const FxReport& r = g_last;
  uint32_t t = (uint32_t)r.fx[0] * 100u / 256u, bpm = r.tempo / 12;
  static const char* const nm[kFxWords] = {"TIM", "X", "WID", "FDB", "DHPF", "DLPF", "DREV", "DVOL", "DOV", "DROUTE",
                                           "PRE", "RDEC", "RFRQ", "GAI", "RHPF", "RLPF", "RVOL", "RROUTE"};
  int n = sniprintf(b, cap, "fx: #%u %u.%ubpm TIM %u.%02u", (unsigned)r.seq, (unsigned)(bpm / 10), (unsigned)(bpm % 10),
                    (unsigned)(t / 100), (unsigned)(t % 100));
  for (int i = 1; i < kFxWords && n < cap; ++i) n += sniprintf(b + n, cap - n, " %s %u", nm[i], (unsigned)(r.fx[i] >> 8));
  if (n < cap) n += sniprintf(b + n, cap - n, " LEV %u play %u%s", (unsigned)(r.lev >> 8), (unsigned)(r.flags & 1),
                              g_refused ? " refused" : "");
  return n;
}

CORE_COLD int fxr_sends_line(char* b, int cap) {
  if (!g_known) return sniprintf(b, cap, "fx: sends unknown");
  int n = sniprintf(b, cap, "fx: sends");
  for (int t = 0; t < kFxTracks && n < cap; ++t)
    n += sniprintf(b + n, cap - n, " T%d d%u r%u p%u", t + 1, (unsigned)(g_last.tr[t].del >> 8), (unsigned)(g_last.tr[t].rev >> 8),
                   (unsigned)(g_last.tr[t].pan >> 8));
  return n;
}

CORE_COLD int fxr_state_line(char* b, int cap) {
  if (!g_state_known) return sniprintf(b, cap, "fx: state unknown");
  const FxState& s = g_state;
  uint32_t age = g_known ? now_ms() - g_t_last : 0;
  int n = sniprintf(b, cap, "fx: %s gate %u ons %u offs %u refused %u quiet %u sent %u deferred %u missed %u age %ums [%s]",
                    s.mode == kFxReportOnly ? "report" : s.mode ? "on" : "off", (unsigned)s.gate, (unsigned)s.c[0],
                    (unsigned)s.c[1], (unsigned)s.c[2], (unsigned)s.c[3], (unsigned)s.c[4], (unsigned)s.c[5],
                    (unsigned)g_st.missed, (unsigned)age,
                    s.gate == kGateClosed ? "closed" : s.gate == kGateFlushing ? "flushing" : "open");
  if (s.ng && n < cap)
    n += sniprintf(b + n, cap - n, " closes %u opens %u settled %u capped %u qplay %u mismatch %u", (unsigned)s.g[0],
                   (unsigned)s.g[1], (unsigned)s.g[2], (unsigned)s.g[3], (unsigned)s.g[4], (unsigned)s.g[5]);
  return n;
}

CORE_COLD int fxr_rate_line(char* b, int cap) {
  return sniprintf(b, cap, "fx: rate %u/s min %ums max %ums missed %u malformed %u", (unsigned)g_rate.reports,
                   (unsigned)g_rate.min_ms, (unsigned)g_rate.max_ms, (unsigned)g_rate.missed, (unsigned)g_rate.malformed);
}
CORE_COLD const FxRate& fxr_rate() { return g_rate; }

CORE_COLD bool fxr_command(const char* p, char* out, int cap) {
  if (strncmp(p, "fx", 2) != 0 || (p[2] && p[2] != '=')) return false;
  if (cap <= 0) return true;
  out[0] = 0;
  const char* a = p[2] ? p + 3 : "";
  int cmd = !*a ? -1 : !strcmp(a, "on") ? kFxOn : !strcmp(a, "off") ? kFxOff : !strcmp(a, "state") ? kFxState
            : !strcmp(a, "report") ? kFxReportOnly : -2;
  if (cmd == -2) {
    sniprintf(out, cap, "fx | fx=on | fx=off | fx=state | fx=report");
    return true;
  }
  if (cmd >= 0) {
    if (!rp_on()) {
      sniprintf(out, cap, "fx: no Rytm link");
      return true;
    }
    if (!fxr_switch_link()) {   // a build without the report takes no 6D at all
      sniprintf(out, cap, "fx: this Rytm build has no FX report (caps3 bit 3); nothing sent");
      return true;
    }
    if (cmd == kFxState && !fxr_sender_free()) {   // one command at a time (docs/HELLO-OPS.md): ON + STATE together would fold
      sniprintf(out, cap, "fx: waiting for the Rytm's answer to the last command; one at a time");
      return true;
    }
    if (cmd == kFxOn) {   // never stop the Rytm's FX where it cannot, or where the Pi has nothing to play them with
      if (const char* why = fx_switch_refusal()) {
        sniprintf(out, cap, "fx: FX OFFLOAD %s; nothing sent", why);
        return true;
      }
    }
    // the wish (fx_switch.h decides what goes and when; report goes out as 1 on a link without the gate); fx=state is
    // the tester's own ask, sent as it is
    if (cmd == kFxState) {
      fxr_send(kFxState);
      sniprintf(out, cap, "fx: asked (state); the Rytm's answer comes as an fx: line");
      return true;
    }
    g_want = cmd;
    const uint32_t before = g_evn.n[kFxEvSent];
    fx_switch_word(cmd);
    const bool went = g_evn.n[kFxEvSent] != before;
    const int c = g_ev.cmd;
    if (went && c == kFxState) sniprintf(out, cap, "fx: %s wanted; the Rytm's state is asked first", a);
    else if (went && (c == cmd || (cmd == kFxReportOnly && c == kFxOn && !fxr_gate_capable())))
      sniprintf(out, cap, "fx: asked (%s); the Rytm's answer comes as an fx: line", a);
    else if (went) sniprintf(out, cap, "fx: %s wanted; sent %s first", a, cmd_name(c));
    else if (fxr_rytm_playing(now_ms()) && (cmd == kFxOn || cmd == kFxReportOnly))
      sniprintf(out, cap, "fx: not while the transport plays or is paused; %s is kept and sent when it stops", a);
    else sniprintf(out, cap, "fx: %s wanted; sent when the Rytm's state allows", a);
    return true;
  }
  fxr_line(out, cap);
  return true;
}

CORE_COLD bool fxr_gate_capable() { return (g_caps3 & kFxGateCapsBit) != 0; }
CORE_COLD bool fxr_rytm_fx_stopped() {
  return fxr_gate_capable() && g_confirmed && g_state_known && g_state.mode == kFxOn && g_state.gate == kGateClosed;
}
CORE_COLD int fxr_wanted() { return g_want; }
// the project's FX OFFLOAD bit (scmode): the wish 1 / 0 as the console's word, silent. Kept through a project load and a link loss
CORE_COLD void fxr_set_wish(int mode) {
  if (mode < 0 || mode > kFxReportOnly) return;
  g_want = mode;
  if (mode == kFxOn && fxr_switch_link())
    if (const char* r = fx_switch_refusal()) log(CORE_STR("fx: the project wants FX OFFLOAD but it %s; nothing sent"), r);
  fx_switch_word(mode);
}
CORE_COLD uint32_t fxr_report_age_ms() { return g_have_seq ? now_ms() - g_t_last : 0xFFFFFFFFu; }
CORE_COLD uint32_t fxr_confirm_age_ms() { return g_confirmed && g_state_known ? now_ms() - g_t_conf : 0xFFFFFFFFu; }

// the timer: on a link with the report the command out that has had its time is forgotten (the event N)
CORE_COLD void fxr_tick(uint32_t ms) {
  rate_close(ms);
  if (fxr_switch_link() && switch_out_due(ms)) {
    const int c = g_cmd;
    g_cmd = -1;
    log(CORE_STR("fx: no answer to %s"), cmd_name(c));
    event(kFxEvNoAnswer, c, nullptr, true);
    fx_switch_event(g_ev);
  }
}
CORE_COLD bool fxr_known() { return g_known; }
CORE_COLD bool fxr_refused() { return g_refused; }
CORE_COLD const FxReport& fxr_last() { return g_last; }
CORE_COLD const FxState& fxr_state_last() { return g_state; }
CORE_COLD const FxStats& fxr_stats() { return g_st; }
CORE_COLD void fxr_reset() {
  g_last = g_logged = FxReport();
  g_state = FxState();
  g_st = FxStats();
  g_known = g_state_known = g_refused = g_have_seq = g_have_logged = g_badlog_any = false;
  g_first = true;
  g_seq = 0;
  g_t_last = g_t_log = g_t_bad = g_t_state = 0;
  g_asked = -1;
  g_caps3 = 0, g_want = -1, g_confirmed = false, g_t_conf = 0;
  switch_reset();
  g_off_anchored = false, g_t_off = 0;
  g_ev = FxEvent(), g_evn = FxEventCounts();
  g_rate = FxRate(), g_rate_any = false, g_rate_n = g_rate_min = g_rate_max = g_rate_missed = g_rate_bad = 0;
  fx_switch_reset();
}

}  // namespace mod
}  // namespace core
#endif
