// core/mod/fx_switch.h - FX OFFLOAD's switch on the Pi: the Pi's own delay and reverb may be heard only while the Rytm
// has confirmed that its own are stopped (mode 1 with the gate closed, on a link with caps3 bit 4), and for a timed tail
// after the Pi's own OFF. The constants of the switch, one place for the codec (rytm_fxrep.h: the decode, the one sender
// on op 6D and its events) and for the decider below; the static_asserts are the sums the timing rests on.
//
// The decider (fx_switch.cpp) is the one place that says when to ask the Rytm and when to send it a mode; the codec only
// sends what it is told, one command at a time, and reports what came back as events. Here it holds the part of the
// switch that runs before anything is audible: a hello's ask (in any transport state), the wish sent again within the
// rules below, the gate asks after an accepted 1, the feed, the open OFF re-sent, the give-ups that end in the 0. The
// output to the stock return (fx_switch_output, X4.4) is the machine: 1 while AUDIBLE or in the ring-out after an OFF, else 0.
//
// The rules (a link with caps3 bit 3; without bit 4, the gate, the changes are listed in rytm_fxrep.h's wanted mode):
// - the wish: the console's fx=on / off / report (fx_switch_word). None from boot until the first word; with none the
//   Pi sends nothing on 6D at all (kNoWishAsks, below). A wish 1 counts as 0 after a give-up: arm_fail until the next
//   word or hello, sync_fail until then or the next answer.
// - unknown state (after a hello, a malformed answer): ask, in any transport state, again kRetryMs after an ask that got
//   no answer; kSyncMaxMs after the first ask since the last answer with still no answer: the 0 instead (sync_fail). A
//   word, a hello or a link loss does not restart that clock: a word or a hello clears sync_fail, and while the clock
//   has run out it is set again at once (the 0 again, no ask) until an answer ends the clock.
// - known state, the wish differs: a 0 (and a 2 from mode 1) at once in any transport state; a 1 (and a 2 from mode 0)
//   only while stopped, after a refusal again at the next stop, at most every kRetryMs; a mode send with no answer:
//   ask, the answer decides. An unasked answer that differs from the last one: asked once, the answer to the ask decides.
// - one command at a time (the codec's sender): an ask waits kAnswerMs, a mode kOutMs; the 0 of a give-up waits for it.
// - a link without the gate: a mode send is not repeated for ever. The 0 goes once (not again while it is out), a 1 at most
//   every kRetryMs; when the send and then the ask after it both get no answer the state is unknown, and that state's clock
//   (kSyncMaxMs) ends the asks, with nothing sent after. A word or a hello clears it and starts over.
// - an OFF (a 0, or a 2 from mode 1) is open from its first send until the Rytm answers that mode (any 0 too): while
//   open it is re-sent kRetryMs after the last, nothing is asked, every answer with mode 1 is stale (ignored, counted),
//   and a wish 1 waits for the OFF's answer.
// - an accepted 1 whose gate has not closed yet: asked again kGateAskMs after the answer, kGateFast times, then every
//   kGateSlowMs, until the gate closes or kArmTimeoutMs after the 1's first send (or after the answer, when this side
//   sent no 1): then arm_fail and the 0 at once. A new give-up clock starts only at a new 1's first send.
// - the feed: the wish 1 and the Rytm's answer mode 1 with the gate closed: a state ask kFeedAskMs after the last request
//   of ours on 6D, in any transport state, so the Rytm never clears itself (kRytmSelfClearMs). It goes through the one
//   sender like any ask and touches no give-up's clock; none with an OFF open, with any other wish or none, or without
//   the gate (wish()).
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

