// core/mod/fx_switch.cpp - see fx_switch.h. Control side only, cold: the rules of when to ask the Rytm and when to send
// it a mode, on a link with caps3 bit 3 (with the gate, bit 4, or without it); the codec (rytm_fxrep.cpp) sends and
// reports.
#include "mod/fx_switch.h"

#if CORE_POLY
#include "hooks.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_param.h"
#include "mod/rytm_retgain.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

struct Sw {
  int known = -1, gate = 0;          // the Rytm's mode and gate as last answered on this link (-1: unknown)
  bool off_open = false;             // an OFF sent and not answered with its mode (or any 0) yet
  int off_mode = 0;
  int t_off_mode = -1;               // the mode of that send
  uint32_t t_off_last = 0;           // its last send
  bool arm_fail = false, sync_fail = false;
  bool sync_clock = false;           // the unknown state's give-up: from the first ask since the last answer
  uint32_t t_sync0 = 0;
  bool ask_open = false;             // a state ask of ours not answered yet (kept through a hello: one ask for two hellos)
  uint32_t t_ask = 0;
  bool retry_ask = false;            // an ask got no answer (or a malformed one): again kRetryMs after
  uint32_t t_retry = 0;
  bool need_ask = false;             // a mode send got no answer: ask, the answer decides
  bool ng_pend = false;              // (no gate) that mode send is unanswered; the ask's silence too ends it: state unknown
  bool check_ask = false;            // an unasked answer that differs from the last: asked once, its answer is the word
  bool arm_clock = false;            // the gate's give-up: from a 1's first send (or the answer, when no 1 was sent)
  uint32_t t_arm0 = 0;
  int gasks = 0;                     // the gate asks since the answer that showed the 1 with the gate not closed
  uint32_t t_gate0 = 0, t_gask = 0;
  bool rf_wait = false;              // a refusal: the 1 waits for the next stop
  bool prev_play = false;
  bool any_mode = false;
  uint32_t t_mode = 0;               // the last mode send (a 1 or a 2 from mode 0: at most one in kRetryMs)
  uint32_t t_req = 0;                // the last request of ours on 6D, any kind (each feeds the Rytm's self-clear count)
  // the machine's output (X4.4): AUDIBLE / RINGOUT / HOLD, judged from the confirmed state and the times below
  uint32_t t_ans = 0;                // the last answer taken (not a stale one): a sign of life
  uint32_t t_fed = 0;                // the send of the last request the Rytm answered (its self-clear count was fed then)
  bool ring = false;                 // RINGOUT: the Pi's timed tail after the first send of its OFF
  uint32_t ring_until = 0;
  bool hold_fail = false;            // G: HOLD's safety 0 went; the wish 1 counts as 0 until a word or a hello
  bool aud_seen = false;             // audible since the Rytm last confirmed this closed state: a lapse is HOLD, not ARMING
  bool hold_clock = false;
  uint32_t t_hold0 = 0;
  bool hold_said = false;            // 0.6.1: this HOLD's enter was logged (its exit is too)
  uint32_t t_hold_in = 0, t_hold_log = 0, hold_quiet = 0;   // its start; the last enter logged; enters not logged since
  uint32_t t_hold_win = 0, hold_win_n = 0, hold_win_quiet = 0;   // F9: the minute's start, its enters logged, not logged
  uint32_t t_rend = 0;               // the last tick the pair was to render (it keeps going for the fade's length after)
  bool x4_on = false;                // the machine's own last wish for the 4x (retgain_set is called only when it changes)
  bool stock_run = false;            // this ON began at stock gain (auto in usb=mirror): no 4x asked until it ends, leaving mirror included
  bool pub_render = false, pub_target = false;   // what core 3 last published for core 0
  uint32_t pub_until = 0, pub_ms = 0;
  uint8_t last_state = kSwNoLink;
  bool room = false;                 // X5: FX OFFLOAD is on now (fx_room; room_step), latched through a drop
  FxSwitchStats st{};
};
Sw s;
// the Pi's boot guards (kept through fx_switch_reset): the stock pair's memory is reserved, the 4x return gain goes with the machine
bool g_mem = true;
int g_x4 = 0;   // stockfx4x: 0 off, 1 strict (FX OFFLOAD refused in usb=mirror), 2 auto (4x unless usb=mirror)
volatile bool g_mirror = false;

