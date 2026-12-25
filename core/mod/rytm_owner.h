// core/mod/rytm_owner.h - the owner of a shared voice, the asking side: a Rytm with rytm-mods 0025 "The owner of a shared voice"
// tells which of RS/CP, MT/HT, CH/OH and CY/CB a voice plays, once a host asked:
//   host -> Rytm  F0 7D 52 54 5A 01 0F <0 off | 1 on | 4 state> F7, answered 2D 01 10 0F <0 done | 1 refused: an older mod>
//   Rytm -> host  2D 01 1A <owners> <block hi7> <block lo7> (core/fx/voice_owner.h, which uses them; here only: one came)
// Asked at every hello of a Rytm with the host command (caps bit 16), again until it is answered: kVoAsks times kVoAskMs apart, then every kVoSlowMs
// (a failed send shuts the way to the Rytm for 5 s and more, pi/engine/usbmidi_merge.h, and no hello follows);
// a refusal ends that: the pairs keep send_fx.h stem_tracks' rule. The Rytm keeps the switch through a port drop and tells
// again by itself when the port is back, and clears it on a quiet link. Control side (core 3 on the Pi), cold.
#pragma once
#include <stdint.h>

#include "fx/voice_owner.h"

namespace core {
namespace mod {

constexpr uint8_t kOpOwner = 0x0F;     // 5A 01 0F <mode>
constexpr uint8_t kLinkOwner = 0x1A;   // 2D 01 1A (core/seq/seq.h kStateCmd kinds)
constexpr uint32_t kVoAskMs = 500, kVoSlowMs = 2000;
constexpr int kVoAsks = 6;

enum VoState : uint8_t { kVoOff, kVoNoLink, kVoAsking, kVoOn, kVoRefused, kVoSilent };   // kVoSilent: asked kVoAsks times, nothing came
VoState vo_state();
void vo_want(bool on);                 // on at boot; off (the console): the Rytm told to stop (again at each hello), the pairs by the rule at once
// (lag is not saved: it is one constant of the device and this engine, measured once and then kLag's default; a value on one card would
// outlive the right default)
void vo_hello(bool host_cmd);          // the Rytm's hello; host_cmd: caps bit 16
void vo_link_lost();
void vo_ack(int status);               // 2D 01 10 0F <status>
void vo_message(const uint8_t* b, int n);   // 2D 01 1A's bytes after the kind
void vo_tick(uint32_t ms);
bool vo_command(const char* p, char* o, int cap);   // voiceown, voiceown=on|off, lag:FRAMES, measure, measure:off
void vo_reset();                       // tests

// The board that plays the stems (pi/engine/sendfx_pi.cpp): what its Owners holds, and the console's words for it. Null: none
struct VoBoard {
  const fx::vo::Owners& (*owners)();
  void (*forget)();                    // the owners are not known any more
  void (*take)(bool on);               // messages are used (at boot), or passed by: off, whatever a Rytm still sends
  void (*lag)(int frames);
  void (*measure)(bool on);            // the stems' onset after each change, for the constant (last, count: below)
  int32_t (*onset)(uint32_t* n);
};
inline const VoBoard* vo_board = nullptr;   // (inline: sendfx_pi.cpp also links without rytm_owner.cpp, in the portable tests)

}  // namespace mod
}  // namespace core
