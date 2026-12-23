// core/lfo.h - the Sidecar's own LFOs (docs/lfo.md): kLfos of them (26 on the Pi and the Mac - two a Rytm track, A and
// B - and 4 on the Sidecar Mini), each on one target:
//   V1..V8    a Sidecar voice's P1..P16 (whatever machine plays it, user machines too): modulated in the engine, on
//             top of the Rytm's value (its knob, a p-lock): x.p[k] = base + depth x wave, clamped to 0..127.99, the
//             base the Rytm's last report. A built-in machine reads it at its next block (Plaits interpolates within
//             the block); a user machine gets it as a parameter call, at most every kUserMs.
//   FX1, FX2  the send FX's P2..P5 (core/fx/send_fx.h): fx::control.knob, the base the Rytm's last 0x20.
//   I1..I8, B1..B3  (fx-ins) a voice's / a bus's INSERT slot params (core/fx/insert.h): an offset on top of the knob.
// (1026: the Rytm's own sound parameters as MIDI CC targets are gone: a CC sets the Rytm's stored value, so an LFO on
// one changed the instrument's state. A Rytm-side SysEx modulation path may come later.)
// Waves SINE TRI SAW+ SAW- SQR S&H RND (random, smooth) and DESIGN (16 steps drawn by the user: a value and a shape
// each, HOLD / RAMP to the next / SMOOTH). Rate: free (0.02..20 Hz) or synced to the Rytm's MIDI clock (1/32 .. 8 bars,
// triplets and dotted; with no clock or stopped it runs on at the last tempo). Retrig: FREE, TRIG (the target's trig:
// the voice's 0x04; FX: any trig, a voice's or a Rytm track's note), PLAY (the Rytm's Start).
// Settings per kit (1026; the Rytm's own LFOs are per kit): /.rytm/lfo/<project>/kNNN.txt (kit 1..128, a line per
// LFO), switched when the Rytm names another active kit (kit_changed) or project, written by idle_save(); a kit
// without its own file starts from the project's /.rytm/lfo/<project>.txt (the pre-1026 per-project file), which is
// also what is used while the Rytm has not named a kit (a build without the kit report).
// Everything runs on the control side (where engine_sysex runs), between blocks: tick() from the platform's loop.
#pragma once
#include <stdint.h>

#include "fx/send_fx.h"   // RYTM_SENDFX_LARGE
#include "mod/target.h"

// 0.5.0 (spec-050 1.1): the LFOs are a source of the modulation layer (core/mod): core/mod owns their targets, their
// bases and the writes. CORE_MOD_LFO 0 keeps 0.4.0's own write path compiled (the rollback; removed in Phase 2).
#ifndef CORE_MOD_LFO
#define CORE_MOD_LFO 1
#endif