CORE_COLD bool live() { return fxr_switch_link() && rp_on(); }
CORE_COLD bool usb_ok() { return !(g_x4 == 1 && g_mirror); }
CORE_COLD bool x4_active() { return g_x4 == 2 ? !g_mirror : g_x4 != 0; }   // the 4x return gain is wanted now
// ... for this ON: one that began at stock gain (auto in mirror) stays there: asking mid-ON would mute the return until 5C 01 and
// step the Pi's other USB audio by 12 dB. The next ON asks.
CORE_COLD bool x4_eff() { return x4_active() && !s.stock_run; }
CORE_COLD int wish() {
  const int w = fxr_wanted();
  if (w == kFxOn && !fxr_gate_capable()) return -1;   // FX OFFLOAD needs the gate: nothing at all on a link without it
  // no stock pair to play, or no 4x to play it at: nothing is started, and a Rytm already closed is opened again
  if (w == kFxOn && (!g_mem || !usb_ok())) return s.known == kFxOn ? kFxOff : -1;
  if (w == kFxOn && (s.arm_fail || s.sync_fail || s.hold_fail)) return kFxOff;
  if (w < 0 && s.sync_fail) return kFxOff;
  return w;
}
// the one sender, and the feed's clock: every well-formed request counts
CORE_COLD bool send(int cmd, uint32_t now) {
  if (!fxr_send(cmd)) return false;
  s.t_req = now;
  return true;
}
CORE_COLD void ask(uint32_t now) {
  if (s.ask_open && now - s.t_ask < kAnswerMs) return;
  if (!send(kFxState, now)) return;
  s.ask_open = true, s.t_ask = now, s.retry_ask = false, s.need_ask = s.check_ask = false, ++s.st.asks;
  if (s.known < 0 && !s.sync_clock) s.sync_clock = true, s.t_sync0 = now;
}
CORE_COLD void send_off(int mode, uint32_t now) {
  // an OFF goes again kRetryMs after its last send of the same kind (on a link without the gate any: a 0 each kRetryMs at most)
  if (s.t_off_last && (s.off_open || mode == s.t_off_mode || !fxr_gate_capable()) && now - s.t_off_last < kRetryMs) return;
  if (!send(mode, now)) return;
  if (s.off_open) ++s.st.offs_resent;
  else {
    s.off_open = true, s.off_mode = mode;
    // RINGOUT (2.4): the Pi's tail runs from this first send, whatever the answer does; only a Pi that is heard has one
    if (s.pub_target && (int32_t)(now - s.pub_until) < 0 && !s.ring) s.ring = true, s.ring_until = now + kOffTailMs, ++s.st.rings;
  }
  s.t_off_last = now, s.t_off_mode = mode, s.arm_clock = false, s.gasks = 0, ++s.st.modes;
}
CORE_COLD void send_on(int mode, uint32_t now, bool paced = true) {
  if (paced && s.any_mode && now - s.t_mode < kRetryMs) return;
  if (!send(mode, now)) return;
  s.any_mode = true, s.t_mode = now, s.gasks = 0, ++s.st.modes;
  if (mode == kFxOn && !s.arm_clock && fxr_gate_capable()) s.arm_clock = true, s.t_arm0 = now;
}
// the gate's asks after an accepted 1 whose gate has not closed yet
CORE_COLD void gate_asks(uint32_t now) {
  const uint32_t since = now - (s.gasks ? s.t_gask : s.t_gate0);
  if (since < (s.gasks < kGateFast ? kGateAskMs : kGateSlowMs)) return;
  if (s.ask_open && now - s.t_ask < kAnswerMs) return;
  if (!send(kFxState, now)) return;
  s.ask_open = true, s.t_ask = now, s.t_gask = now, s.check_ask = false, ++s.gasks, ++s.st.asks;
}

// the last sign of life from the Rytm: its last report on this link or its last answer (the later)
CORE_COLD uint32_t sign_ms(uint32_t now) {
  const uint32_t age = fxr_report_age_ms();
  const uint32_t t_rep = age == 0xFFFFFFFFu ? 0 : now - age;
  return age != 0xFFFFFFFFu && (int32_t)(t_rep - s.t_ans) > 0 ? t_rep : s.t_ans;
}

