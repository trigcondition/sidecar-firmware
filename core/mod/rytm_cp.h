// core/mod/rytm_cp.h - the offload's ask on the Rytm (offload plan S1; carried from the cpu-offload experiment's cp, with the
// lease and the freshness window dropped). The project's two switches (SAMPLE OFFLOAD, FX OFFLOAD) and its excluded tracks
// are asked of the Rytm's mod as one message; the mod answers; nothing is renewed.
//   wire: F0 7D 52 54 5A 01 62 <bits 0..3> <excluded tracks lo 7 bits> <hi 5 bits> F7, answered 2D 01 10 62 <0 done,
//         1 refused>. No Rytm build has this op yet (the wire layout is provisional until the Rytm side, stage S5).
//   who is asked: only a Rytm whose hello has the mod command and the capability bit of what is wanted (the hello's caps2:
//         ui/remote.h kCaps2OffloadSamples / kCaps2OffloadFx, unassigned today, so today nothing is ever sent). What the
//         Rytm cannot do is shown as "needs a newer Rytm build".
//   when: after every hello (the Rytm's state is gone with its link), and at once on a change. Never renewed, no lease:
//         the Rytm keeps what it was told until the next hello. A refusal is kept until the next hello. Op 63 (the
//         experiment's automatic gates) is not sent.
// Control side (core 3 on the Pi), cold.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

// NOTE (decided 2026-12-05 night, for the owner): 0x62 meant the experiment's 3 s lease. S5 gives the ask a fresh op number
// before any capability bit is assigned, so an old experiment mod can never read it with the old meaning.
constexpr uint8_t kOpCp = 0x62;
enum : uint8_t { kOffSamples = 1, kOffFx = 2 };   // the bits of the ask and of the capability set
constexpr int kOffTrackMask = 0xFFF;              // the Rytm's 12 tracks
enum CpState : uint8_t { kCpOff, kCpNoLink, kCpRefused, kCpNeedsBuild, kCpAsking, kCpOn };

void cp_set(int bits, int excl);    // what the project wants (bits 0..3, excluded tracks 0..0xFFF); sent at the next tick
int cp_want();
int cp_excl();
int cp_can();                       // the capability bits of the Rytm's hello (0 when it has none or no mod command)
bool cp_needs(int bit);             // the project wants this switch and the Rytm cannot do it ("needs a newer Rytm build")
int cp_on();                        // the bits the mod confirmed (0 after a hello until it answers)
CpState cp_state();
const char* cp_state_name(CpState s);
void cp_hello(bool host_cmd, int can);   // the Rytm's hello: its mod command there or not, and what it can offload
void cp_ack(int status);            // 2D 01 10 62 <status>
void cp_tick();                     // mod::tick
int cp_json(char* o, int cap);      // {"want":3,"can":3,"excl":0,"on":3,"state":"on"}
void cp_reset();                    // mod::reset

}  // namespace mod
}  // namespace core
