// core/mod/rytm_lfo2.h - LFO 2: the Rytm's own LFO a second time on each track (rytm-mods 0026 "lf2"; docs/HELLO-OPS.md
// "LFO 2" there), host side. The Rytm runs its stock LFO pass again over LFO 2's own settings and state, adding into the
// same words as its LFO 1, but only while its send FX are stopped (FX OFFLOAD on, the gate closed: rytm_fxrep.h). It
// stores nothing: the host keeps the settings and sends them. Here the settings live per kit, eight a track (T1..T12 and
// the FX track), as "#LFO2" lines in the kit's LFO file (core/lfo.h: a comment line, so a build without LFO 2 skips it
// and an old file loads with LFO 2 off). No p-locks, scenes or PERF on them; stopped, it runs on as the stock LFO does.
// Wire (rytm_out.h kHostCmd; only to a Rytm whose hello has caps3 bit 5, never to an older mod):
//   5A 01 0D 00                                                   off: every kit's table cleared (a step to the base)
//   5A 01 0D 01 <kit> <t> {<hi> <lo>} x 8                         one track of one kit (t 0..12)
//   5A 01 0D 02 <kit> <mask lo7> <mask hi6> {{<hi> <lo>} x 8} x n   a kit's tracks in the mask (n of them, in order); the
//                                                                  kit's other tracks off. 0.6.1: this side always lists
//                                                                  all 13 (mask 7F 3F), so an off track's words left on the
//                                                                  Rytm by an earlier table, project or edit are reset
// 0.6.1: a track that is off goes out at the defaults (DST 127), in 0D 01 too: its other values stay here (the file, the
// console) but never sit on the Rytm under a DST of None, where one DST turn on its page would play them at once.
// The 8 values are the stock LFO's words 1..8 in the stock order MUL WAV MOD DST SPD FAD SPH DEP, each the word >> 1 in 14
// bits (v = hi << 7 | lo, the word v << 1). A knob value k (0..127; SPD, FAD, DEP signed -64..63 as k + 64) is the word
// k << 8, so hi = k and lo = 0 here. MUL <= 23, WAV <= 6, MOD <= 4, DST <= 41 (the track's own word 0..41) or 127 (the
// track off: the Rytm runs a track only with DST <= 41). Refusals 2D 01 10 0D <1 malformed / 2 not available>.
// DST: only a word the stock LFO's DST picker offers on that track (Lf2DstTable below, from core/mod/lfo2_dst.json: per
// Rytm machine, and the FX track's own). The console refuses others; a file's other DST loads as off; a track whose DST
// is not in its machine's list now (the machine changed) is sent as off, its setting kept.
// The Rytm's own LFO 2 page (its LFO key's page 2) edits the same tables and reports each edit as 2D 01 17 (lf2_report):
// kept here as the host's own setting, not sent back (one 0D of it only when it crossed a 0D of its track or dropped
// a host edit not yet sent: kLf2RaceMs).
// The Rytm keeps one table a kit (128) and switches with its active kit by itself. It stops LFO 2 (a fade) at a port drop,
// at a new hello and when its gate opens after LFO 2 ran, and then waits for the host's next table. So this side sends:
// at a hello 00, the active kit's table, then every other kit of the project that has a track on (from the RAM store,
// one at a time); at a project change the same; at a kit change and when the gate closes the active kit's table; an
// edit as the one track (several in one gap: the kit); the walk at most one kit every kLf2WalkGapMs and only while rp's
// cap has credit (rytm_param.h kBytesPerS: every 0D's bytes are charged to it; the rest goes at once, a debt as a p-lock's),
// or one after kLf2WalkStarveMs without credit (a saturated link never holds the project's other kits back for good).
// Op 07's answer (2D 01 11, rytm_param.h) carries LFO 2's state in
// 4 bytes after pm's 8: <flags> <running mask lo7> <hi6> <why>; flags bit 0 in place, 1 refused at boot, 2 on (a table
// in force), 3 the gate closed, 4 ran in the last block, 5 fading. It is asked every kLf2PollMs on a link with bit 5 while
// a track of some kit of the project has LFO 2 on (and once after a send, to confirm), and an
// answer that says off while the gate is closed and the active kit has a track on (a stop the host did not see) sends
// that kit's table again. A Rytm without bit 5 answers 8 bytes: nothing is read there. Control side, cold; CORE_POLY.
#pragma once
#include <stdint.h>