CORE_COLD void decide(uint32_t now) {
  if (!live()) return;
  // the give-ups: the gate not closed kArmTimeoutMs after the 1 (arm_fail); the state unknown kSyncMaxMs after the first
  // ask since the last answer (sync_fail). Each ends in the 0, sent at once
  if (s.arm_clock && now - s.t_arm0 >= kArmTimeoutMs && !(s.known == kFxOn && s.gate == kGateClosed)) {
    s.arm_clock = false, s.arm_fail = true, s.gasks = 0;
    log(CORE_STR("fx: the gate did not close in %u ms; the 0 goes"), (unsigned)kArmTimeoutMs);
    send_off(kFxOff, now);
  }
  if (s.known < 0 && s.sync_clock && now - s.t_sync0 >= kSyncMaxMs && !s.sync_fail && (fxr_wanted() >= 0 || kNoWishAsks)) {
    s.sync_fail = true;
    log(CORE_STR("fx: no answer in %u ms; the 0 goes"), (unsigned)kSyncMaxMs);
  }
  int w = wish();
  if (w < 0 && !kNoWishAsks && !s.off_open) return;   // no wish: nothing at all on 6D
  if (s.off_open) {   // the OFF again at its pace; no ask, no other mode until its answer
    send_off(s.off_mode, now);
    return;
  }
  if (s.known >= 0 && s.check_ask) return ask(now);   // an unasked answer said something new: asked to confirm it
  if (s.known < 0) {   // the state is unknown: ask (any transport state); after the give-up, the 0 (without the gate the
                       // Rytm's FX never stopped: the asks just end)
    if (s.sync_fail) return fxr_gate_capable() ? send_off(kFxOff, now) : void();
    if (s.retry_ask && now - s.t_retry < kRetryMs) return;
    return ask(now);
  }
  if (!fxr_gate_capable()) {   // the report without the gate: report only goes out as 1 (that Rytm's report only), 1
                               // never (wish()); the 1 only stopped and at most every kRetryMs, the 0 at once; after a
                               // refusal at the next stop; no answer: ask (no open OFF, no re-send each kRetryMs: its 0
                               // is no safety)
    const int m = w == kFxReportOnly ? kFxOn : w;
    if (m < 0 || m == s.known) return;
    if (s.need_ask) return ask(now);
    if (s.rf_wait || (m == kFxOn && fxr_rytm_playing(now))) return;
    if (m == kFxOff && fxr_outstanding() == kFxOff) return;   // not re-sent while out: its silence ends it (kFxEvNoAnswer)
    return send_on(m, now, m != kFxOff);
  }
  if (w < 0) w = s.known == kFxOn ? kFxOff : s.known;   // no wish, asking (kNoWishAsks): a closed Rytm is opened
  if (w == s.known) {
    if (w == kFxOn && s.gate != kGateClosed) {
      if (!s.arm_clock) s.arm_clock = true, s.t_arm0 = s.t_gate0;   // no 1 of ours: the clock runs from the answer
      gate_asks(now);
    } else if (w == kFxOn && (now - s.t_req >= kFeedAskMs || (now - sign_ms(now) >= kAskQuietMs && now - s.t_ask >= kRetryMs))) {
      ask(now);   // the feed: the Rytm closed for the wish 1 clears itself after kRytmSelfClearMs with no FX request; any
                  // transport. And (rev 3.3, M5; plan N9: on any link, reporting or not) no report or answer for kAskQuietMs: asked at once, the answer renews the output
    }
    return;
  }
  if (s.need_ask) return ask(now);   // a mode send nobody answered: the answer to an ask decides
  if (w == kFxOff || (w == kFxReportOnly && s.known == kFxOn)) return send_off(w, now);   // an OFF: at once, any transport
  if (fxr_rytm_playing(now) || s.rf_wait) return;   // a 1, or a 2 from mode 0: only while stopped
  send_on(w, now);
}


