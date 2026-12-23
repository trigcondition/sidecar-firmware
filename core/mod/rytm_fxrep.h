// core/mod/rytm_fxrep.h - the Rytm's FX report, host side (FX OFFLOAD, first step: the host only listens). A Rytm firmware
// with it (rytm-mods 0026 "fxo"; the hello's caps3 bit 3) reports, while the mode is on, the words its own delay and
// reverb read, the FX level, each voice track's DEL / REV / PAN and the tempo, from its UI task at about 20 Hz. Nothing
// here changes what is heard: this side switches the mode and parses and logs what comes back; the Rytm's effects run
// as before.
// Wire (rytm_out.h kHostCmd): host -> Rytm F0 7D 52 54 5A 01 6D <mode> F7, mode 0 off, 1 on, 2 report only, 4 state. A
// Rytm with the gate takes 1, and 2 from mode 0, only while its transport is stopped (not playing, not paused), and 0, and
// 2 from mode 1, in any transport state; a Rytm without the gate takes every mode only while stopped. Else it refuses
// (2D 01 10 6D 02, the mode unchanged); 2D 01 10 6D 01 is a malformed request, which is all a Rytm without the gate makes
// of 2. Mode 1 is the
// report with the Rytm's own send FX stopped, mode 2 the report with them running; a Rytm without the gate (the hello's
// caps3 bit 4 clear) takes 1 as report only. Mode 2 on a link without the gate bit (caps3 bit 4 clear): the Pi never sends it
// (report only goes there as 1), and a Rytm build without the gate refuses it as malformed (2D 01 10 6D 01); the mode byte
// of an answer is only ever a mode the link's capabilities allow (0 / 1 without the gate bit), else the answer is
// malformed here (the state unknown). Answers: 2D 01 6D <st> <mode 0/1/2> <gate> {<counter: 3 x 7 bits>} x 6 (ons,
// offs, refused while playing, quiet clears, reports sent, reports deferred), then, from a Rytm with the gate, 6 more
// (closes, opens, flushes ended by settling, flushes ended by the cap, quiet clears while playing, latch mismatches);
// counters are only ever appended, a longer answer parses and a shorter one (the 29-byte answer of a Rytm without the gate)
// has none of them. gate 0 open (the Rytm's own FX run), 1 closed (they are stopped), 2 flushing (opening again, FX muted
// for 2 to 4 s): the interrupt's state as the UI task last read it. Within one UI tick (50 ms) of an accepted switch it shows
// the switch (1 for a close, 2 for an opening), and an answer in that tick may still carry the old state, so this side asks again
// 60 ms after the answer to an accepted 1 on a link with the gate (fx_switch.h); an opening
// reads 0 only when its flush has ended. The
// Rytm-side counterparts: rytm-mods 0026-remote-ui rui.c ("fxo" and "fxg") and its design.md, docs/HELLO-OPS.md "The FX
// report". Gate and mode in the answer are the Rytm's confirmed state; what this side wants (a console command) is kept
// apart and re-sent by the switch's rules (fx_switch.h). And the report
// 2D 01 6E <ver 1> <seq> <flags> <tempo: 3 x 7 bits, 1/120 BPM> {<word: hi lo>} x 18 <level: hi lo> {<DEL, REV, PAN: hi lo
// each>} x 12 (124 bytes with the framing; at least 116 data bytes, a later field is appended after the tracks). A word w
// is sent as hi = w >> 8 & 0x7F, lo = w >> 1 & 0x7F and read back as hi << 8 | lo << 1: a knob value is w >> 8, the low
// bits are fine steps; bit 0 and bit 15 are not carried. The 18 words are the FX track's words 9..26 in this order: TIM
// (the delay time, 1/256 of a note step, always synced), X, WID, FDB, DHPF, DLPF, DREV, DVOL, DOV, DROUTE (0 PRE), PRE,
// RDEC, RFRQ, GAI, RHPF, RLPF, RVOL, RROUTE (0 PRE). flags bit 0: the transport plays or is paused. seq counts the reports
// the Rytm sent, mod 128 (one it deferred moves nothing): a gap is counted in missed, never a repeat.
// The state is kept for the console and the log line; a word is held until the next report (a gap in seq counts in
// missed, nothing is replayed); how long a report stays fresh is the switch's kReportGapMs (fx_switch.h). The hello's
// caps3 (remote_caps3()) says whether the firmware has this: bit 3. Control side (the console, the web page through it). CORE_POLY builds only.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kOpFx = 0x6D;       // 5A 01 6D <mode>; 2D 01 6D the state answer (core/seq/seq.h kStateCmd kinds)
constexpr uint8_t kLinkFx = 0x6E;     // 2D 01 6E the report
constexpr uint8_t kFxVer = 1;
constexpr int kFxWords = 18, kFxTracks = 12, kFxCounters = 6;
constexpr int kFxBytes = 116;         // the report's data bytes after its kind (version ... the last track's PAN)
constexpr int kFxCapsBit = 8;         // the hello's caps3 bit: the FX report and the switch (0026 "fxo")
constexpr int kFxGateCapsBit = 16;    // caps3 bit 4: the Rytm's own send FX really stop while the mode is 1 (0026 "fxg", the self-checked gate)
constexpr int kFxGateCounters = 6;    // the counters a Rytm with the gate appends to the answer's first kFxCounters
enum : uint8_t { kFxOff = 0, kFxOn = 1, kFxReportOnly = 2, kFxState = 4 };   // 5A 01 6D <mode>; the answer's mode is 0/1/2
enum : uint8_t { kGateOpen = 0, kGateClosed = 1, kGateFlushing = 2 };         // the answer's gate byte
struct FxSends { uint16_t del, rev, pan; };
struct FxReport {
  uint8_t seq, flags;
  uint32_t tempo;                     // 1/120 BPM (15240 is 127.0)
  uint16_t fx[kFxWords];              // words 9..26 of the FX track, masked to bits 1..14
  uint16_t lev;                       // the FX track's level
  FxSends tr[kFxTracks];              // track 1 first
};
struct FxState {
  uint8_t status, mode, gate;         // status 0 so far (reserved); mode 0 off, 1 on, 2 report only; gate kGateOpen / Closed / Flushing
  uint32_t c[kFxCounters];            // ons, offs, refused, quiet clears, reports sent, reports deferred
  uint32_t g[kFxGateCounters];        // closes, opens, flushes ended by settling, by the cap, quiet clears while playing, latch mismatches
  int n;                              // the counters the answer held (at least kFxCounters)
  int ng;                             // how many of g it held (0 from a Rytm without the gate, at most kFxGateCounters)
};
struct FxStats { uint32_t reports, bad, missed, lines, states; };

