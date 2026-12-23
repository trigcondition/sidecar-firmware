// core/mod/rytm_icl.h - the Rytm's instruction-cache half lock, host side (a test build's switch, for an A/B with the
// load meter, rytm_load.h). A Rytm firmware with it (rytm-mods 0026 "icl") locks 256 lines of its audio interrupt's
// code in half of its instruction cache when asked, and unlocks when asked; it is off after every boot and nothing is
// stored. This side only sends what the user asks (console or web page) and keeps the Rytm's last answer.
// Wire (rytm_out.h kHostCmd): host -> Rytm F0 7D 52 54 5A 01 64 <cmd> F7, cmd 0 = lock off, 1 = lock on (again: the
// lines loaded again), 2 = the SRAM fetch probe (can the Rytm run code from its internal SRAM: two timed runs of a
// loop, from DDR and from the SRAM; p_res 1 ran, 2 not run, 3 / 4 a fault in the DDR / SRAM run, | vector << 8),
// 3 = the cache-push check (does CPUSHL push a line named by set and way, or by its address: CACR[SPA]; spa = A |
// B << 8 | 0x10000, A 2 = by set and way reached memory (1 not), B 3 = by address reached memory; read from A: A 2 by
// set and way (B then 2 or 3), A 1 with B 3 by address, A 1 with B 1 neither; 0x20000 not run, the lock on), 4 = the
// state only; answered 2D 01 64 <ver 1> <nw 14> {<word: 5 x 7 bits, MSB first>} x 14
// (IclAns's fields in order); refused 2D 01 10 64 1 (a firmware without the lock, an OS without its table, or a
// command that firmware does not have). The answer's caps word says what the firmware can do (bit 0 the lock, 1 the SRAM
// probe, 2 the cache-push check, 3 the second table). cmd 1 takes an optional table byte (5A 01 64 1 <0|1>: table 0 or
// the second table; none: table 0, the form every firmware knows); the state word is then 1 (on, table 0) or 2 (on, table 1).
// Control side (the console, the web page through it). CORE_POLY builds only.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kOpIcl = 0x64;        // 5A 01 64 <cmd>; 2D 01 64 the answer (core/seq/seq.h kStateCmd kinds)
constexpr uint8_t kIclVer = 1;
constexpr int kIclWords = 14;
enum : uint8_t { kIclOff = 0, kIclOn = 1, kIclProbe = 2, kIclSpa = 3, kIclState = 4 };
constexpr uint32_t kIclCapLock = 1, kIclCapProbe = 2, kIclCapSpa = 4, kIclCapTable = 8;
// the Rytm's answer. t_apply, p_sram, p_ddr: the Rytm's bus clock (132 MHz). p_res: the SRAM probe (0 not run). spa:
// the cache-push check (0 not run)
struct IclAns {
  uint32_t seq, caps, state, applies, offs, tab_os, tab_n, cmd, res, t_apply, p_res, p_sram, p_ddr, spa;
};
bool icl_decode(const uint8_t* b, int n, IclAns* out);   // 2D 01 64's bytes after the kind; false: not version 1
void icl_answer(const uint8_t* b, int n);                // 2D 01 64 from the Rytm
void icl_ack(int status);                                // 2D 01 10 64 <status>
// the console: "icl" (what the Rytm said last; before any answer "icl: unknown", with " lockable" while the load
// meter's last window says the firmware has the lock: rytm_load.h kLoadIclCaps), "icl=on" (the old frame), "icl=on:0",
// "icl=on:1" (a table byte: refused here once an answer says there is no switch), "icl=off", "icl=state", "icl=probe",
// "icl=spa" (asks the Rytm). False:
// not "icl..."
bool icl_command(const char* p, char* out, int cap);
int icl_line(char* b, int cap);   // "icl: on applies 2 offs 1 table 74/256 apply 70.1us caps 7[ tbl 1][ probe sram 9.0us ddr 9.0us][ push by address (set and way 1, address 3)]" (tbl: caps bit 3 and the lock on)
bool icl_known();                                        // the Rytm answered since the reset
bool icl_refused();                                      // it refused the last command
const IclAns& icl_last();
void icl_reset();                                        // tests

}  // namespace mod
}  // namespace core