// ---- the machine's output (X4.4, x4-plan 2.4): AUDIBLE, RINGOUT, HOLD from the confirmed state and the times ----
// The Pi's stock return may be heard only (a) AUDIBLE: the Rytm has confirmed mode 1 with its gate closed on a link with the gate,
// no OFF is open, the 4x (if used) is settled, and the confirmation is fresh: min(last report or answer + kReportGapMs, the send
// of the last request the Rytm answered + kFeedLostMs); (b) RINGOUT: from the first send of our OFF for kOffTailMs. The pair renders
// from the first answer that says mode 1 until the ring-out's end (ARMING included), so its tank is warm when it is heard.
struct Out {
  bool render, target;
  uint32_t until;
};
CORE_COLD bool x4_settled() { return !x4_eff() || retgain_on() || retgain_state() == kRgUnsupported; }
CORE_COLD Out compute(uint32_t now) {
  Out o{false, false, 0};
  if (!live() || !fxr_gate_capable()) return o;
  if (s.ring && (int32_t)(now - s.ring_until) < 0) {   // the tail: sends live, heard until its end
    o.render = o.target = true, o.until = s.ring_until;
    return o;
  }
  if (s.known != kFxOn || s.off_open || !g_mem || wish() < 0) return o;
  o.render = true;
  if (s.gate != kGateClosed || !x4_settled() || s.t_fed == 0) return o;
  const uint32_t a = sign_ms(now) + kReportGapMs, b = s.t_fed + kFeedLostMs;
  o.until = (int32_t)(a - b) < 0 ? a : b;
  o.target = (int32_t)(now - o.until) < 0;
  return o;
}
CORE_COLD bool hold_candidate() {
  return live() && fxr_gate_capable() && !s.off_open && !s.ring && s.known == kFxOn && s.gate == kGateClosed && wish() == kFxOn;
}
CORE_COLD FxSwState state_of(uint32_t now, const Out& o) {
  if (!live()) return kSwNoLink;
  if (s.ring && (int32_t)(now - s.ring_until) < 0) return kSwRingout;
  if (s.known >= 0 && s.known == (fxr_gate_capable() ? kFxReportOnly : kFxOn) && !s.off_open) return kSwShadow;   // (confirmed report-only)
  if (s.known < 0) return kSwSync;
  if (s.known != kFxOn) return kSwStock;
  if (s.gate != kGateClosed || !o.render) return kSwArming;
  return o.target ? kSwAudible : s.aud_seen ? kSwHold : kSwArming;
}
// X5 (fx_room): the wish 1 that may go out (no give-up, the pair's memory, the usb mode) and no OFF open; then a known state
// decides (mode 1 with the gate closed on a link with the gate: on; anything else: off), an unknown one (a link loss, a hello
// before its answer) keeps the last value: the Rytm keeps its mode at a drop. After every event, in machine()
CORE_COLD void room_step() {
  const bool want = fxr_wanted() == kFxOn && g_mem && usb_ok() && !s.arm_fail && !s.sync_fail && !s.hold_fail;
  if (!want || s.off_open) s.room = false;
  else if (s.known >= 0) s.room = fxr_gate_capable() && s.known == kFxOn && s.gate == kGateClosed;
}
bool s_shadow_pub = false;   // (below: the shadow's)
// 0.6.1 (black box 2026-12-19: a sound drop could not be told from HOLD): HOLD's enter (the return fades out in kFadeMs: the
// Rytm's confirmation went stale) and exit, a line each; enters closer than kHoldLogGapMs to the last one logged are counted,
// not logged (their exits neither), and the next logged enter says how many
constexpr uint32_t kHoldLogGapMs = 500;
// F9: at most kHoldLogMax enters a minute; a minute with enters not logged ends with a line saying how many
CORE_COLD void hold_log(uint32_t now, FxSwState st) {
  if (now - s.t_hold_win >= 60000) {
    if (s.hold_win_quiet)
      log(CORE_STR("fx: %u HOLDs not logged in the last minute"), (unsigned)s.hold_win_quiet), s.hold_quiet = 0;
    s.t_hold_win = now, s.hold_win_n = 0, s.hold_win_quiet = 0;
  }
  const bool was = s.last_state == kSwHold, is = st == kSwHold;
  if (is && !was) {
    s.t_hold_in = now;
    if ((s.t_hold_log && now - s.t_hold_log < kHoldLogGapMs) || s.hold_win_n >= kHoldLogMax) {
      s.hold_said = false, ++s.hold_quiet, ++s.hold_win_quiet;
      return;
    }
    ++s.hold_win_n;
    const uint32_t seen = sign_ms(now);
    if (s.hold_quiet)
      log(CORE_STR("fx: HOLD: the confirmation is %u ms old, the Pi's return fades out (%u ms); %u HOLDs before not logged"),
          seen ? (unsigned)(now - seen) : 0u, (unsigned)kFadeMs, (unsigned)s.hold_quiet);
    else
      log(CORE_STR("fx: HOLD: the confirmation is %u ms old, the Pi's return fades out (%u ms)"), seen ? (unsigned)(now - seen) : 0u,
          (unsigned)kFadeMs);
    s.hold_win_quiet -= s.hold_quiet < s.hold_win_quiet ? s.hold_quiet : s.hold_win_quiet;   // (said on this line: not again)
    s.hold_said = true, s.t_hold_log = now | 1, s.hold_quiet = 0;
  } else if (!is && was && s.hold_said) {
    log(CORE_STR("fx: HOLD over after %u ms: %s"), (unsigned)(now - s.t_hold_in), fx_switch_state_name(st));
    s.hold_said = false;
  }
}
// the machine's step: after every decide. The ring-out's end, HOLD's clock and its safety 0 (G), the 4x gain, and the publish
CORE_COLD void machine(uint32_t now) {
  if (s.ring && (int32_t)(now - s.ring_until) >= 0) s.ring = false;   // E
  Out o = compute(now);
  if (o.target && !s.ring) s.aud_seen = true;
  else if (!hold_candidate()) s.aud_seen = false;
  if (s.aud_seen && !o.target && hold_candidate()) {   // HOLD: the Pi is silent, the Rytm may be closed: the safety 0 at kHoldMaxMs
    if (!s.hold_clock) s.hold_clock = true, s.t_hold0 = now;
    else if (now - s.t_hold0 >= kHoldMaxMs) {   // G
      s.hold_clock = false, s.hold_fail = true, s.aud_seen = false, ++s.st.holds;
      log(CORE_STR("fx: held %u ms with no answer; the 0 goes"), (unsigned)kHoldMaxMs);
      decide(now);
      o = compute(now);
    }
  } else {
    s.hold_clock = false;
  }
  if (g_x4) {   // the Rytm's returns at 4x while the pair renders (and from the 1's own tick, before its answer)
    const bool running = live() && fxr_gate_capable() && usb_ok() && (o.render || (s.arm_clock && wish() == kFxOn));
    if (!running) s.stock_run = false;
    else if (!x4_active()) s.stock_run = true;   // (auto in mirror: this ON runs at stock gain to its end)
    const bool want = running && x4_eff();
    if (want != s.x4_on) s.x4_on = want, retgain_set(want);   // (only on a change: the console's retgain=1 is not undone)
  }
  // the pair keeps rendering until core 0's fade has ended and the Pi's own latency is out: a kill before it cuts the tail short
  if (o.render) s.t_rend = now;
  else if (s.t_rend && now - s.t_rend < kFadeMs + kPiOutLagMs + 2) o.render = true;
  s.pub_render = o.render, s.pub_target = o.target, s.pub_until = o.until, s.pub_ms = now;
  room_step();
  const FxSwState st = state_of(now, o);
  hold_log(now, st);
  s.last_state = (uint8_t)st;   // (the state's name is on /status, scmode's fxState; not a log line a tick)
  if (FxOutListener l = fx_switch_out_listener()) l(o.render, o.target, o.until, now);
}