// A follower of the report (the stock pair on the Pi, fx/stockfx_follow.h): fxr_report calls it with each report that
// decoded (a malformed or short one never reaches it), on the control core, in the report's own call. One follower. It
// is a function-local static, so a build that does not link rytm_fxrep.cpp can still set and call it (the Pi's host tests).
using FxListener = void (*)(const FxReport&);
inline FxListener& fxr_listener() {
  static FxListener l = nullptr;
  return l;
}
// And of the link's loss (the stock pair drops the last report's words: nothing is followed until the first report of the
// next link). The same kind of static.
using FxLinkListener = void (*)();
inline FxLinkListener& fxr_link_listener() {
  static FxLinkListener l = nullptr;
  return l;
}

bool fxr_decode(const uint8_t* b, int n, FxReport* out);          // 2D 01 6E's bytes after the kind: version 1, >= 116 bytes, 7-bit, tempo > 0
// 2D 01 6D's bytes after the kind: >= 6 counters, 7-bit; from a Rytm with the gate (`gate` true: caps3 bit 4) the mode is 0 / 1 /
// 2 and the gate byte 0 / 1 / 2, from one without it the mode is 0 / 1 (and the gate byte is as ever reserved)
bool fxr_decode_state(const uint8_t* b, int n, FxState* out, bool gate = false);
void fxr_report(const uint8_t* b, int n);                         // 2D 01 6E from the Rytm
void fxr_state(const uint8_t* b, int n);                          // 2D 01 6D from the Rytm
void fxr_ack(int status);                                         // 2D 01 10 6D <status>
void fxr_hello(int caps3);                                        // the Rytm's hello: a new link, the first report is logged and counted from
void fxr_link_lost();                                             // its USB gone
// the console: "fx" (the last report as a line; before any "fx: unknown"), "fx=on", "fx=off", "fx=report" (mode 2, a test:
// refused here without caps3 bit 4), "fx=state" (asks the Rytm; its answer comes as an fx: line). On a link with the gate,
// on, off and report are the wish (fx_switch.h sends them by its rules) and state is sent as it is when nothing is out. On a
// link without the report (caps3 bit 3) nothing is sent, and each word says so; on one without the gate (bit 4) on sends
// nothing ("needs a newer Rytm build") and report goes out as 1, that Rytm's report only. One command at a time: the next waits (500 ms at most) for the Rytm's answer, as the Rytm
// folds two commands of one UI tick into the later. False: not "fx..."
bool fxr_command(const char* p, char* out, int cap);
int fxr_line(char* b, int cap);          // "fx: #17 127.0bpm TIM 23.00 X 1 WID 127 FDB 50 ... RROUTE 1 LEV 100 play 0"
int fxr_sends_line(char* b, int cap);    // "fx: sends T1 d0 r0 p64 T2 ..."
int fxr_state_line(char* b, int cap);    // "fx: on gate 0 ons 1 offs 0 refused 0 quiet 0 sent 412 deferred 3 missed 0 age 38ms [open] closes 3 opens 3 settled 3 capped 0 qplay 0 mismatch 0"   // up to ~245 characters: the log takes it as two lines
bool fxr_known();                        // a report came since the reset
bool fxr_refused();                      // the Rytm refused the last command
const FxReport& fxr_last();
const FxState& fxr_state_last();
const FxStats& fxr_stats();
// the wanted mode and the gate. The wanted mode (-1 none yet, else 0 / 1 / 2) is set by the console only and kept through a
// project load and a link loss; the switch's rules send it (fx_switch.h), on every link with caps3 bit 3. Without bit 3
// nothing is ever sent on 6D. Without bit 4 the Rytm's FX cannot be stopped: a wish 1 sends nothing (one log line at each
// hello: "needs a newer Rytm build"), a wish 2 goes as 1 (report only there), a 0 at once; no gate asks, no give-up's 0
// (the asks of the unknown state just end), and a hello or a word starts a fresh set of asks.
// ---- a link with the report (caps3 bit 3): the codec and its one sender ----
// The codec decides nothing: fx_switch.h says when to ask and what to send. It sends one command at a time: a state ask
// waits kAnswerMs for its answer, a mode send kOutMs, and nothing else goes on 6D meanwhile (two requests in one Rytm
// tick fold into the later: an ask behind a mode would take the mode's place). The one exception: an open OFF (a 0, or a 2
// sent while the Rytm had 1) may go again kRetryMs after its last send. An answer is ours when it answers the command out
// (an ask: any answer; a mode: that mode); a command that has had its time is forgotten (the event N). A refusal leaves the
// confirmation as it was; a send never takes it. An answer that is not ours and equals the confirmed one keeps the
// confirmation at any age (and is no new event within kDupMs: a copy); one that differs drops it once a mode was sent on
// the link (before that, nothing it says can be stale). One line to the log for each hello, send, answer and no-answer.
enum : uint8_t { kFxEvNone = 0, kFxEvHello, kFxEvLinkLost, kFxEvSent, kFxEvAnswer, kFxEvRefused, kFxEvNoAnswer, kFxEvMalformed,
                 kFxEvKinds };
