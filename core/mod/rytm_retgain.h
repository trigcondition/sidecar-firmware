// core/mod/rytm_retgain.h - F3b, the Pi side: the Rytm's USB return gain at 4x (rytm-mods 0030-fx-in design.md, "F3b").
// The stock return mixers multiply the host's USB 0..3 (POST 0/1, PRE 2/3) by 0.163, so the Pi's full scale on those
// channels is only 0.163 of a stock return word (K = 6.06 undoes it). A 4x switch in the Rytm's mod (0030) lifts that to
// 0.651; while it is on, everything the Pi sends on USB 0..3 must be 1/4 as loud (out_scale) and the Pi's return level
// K is 1/4 of the stock one (k()). Messages (F0 7D 52 54 ... F7):
//   host -> Rytm  5B <v>   v 1: the returns at 4x, 0: stock, 7F: ask (no change)
//   Rytm -> host  5C <s>   s 1 at 4x, 0 stock: the answer to each 5B, never unasked
// The Rytm falls back to stock by itself when its USB port goes down and on the host's re-hello ask (3C 01, flag bit 0).
// Rules (owner, 2026-12-02): nothing is scaled before the Rytm has said 5C 01 (an older mod never answers: stock, K 6.06);
// off, on a hello and on a disconnect the host assumes stock at once (the scale and K back) and, port up, sends 5B 00.
// Not ramped: the Rytm's gain steps when its 5B is applied, the Pi's scale when the 5C is read (up to about 50 ms later);
// switch it while the returns are silent. Nothing here is on by itself: retgain_set(true) is the SEND FX offload's call
// (and the console's `retgain=1`). Control side (core 3 on the Pi), cold; out_scale() is the one value the output reads.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kRetGainSet = 0x5B, kRetGainState = 0x5C;
constexpr float kReturnKStock = 6.06f;    // the Pi's return level against the stock return word (measured, f4-hw-checks)
constexpr float kReturnFactor = 4.0f;     // the Rytm mod's gain factor
constexpr uint32_t kRetGainRetryMs = 1000;
constexpr int kRetGainTries = 3;          // 5B 01 + the ask this many times without a 5C: "unsupported", stock

enum RetGainState : uint8_t { kRgOff, kRgNoLink, kRgAsking, kRgOn, kRgUnsupported };

void retgain_set(bool want);               // the offload turns on / off
bool retgain_want();
bool retgain_on();                         // the Rytm said 5C 01 (and nothing since has put it back to stock)
RetGainState retgain_state();
const char* retgain_state_name(RetGainState s);
float retgain_k();                         // kReturnKStock, or / kReturnFactor while on
namespace detail {
inline volatile float g_out_scale = 1.0f;   // the one value another core reads (header-only: the Pi's output stage links no more)
}
inline float retgain_out_scale() { return detail::g_out_scale; }   // 1, or 1 / kReturnFactor while on: the gain on USB 0..3
void retgain_hello();                      // the Rytm's hello: stock assumed, 5B 00 sent, the port is up
void retgain_link_lost();                  // the USB port went down: stock assumed (nothing to send)
void retgain_state_seen(int s);            // 5C <s>
void retgain_tick(uint32_t ms);            // mod::tick
bool retgain_command(const char* p, char* o, int cap);   // retgain, retgain=1|0
int retgain_json(char* o, int cap);
void retgain_reset();                      // tests (mod::reset)

}  // namespace mod
}  // namespace core
