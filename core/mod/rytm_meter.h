// core/mod/rytm_meter.h - the Rytm link meter, host side (off until `lm=on`; it reads the Rytm's reports only;
// rytm-mods 0026 design.md "lm"). With a Rytm firmware that reports the meter, the Rytm measures where its CPU goes (per
// task at its context switch, the audio render, its param stage S, 0026's SysEx in its MIDI task, the UI tick, the
// panel UART bytes) and reports 0.5 s windows; this side asks for them, logs them, and runs a test that loads the link
// in steps so one hardware session gives a table.
// Wire (rytm_out.h kHostCmd): host -> Rytm F0 7D 52 54 5A 01 60 <on 0/1> F7 (on: a 3 s lease, sent every second while
// the meter runs; never answered unless refused: 2D 01 10 60 1 = firmware that does not report the meter). Rytm -> host
// 2D 01 60 <ver 1> <nw> {<word: 5 x 7 bits, MSB first>} x nw: 24 words (LmWin's fields in order) and 3 a task.
// The test (lm=test[:SECS], default 8 s a step; the first window of each step is left out as the change-over):
//   quiet     the meter only
//   xy4       4 Rytm params moving slowly (a triangle, 0.5 Hz, +-16 steps): an XY pad's or a learnt knob's traffic
//   lfo1pan   RT1:PAN, 2 Hz, +-32 steps (the 0.5.0 case that felt slow); lfo3, lfo8, lfo16, lfo32, lfo64 likewise on
//             PAN, then FRQ, RES, VOL, DEC, ATK across the 12 tracks
//   page      the remote page opened by the host (3A), no load; page8: open, with lfo8's load
//   flood     64 entries in 28-record 04s every 2 ms past the param link's cap (~60 KB/s), then a zero offset for each of those not in the sender's books (no CLEAR: the user's own entries stay)
// Its loads go through the param link's sender (rytm_param.h rp_offset) like the layer's, except the flood; the
// Rytm's own sound changes while it runs (PAN, FRQ, ... move): run it on a kit that may be moved, levels low.
// Control side (mod::tick, the console). CORE_POLY builds only.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kOpMeter = 0x60;      // 5A 60 <on>
constexpr uint8_t kLinkMeter = 0x60;    // 2D 01 60 (core/seq/seq.h kStateCmd kinds)
constexpr uint8_t kLinkGates = 0x61;    // 2D 01 61: the per-block gates' counts of the window just reported
constexpr int kLmMaxTasks = 20;
// one window as the Rytm sent it (counts: DTCN0's, the Rytm's bus clock; blk: audio blocks, 1500 a second)
struct LmWin {
  uint32_t seq, win_t, win_blk, r_sum, r_max, r_n, r_other, s_sum, s_max, x_sum, x_max, x_calls, x_bytes, ui_n, ui_gap,
      ui_rui, u_bytes, sw_n, sw_other, pm_used, pm_recs, tx_ok, tx_busy, nt;
  struct Task { uint8_t role; uint32_t tcb, acc, isr; } task[kLmMaxTasks];   // role 1 idle, 2 UI, 3 MIDI, 0 another
};
bool lm_decode(const uint8_t* b, int n, LmWin* out);   // 2D 01 60's bytes after the kind; false: malformed
void lm_report(const uint8_t* b, int n);               // a report from the Rytm (logged, booked to the test's step)
// 2D 01 61 <ver 1> <nw 5>: how often the Rytm's gated work ran in window seq: the audio-entry handler's body, pm's
// stage, the analog pin's handler, and the voice-blocks the idle sample skip took (8 a block = every voice idle)
struct LmGates { uint32_t seq, rin, pmo, pin, idle; };
bool lm_gates_decode(const uint8_t* b, int n, LmGates* out);   // the bytes after the kind; false: malformed
void lm_gates(const uint8_t* b, int n);                // logged as "lm   gates ..." while the reports are on
const LmGates& lm_gates_last();
void lm_ack(int status);                               // 2D 01 10 60 <status>: refused, the build has no meter
void lm_tick(uint32_t us);                             // mod::tick's ms pass: the lease, the test's steps and loads
// the console: "lm" (the state, the last 10 s's min/avg/max, the last window), "lm=on" / "lm=off" (each window logged
// with the transport, stop / play / pause, as it came; every 10 s a min/avg/max line "lm 10s ..."), "lm=test[:SECS]",
// "lm=stop", "lm=table" (the last test's table into the log). False: not "lm..."
bool lm_command(const char* p, char* out, int cap);
// one window's line ("idle 46.1% render 51.6% (max 348us) ..."), into b; the row of a step's sums likewise
int lm_line(const LmWin& w, char* b, int cap);
bool lm_on();                                          // the reports asked for (lm=on or a test)
int lm_windows();                                      // reports received since the reset
const LmWin& lm_last();
bool lm_testing();
int lm_step();                                         // the test's step, -1 none
void lm_reset();                                       // tests
void lm_test_max_targets(int n);                       // tests: at most n of the test's 64 targets (0: none)

}  // namespace mod
}  // namespace core