namespace core {
namespace lfo {

// 0.5.0 (the owner, LFO FINAL 2026-11-12): 26 on the Pi (and the Mac), 2 a track - T1..T12 and the FX track - LFO i
// being track i / 2's A (even i) or B (odd i). 0.5.0 owner test (2026-11-13): A and B alike target the Sidecar's own
// only (the voices, inserts, the master, the send FX, the sends, the OUT routes): never RT1..RT12 / RFX, so no LFO uses
// the Rytm link (set, the console, the page, the web refuse it; a file's line on one loads OFF): an LFO on a Rytm param
// made the whole Rytm slow. The Mini keeps its 4 (no tracks, no A / B).
#if RYTM_SENDFX_LARGE
constexpr int kLfos = 26;
constexpr bool kPerTrack = true;
#else
constexpr int kLfos = 4;   // the Sidecar Mini
constexpr bool kPerTrack = false;
#endif
constexpr int kTracks = 13;   // T1..T12, FX (kPerTrack)
// LFO i's track (0..11 T1..T12, 12 FX; -1 on the Mini) and slot (0 A, 1 B); the LFO of a track's slot
constexpr int track_of(int i) { return kPerTrack ? i / 2 : -1; }
constexpr int slot_of(int i) { return kPerTrack ? i % 2 : 0; }
constexpr int lfo_of(int track, int slot) { return kPerTrack ? 2 * track + (slot & 1) : track; }
constexpr int kSteps = 16;
constexpr uint32_t kUserMs = 5;  // a user machine's parameter call at most this often
enum Wave : uint8_t { kSine, kTri, kSawUp, kSawDown, kSquare, kSampleHold, kRandom, kDesign, kWaves };
enum Retrig : uint8_t { kFree, kOnTrig, kOnPlay, kRetrigs };
enum StepShape : uint8_t { kHold, kRamp, kSmooth, kShapes };
// Targets: 0 OFF, 1..8 V1..V8, 9 / 10 FX1 / FX2; fx-ins (CORE_POLY builds): 11..18 I1..I8 the voices' INSERT chains,
// 19..21 B1..B3 the buses' (core/fx/insert.h; params 0..7: slot A P1..P4, slot B P1..P4; ins1112: 8..11 the chain's
// POST EQ HPF / LPF / LOW / HIGH; an offset on the knob / lock); 22..29 O1..O8 the voices' OUT route (core/fx/out.h;
// params 0..2: LEV PAN WID, an offset on the knob). 0.5.0 (spec-050 1.6): 30 31 M1 M2 the master's two chains (params as
// an INSERT chain's), 32 MFX the master's LEV and MIX1..4 (0..4), the bus slots' send TYPE MIX B1A..B3B (5..10), 33..44 S1..S12 a Rytm track's sends to FX1 / FX2
// (0..1: F1 F2), 45..52 X1..X8 a voice's sends to the buses (0..2: B1..B3); all through core/mod (an LFO file naming
// one is locked on 0.4.0, as any line it does not read). 0.5.0 (rytm-param-mod): 53..64 RT1..RT12 the Rytm tracks' own
// sound parameters and 65 RFX its FX track's (core/mod/rytm_param.h): params the words an offset may move (kRtWords /
// kRfxWords in lfo.cpp; the file names the word); since the owner's test no LFO may take them (target_ok): the ids,
// names and words stay for the files and the other layer users.
#if CORE_POLY
constexpr int kTVoice = 1, kTFx = 9, kTIns = 11, kTOut = 22, kTMaster = 30, kTMfx = 32, kTSnd = 33, kTIsnd = 45,
              kTRt = 53, kTRfx = 65, kTargets = 66;
#else
constexpr int kTVoice = 1, kTFx = 9, kTIns = 11, kTargets = 11;
#endif
constexpr int kDivs = 19;        // synced rates: 1/32 .. 8 bars
constexpr int kFreeRates = 128;  // free rates: 0..127

struct Settings {
  uint8_t target;          // 0..kTargets-1 (above)
  uint8_t param;           // the target's parameter: P1..P16 (0..15), FX P2..P5 (0..3)
  uint8_t wave;            // Wave
  uint8_t rate;            // free: 0..127 (0.02 Hz x 1000^(rate / 127)); synced: 0..kDivs-1
  uint8_t sync;            // 0 free, 1 the Rytm's clock
  uint8_t retrig;          // Retrig
  int8_t depth;            // -64..63: the swing around the base, in parameter steps
  uint8_t base;            // unused since 1026 (the Rytm's CC targets' base; kept in the file's lines)
  int8_t step[kSteps];     // DESIGN: each step's value -64..63
  uint8_t shape[kSteps];   // DESIGN: each step's StepShape
  int8_t fade;             // -64..63 as the Rytm's own LFO: < 0 fades the depth in, > 0 out, 0 off (below)
};
// ---- FADE (0.6.0): the depth times a gain that runs from the fade's start - 0 to 1 (fade < 0, in) or 1 to 0 (> 0, out) over
// fade_len_s(fade), then stays: the Rytm's own LFO's line and lengths (lfo.cpp fade_at: by FADE & 63, so -1 and +63 are
// the fastest, 4 ms, and -64 the slowest, 3.3 minutes). It starts when the LFO restarts (TRIG: its trig, PLAY: the
// Rytm's Start), when FADE is edited and when the kit's settings load; FREE never restarts it (use TRIG or PLAY for
// fades). It scales what the layer gets (every target, the Rytm's params too) and what the look-ahead sends. FADE 0: no
// gain at all, the output as before the setting existed. The file's line carries it after DESIGN only when not 0 (an
// older build reads the line and ignores it).
uint32_t fade_step(int fade);         // the Rytm's envelope step a 32-sample block (of 0x3fffffff; fade 0: 0)
float fade_len_s(int fade);           // the fade's length in seconds (fade -64..63, 0: 0)
float fade_gain(int fade, float t);   // the gain t seconds after the fade's start, 0..1 (fade 0: 1)
float fade_now(int i);                // LFO i's gain at the latest tick (1 without a fade)

const Settings& get(int i);
// The control side's edits (the page, the console): each takes effect at the next tick. False: out of range, or a
// target LFO i may not have (target_ok).
bool set(int i, const Settings& s);
// LFO i may have target t: never a Rytm target (RT1..RT12, RFX; 0.5.0 owner test), and (kPerTrack) OFF, a target of its
// track's own set (own), or any other while its track's LINK is on (link)
bool target_ok(int i, int t);
// ---- LINK (0.6.0, docs/lfo.md "Own track and LINK"): one setting a track (T1..T12, FX; kPerTrack only), kept per kit
// in the kit's LFO file as the line "#LINK <13 x 0/1>" (T1 first). Off, the default: the track's two LFOs take only the
// track's own targets. On: every target (as before 0.6.0). The Mini has no tracks: no setting, the whole list.
// A file without the line (from before 0.6.0, or saved by an older build, which drops it): LINK is on for exactly the
// tracks whose LFOs already hold a target outside their own set, so every stored target keeps playing.
// Track `track`'s own set: a sound track's voice (V), its INSERT chain (I), its OUT route (O), its sends to the buses (X)
// and the track's sends to FX1 / FX2 (S); the FX track's: FX1, FX2, B1..B3, M1, M2, MFX. OFF is not in it (always allowed).
bool own(int track, int target);
bool link(int track);                // the track's LINK is on (the Mini: always)
uint32_t link_bits();                // bit t: track t's LINK
// The LFO that keeps the track's LINK on: the first of its two on a target outside the own set; -1 none (LINK may go off)
int link_holder(int track);
// "LFO 2 ON FX1: LINK STAYS ON" into b for the holder ("" none): the page's footer, the web, the touchscreen
const char* link_holder_text(int track, char* b, int cap);
// Sets the track's LINK. Turning it off while one of its LFOs is on another track's target is refused (false; nothing
// changes, link_holder names the LFO): the user retargets that LFO or switches it off first.
bool set_link(int track, bool on);
// the highest target LFO i may have (the page's TGT list ends there: before RT1)
int target_max(int i);
// LFO i's name: "T3A", "FXB" (kPerTrack; the console, the file), "3" on the Mini; -1 from lfo_index: not a name
const char* lfo_name(int i, char* b, int cap);
int lfo_index(const char* s, const char** end = nullptr);   // "T3A" / "fxb" / "5" (N 1..kLfos) -> 0..kLfos-1, -1 none
// 0.5.0 (LFO FINAL): the Rytm link is saturated (core/mod/rytm_param.h rp_saturated) while an LFO targets the Rytm: the
// page, the touchscreen and the web say "RYTM LINK FULL: LFOs update slower" (releases and p-locks keep priority)
bool link_full();
void defaults(Settings* s);
void preset(Settings* s, int which);   // DESIGN presets: 0 RAMP, 1 TRI, 2 STEPS, 3 RANDOM
constexpr int kPresets = 4;
const char* preset_name(int which);

// ---- the engine's hooks (control side)
// every pass of the control loop. 0.5.0: a forwarder to mod::tick (core/mod/mod.h) for one release (removed in 0.6.0):
// the platforms call mod::tick; tests, the emulator lib (core_c_lfo_tick) and older callers keep meaning the same
void tick(uint32_t us);
void waves(uint32_t us, uint32_t dus);                  // mod::tick's source: the clock position, each LFO's offset
// The look-ahead for the Rytm's own params (core/mod/rytm_param.cpp): a record sent at us (now_us()-based, after the
// latest tick) that the Rytm ramps to over ramp_us should carry what the LFOs on Rytm word t (mod::rytm_tid) will hand
// the layer when the ramp lands - a held shape's (SQR, S&H, a DESIGN HOLD step) half way, so a step's ramp is centred on
// the step. Returns that minus what they handed it at the latest tick, in steps: the phase on at the rate (synced: the
// clock on at its tempo; a retrig due from 0), S&H / RND drawn on a copy of the generator (their next values are known).
// 0: no LFO on t (or the Rytm stopped, the trial switch off: none hands it one). held_out: a held shape is on t (its
// changes ramp at the grid: a step's ramp centred on it, however fast the steps). A jump inside a continuous shape (a
// SAW's reset, a DESIGN RAMP step into the next level) is looked at a whole ramp ahead like the rest of it, so its ramp
// ends on the jump: centred half a ramp (about 2.7 ms) before it. A retrig is known only once it came
float ahead(mod::Tid t, uint32_t us, uint32_t ramp_us, bool* held_out = nullptr);
// The same for every Rytm word at once (the sender's grid slot: each RT LFO stepped once, whatever the entries): out[]
// (kLfos at most) each RT LFO with a depth, its word, its share as ahead() gives it, held as ahead's held_out; the count
// (0: none, the Rytm stopped, the trial switch off). An entry sums the shares of its word's LFOs (ahead()'s order)
struct Ahead { mod::Tid t; float dv; bool held; };
int ahead_all(uint32_t us, uint32_t ramp_us, Ahead* out);
mod::Tid tid_of(int target, int param);                 // an LFO target's id on the layer (0: OFF)
void clock(uint8_t status, uint16_t spp);               // fx::clock_in's MIDI realtime / SPP (F8 FA FB FC F2)
void midi_in(uint8_t status, uint8_t d1, uint8_t d2);   // the Rytm's channel messages: its notes (an FX target's TRIG)
void voice_params(int vi, float* p, int np, bool trig); // voice_report: the bases (mod::voice_params), a trig's retrig
uint8_t fx_knob(int slot, int knob, uint8_t v);         // take_sendfx: knob 0..5 of FX slot reported v (mod::fx_knob)
float base_of(int vi, int k, float cur);                // mod::base_of (the callers use it directly)
void project_changed();                                 // the Rytm's project changed: the LFOs of the new one (card)
void project_leaving();   // the edits so far saved (queued) into their own file: the Rytm leaves the project (pool.h edits_held)
void edits_drop();   // the edits not saved yet never will be (refused: pool.h edits_hold_step)
void kit_changed(int kit);                              // the Rytm's active kit (0..127): its LFOs (card), when another
int kit();                                              // the kit the settings are of (0..127), -1 unknown
int rytm_kit();                                         // the Rytm's active kit as it last said (kit() once loaded), -1 unknown
void load();                                            // boot / project or kit change: the kit's file (above)
#if CORE_MSAMP
// 2026-10-26, the RAM store (core/store/store.h): the paths a project's fill reads for the LFOs - the project's file and
// every kit's (128) - of the project now named (core::project). A project load fills the store before load() runs
// (core/pool/pool.h project_fill_step), and load() reads it only, never the card (a kit change cost core 3 40 ms of
// FatFs path operations); a kit change while it fills is only noted. save() puts its text there too while the store is
// its project's.
void want_files();
// 0.6.0, LFO 2 (core/mod/rytm_lfo2.h): the text of kit k's LFO file of the project the settings are of, from the store (the
// project's own file for a kit without one): 1 there (*d, *n), 0 none, -1 not now (the store filling, a rename moving it).
// own (when given): the text is the kit's own file (0.6.1: LFO 2 reads "#LFO2" lines only from that one)
int kit_text(int kit, const uint8_t** d, uint32_t* n, bool* own = nullptr);
// LFO 2's edit on the Rytm of a kit that is not the one in memory (core/mod/rytm_lfo2.h lf2_report): kit k's file (the
// project's own text for a kit without one) with its lines that start with key dropped and line ("...\n", "" none)
// added, into the store and posted to the card (for a kit without one: its own file from then on, as its save makes);
// every other line kept as it is - but the project's text's "#LFO2" lines (0.6.1: LFO 2 is never the default's). False: not written (k the kit in
// memory, the store not ready or another project's, the file unreadable, or too long)
bool put_kit_line(int kit, const char* key, const char* line);
// the settings in memory are now name's: its files are where save() writes (and, while the store is its, puts) - a
// rename moved the old name's files to name before its switch, the boot names its project before the first fill ends
void rekey(const char* name);
const char* key();   // the project the settings in memory are of
void boot_key(const char* name);   // rekey at the boot: nothing of name's file is in RAM until its first load. An edit before that is
                                   // saved only when the project has no file: it would replace the saved settings by itself
#endif
// 0.6.1: text (a project's default LFO file's) without its "#LFO2" lines into out (at most cap): its length, or -1 when it
// does not fit. A kit's own file made from the default text (core/bundle/kits.cpp) never takes the default's LFO 2 rows
int32_t drop_lf2_lines(const uint8_t* d, uint32_t n, char* out, uint32_t cap);
bool save();                                            // idle_save: the file, a second after the last change; true if it wrote
// 0.6.0: LFO 2's settings live in the kit's file too ("#LFO2" lines, core/mod/rytm_lfo2.h): an edit of them marks the file
// for saving as an LFO's does
void touch();
// 1042: the kit's file has lines this build does not read (or could not be opened): kept as it is, never written
bool file_locked();

// ---- names and views (the page, the web)
const char* wave_name(int w);        // "SINE" .. "DESIGN"
const char* retrig_name(int r);      // "FREE" "TRIG" "PLAY"
const char* shape_name(int s);       // "HOLD" "RAMP" "SMTH"
const char* target_name(int t);      // "OFF" "V1".."V8" "FX1" "FX2" (the console, the wire)
const char* target_label(int t);     // the same for the screens: a voice by its track ("BD", "CH"), not "V1"; RT1..RT12 the same
// DISPLAY ORDER of the TGT list (the page's knob; 0.5.0), a mapping only: the stored target id + param (Settings, files,
// the wire) keep their meaning. On the Rytm the list is OFF, the 8 Sidecar voices (each ONCE, labelled by the track it
// is shown under - the first track of its voice that plays a Sidecar machine, else the first - and in that track's
// order), then ids 9..52 (FX1 .. X8); no RT1..RT12, no RFX (0.5.0 owner test: A's list is B's, one list). Behind a foreign box (its own voice names) the list is the id order. A target's PAR list is its own
// params; a voice's only those its machine names (ui::voice_label; the stored one kept while stored; a machine naming
// none: all 16), and TGT lands on its P2, else its first named. Every step moves, no entry repeats, every entry is reachable.
int target_count();                     // list positions
int target_pos(int target);             // the list position of a stored target (-1: out of range)
bool target_step(Settings* s, int d);   // TGT turned d positions: s.target and s.param of the entry landed on (false: at an end)
// LFO i's own TGT list (0.6.0): the list above without the entries i may not have (target_ok): its track's own set
// while the track's LINK is off (a sound track: OFF and five entries), the whole list while it is on
int target_count(int i);
int target_pos(int i, int target);      // -1: not in i's list
int target_at(int i, int pos);          // the target at a position of i's list (-1: out of range)
bool target_step(int i, Settings* s, int d);
int param_count(const Settings& s);     // the PAR list's length of s's target entry
int param_index(const Settings& s);     // s's place in it
void param_step(Settings* s, int d);    // PAR turned d: s.target / s.param of the entry landed on (clamped)
int target_from_name(const char* s); // -1 none
int params_of(int target);           // how many parameters it has
// The parameter's name (<= 5 chars) into b: the voice machine's label (ui::voice_label), the FX type's P2..P5 label;
// "-" (an INSERT slot's "A-") for one its machine / TYPE leaves unused.
const char* param_name(int target, int param, char* b, int cap);
void rate_name(const Settings& s, char* b, int cap);    // "1/16T", "2BAR", "0.35HZ"
float rate_hz(int rate);
int div_ticks(int div);              // a synced rate's cycle in 24 ppqn ticks
float wave_at(const Settings& s, float ph, uint32_t seed);   // -1..1 at phase ph (S&H / RND: a fixed pattern by seed)
float design_at(const Settings& s, float ph);
float phase(int i);                  // the LFO's phase now, 0..1
// The Sidecar's clock as the LFOs run on it (any core may read it: GRANULAR's ANIM): the position in 24 ppqn ticks
// (mod 2304, locked to the Rytm's song position while it plays, else on at the last tempo) and a tick's length in us.
// False until tick() first ran (tests without the control loop).
bool clock_now(float* ticks, float* tick_us);
// Plugin API 3's transport (core/user/um.cpp pre_block): the clock as clock() keeps it - running (FA / FB .. FC), ticking
// (an F8 seen), the latest tick's song position (24 ppqn since Start or an F2, -1 none) and when it came, the tempo, the
// position tick() keeps (clock_now's), and counts of Start / Continue, Stop and song position messages since boot.
struct ClockState { bool run, ticking; int32_t pos; uint32_t last_us; float tick_us, tp; uint32_t starts, stops, jumps; };
void clock_state(ClockState* out);
float out(int i);                    // its wave now, -1..1
bool active(int i);                  // on a target with a nonzero depth

// ---- the console / web: "lfo" (the state), "lfo=N:KEY:VALUE" (N 1..kLfos, or the LFO's name: T3A, FXB; KEY tgt par wav
// rate sync trig dep fade base,
// st:I:V:S one DESIGN step, des:<48 hex: per step value + 64 (2) and shape (1)>, pre:ramp|tri|steps|rnd, off);
// "lfo=T3:link:1", "lfo=FX:link:0" a track's LINK (the LFO's name works too: lfo=T3A:link:1).
bool command(const char* p, char* out, int cap);
// The Rytm-targets trial switch (lfo=rytm:on|off) is kept across a restart as one settings line (the Pi's display.txt, with the
// other options): rytm_trial_text writes "lforytm=on\n" when on and nothing when off (the default): its length; rytm_trial_from_text
// takes the settings text (no line, or any other value: off); rytm_trial_changed: true once after each console change (the Pi saves).
bool rytm_trial();
int rytm_trial_text(char* out, int cap);
void rytm_trial_from_text(const char* text);
bool rytm_trial_changed();
// "\"lfo\":{\"n\":26,\"pt\":1,\"kit\":K,\"full\":0,\"trk\":T,\"l\":[...]}" (K 1..128, 0 unknown; pt 1: two a track, l[i] track
// i / 2's A or B; full: link_full; trk: the Rytm's selected track 0..12 (12 FX), -1 none named - the web follows it).
// 0.6.0 (kPerTrack): "lnk":"<13 x 0/1>" the tracks' LINK, "tm":[13 hex strings] per track the targets its LFOs may have
// now (bit t: target id t; the web's lists filter by it, the rule stays here), "lh":[13 strings] link_holder_text.
int json(char* out, int cap);
// The /status buffer json() writes into on the Pi (pi/engine/kernel.cpp): every LFO with its params' 16 names ("pns"),
// sized for 26 LFOs (the owner, 2026-11: 2 per Rytm track T1..T12 and 2 for the FX track; test_param_names checks it)
constexpr int kJsonCap = 12288;

// aheads: the RT LFOs the look-ahead went through (lfo::ahead, ahead_all: its cost; the tests count it)
struct Stats { uint32_t ticks, voice_sets, user_calls, fx_sets, restores, aheads; };
const Stats& stats();
void reset();                        // tests: defaults, no targets, the clock forgotten, LINK as reset_links said (off)
void reset_links(uint32_t bits);     // tests: the LINK bits reset() leaves from now on (cases from before 0.6.0: 0x1FFF)

// core/bundle/rename (UX review B1): the unsaved edits due now (the next save() writes them), and whether any wait
void save_due();
bool dirty();
}  // namespace lfo
}  // namespace core