// the shadow: the wish 2 and the Rytm's confirmed report-only state, on a live link, no OFF open
CORE_COLD bool shadow_now() {
  if (!live() || s.off_open || fxr_wanted() != kFxReportOnly) return false;
  return fxr_gate_capable() ? s.known == kFxReportOnly : s.known == kFxOn;
}
uint32_t s_shadow_hold_until = 0;   // a hello while the shadow is up: it holds (the state unknown) until this ms, or the answer
CORE_COLD void publish_shadow() {
  bool on = shadow_now();
  if (!on && s_shadow_pub && s_shadow_hold_until != 0 && live() && !s.off_open && fxr_wanted() == kFxReportOnly && s.known < 0 &&
      (int32_t)(now_ms() - s_shadow_hold_until) < 0)
    on = true;   // (the hello's unknown state: the take's tails stay)
  if (s.known >= 0 || !live()) s_shadow_hold_until = 0;
  if (on == s_shadow_pub) return;
  s_shadow_pub = on;
  if (FxShadowListener l = fx_switch_shadow_listener()) l(on);
}

}  // namespace

CORE_COLD void fx_switch_event(const FxEvent& e) {
  const uint32_t now = e.t;
  switch (e.kind) {
    case kFxEvAnswer:
      if (s.off_open && e.mode == kFxOn) {   // composed before the OFF was taken: stale (the answer path lives)
        ++s.st.stale, s.sync_fail = false, s.sync_clock = false, s.ask_open = false;
        break;
      }
      s.t_ans = now;
      if (e.ours) s.t_fed = s.t_req;   // the Rytm answered our last request: its self-clear count was fed then
      if (e.mode == kFxOn && e.confirms) fxr_off_rearm();   // (a stale one above never re-arms the OFF's anchor)
      if (!e.ours && s.known >= 0 && (e.mode != s.known || e.gate != s.gate)) s.check_ask = true;
      else if (e.ours) s.check_ask = false;
      if (e.ours || e.cmd == kFxState) s.ask_open = false;
      s.retry_ask = s.need_ask = s.ng_pend = false;
      s.sync_clock = false, s.sync_fail = false;
      if (s.off_open && (e.mode == kFxOff || e.mode == s.off_mode)) s.off_open = false;
      if (e.mode == kFxOn && e.gate != kGateClosed && (s.known != kFxOn || s.gasks == 0)) s.t_gate0 = now;
      if (e.mode == kFxOn && e.gate == kGateClosed) s.arm_clock = false, s.gasks = 0;
      if (e.mode != kFxOn) s.gasks = 0;
      s.known = e.mode, s.gate = e.gate;
      break;
    case kFxEvRefused:
      s.rf_wait = true;
      if (e.cmd == kFxOn) s.arm_clock = false;   // the 1 was not taken: no gate to wait for (a new clock at its next send)
      break;
    case kFxEvNoAnswer:
      if (e.cmd == kFxState) {
        s.ask_open = false;
        if (s.ng_pend && s.known >= 0) {   // a link without the gate: the send and its ask both unanswered: the state is
                                           // unknown, and that state's clock ends the asks (nothing is sent after it)
          s.known = -1, s.gasks = 0, s.ng_pend = false;
          if (!s.sync_clock) s.sync_clock = true, s.t_sync0 = now;
        }
        if (s.known < 0) s.retry_ask = true, s.t_retry = now;
      } else if (e.cmd == kFxOn || e.cmd == kFxReportOnly || !fxr_gate_capable()) {
        s.need_ask = true;
        if (!fxr_gate_capable()) s.ng_pend = true;
      }
      break;
    case kFxEvMalformed:
      s.ask_open = false, s.known = -1, s.retry_ask = true, s.t_retry = now, s.gasks = 0;
      break;
    default:
      break;
  }
  decide(now);
  machine(now);
  publish_shadow();
}

