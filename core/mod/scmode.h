// core/mod/scmode.h - the project's offload switches (offload plan S1; carried from the cpu-offload experiment's scmode).
// SAMPLE OFFLOAD (the Sidecar plays the project's stock samples) and FX OFFLOAD (the Sidecar plays its send FX) are per
// project and off in every project that has not turned them on. S1 only keeps the switches, shows them and asks the
// Rytm (core/mod/rytm_cp.h) once a Rytm build can; nothing in the sound changes with them.
//   card:    /.rytm/mode/K.txt (K the project's key), version 2:
//              "#sidecar mode 2", "SAMPLES 0|1", "FXOFFLOAD 0|1", "TRACKS 0xNNN" (the tracks kept on the Rytm: bit t = track
//              t+1; 12 bits, default 0 = none kept back). Version 1 (the experiment's SAMPLER / SENDFX) reads as the two
//              switches. A file with a newer version or a line this build does not read is taken as far as it reads and
//              never written (1042: the lock). A file without FXOFFLOAD (0.6.1: the tracks or samples saved before the
//              notice's answer) leaves the project's FX unanswered: the default's applies, and the built-in one asks again.
//   default: /.rytm/offload.txt (global): "samples=0|1", "fx=0|1" for a project that has no file. Without that file (or a
//            console default:...) the built-in default: sample offload off, FX OFFLOAD on where the Rytm can take it
//            (mod::fx_switch_refusal() none; 0.6.1, owner 2026-12-19), else off. A Rytm whose hello comes after the load
//            gets it at the idle step, while stopped.
//   notice:  a project that got FX OFFLOAD through the built-in default asks once (the PROJECT page opens: keep it, or
//            stock FX); the answer is saved into the project's file, so it never asks again. An FX switch of the project
//            (the OFFLOAD view, the console) answers it too; a sample switch or a TRACKS edit does not, and their save
//            leaves FXOFFLOAD out of the file until the answer (F1, F12). Not shown while a project change fills (F4).
//   console: scmode, scmode=off|samples|fx|on, scmode=tracks:0xNNN, scmode=default:off|samples|fx|on
//   rule:    FX OFFLOAD changes only at a project load or while the transport is stopped (owner 2026-12-02): a change of
//            its bit while the Rytm plays is refused ("FX OFFLOAD: STOP FIRST"). The sample bit changes any time.
//   extras(): the features the freed Rytm time pays for may be offered (X5, sidecar notes x5-gate.md): the project's FX
//            OFFLOAD on and the Rytm closed for it (mod::fx_room(), latched through a drop); only FX OFFLOAD unlocks extras
//            (2026-12-04), SAMPLE OFFLOAD plays no part. A gated control asks ui::fx_gate (ui/fx_gate.h).
// Control side (core 3 on the Pi), cold.
#pragma once
#include <stdint.h>

namespace core {
namespace scmode {

enum : uint8_t { kSamples = 1, kFx = 2 };

int bits();                          // the project's switches (kSamples | kFx)
int excl();                          // the tracks kept on the Rytm (12 bits)
int def_bits();                      // the global default for a project without a file
bool locked();                       // the project's file is a newer build's or has a line this build does not read
bool extras();
bool notice();                       // the project's FX OFFLOAD came from the built-in default and is not answered yet (false
                                     // while a project change fills)
uint32_t notice_asks();              // counts each notice that became due (the remote UI opens the PROJECT page on a change)
bool notice_answer(bool keep);       // keep: FX OFFLOAD stays on; else stock FX. Saved with the project. false: refused (stock
                                     // FX while the transport plays: FX OFFLOAD STOP FIRST; any answer while a project change
                                     // fills), the notice stays
void force_notice(bool on);          // tests: the notice up (or down) without a capable Rytm
void loaded_reset();                 // tests: a boot again (no project's switches loaded yet)
bool loaded();                       // a project's switches are in (load() ran): UX phase 1 item 1b
bool changing();                     // a project change is filling: bits() still holds the old project's
bool set(int bits);                  // 0..3: saved with the project (a second after the last change), the Rytm follows. false:
                                     // refused (FX OFFLOAD while the transport plays)
bool set_excl(int mask);             // 0..0xFFF
bool set_default(int bits);          // the global default; a project without a file follows it
void load_default();                 // the boot's: /.rytm/offload.txt
void want_files();                   // the project's path into the coming store fill
void load();                         // from the store (a project change)
bool save();                         // the idle step: true when it posted a write
void save_due();                     // a restart or power-off is coming: no second's wait
bool dirty();                         // an edit of the project's switches is not saved yet
void rekey(const char* name);         // the switches in memory are now name's (a rename or a slot job moved the files)
void project_changed();              // the old project's edit saved, the new one's file loaded
void project_leaving();   // the edits so far saved (queued) into their own file: the Rytm leaves the project (pool.h edits_held)
void edits_drop();   // the edits not saved yet never will be (refused: pool.h edits_hold_step)
bool command(const char* p, char* o, int cap);   // false: not "scmode..."
// The touchscreen's OFFLOAD tab and header badge (pi/ui/sidecar_ui.c, through pi/engine/bridge.h offload_ui): plain reads.
// fx / samples: the project's switches (bits()); gate: the Rytm's own FX, kUiGateClosed once it stopped them for the Sidecar
// (extras()), kUiGateAsking while FX OFFLOAD is wished and nothing refuses it or while it is off and the Rytm's last
// answer still has its FX stopped (mod::fxr_rytm_fx_stopped), else kUiGateOpen; why: fx_switch_refusal() as
// a code (kWhy*); stopped: the FX switch may change now (the transport stopped); scap: the Rytm's hello says S5 (caps3 bit 1,
// s5-plan 2.3: sample offload), caps3 the hello's (ui::remote_caps3); locked: locked()
enum : int8_t { kUiGateOpen = 0, kUiGateClosed = 1, kUiGateAsking = 2 };
enum : int8_t { kWhyNone = 0, kWhyBuild = 1, kWhyStockfx = 2, kWhyUsb = 3 };
constexpr int kCaps3Samples = 2;
struct UiView {
  int8_t fx, samples, gate, why, stopped, scap, locked;
};
UiView ui_view(int caps3);
int json(char* o, int cap);          // {"samples":true,"fx":true,"tracks":0,"default":{"samples":false,"fx":true,"explicit":false},
                                     //  "notice":true,"locked":false,"extras":false,"rytm":{cp_json}}: default the one in force
                                     //  (explicit false: the built-in, FX OFFLOAD where the Rytm can), notice as notice()

}  // namespace scmode
}  // namespace core
