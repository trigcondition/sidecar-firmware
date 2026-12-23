// core/mod/rytm_load.h - the Rytm's built-in load meter, host side (off until `load=on` or the web page's switch).
// A Rytm with the meter measures only while this side asks: the audio interrupt's time a block, its longest block and
// the longest gap between two blocks, the idle task's share, the UI tick's rate and longest gap, in 0.5 s windows.
// This side asks, sorts each window by what the Rytm was doing (stopped, playing, panel in use), keeps a summary per
// state, and gives it as text a user can copy into a report.
// Wire (rytm_out.h kHostCmd): host -> Rytm F0 7D 52 54 5A 01 60 <mode> F7, mode 2 = on (a 3 s lease, sent every second
// while the meter runs), 0 = off; never answered unless refused (2D 01 10 60 1: a Rytm firmware without the meter).
// Rytm -> host 2D 01 60 <ver 2> <nw 13> {<word: 5 x 7 bits, MSB first>} x 13 (LoadWin's fields in order). A report of
// version 1 is the older test builds' (rytm_meter.h). Control side (mod::tick, the console). CORE_POLY builds only.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kLoadMode = 2;        // 5A 01 60 2: on, reports of version 2
constexpr uint8_t kLoadVer = 2;
constexpr int kLoadWords = 13;
// flags (word 1). kLoadLong: the window ran over 10 s (the Rytm's UI task stalled); past 32 s its count words are
// saturated (2^32 - 1), not wrapped. In no summary
constexpr uint32_t kLoadPlaying = 1, kLoadChanged = 2, kLoadPanel = 4, kLoadFirst = 8, kLoadNoVectors = 16,
                   kLoadNoBlocks = 32, kLoadLong = 64;
// (a Rytm with the I-cache half lock, rytm_icl.h) kLoadLock: the lock is on at the window's end, the window goes to the
// "+lock" summaries; kLoadLockSwitch: the lock was applied or switched off in the window (its masked time is in it):
// in no summary
constexpr uint32_t kLoadLock = 128, kLoadLockSwitch = 256;
// kLoadIclCaps: the Rytm's firmware has the I-cache lock for its OS (every window of such a firmware carries it): a
// page may ask icl=state without being refused (rytm_icl.h "lockable"). No effect on the summaries
constexpr uint32_t kLoadIclCaps = 512;
// one window as the Rytm sent it (counts: the Rytm's bus clock; blk: audio blocks, 1500 a second)
struct LoadWin {
  uint32_t seq, flags, win_t, win_blk, r_n, r_sum, r_max, g_max, idle, sw_n, ui_n, ui_gap, ui_own;
};
bool load_decode(const uint8_t* b, int n, LoadWin* out);   // 2D 01 60's bytes after the kind; false: not version 2
enum LoadState : int { kLoadStopped = 0, kLoadPlay = 1, kLoadEdit = 2, kLoadStates = 3, kLoadNone = -1 };
// which summary a window goes to: the first window and one in which the transport changed go to none; the panel in
// use is "editing" whether playing or not
LoadState load_state(const LoadWin& w);
// a state's summary since the last reset. Times in us (blk10: the mean block, tenths), shares in tenths of a percent.
struct LoadSum {
  uint32_t wins;                 // windows
  uint32_t blk10, render, busy;  // the mean block; the audio interrupt's share; the mean busy share (1 - idle)
  uint32_t worst, gap;           // the longest block, the longest gap between two blocks
  uint32_t busy_peak;            // the busiest window
  uint32_t ui10, ui_gap_ms;      // UI ticks a second (tenths), the longest gap between two
};
LoadSum load_sum(LoadState s, bool lock = false);       // lock: the windows with the I-cache lock on (kLoadLock)
void load_report(const uint8_t* b, int n);             // a version 2 report from the Rytm
// 2D 01 10 60 <status>: refused, the firmware has no meter. lm_asking: the older meter (rytm_meter.h, mode 1) asked
// too; the refusal names no mode and a Rytm with this meter refuses mode 1, so it is taken as the older meter's and
// this one keeps asking (a Rytm without either refuses the next mode 2 again, which then is this one's)
void load_ack(int status, bool lm_asking = false);
void load_tick(uint32_t us);                           // mod::tick's ms pass: the lease
// the console: "load" (the state and the last window), "load=on" (10 minutes; again to renew), "load=off",
// "load=sum" (the summary per state into the log, lines "load sum <state>: ..." then "load sum end"; with the I-cache
// lock on in some window also "load sum <state>+lock: ..." for those windows), "load=reset".
// False: not "load..."
bool load_command(const char* p, char* out, int cap);
int load_line(const LoadWin& w, char* b, int cap);      // one window's line
int load_sum_line(LoadState s, char* b, int cap, bool lock = false);   // one state's summary line ("stopped: n 12 blk
                                                                       // 589.6us ..."; lock: "stopped+lock: ...")
bool load_on();                                         // the reports asked for
bool load_refused();
int load_windows();                                     // version 2 reports received since the reset
const LoadWin& load_last();
void load_reset();                                      // tests

}  // namespace mod
}  // namespace core
