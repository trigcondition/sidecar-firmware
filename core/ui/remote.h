// core/ui/remote.h - the Remote UI host: the Sidecar draws pages on the Rytm's screen (rytm-mods 0026-remote-ui, a dumb
// terminal: a 1 KB shadow, tiles diffed to the panel at its 20 Hz UI tick, keys and encoders reported while the page is
// open). Protocol 0x30..0x3F, every message F0 7D 52 54 <cmd> <ver 1> ... F7 (sim/protocol.py, core/ui/README.md):
//   Rytm -> host  30 <page> <on> <reason>   (rui1026: page 0 the default (SIDECAR), 1 the LFO page: TRK + LFO, also
//                 again while open; a close always page 0)
//                 31 <key >> 7> <key & 0x7f> <down>   32 <enc> <delta + 64> <func>
//   host -> Rytm  38 <seq> <col0> <page0> <ncols> <npages> <packed>   39 <seq>   3A <page> <on>   3C
//                 1021: 3D <seq> <slot> <x> <y> <font> <flags> <chars> (text the Rytm draws in its own font, committed by
//                 39), 3E <seq> (every text slot empty), 3F <enc> <slot> <value> <lo> <hi> <flags> <prefix> (local echo)
//                 1022: 37 <e0 e1 e2> <k0 ..> the catch mask: the keys and encoders the page takes (the rest work on the
//                 Rytm as on its stock screen; RECORD / PLAY / STOP always there), sent before a frame when it changed
//                 1023: 36 <ticks> the connect splash: the last committed frame shown with the page closed for ticks x
//                 50 ms, every key and knob staying the Rytm's (0: end it); the answer to the Rytm's hello
//   host -> Rytm  rui1026: 34 1 <c1..c16> the trig keys' LEDs while a page shows (palette 0..111: ramps of 16, red 0,
//                 green 16, blue 32, amber 48, cyan 64, magenta 80, white 96; a ramp's entry 0 off), 34 0 = stock again
//   Rytm -> host  rui1026: 3B <kit 0..127> the active kit, after each hello and when it changes (the LFOs
//                 are per kit: core/lfo.h kit_changed)
//   Rytm -> host  1027 (provisional): 29 <track> <on> the stock SRC page of track t shown / left (again after each
//                 hello); 2A <track> <first> <n> {<int> <frac>} x n its P<first+1>.. as the stock page has them (P1..P8
//                 SRC A..H, P9..P16 SMPL; all 16 after each 29 t 1). The host answers a 29 t 1 with a whole frame
//                 (the Rytm shows it from that 39 on, while 3C keeps coming) or nothing (no page: stock; 3A 0 0 when
//                 a page it drew is gone). The view only draws: no 37, no 3F, no 34; the TRK + YES page comes first.
//   Rytm -> host  1023: 35 <uptime >> 7> <uptime & 0x7F> <caps> hello when its USB port came up (uptime in 50 ms ticks):
//                 the splash (3 s: the product, CONNECTED, voices and FX, the address) when the Rytm was up >= 3 s
// Pages: SIDECAR (tracks, send FX), SYSTEM (U1..U5, recorder, Overbridge, cores, network), then one per voice whose
// machine has a page (page.h's machine table; not once the Rytm has sent a 29 / 2A / 2B, rui1027+: its SRC page shows
// them, the SRC view), then the pages drawn by code (extra.h: SCOPE, ...). Keys: LEFT the previous page, RIGHT / DOWN / PAGE the next (UP is the Sidecar modifier, fix1049: no page arrow), NO back
// to SIDECAR, NO on SIDECAR leaves (3A 0 0, as TRK + YES; a page's own NO, the LFO design view's, comes first). Encoders A..H change the page's parameters through
// the voices' own report path (a 0x03 PARAMS into voice_report, as core/notes.cpp's CCs do); an edit holds over the
// Rytm's later reports of the same value and gives way when the Rytm's value moves (its knob, a p-lock, a new sound).
// Frames: the page drawn (only widgets whose inputs changed), diffed against what the Rytm has, the changed 8x8 tiles
// sent as 38 runs and the changed text slots as 3D, then one 39; when a turn changed more than its knob, the knob's
// cell and the bottom bar go first in a commit of their own. A frame at most every 25 ms, and at once (8 ms after the
// last) after a key or a turn; 3C every 250 ms otherwise (the Rytm leaves after 1 s without). Each numeric encoder
// of a voice page is bound (3F) to the bottom bar, so the Rytm shows a turn's value before the round trip.
// All of it runs on the control side (where engine_sysex runs; the Pi's core 3): remote_sysex from host_sysex,
// remote_tick from the platform's loop. Cold; nothing while the page is closed but one compare per tick.
#pragma once
#include <stdint.h>