struct FxEvent {
  uint8_t kind = kFxEvNone;
  int8_t cmd = -1;                    // the command it concerns (sent, answered, refused, unanswered); -1 none (an unasked answer)
  uint8_t mode = 0, gate = 0;         // an answer's
  uint8_t status = 0;                 // a refusal's
  bool ours = false;                  // an answer to the command out
  bool confirms = false;              // an answer the codec takes as the Rytm's word (ours, or before any mode was sent)
  uint32_t t = 0;                     // now_ms
};
struct FxEventCounts { uint32_t n[kFxEvKinds] = {}; };
bool fxr_switch_link();                  // caps3 bit 3 on this link (the report; bit 4, the gate, or not)
bool fxr_send(int cmd);                  // the one sender: false (nothing sent) without the link, or while a command is out
bool fxr_sender_free();                  // nothing out (or it has had its time)
int fxr_outstanding();                   // the command out, -1 none
bool fxr_off_anchor(uint32_t* t);        // the first send of an OFF since the last confirmed mode 1 (a re-send never moves it)
void fxr_off_rearm();                    // the switch: a confirmed 1 that is not stale; the next OFF's first send anchors anew
const FxEvent& fxr_last_event();
const FxEventCounts& fxr_event_counts();
bool fxr_rytm_playing(uint32_t ms);      // the Pi's transport not stopped (paused counts), or the last report's play bit within kHeldMs
// the report's rate, one log line a second while reports come: "fx: rate 20/s min 50ms max 51ms missed 0 malformed 0"
struct FxRate { uint32_t reports = 0, min_ms = 0, max_ms = 0, missed = 0, malformed = 0, seconds = 0; };
int fxr_rate_line(char* b, int cap);
const FxRate& fxr_rate();                // the last full second's figures (seconds: how many lines so far)
bool fxr_gate_capable();                 // the Rytm's hello said caps3 bit 4 (cleared with the link)
bool fxr_rytm_fx_stopped();              // capable and its last confirmed answer since the hello: mode 1, gate closed
// (control core only, for the console and the tests: never what makes the Pi's return audible; that is the switch's state,
// timed from its own sends: an OFF sent and not answered yet leaves this true)
int fxr_wanted();                        // -1 none, else the mode the console asked last
void fxr_set_wish(int mode);             // the project's FX OFFLOAD bit (scmode): the wish 1 / 0, as the console's word but silent
uint32_t fxr_report_age_ms();            // ms since the last report of this link, 0xFFFFFFFF with none (a hello or a link loss takes it)
uint32_t fxr_confirm_age_ms();           // ms since the answer that confirmed the Rytm's state, 0xFFFFFFFF with none (a hello or a link loss takes it)
void fxr_tick(uint32_t ms);              // the timer: a command that has had its time (the event N)
void fxr_reset();                        // tests

}  // namespace mod
}  // namespace core