// ---- the constants (milliseconds unless named otherwise) ----
constexpr uint32_t kAnswerMs = 500;          // the wait for an answer to a state ask before the next command
constexpr uint32_t kOutMs = 2000;            // an unanswered mode send is forgotten; nothing else goes on 6D meanwhile
constexpr uint32_t kRetryMs = 1000;          // the next try of a refused or unanswered command; an open OFF's re-send
constexpr uint32_t kGateAskMs = 60;          // after an accepted 1: the gate asked again at this gap, kGateFast times,
constexpr int kGateFast = 5;
constexpr uint32_t kGateSlowMs = 1000;       // then at this one, until the gate closes or kArmTimeoutMs
constexpr uint32_t kHeldMs = 3000;           // a report with the play bit is "the Rytm plays" this long
constexpr uint32_t kDupMs = 100;             // a copy of the last answer this soon after it (nothing out) is no new event
constexpr uint32_t kFeedAskMs = 2000;        // the feed: a state ask at least this often while the Rytm may be in mode 1
constexpr uint32_t kFeedLostMs = 7000;       // no ask answered this long while audible: hold (fade out, ask)
constexpr uint32_t kHoldMaxMs = 10000;       // held with no answer this long: the safety 0
constexpr uint32_t kSyncMaxMs = 4000;        // unknown state with a wish, no answer this long after the first ask: the 0
constexpr uint32_t kReportGapMs = 1500;      // no report or answer this long while audible: hold (no safety rests on it)
constexpr uint32_t kAskQuietMs = 1100;       // audible with no report this long: ask at once (under kReportGapMs by 400 ms: a slow answer still lands in time; over the 1000 ms report beat)
constexpr uint32_t kCore3StaleMs = 1500;     // the output core's watchdog on the control core's publish
constexpr uint32_t kHoldLogMax = 6;          // 0.6.1 F9: HOLD enters logged a minute at most (their exits too); the rest a summary
constexpr uint32_t kFadeMs = 10;             // every fade of the stock return
constexpr uint32_t kOffTailMs = 1900;        // the Pi's tail after the first send of its OFF
constexpr uint32_t kArmTimeoutMs = 4000;     // the longest wait for the gate after a 1 (and for the return gain's answer)
constexpr uint32_t kPiOutLagFrames = 226;    // a Pi sample sent -> MAIN
constexpr uint32_t kPiOutLagMs = (kPiOutLagFrames * 1000 + 47999) / 48000;   // in ms rounded up: 5
constexpr uint32_t kMsgLagMaxMs = 10;        // the longest message transit assumed
constexpr uint32_t kReportRampFrames = 2400; // the report's gain ramps
constexpr uint32_t kRytmFlushMinMs = 2000;   // the Rytm's flush after an OFF: at least (its FXG_FLUSH_MIN) ...
constexpr uint32_t kRytmFlushMaxMs = 4000;   // ... and at most twice that
constexpr uint32_t kRytmTickMs = 50;         // the Rytm's UI tick (nominal)
constexpr uint32_t kRytmSelfClearMs = 10000; // the Rytm clears mode 1 itself after this long without an FX request

static_assert(kPiOutLagMs == 5, "226 frames at 48 kHz rounded up");
static_assert(kOffTailMs + kFadeMs + kPiOutLagMs < kRytmFlushMinMs, "the Pi's tail ends before the Rytm's flush");
static_assert(4 * kFeedAskMs < kRytmSelfClearMs, "four feed asks inside the Rytm's self-clear count");
static_assert(kFeedLostMs > 3 * kFeedAskMs + kAnswerMs, "three feed asks and an answer before the fade");
static_assert(kFeedLostMs + kFadeMs + kPiOutLagMs < kRytmSelfClearMs - kRytmTickMs + kRytmFlushMinMs,
              "the Pi silent before a self-clear's stock FX come back");
static_assert(kArmTimeoutMs > 3000, "longer than the return gain's 3 s to 'unsupported'");
static_assert(kReportGapMs <= 5000, "the report gap's ceiling");
static_assert(kSyncMaxMs > 3 * kRetryMs, "three asks fit before the give-up");
static_assert(kAskQuietMs < kReportGapMs, "the quiet ask goes before the report gap");
static_assert(kReportGapMs - kAskQuietMs >= 400 && kAskQuietMs > 1000, "an answer up to 400 ms late still renews; the 1000 ms report beat does not ask");

// The state with no wish (from boot until the first word). false: stay quiet, nothing on 6D, so a Rytm left closed by a
// rebooted Pi clears itself (its stock FX back within 14.1 s at most). true: ask at the hello and send the 0 at once when
// the Rytm says mode 1 (sooner, but it undoes the project's own state). The one switch between the two.
constexpr bool kNoWishAsks = false;