namespace core {
namespace mod {

constexpr uint8_t kOpLfo2 = 0x0D;     // 5A 01 0D ...; refusals 2D 01 10 0D <status>
constexpr int kLf2CapsBit = 32;       // the hello's caps3 bit 5: LFO 2 (the Rytm's clone passed its checks, the FX gate is there)
constexpr int kLf2Tracks = 13;        // T1..T12, FX (t 12)
constexpr int kLf2Params = 8;
enum : uint8_t { kL2Mul = 0, kL2Wav, kL2Mod, kL2Dst, kL2Spd, kL2Fad, kL2Sph, kL2Dep };
constexpr int kL2DstOff = 127;        // DST: the track off
constexpr int kL2DstMax = 41;         // DST 0..41: the track's own word (the Rytm's effective word 26 + 42 t + DST)
constexpr uint32_t kLf2GapMs = 20;    // one 0D at most this often (a knob turned: the latest values)
constexpr uint32_t kLf2WalkGapMs = 100;   // the walk's kits at most this often (and only while rp's credit lasts)
constexpr uint32_t kLf2MachSettleMs = 50;   // a machine changed: the kit again this long after the last change, its kit's 3B and load first
constexpr uint32_t kLf2MachSettleCapMs = 1000;   // ... or this long after the first change (changes that never settle)
constexpr uint32_t kLf2WalkStarveMs = 1000;   // no credit this long while the walk waits: one kit anyway (its own share)
constexpr uint32_t kLf2RaceMs = 250;  // a 2D 01 17 this soon after a 0D of its track may have crossed it: adopted and sent once
constexpr uint32_t kLf2PollMs = 1000; // 07 asked this often on a link with bit 5 (LFO 2's state for the console and web)
constexpr int kLf2MsgMax = 7 + 5 + 16 * kLf2Tracks;   // the longest 0D (a kit with all 13 tracks): 220 bytes with F0 .. F7

// A track's settings as the Rytm's LFO page shows them: MUL 0..23, WAV 0..6 (TRI SIN SQR SAW EXP RMP RND), MOD 0..4
// (FREE TRIG HOLD ONE HALF), DST 0..41 or kL2DstOff, SPD FAD DEP -64..63, SPH 0..127.
struct Lf2Track { int16_t v[kLf2Params]; };
// the Rytm's page's: off (DST kL2DstOff), SPD 48, MUL 4 (x16), the rest 0. A file has no line for a track at the
// defaults, so an earlier 0.6.0 test build's track at its defaults then (MUL 1, off) loads as MUL x16: off either way,
// nothing sounds different; kept as the stock page's default
void lf2_defaults(Lf2Track* t);
bool lf2_valid(int param, int v);   // the range (DST 0..41 or off; a track's list: lf2_dst_ok)
const Lf2Track& lf2_get(int track);
bool lf2_on(int track);             // DST <= kL2DstMax
uint32_t lf2_mask();                // bit t: track t on (the active kit's)
// an edit of the active kit's (the console, the web): false out of range, a DST not in the track's list now
// (lf2_dst_ok) or the kit unknown (0.6.1: it would land in the project's default file); marks the kit's LFO file for
// saving and the track for sending; logged with its source (lf2_cmd_source)
bool lf2_set(int track, int param, int v);
int lf2_track_index(const char* s, const char** end = nullptr);   // "T3" / "fx" -> 0..12, -1 none
const char* lf2_param_name(int param);   // "MUL" .. "DEP" (the file's order); "" out of range
int lf2_param_index(const char* s);      // "spd" -> kL2Spd (any case), -1 none
const char* lf2_wave_name(int w);        // "TRI" .. "RND"
const char* lf2_mode_name(int m);        // "FREE" .. "HALF"
const char* lf2_mul_name(int m);         // "x1" .. "x2k", ".1" .. ".2k"

// ---- the DST table (core/mod/lfo2_dst.json; core/mod/rytm_lfo2_dst.h is generated from it by tools/gen_lfo2_dst.py):
// lists of (word, the stock display name), one per Rytm machine (machine 0..52 as the 33 says), the FX track's
// (kLf2DstFx) and a sound track's whose machine is unknown (kLf2DstUnknown: no 33 yet, or a machine not in the table)
struct Lf2DstWord { uint8_t word; const char* name; };
constexpr int16_t kLf2DstFx = -1, kLf2DstUnknown = -2;
struct Lf2DstList { int16_t machine; uint8_t n; const Lf2DstWord* w; };
struct Lf2DstTable { const Lf2DstList* lists; int n; bool provisional; };   // provisional: not yet from the stock picker
const Lf2DstTable& lf2_dst_table();
void lf2_dst_table_set(const Lf2DstTable* t);   // tests: another table (nullptr: the built-in one)
const Lf2DstList* lf2_dst_list(int track);      // the track's list now (its machine's; FX the FX track's); null none
bool lf2_dst_ok(int track, int dst);            // dst in that list, or kL2DstOff
// dst in a list the track can have (a sound track: any machine's or the unknown one; FX its own), or kL2DstOff: what a
// file may hold (the machines of a kit not active are not known here)
bool lf2_dst_any(int track, int dst);
const char* lf2_dst_name(int track, int dst);   // its name in the track's list now; null none

// ---- the wire
uint16_t lf2_word(int param, int v);     // the stock word (knob << 8; signed ones + 64)
int lf2_msg_off(uint8_t* out, int cap);                                   // F0 .. F7, its length (0: no room)
int lf2_msg_one(int kit, int t, const Lf2Track& s, uint8_t* out, int cap);
int lf2_msg_kit(int kit, const Lf2Track* tab, uint8_t* out, int cap);     // tab[kLf2Tracks]; every track (0.6.1), off ones at the defaults
// LFO 2's 4 bytes of op 07's answer (from 2D 01 11's bytes after the kind: pm's 8 first); false: an older answer (< 12)
struct Lf2Status { uint8_t flags; uint16_t mask; uint8_t why; };
bool lf2_decode_status(const uint8_t* b, int n, Lf2Status* out);

// ---- the kit's file (core/lfo.cpp): "#LFO2 T3 MUL WAV MOD DST SPD FAD SPH DEP", a line a track that is not at the
// defaults; anything else after "#LFO2" is a comment. 0.6.1: only the kit's own file (/.rytm/lfo/<key>/kNNN.txt) is read
// for them, never the project's default file (/.rytm/lfo/<key>.txt, which a kit without a file of its own loads for its
// LFOs): a row there played on every such kit, set on none of them. A default file that has "#LFO2" lines is kept as it
// is; its rows are said once a project (the log, lf2_default_note), and no kit takes them. Read tolerantly: fields after the eight are ignored (a later
// build's), a value out of range is clamped, a DST not in lf2_dst_any is off (the rest of the line kept), a line with a
// bad track, fewer than eight values or a value that is not a number is skipped; each logged (the active kit's load)
void lf2_load_begin();                         // a load starts: every track at the defaults
bool lf2_line_in(const char* b);               // a file's line: true when it is a "#LFO2" line taken
// a line of the project's default file read for a kit without its own, or while the kit is unknown (lfo.cpp): its
// "#LFO2" lines noted, not taken
void lf2_default_line(const char* b);
int lf2_line_out(int track, char* b, int cap); // track's line with its "\n" (0: at the defaults, no line)
void lf2_loaded(int kit);                      // the load ended: kit's settings (kit -1 the project's own file)
// the FX OFFLOAD notice's line (core/ui/page_project.cpp) when the project's default file has LFO 2 rows that no kit
// takes: "DEFAULT LFO 2 ROWS: OFF"; 0 (out "") otherwise
int lf2_default_note(char* out, int cap, int width);
void lf2_rekey(const char* project);           // lfo::rekey: the settings are project's now (a rename: no new project)
// another kit's settings from a file's text (its own file's: the walk at a hello / project change); false: no LFO 2 track on
bool lf2_parse_text(const uint8_t* d, uint32_t n, Lf2Track* tab);

// ---- the link
void lf2_hello(int caps3);                     // the Rytm's hello (every one: a new link or a re-hello's answer)
void lf2_link_lost();                          // its USB gone: nothing sent until the next hello
void lf2_ack(int status);                      // 2D 01 10 0D <status>
void lf2_status(const uint8_t* b, int n);      // 2D 01 11's bytes after the kind (pm's 8, then LFO 2's 4 when there)
// 2D 01 17 <kit> <t> {<hi> <lo>} x 8 (b from <kit>): an edit on the Rytm's own LFO 2 page (rytm-mods 0026 "lf2p"), the
// track's eight words as 0D 01 carries them (a track off: DST 127). The host's state from then on: the active kit's
// settings (saved with the kit, /status), a kit not active into its file (lfo::put_kit_line). Not sent back as a 0D, but
// once inside the race window (kLf2RaceMs, above): the report's values as they are (a DST not in the track's list here
// too, as the Rytm holds them without a race). A DST in no list of the track is shown (and saved) here, but every full send and the next load make it off
// Malformed (not 18 bytes, kit > 127, t > 12, a value out of range): ignored, counted, logged at most once a second
void lf2_report(const uint8_t* b, int n);
void lf2_tick(uint32_t ms);                    // mod::tick: the sends due, the poll
bool lf2_capable();                            // the hello said caps3 bit 5 and the link is up
// ---- what is on, shown (0.6.1: FX OFFLOAD on by default starts a kit's saved rows, which ran nowhere before). The log
// lists the active kit's rows on each kit load (kLf2RowsLoadMs later: its machines' 33s first, for the DST names), when
// a late 33 has settled under a row on, and each time the gate closes: a line saying whether they run, then one a row
// ("lf2: kit 7 2 rows (running)" / "(saved, FX OFFLOAD off)" / "(saved, no LFO 2 link)", then "lf2: kit 7 T1 DST VOL WAV
// EXP MOD TRIG DEP -64 MUL x16 SPD 48 FAD 0 SPH 0"), at most kLf2RowsPerTick lines a control tick; "lf2: kit 7 no rows"
// with a Rytm that has LFO 2, only when it changes (the first listing after a hello, or rows before). A gate that flaps
// can't flood the log: one listing at most a kLf2RowsGapMs (a later one waits), and the same listing (kit, running or
// not, rows and their machines) again only after kLf2RowsSameMs.
constexpr uint32_t kLf2RowsLoadMs = 300;
constexpr uint32_t kLf2RowsGapMs = 1000;
constexpr uint32_t kLf2RowsSameMs = 60000;
constexpr int kLf2RowsPerTick = 4;
// track t's row of the active kit, as the log has it after "lf2: kit K ": "T1 DST VOL WAV EXP ..." (a DST not in the
// track's list now: "W<n>", as the web names it); 0 when the track is off
int lf2_row_text(int t, char* out, int cap);
const char* lf2_dst_label(int t, int dst, char* buf, int cap);   // lf2_dst_name, else "W<n>"
// the tracks on, for a screen line of width characters: "LFO 2 ON: T1 T3 FX", or "LFO 2 ON: 9 TRACKS" when the names
// do not fit; 0 (out "") when no track is on
int lf2_on_line(char* out, int cap, int width);
// ---- 0.6.1: every row change in the log with its source (where a row came from, from a black box). One line a change:
// "lf2: kit 7 FX now DST 37 CVOL WAV TRI MOD FREE DEP -40 MUL x16 SPD 48 FAD 0 SPH 0 (Rytm page)", "lf2: kit 7 T3 now off
// (console)" (a DST's name only where the kit's machines are known: the active kit, the FX track). Sources: the console,
// the web (lf2_cmd_source: the Pi's web page sends the console's lf2= lines), the Rytm's LFO 2 page (2D 01 17), RELOAD KIT,
// RESTORE KIT, SAVE KIT to another kit ("(SAVE KIT from kit 2)"). A kit load is the row listing's (above: "..., loaded
// from its file"). Rate: a track's changes at most one line a kLf2ChgGapMs - the first at once, those after it as one
// line with the latest values and the count ("(Rytm page, 12 edits)"; a knob turned); a change that changes nothing is
// no line. The active kit's lines wait their turn (the latest kept); another kit's (the kits' ops, a RELOAD ALL) at
// most kLf2ChgBurst a kLf2ChgGapMs, the rest counted in one line ("lf2: 40 more row changes not logged").
// Kept as they are (2026-12-20): RELOAD KIT brings back a row cleared but not saved (stock reload semantics);
// SAVE KIT to another kit copies its rows. Both logged.
enum Lf2Src : uint8_t { kL2SrcConsole = 0, kL2SrcWeb, kL2SrcPage, kL2SrcReload, kL2SrcRestore, kL2SrcSave };
constexpr uint32_t kLf2ChgGapMs = 1000;
constexpr int kLf2ChgBurst = 8;
void lf2_cmd_source(Lf2Src s);   // the source of the console lines that follow (the Pi: the web's, else the console's)
// kit's rows changed from before to after (both [kLf2Tracks]) by a kits op (core/bundle/kits.cpp); from: SAVE KIT's
// source kit (0..127). Each track that differs logged
void lf2_rows_changed(int kit, const Lf2Track* before, const Lf2Track* after, Lf2Src src, int from = -1);
// ---- the console: "lf2" (the state, every track on), "lf2=T3" (a track), "lf2=T3:KEY:VALUE" (KEY mul wav mod dst spd fad
// sph dep; dst also "off"; wav / mod also by name), "lf2=T3:off", "lf2=send" (the active kit again), "lf2=status" (asks 07).
// False: not "lf2..."
bool lf2_command(const char* p, char* out, int cap);
// "\"lf2\":{\"cap\":0|1,\"kit\":K,\"lk\":0|1,\"gate\":0|1,\"st\":{\"known\":0|1,\"fl\":F,\"run\":M,\"why\":W},\"refused\":R,
// \"t\":[[8 values] x 13],\"mach\":[12 machines],\"act\":[[t,\"DST\"] ...]}" (act: the tracks on, each with its DST's name
// as lf2_dst_label; K 1..128, 0 unknown; lk: the kit's LFO file kept as it is, not
// written (lfo::file_locked); gate: the Rytm's FX stopped (rytm_fxrep.h); mach: per sound track its Rytm machine, -1
// unknown: the web's DST list is that machine's in core/mod/lfo2_dst.json)
int lf2_json(char* out, int cap);
// dst_refused: tracks sent as off because their DST is not in the track's list now; reports: the Rytm's page edits taken
// (2D 01 17, lf2_report), reports_bad: those ignored (malformed)
// rows_logged / rows_skipped: the row listings written to the log, and those left out as a repeat (lf2_row_text below)
// chg_logged / chg_dropped: the row change lines written, and another kit's left out over kLf2ChgBurst (counted)
struct Lf2Stats { uint32_t msgs, offs, ones, kits, walked, bytes, refused, polls, heals, dst_refused, reports, reports_bad, rows_logged, rows_skipped, chg_logged, chg_dropped; };
const Lf2Stats& lf2_stats();
void lf2_reset();                              // tests (mod::reset): defaults, nothing sent, no link

}  // namespace mod
}  // namespace core
