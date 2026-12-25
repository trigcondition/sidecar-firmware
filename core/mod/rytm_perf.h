// core/mod/rytm_perf.h - the Rytm's PERF macros on the parameters this engine plays: SFX1 / SFX2 (the tracks' sends) and SEND FX 1 / 2's
// P2..P5. A Rytm with rytm-mods 0026 "PERF on the Sidecar's parameters" tells, once asked, the 12 macros' final amounts (pads, QUICK PERF, a
// MIDI controller: whatever moved them) and each kit's depths; the sum is done here, as stock does it for its own parameters:
//   value = clamp(value + depth x amount, 0, 127.996) for each entry in the kit list's order, after the scene and the trig lock (both in the
//   Rytm's 0x20 already, the base), after a morph scene of this side and before the LFOs. The amounts through stock's pole, 3 % per 1/1500 s
//   host -> Rytm  F0 7D 52 54 5A 01 0E <0 off | 1 on | 4 state> F7, answered 2D 01 10 0E <0 done | 1 refused: an older mod>
//   Rytm -> host  2D 01 18 <0> <flags: 1 muted> <mask hi5> <mask lo7> {<amount hi7> <amount lo7>} x n
//                 2D 01 19 <kit> <num> <1 first part, 2 last> <n 0..10> {<track> <field, 40h negative> <macro> <depth>} x n
//                 2D 01 1B <kit> <num> <flags: 1 the end, 2 muted, 4 a state>   (0: the begin)
//   field: track 12: 0..3 the hi halves of the FX words 38..41, 4..7 their lo halves; a drum track: 0 / 1 SFX1 / SFX2.
//   num: 1..127, another one with each change of that kit's depths; 0: the kit has none
// A kit change: the Rytm sends the begin, its 0x20s with the new kit's values, the end. In between the old values and depths play on (the
// 0x20s wait here), and the end takes both at once. The depths come ahead of it, a table a kit; num says whether the one here is the right one.
// Control side (core 3 on the Pi).
#pragma once
#include <stdint.h>

#include "mod/target.h"

namespace core {
namespace mod {

constexpr uint8_t kOpPerfTell = 0x0E;    // 5A 01 0E <mode>
constexpr uint8_t kLinkPerfAmt = 0x18, kLinkPerfTab = 0x19, kLinkPerfKit = 0x1B;   // 2D 01 ..
constexpr uint32_t kPfSlowMs = 2000;     // after kPfAsks asks without an answer: they go on so far apart until it comes (a failed send shuts the way to the Rytm
                                         // for 5 s and more, pi/engine/usbmidi_merge.h, and no hello follows; its switch would stay off until the next one)
constexpr uint32_t kPfAskMs = 500, kPfLackMs = 300, kPfHoldMs = 250;
constexpr int kPfAsks = 6, kPfEntries = 48;

enum PfState : uint8_t { kPfOff, kPfNoLink, kPfAsking, kPfOn, kPfRefused, kPfSilent };
PfState pf_state();
void pf_want(bool on);                   // on at boot; off: the Rytm told to stop, the values back to their bases
void pf_hello(bool host_cmd);
void pf_link_lost();                     // the values stay as they are until the link is back
void pf_ack(int status);
void pf_amounts(const uint8_t* b, int n);   // the bytes after the kind
void pf_table(const uint8_t* b, int n);
void pf_kit(const uint8_t* b, int n);
bool pf_hold(const uint8_t* d, int len);    // a 0x20 while a kit change is under way: kept (true), given to pf_replay at its end
inline void (*pf_replay)(const uint8_t* d, int len) = nullptr;   // host_link.cpp's 0x20
void pf_tick(uint32_t ms);               // each control pass: the asks, a begin whose end was lost
void pf_run(uint32_t dus);               // mod::tick, after the scenes: the pole, and which targets PERF moves now (mod::perf)
float pf_apply(int chain, float v);      // the entries of one target (chain: pf_chain's) on v
int pf_chain(Tid t);                     // the first entry of t in the kit that plays + 1; 0: none
bool pf_command(const char* p, char* o, int cap);   // perfin, perfin=on|off
void pf_reset();                         // tests
struct PfStats { uint32_t amounts, tables, kits, holds, lost_end, asks, bad; };
const PfStats& pf_stats();

}  // namespace mod
}  // namespace core