// ---- the decider ----
struct FxEvent;
// The shadow (x4-plan 2.4 SHADOW, 2.6): the wish 2 (fx=report) confirmed by the Rytm: mode 2 on a link with the gate, mode 1 (report
// only there) on one without it, no OFF open. The Pi renders the stock pair from the report and writes its return to the
// recorder's SFX channels only; the output to USB 0..3 is not the shadow's (fx_switch_output). The listener (one: the Pi's stock pair, set
// by sendfx_pi) is called on the control core each time the flag changes. A function-local static, as fxr_listener.
// the shadow holds through the unknown state a hello leaves on a live link (the Rytm re-hellos): the take's tails stay
inline constexpr uint32_t kShadowHoldMs = 2500;
using FxShadowListener = void (*)(bool on);
inline FxShadowListener& fx_switch_shadow_listener() {
  static FxShadowListener l = nullptr;
  return l;
}
bool fx_switch_shadow();
void fx_switch_event(const FxEvent& e);   // the codec's answer / refusal / no-answer / malformed hook
void fx_switch_after_hello();             // the codec's hello hook: a new link with caps3 (the state is unknown again)
void fx_switch_link_lost();               // the codec's link-loss hook
void fx_switch_word(int mode);            // the console's fx=on / off / report: the wish (0 / 1 / 2)
void fx_switch_tick(uint32_t ms);         // the control tick: the codec's timers first (rytm_fxrep fxr_tick), then the rules
int fx_switch_wish();                     // the mode that would go out now: -1 none, else 0 / 1 / 2 (after the give-ups)
uint8_t fx_switch_output();               // the stock return's target as core 0 sees it (0 / 1): AUDIBLE or RINGOUT, fresh
struct FxSwitchStats {
  int known_mode;                         // the Rytm's mode as last answered on this link, -1 unknown
  bool off_open, arm_fail, sync_fail;
  uint32_t stale;                         // answers with mode 1 ignored while an OFF was open
  uint32_t asks, modes, offs_resent;      // what the decider sent
  uint32_t holds, rings;                  // HOLD's give-ups (G) and the ring-outs begun
  bool hold_fail;
};
const FxSwitchStats& fx_switch_stats();
void fx_switch_reset();                   // tests (and rytm_fxrep's fxr_reset)

// ---- X4.4: the machine's output and the Pi's guards ----
// The Pi's boot: the stock pair's memory is reserved (`mem`, stockfx=1) and the Rytm's returns go to 4x with the machine (`x4`,
// the boot option stockfx4x: 0 off, 1 strict, 2 auto; 5B 01 with the 1, 5B 00 at the end of the ring-out). Defaults: mem true, x4 0
// (the tests'); the Pi sets both at boot (stockfx4x default 2). Kept through fx_switch_reset. usb=mirror (any core, the kernel's USB-C
// mode): the 4x cannot be set there: strict (1) refuses FX OFFLOAD, auto (2) runs it at stock gain.
void fx_switch_config(bool mem, int x4);
void fx_switch_usb_mirror(bool mirror);
// why FX OFFLOAD cannot go ON now, "" never: nullptr when it can ("needs a newer Rytm build (caps3 bit 4, the gate)", "needs
// stockfx=1", "needs usb not mirror"). The console's fx=on and the PROJECT page / web card read it (not op 62).
const char* fx_switch_refusal();
bool fx_switch_render();                  // the pair renders (ARMING, AUDIBLE, the ring-out, HOLD)
// The output for the Pi's core 0: the switch publishes (render, target, t_until, pub_ms) through this listener on the control
// core at every tick and change; core 0 fades the stock return toward target && now < t_until and to 0 when pub_ms is older
// than kCore3StaleMs (sendfx_pi::SetOutput). A function-local static, as the others.
using FxOutListener = void (*)(bool render, bool target, uint32_t t_until, uint32_t pub_ms);
inline FxOutListener& fx_switch_out_listener() {
  static FxOutListener l = nullptr;
  return l;
}
// X5 (sidecar notes x5-gate.md): "FX OFFLOAD is on now", the one read-only state Pi-side feature code checks: the wish 1 (no
// give-up, the stock pair's memory, the usb mode) and the Rytm's last answer on the link mode 1 with the gate closed, no OFF
// open. Latched through a link loss and a hello's unknown state (the Rytm keeps its mode at a drop) until the next answer;
// any other known state, an OFF, a give-up or the wish leaving 1 clears it. A Pi boot starts it false.
bool fx_room();
void fx_room_clear();   // the codec's hello from a Rytm without the gate (caps3 bit 4 clear, bit 3 or not): the latch goes
enum FxSwState : uint8_t { kSwNoLink, kSwSync, kSwStock, kSwArming, kSwAudible, kSwRingout, kSwHold, kSwShadow };
FxSwState fx_switch_state();
const char* fx_switch_state_name(FxSwState s);

}  // namespace mod
}  // namespace core
