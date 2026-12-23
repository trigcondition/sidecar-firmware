// core/osc/addr.h - OSC OUT's address table (docs/osc-out.md) in one place: every address is built here and every message
// of the table is made by one function here, so the dump, the events and the streams cannot drift apart. A message
// goes into a Packer (wire.h); the functions return false when the Packer dropped it (never happens for these sizes).
// Numbers are 1-based as on the panel; floats 0..1 unless stated; <id> is a device::Profile's `osc` word.
#pragma once
#include <stdint.h>

#include "osc/wire.h"

namespace core {
namespace osc {

constexpr int kProto = 1;          // /sc/hello/ack's proto: bumped only for a breaking change
constexpr int kMaxDev = 4;         // devices in one dump (v1 serves one)
constexpr int kMaxTracks = 12;
constexpr int kMaxStems = 8;
constexpr int kMaxMacros = 8;
constexpr int kLanes = 8;          // /sc/vis/<n>: the Sidecar voices V1..V8
constexpr int kVoices = 8;         // /sc/voice/levels: V1..V8

// What a device reports (a /sc/state/dev row's `features`): a bit for each group of /sc/dev/<id>/...
enum Feature : uint32_t {
  kFeatTrig = 1u << 0,       // trk/<n>/trig
  kFeatEnd = 1u << 1,        // trk/<n>/end
  kFeatMute = 1u << 2,       // trk/<n>/mute
  kFeatPattern = 1u << 3,    // pattern, pattern/next
  kFeatScene = 1u << 4,      // scene
  kFeatMorph = 1u << 5,      // morph
  kFeatMacro = 1u << 6,      // macro/<n>
  kFeatLevels = 1u << 7,     // levels (its stems)
  kFeatMaster = 1u << 8,     // master (its MAIN)
  kFeatTracks = 1u << 9,     // state/tracks
  kFeatAll = (1u << 10) - 1,
};

// Global addresses
extern const char kHello[], kHelloAck[], kBye[], kPing[], kPong[], kHb[], kTransport[], kPos[], kVoiceLevels[], kStateDev[],
    kVisHeartbeat[], kVisScene[];

// /sc/dev/<id>/<what> for what one of
enum DevLeaf : uint8_t {
  kTrkTrig, kTrkEnd, kTrkMute,   // trk/<n>/trig|end|mute (n = the track, 1..)
  kPattern, kPatternNext, kScene, kMorph,
  kMacro,                        // macro/<n>
  kLevels, kMaster, kStateTracks,
};
// out gets the address; n is the track / macro number for the leaves that take one. Returns the length, 0 if id is not a
// valid id or it does not fit.
int dev_addr(char* out, int cap, const char* id, DevLeaf leaf, int n = 0);
// /sc/vis/<lane>/trig, or /sc/vis/<lane>/val/<k>
int vis_trig_addr(char* out, int cap, int lane);
int vis_val_addr(char* out, int cap, int lane, int k);

// Events and streams (one message each)
bool add_hello_ack(Packer& p, const char* version, int ntracks, int nstems, int nlanes, int ndev);
bool add_state_dev(Packer& p, const char* id, const char* model, int ntracks, int nstems, uint32_t features);
bool add_state_tracks(Packer& p, const char* id, const char* const* names, int n);
bool add_transport(Packer& p, int state /*0 stop, 1 play, 2 pause*/, float bpm);
bool add_pos(Packer& p, int bar, int beat, int step);
bool add_pattern(Packer& p, const char* id, int bank, int pattern);
bool add_pattern_next(Packer& p, const char* id, int bank, int pattern, int at_bar);   // -1 -1 -1: cleared
bool add_scene(Packer& p, const char* id, int scene);                                  // 0 none, 1..12
bool add_morph(Packer& p, const char* id, float position, int a, int b);
bool add_macro(Packer& p, const char* id, int n, float value);
bool add_trk_trig(Packer& p, const char* id, int trk, int note, float velocity, float length_steps, float lead_ms);
bool add_trk_end(Packer& p, const char* id, int trk, int note, float length_steps);
bool add_trk_mute(Packer& p, const char* id, int trk, int muted);
bool add_levels(Packer& p, const char* id, const float* v, int n);
bool add_master(Packer& p, const char* id, float left, float right);
bool add_voice_levels(Packer& p, const float* v /*kVoices*/);
bool add_vis_trig(Packer& p, int lane, int note, float velocity, float length_steps, float lead_ms);
bool add_vis_val(Packer& p, int lane, int k, float value);
bool add_hb(Packer& p, int uptime_s);
bool add_bye(Packer& p);
bool add_pong(Packer& p, int token);

}  // namespace osc
}  // namespace core