CORE_COLD void fx_switch_after_hello() {
  // the state is unknown again; a hello clears the give-ups (it never restarts their clocks) and keeps an open OFF
  if (fxr_wanted() == kFxOn && !fxr_gate_capable())
    log(CORE_STR("fx: FX OFFLOAD needs a newer Rytm build (caps3 bit 4, the gate); nothing sent"));
  if (s_shadow_pub && s_shadow_hold_until == 0) s_shadow_hold_until = now_ms() + kShadowHoldMs;   // (one window: a Rytm that re-hellos and never answers does not extend it)
  s.known = -1, s.gasks = 0, s.arm_fail = s.sync_fail = s.hold_fail = false;
  if (!s.off_open) s.t_off_last = 0;   // (the Rytm is new to us: a 0 at once, the pace starts again; an open OFF keeps its pace)
  s.ring = false, s.t_fed = 0, s.aud_seen = s.hold_clock = false;   // (a re-hello: the tail and the fade go at once, nothing of the old link counts)
  if (!fxr_gate_capable()) s.sync_clock = false;   // (without the gate the clock guards nothing audible: a fresh set of asks)
  s.retry_ask = s.need_ask = s.check_ask = s.rf_wait = s.ng_pend = false;
  s.any_mode = false;   // (the pace of a 1's re-sends starts over: the wish goes in the answer's own call)
  decide(now_ms());
  machine(now_ms());
  publish_shadow();
}
CORE_COLD void fx_switch_link_lost() {
  s.known = -1, s.gasks = 0, s.retry_ask = s.need_ask = s.check_ask = s.rf_wait = s.ng_pend = false;
  s.ring = false, s.t_fed = 0, s.aud_seen = s.hold_clock = false;   // (output 0 at once; the 0 stays open)
  machine(now_ms());
  publish_shadow();
}
CORE_COLD void fx_switch_word(int mode) {
  (void)mode;   // (the wish itself is the codec's fxr_wanted)
  // the give-ups' flags clear; their clocks run on (a word never restarts or extends them: once the unknown state's has
  // run out, the next decide sets sync_fail again and the 0 goes, not an ask). An open 0 stays open
  s.arm_fail = s.sync_fail = s.hold_fail = s.ng_pend = false;
  if (!fxr_gate_capable()) s.sync_clock = false;   // (the same on a link without the gate as after a hello)
  decide(now_ms());
  machine(now_ms());
  publish_shadow();
}
CORE_COLD void fx_switch_tick(uint32_t ms) {
  fxr_tick(ms);
  const bool play = fxr_rytm_playing(ms);
  if (s.prev_play && !play) s.rf_wait = false;   // a stop: a refused 1 goes again
  s.prev_play = play;
  decide(ms);
  machine(ms);
  publish_shadow();
}
CORE_COLD int fx_switch_wish() { return wish(); }
// what core 0 sees of the last publish (sendfx_pi::Audible's rule): the target, not past its end, the publish fresh. (The shadow
// never plays: its return goes to the recorder's SFX channels only)
CORE_COLD uint8_t fx_switch_output() {
  const uint32_t now = now_ms();
  return s.pub_target && (int32_t)(now - s.pub_until) < 0 && now - s.pub_ms <= kCore3StaleMs ? 1 : 0;
}
CORE_COLD bool fx_switch_shadow() { return s_shadow_pub; }
CORE_COLD void fx_switch_config(bool mem, int x4) { g_mem = mem, g_x4 = x4 < 0 ? 0 : x4 > 2 ? 1 : x4; }   // above 2: strict, the old non-zero meaning
CORE_COLD void fx_switch_usb_mirror(bool mirror) { g_mirror = mirror; }
CORE_COLD const char* fx_switch_refusal() {
  if (!fxr_gate_capable()) return "needs a newer Rytm build (caps3 bit 4, the gate)";
  if (!g_mem) return "needs stockfx=1 (the stock pair's memory is not reserved)";
  if (!usb_ok()) return "needs usb not mirror (the 4x return gain cannot be set there)";
  return nullptr;
}
CORE_COLD bool fx_switch_render() { return s.pub_render; }
CORE_COLD bool fx_room() { return s.room; }
CORE_COLD void fx_room_clear() { s.room = false; }
CORE_COLD FxSwState fx_switch_state() {
  const uint32_t now = now_ms();
  return state_of(now, compute(now));
}
CORE_COLD const char* fx_switch_state_name(FxSwState st) {
  static const char* const k[] = {"nolink", "sync", "stock", "arming", "audible", "ringout", "hold", "shadow"};
  return k[st <= kSwShadow ? st : 0];
}
CORE_COLD const FxSwitchStats& fx_switch_stats() {
  s.st.known_mode = s.known, s.st.off_open = s.off_open, s.st.arm_fail = s.arm_fail, s.st.sync_fail = s.sync_fail, s.st.hold_fail = s.hold_fail;
  return s.st;
}
CORE_COLD void fx_switch_reset() {
  s = Sw();
  s_shadow_hold_until = 0;
  if (FxOutListener l = fx_switch_out_listener()) l(false, false, 0, 0);
  const bool was = s_shadow_pub;
  s_shadow_pub = false;
  if (was)
    if (FxShadowListener l = fx_switch_shadow_listener()) l(false);
}

}  // namespace mod
}  // namespace core
#endif