#include "fx/send_fx.h"   // RYTM_SENDFX_LARGE: 0 on the Teensy build
#include "ui/page.h"

namespace core {
namespace ui {

// The status page's title: "SIDECAR MINI" on the Teensy build (Sidecar Mini; 12 characters at 5 px = 60 px, clear of the 12
// page dots from x = 78), "SIDECAR" on the Pi and the Mac.
#if RYTM_SENDFX_LARGE
inline constexpr const char kStatusTitle[] = "SIDECAR";
#else
inline constexpr const char kStatusTitle[] = "SIDECAR MINI";
#endif

void remote_sysex(const uint8_t* d, int len);   // a whole 0x30..0x3F message from the Rytm
void remote_tick(uint32_t ms);                  // every pass of the platform's control loop (any ms clock)
void remote_link_lost();                        // the Rytm's USB MIDI gone: the re-hello asking starts over at the next Rytm traffic
void remote_link_state(bool up);                // each control pass: records can reach the Rytm (its rising edge: the asking starts, 0.5.3)
void remote_resync();                           // records for the Rytm were lost (no hello comes): what is owed goes again
void remote_request(bool on);                   // the host opens / closes the page (3A 0 on)
void remote_request_out();                      // closes it and has the Rytm leave GRID REC (3A 1 0; an older one closes only)
bool remote_open();
int remote_caps();   // fix1049: the Rytm's last hello's caps (bit 0: 36; bit 1, rui1049: 16 send FX label tables), 0 none yet
// 0.5.0 FILL: the hello's 4th byte (0: none, an older Rytm). kCaps2Arrows: UP + LEFT / RIGHT reach the host as the page
// requests 49 1 1 kPageGenerator / kPageFill once claimed (remote.cpp fill_claim: 4A 7E 1 after each hello).
int remote_caps2();
// the hello's caps3 (from the slot read on; layout >= 2): bit 0 slot info / pull, bit 3 the FX report (core/mod/rytm_fxrep.h); 0 for an
// older hello (11 or 12 bytes)
int remote_caps3();
constexpr int kCaps2Arrows = 1;
// 0.5.0 v2 Task 6: the mod's QPERF report (2D 01 0E) carries the macros' mute in flags bit 2 (FUNC + QPER); the host
// trusts that bit only from a mod whose hello has this (scene::qperf: QPERF FADER MUTED ONLY acts as OFF without it)
constexpr int kCaps2QpMute = 2;
// 0.5.0 v2 P2: kCaps2Capture - PAGE + T15 / T16 on the Rytm's own pages is the MORPH scene edit, once armed (5A 01 0B 1,
// sent after every hello: core/mod/rytm_out.h kOpEditArm); its reports 2D 01 12 / 13 (core/mod/scene.h capture)
constexpr int kCaps2Capture = 4;
// 0.5.0 v2 P3: kCaps2Morph - the Rytm morphs its own params itself: 5A 01 09 MORPH-SET (each lock's A / B once) and
// 0A FADER (core/mod/rytm_param.h rp_morph_set / rp_fader); without it the morph goes as 05 overrides
constexpr int kCaps2Morph = 8;
// 0.5.2 re-hello: kCaps2Rehello - the Rytm answers 3C with flags bit 0 (the keepalive) with its hello again, at most once a
// second (remote.cpp rehello_tick: sent when Rytm traffic came but no hello). Bit 3 is the morph-v2 branch's (5A 01 09 / 0A).
constexpr int kCaps2Rehello = 16;
// 0.5.2 TBLB: kCaps2ListP13 - the Rytm opens the host's bank list for table B (P13) from the SMPL page of a WAVETABLE track: 4A's
// optional 6th byte (12 = P13). The host says it draws such lists with 4A 7D 1 after each hello, and only to a Rytm with this bit
// (remote.cpp list_p13_announce). Bit 3 is the morph-v2 branch's, bit 4 re-hello's.
constexpr int kCaps2ListP13 = 32;
// The offload (core/mod/rytm_cp.h): the hello bits for "the Rytm takes SAMPLE OFFLOAD / FX OFFLOAD". Unassigned (0) until a Rytm
// build has them (stage S5 / X3): the host asks nobody and the switches say "needs a newer Rytm build". A bit assigned later
// is a value here and nothing else changes.
constexpr int kCaps2OffloadSamples = 0, kCaps2OffloadFx = 0;
int remote_offload_caps(int caps2);   // mod::kOffSamples | mod::kOffFx of a hello's caps2
// FILL's claim dropped (4A 7E 0: the Rytm's UP + LEFT / RIGHT stock's again) - fill-keys review L1: a claim left on a
// Rytm whose host stopped answering. remote_fill_keys(false) (fill=keys:off): dropped, no claim after a hello until
// remote_fill_keys(true) claims again; control core. remote_going_down(): a planned reboot or power-off (the Pi's
// kernel, any core: a flag); the control core's next remote_tick drops the claim and claims no more (until a
// remote_fill_keys(true)).
void remote_fill_keys(bool on);
bool remote_fill_keys_on();
void remote_going_down();
constexpr int kPageGenerator = 15, kPageFill = 16;
// The page drawn by code titled `title` (extra.h: "SEQ", "LFO" ..) shown: at once when the page is open, else the page
// opened (3A 0 1) and that page shown when the Rytm says it is open (30).
void remote_show_page(const char* title);
void remote_morph_qperf_move();   // a QUICK PERF fader move (scene): on the open MORPH page its frames commit every 50 ms while playing
const char* remote_page_title();   // the page shown now when it is one drawn by code (open), else null

// The platform's numbers for the SYSTEM page (any time; plain words, a stale value at worst). The fields after cpu
// read 0 as "unknown", so an older initialiser ({ob, underruns, {c1, c2, c3}}) stays valid.
struct RemoteStatus {
  int8_t ob;            // the Overbridge stream runs: 1, stopped: 0, unknown: -1
  uint32_t underruns;   // the voices' output underruns since boot
  int8_t cpu[3];        // load percent of up to three cores (-1: not measured)
  uint8_t rec;          // the recorder: 0 unknown, 1 idle, 2 armed, 3 recording, 4 off (none)
  uint32_t rec_secs;    // recording: its length
  uint8_t eth, wifi;    // the network over each: 0 unknown / none, 1 down, 2 up (the Wi-Fi's name and key never)
  uint8_t ip[4];        // the network's address, 0.0.0.0 none
  char user[5][9];      // U1..U5 as the Rytm shows them ("---" empty), "" unknown
};
void remote_status(const RemoteStatus& s);
// The pairing code (pi/engine/paircode.h) on the SIDECAR status page, "PAIR 1234 5678" (grouped: "1234 5678"; "" or
// null: no line - the gate off, or no code). A headless Sidecar's only screen is the Rytm's, so the code has to be
// readable there on demand (UP + T10), not only in the popup at a connect. Whoever stands at the Rytm may read it
// (physical access is outside the threat model, docs/pi-engine.md "Pairing code"); it is never sent anywhere else.
void remote_pair_code(const char* grouped);
const char* remote_pair_code_now();   // what it was given ("" none)
// The WEB UI page (the SIDECAR MENU's WEB UI, page_menu.cpp): the platform's web page and network installs on or off,
// the pairing code (remote_pair_code), a new code, forget every paired device. The Pi's (pi/engine/cores.cpp ->
// paircode_pi); with none set (the default: the Teensy, the Mac) the row says it is not here. Called on the control
// side; each hook only asks (the platform applies it where its state lives) and reads plain values.
struct RemoteWebUi {
  bool (*on)();               // the web UI serves (the page and port 7310 from the network)
  void (*set_on)(bool on);    // kept on the card by the platform
  int (*gate)();              // the pairing gate: 0 off (cmdline.txt paircode=0), 1 on, 2 a fixed code, 3 the RNG failed
  int (*devices)();           // paired devices remembered
  bool (*new_code)();         // a fresh code asked for (the devices stay paired); false: not on this gate (fixed, off)
  void (*forget)();           // every paired device and session forgotten
};
void remote_webui(const RemoteWebUi* h);
const RemoteWebUi* remote_webui();
// The USB-C page (the SIDECAR MENU's USB-C, page_menu.cpp): what the platform's USB-C port is to the computer, one mode
// at a time (pi/engine/usb_mode.h): 0 CLASS COMPLIANT (the Sidecar's own audio + MIDI device), 1 OVERBRIDGE (the box
// itself, passed through: docs/usb-mirror.md). The Pi's (pi/engine/usbc_pi.h, cores.cpp); with none set (the Teensy,
// the Mac) the row says it is not here. Control side; set_mode only asks (the platform stores and applies it).
struct RemoteUsb {
  int (*mode)();              // the mode set (-1: not known yet)
  unsigned (*modes)();        // bit m: mode m can run here (0: USB-C is not the Sidecar's device: cmdline gadget=)
  int (*shown)();             // what the computer sees now: 0 the Sidecar device, 1 the box, 2 off the bus (a replug), -1 none
  void (*set_mode)(int mode);
  // why OVERBRIDGE cannot run here, the row's short word (13 characters at most) and YES's note; none set (the Pi: the
  // generic words), or it returns nullptr: NOT IN BUILD / NOT IN THIS BUILD
  const char* (*no_ob)();
};
void remote_usb(const RemoteUsb* h);
const RemoteUsb* remote_usb();
// The USER SLOTS page (page_slots.cpp): which installed user machine each slot U1..U5 plays. The platform's user
// machines (core/user/um.cpp installs these in um::begin: the Pi, the Mac); none set (the Teensy) and the page is not
// shown. Control side, as the console's um commands.
struct RemoteSlots {
  int (*machines)();   // the installed list: the box's own (loadable packages, the newest version of each id)
  // entry i (0..machines() - 1): its name into name (the list's, as the box shows it), *id its package id; false: none
  bool (*machine)(int i, char* name, int cap, const char** id);
  // slot s (0..4) as the box shows it into name ("---" empty, "!NAME" missing / no room, "NAME..." loading); returns
  // the id the slot map names ("" explicitly empty or nothing)
  const char* (*slot)(int s, char* name, int cap);
  // a console command (um::command: "um=assign:<1..5>:<id>", "um=clear:<1..5>"), the web page's own path; false: not one
  bool (*command)(const char* c, char* out, int cap);
  // ---- Plugin API 3's user effects (UFX1..UFX4); all three null on a platform without them (no UFX rows). Added at the end.
  int (*effects)();    // the installed effects (loadable API 3 effect packages, the newest version of each id)
  bool (*effect)(int i, char* name, int cap, const char** id);   // entry i: as machine(); false: none
  // UFX u (0..3) as the box shows it into name ("---" empty, "!NAME" missing / bad, "NAME..." loading); returns the id
  // the slot names ("" empty). The change is the console's "um=fx:<1..4>:<id|->" through command.
  const char* (*ufx)(int u, char* name, int cap);
};
void remote_slots(const RemoteSlots* h);
const RemoteSlots* remote_slots();
// UX review F1 / F4: a short popup on the Rytm's own screen (the page closed: through the connect splash's 36, so every
// key and knob stays the Rytm's; ~0.8 s; the same text again within 2 s: not shown twice). Sent only to a Rytm whose
// hello said it understands 36. Also on the first underrun of the session (remote_status: SIDECAR AUDIO DROPOUT).
// hold_ms: how long it stays, 0 the usual 0.8 s, at most kPopupMaxMs (30 s: past the 127 ticks one 36 carries the host
// sends it again, with a 3C every 0.5 s, since the Rytm ends a splash after 1 s without a host message). The pairing
// code (pi/engine/bridge.cpp) asks for all 30 s; a key ends it early (the Rytm's own splash rule with the page closed,
// remote.cpp's with a page open: the key is eaten).
// over: a modal, in a small box in the middle of the panel, drawn OVER whatever is showing - a Sidecar page, the
// connect splash, the SRC view - and taken off again with the page underneath intact (it is redrawn from the model,
// as a page change does). That is for the pairing code (pi/engine/paircode.h), which the user needs before the
// device can be used at all; a status popup leaves `over` false and defers to a page that is open - and to the
// pairing code's own popup while that is owed or up (refused: FALSE, offered again by its caller).
// FALSE: the Rytm cannot draw one at all (no 36 in its hello, or a legacy build) and nothing was shown - that is a
// capability, not policy, so the caller has to say so elsewhere (pi/engine/paircode_pi.h does).
inline constexpr uint32_t kPopupMaxMs = 30000;
bool remote_popup(const char* line1, const char* line2 = nullptr, uint32_t hold_ms = 0, bool over = false);
void remote_popup_end();   // take it off now (the job is done: a device paired)
uint32_t remote_popups();   // how many were shown (tests)
const char* remote_popup_text();   // the last popup's first line (tests)
// of them, the status popups (`over` false): a status popup's caller watches this one, so that the pairing code's
// popup being shown never reads as its own having been (pi/engine/thermal.h popup_due)
uint32_t remote_status_popups();
void remote_legacy(bool on);   // tests: the 1020 behaviour (50 ms frames, no input path, no echo, one commit)
void remote_src_log(bool on);  // 1027: log each 29 / 2A from the Rytm and each SRC view commit (core::log)

// voice_report's hook (voices.cpp, after the report's P1..Pn are decoded, before they apply): the page's held edits for
// voice vi on machine m (voice byte & 0x78).
void remote_params(int vi, int m, float* p, int np);
// 0.5.0 scenes (core/mod/scene.h): voice vi's P(k + 1) is a list cell on its page now (a model, a pattern: the morph
// takes it whole, at halfway; spec-050 1.3 kV "built-in list knobs step")
bool remote_is_list(int vi, int k);

struct RemoteStats {
  uint32_t opens, closes, frames, tiles, rects, bytes, keepalives, keys, encs, edits, widgets, bad;
  uint32_t texts, echoes, split;       // 3D text slots sent, 3F echo bindings, frames sent as two commits
  uint32_t masks;                      // 1022: 37 catch masks sent
  uint32_t hellos, splashes, resyncs;  // 1023: the Rytm's 35s, connect splashes shown; remote_resync's
  uint32_t machines;                   // 1025: the Rytm's 33s (the tracks' machines)
  uint32_t leds;                       // 1026: 34s sent (the trig keys' LEDs)
  uint32_t src_views, src_vals, src_frames;   // 1027: the Rytm's 29s and 2As, SRC view frames committed
  uint32_t draw_us_max, draw_us_sum;   // the time a tick's draw + diff + send took (when it drew)
  uint8_t page, voice;                 // the current page: 0 SIDECAR, 1 a voice page (voice 0..7), 2 SYSTEM, 3 extra,
                                       // 4 the SRC view (voice = the track 0..11)
};
const RemoteStats& remote_stats();
const uint8_t* remote_frame();   // the last frame sent (what the Rytm's shadow holds), 1024 B in its layout
void preview_sent(uint8_t out[kBytes]);   // that frame with its text slots in the host's font (preview())
int sent_texts(uint8_t* out, int max);    // its text items, 36 B each (x, y, font, flags, 32 chars); how many
void remote_reset();             // tests: closed, statistics and held edits cleared
// 0.5.0 UI feel: a held UP / DOWN / LEFT / RIGHT the page took repeats on the host (the Rytm sends the press and the release
// only): the first repeat kRepeatFirstMs after the press, then one every kRepeatMs; it gives up after kRepeatCapMs (a release
// lost with the link). [The stock list pages' own rate could not be measured here: no emulator in this lane.]
constexpr int kRepeatFirstMs = 400, kRepeatMs = 80, kRepeatCapMs = 10000;
bool remote_key_repeating();     // tests: a held UP / DOWN / LEFT / RIGHT is repeating (remote.cpp kRepeatFirstMs)
void remote_juno_forget();       // another project: no JUNO patch chosen by hand waits for its first hit any more
int remote_sound_pat(int vi);    // the stored PAT of voice vi's JUNO track, -1 not known for certain (an LFO, a lock, two JUNO tracks)
int remote_track_machine(int t);  // 1025: track t's voice byte from the Rytm's 33 (0x7F not a Sidecar machine), -1 none
int remote_track_rytm_machine(int t);   // 0.5.0: track t's machine number from the 33 (the Rytm's 0..52), -1 none
// SAMPLER (machines.h kSmplMachine): track t's 33 named machine 43 on DSP SAMPLE's flag; voice vi's first Sidecar track
// is one (before any 33: its reports' tag, voices.h x.smpl)
bool remote_track_smpl(int t);
bool remote_voice_smpl(int vi);
int remote_voice_machine(int vi);   // the machine voice vi plays, by name (SAMPLER kSmplMachine; its state's before a report)
                                  // (no 33 has named track t yet: a single-track 33 leaves the others unreported)
int remote_track_voice(int t);    // the voice track t plays on (kTrackVoice; core/poly.h: a chord write-back's track)
int remote_src_track();           // 1027: the track whose stock SRC page shows (29 t 1: the selected track, on a Sidecar machine), -1 none
// seq-ux (1036): track t's P(k+1) as the Rytm shows it (the SRC view's 2A, else the voice's own), 0..127; the machine
// page the SRC view draws for t (null: none) - the SEQ page's lock pages read both
int remote_track_param(int t, int k);
// rui1036: P(k + 1) = value on every Rytm track that plays voice vi on machine (the voice byte's machine): 48 to the
// Rytm, which writes it as a knob turn (kit and live sound): a touchscreen pick becomes the Rytm's own value. Returns
// the tracks it was sent for (an older Rytm build ignores it).
// rui1038: lo, the 7-bit fraction (a source's bank << 4: srclib::lo_of), sent as 48's fourth byte when not 0.
int remote_param_write(int vi, int machine, int k, int value, int lo = 0);
// rui1038: P(k + 1) of track t alone (the bank list's commit: flags 1 - the Rytm locks the steps held at its YES
// instead of writing the kit); false: not a Sidecar track. remote_track_src14: P1's last 14-bit value (index << 7 |
// bank << 4) as the SRC view's 2A or our own 48 said it, -1 unknown (the song recorder's SRC / TBL / INST: never the
// 7-bit CC).
// rui1045: on DSP SAMPLE the banked knob is SMP, P11 (remote_track_src_param 10; 0 P1 elsewhere): src14 is its value.
bool remote_track_write(int t, int k, int value, int lo, int flags);
// The Rytm's answer to track t's last P(k+1) write: -2 none (nothing written, or an older build), -1 owed, else its
// status (0 done, 1 refused: SAMPLE EDIT sends it again for a while, 4 locked on the steps held, others refused)
int remote_track_write_answer(int t, int k);
// how many answers the Rytm has given to track t's P(k+1) writes (a counter: with the writes sent it says whether the last is answered)
uint16_t remote_track_write_answers(int t, int k);
int remote_track_src14(int t);
// The touchscreen's VOICE knobs: the console's "vparam=T:K:V" (track 0..11, the Rytm's P(K+1), value 0..127; ":0" appended: a
// drag's live line, written but not followed; returns false for any other line) writes P(K+1) of track T as a knob turn does
// (remote_track_write: 48) and follows the answer to the final one, which remote_tick polls (status 1, refused, is sent again every
// 100 ms, at most 10 times within a second, then refused); remote_vparam_failed: bit k set when the last write of P(k + 1) of track t
// was refused or locked on the steps held (*kind: 1 locked, 2 refused; cleared by the knob's next write), remote_vparam_gen counts
// the failures (read it first, then the mask: it is published last)
bool vparam_command(const char* p, char* out, int cap);
void vparam_tick(uint32_t ms);
unsigned remote_vparam_failed(int t, int* kind);
uint32_t remote_vparam_gen();
// 0.5.0: src14 when the Rytm's 2A said it after the last report of the track's voice (a pick or a turn on an idle
// voice; on a voice shared with another track of ours on the same machine, whenever known), else -1
// (the voice's report is the newer word: its own state). SAMPLE EDIT's sample (sedit::open_track).
int remote_track_src14_fresh(int t);
// 1027e: track t's P(k+1) as the SRC view draws it (the Rytm's 2A; -1 none yet)
int remote_track_src_value(int t, int k);
// 2026-11-24 TBLB: track t's P(k+1) as a 14-bit word (value << 7 | fraction: a banked knob's code), -1 none yet
int remote_track_src_word(int t, int k);
// P13 (WAVETABLE's table B) was the knob touched last on track t, P1 not since (the names bank for the Rytm's value text follows it)
bool remote_track_names_p13(int t);
int remote_track_src_param(int t);
// 0.5.2 rc4: P(k+1) of track t picks a source or preset from a list (the Rytm's bank list: GRANULAR SRC, WAVETABLE TBL /
// TBLB, MULTISAMPLE INST, CHOP SRC, JUNO / 6-OP FM's preset, DSP SAMPLE / SAMPLER's SMP): never a MORPH scene lock (a
// morph would sweep through the pool)
bool remote_track_src_list(int t, int k);
// The Rytm's mods are 0.4.0's or newer (its slot asks say 36 names, core/user/um.cpp): DSP SAMPLE's knob A is SMP (rytm-mods 7h)
void remote_rytm_040(bool on);
bool remote_rytm_040();
// rui1036b (49): the page asked for on the Rytm (49 1 <code>; the Rytm: UP + T<code>). What each code is comes from the
// device's table (ui/page_keys.h: a row with no `rytm` title is the touchscreen's alone, the rest remote.cpp opens on
// the Rytm's own screen unless the touchscreen has the page, remote_display_owns); the request count, *page the last);
// the Rytm's selected track (-1 unknown; *gen counts its changes); its machine (0..52), name, P1..P8 and their labels
// (returns a count that moves with each report). Plain reads: the display's core polls them.
uint32_t remote_display_request(int* page);
// The platform's touchscreen has its own page for these codes (bit p; the Pi with a display: REC SCOPE STATUS SONG
// PROJECT POOL): the request still counts (remote_display_request), but the Rytm's screen stays as it is. 0 (the
// default): all on the Rytm. remote_display_owned(p): bit p.
void remote_display_owns(uint16_t pages);
bool remote_display_owned(int page);
// rui1052: a touchscreen is up (remote_display_owns was given pages: the Pi whose panel initialised, pi/engine/kernel.cpp
// -> voice_pi::OwnPages). The one signal for it in the engine; UP's map reads it (page_menu.cpp) to leave the pages only
// the touchscreen has off the map and light only the keys that show something.
bool remote_display_present();
int remote_selected_track(uint32_t* gen);
// 0.5.0 (LFO FINAL): the track the LFO page shows the pair of: remote_selected_track, or 12 while the Rytm has the FX track
// selected (a 0026 that sends 49 1 2 12: today's sends sound tracks only); *gen counts its changes
int remote_lfo_track(uint32_t* gen);
uint32_t remote_track_info(int* track, int* machine, char name[13], uint8_t val[8], char label[8][5]);
struct Page;
const Page* remote_track_page(int t);
void remote_forget_voices();     // no voice reported by the Rytm yet (after the platform's own boot bench): no voice pages
// The renderer and the tests (core/host/core_c.cpp): page `which` (0 SIDECAR, 4 SYSTEM from the live status, 1 voice
// `voice`'s machine page from its P1..P16, 2 / 3 the widget gallery from vals[16] with a synthetic sample, 5 the connect
// splash at vals[0] x 25 ms, 6 + k the page drawn by code k: LFO, REC, SCOPE, SEQ (CORE_POLY builds)) drawn whole into c;
// false when there is no such page. remote_bench: the mean us of a whole page drawn and diffed (full) and of one
// parameter change redrawn and diffed (one), over n rounds.
#if CORE_UI_TOOLS   // the Mac build (core/Makefile)
bool remote_render(int which, int voice, const uint8_t* vals, Canvas& c);
void remote_bench(int which, int voice, int n, float* full_us, float* one_us);
#endif

}  // namespace ui
}  // namespace core
