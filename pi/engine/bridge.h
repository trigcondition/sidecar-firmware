// pi/engine/bridge.h - the engine core as plain functions for the kernel's Circle-compiled files (kernel, cores,
// guard, console): the core's headers pull Plaits' C++ library headers, which Circle's flags hide. bridge.cpp is
// compiled hosted, with the core.
#pragma once
#include <stdint.h>

namespace core { namespace out { struct Device; } }   // (sidechain_in's: the box's row)
namespace bridge {
const int kVoices = 16, kBlock = 12, kMachines = 7;   // core::kVoices, kBlock, kMachines (bridge.cpp checks)
// Two boxes' voices: slot 0's (the Rytm's) 0..7, slot 1's 8..15 (core/machines.h). The output stage carries one box's
// eight (kBoxVoices), the base box's: out_base() is its first engine voice.
const int kBoxVoices = 8, kVoiceSlots = kVoices / kBoxVoices;
int out_base();              // the base box's first engine voice (core/device/device.h base_voice_base), any core
bool slot_renders(int slot);  // the slot's voices render: slot 0 always (a lone Rytm as ever), slot 1 while a box has it
// Before begin(): /Samples/pi-test/sine440.wav (2 s, 440 Hz, 16-bit mono, 48 kHz) and, if the project's pool file
// is missing, /.rytm/pools/_default.txt naming it as slot 1; nothing that exists is touched. False: no card.
bool selftest_content();
// The core's big buffers (core/heap_buffers.h: Plaits' scratch, DSP SAMPLE's heads and rings, the pool's files, the
// card's folder table): the bytes to reserve, then their placement into that memory (zeroed here). Once, before
// begin() and before the cores start. Without CORE_HEAP_BUFFERS (the Mac's port): 0, and nothing to place.
unsigned long heap_bytes();
void heap_place(void* mem);
bool begin(void (*to_host)(const uint8_t* m, int n));   // core::hooks.to_rytm = to_host; core::engine_begin()
void sysex(const uint8_t* d, int len);                  // core::engine_sysex
void sysex_link(int link, const uint8_t* d, int len);    // core::engine_sysex_link: the second box's (link1.h)
void sysex_self(const uint8_t* d, int len);             // core::engine_sysex_self: the Pi's own (self-check, bench)
void sysex_self_slot(int slot, const uint8_t* d, int len);   // the same as slot's box's (the load test's notes)
bool in_slot(int slot, void (*fn)(void*), void* arg);        // fn in slot's Scope (the load test's slot=S:); false: no such slot
bool admit_command(const char* p);                           // admit=report|enforce, loadtest=on|off
uint32_t render(int16_t (*block)[kVoices], int v0, int v1, uint64_t* mach,   // one block of voices v0..v1-1
                int16_t (*block_r)[kVoices] = nullptr, uint8_t* st = nullptr);  // (R, real-stereo bytes: core/voices.h)
bool idle_prepare();
bool idle_save();
void idle_stream();
// the slowest idle step since the last call (core/engine.h IdleSlow), *sum all the named steps' us, *here the control core's
// own time on the card (cardq::here_take)
const char* idle_slowest(unsigned* us, unsigned* sum, unsigned* here);
void idle_note(const char* name, unsigned us);
bool take_restart();                       // another box needs its state folder (core/device/device.h): reboot
// The control core's loop, every pass: the 13-byte 1D (user slots, all EMPTY) every 5 s, as the Teensy's loop sends
// it (core::slots_1d(5000)): a Rytm whose 1D went missing sees a host again and asks for the slots' 1A.
void tick();
// The Sidecar sequencer (core/seq/seq.h): before each render block, on the control core (its due notes start / end)
void seq_block();
void seq_block_side(int slot);   // the side stage's pass: slot's sequencer block (core/seq/seq.h pre_block_side)
// The remote UI (core/ui/remote.h): its tick runs in tick(); the status for its SIDECAR page (core 0's stats, once a
// second: plain words); the console's rui=on|off (the page opened / closed from here) and rui (its numbers, logged).
// The rest of the remote UI's SIDECAR page (1021): the recorder (1 idle, 2 armed, 3 recording, 4 off), the network
// (eth / wifi: 0 none, 1 down, 2 up; the address), U1..U5 as the Rytm shows them. Only up / down and the address of
// the network go to the Rytm, never the Wi-Fi's name or key.
struct RuiMore {
  int rec;
  unsigned rec_secs;
  int eth, wifi;
  unsigned char ip[4];
  char user[5][9];
};
// A popup on the Rytm's own screen (core::ui::remote_popup): dropped when the Rytm cannot take it (a page open, the
// splash, no 36, the pairing code's popup owed or up); rui_popups counts the status popups shown (a changed count: it was; the
// pairing code's popup is not counted, so it never reads as the temperature warning having been seen).
// rui_popup and rui_status are core 0's (the stats tick, the only caller of each): they queue, and the control core's
// tick() hands them to the remote UI, which is that core's alone.
void rui_popup(const char* line1, const char* line2);
uint32_t rui_popups();
void rui_status(int ob_running, uint32_t underruns, int c1, int c2, int c3, const RuiMore* more = nullptr);
bool rui_command(const char* p);
// The pairing code on the Rytm's screen (pi/engine/paircode.h, paircode_pi.h): a 30 s popup with the code in it (a key
// ends it). The control core's, like everything else of the remote UI; the line comes from paircode_pi::TakeShow.
bool pair_popup(const char* line);   // FALSE: the Rytm would not take it (paircode_pi::ShowFailed)
void pair_code(const char* grouped); // the SIDECAR status page's "PAIR 1234 5678" line ("": none; paircode_pi::StatusLine)
uint32_t rytm_hellos();              // the Rytm's hellos so far (a new one: paircode_pi::RytmHello)
// the SIDECAR MENU's WEB UI page (core::ui::RemoteWebUi): paircode_pi's (cores.cpp, the control core at its start)
void webui_init(bool (*on)(), void (*set_on)(bool), int (*gate)(), int (*devices)(), bool (*new_code)(),
                void (*forget)());
// the SIDECAR MENU's USB-C page (core::ui::RemoteUsb): usbc_pi's (cores.cpp, the control core at its start)
void usb_init(int (*mode)(), unsigned (*modes)(), int (*shown)(), void (*set_mode)(int), const char* (*no_ob)());
// The Rytm has said hello on this run: before that a refused popup is "no Rytm yet", not "this Rytm cannot" - the
// boot's code stays owed until it arrives instead of being given up after ten seconds (the modal never appeared:
// the Rytm's first hello comes well after the engine's boot, audit 2026-10-26)
bool rytm_greeted();
void pair_popup_end();               // a device paired: take it off now
// The IN L/R source (core/host_link.h, 26 / 27): the console's `fxin`, `fxin=1|0|?` (the answer in out; false: not an fxin
// command) and /status's "fxin":{...} (any core, plain reads)
bool fxin_command(const char* p, char* out, int cap);
int fxin_json(char* out, int cap);
// The Sidecar's LFOs (core/lfo.h): the Rytm's channel messages (a track's trig retrigs, its knob's CC is the base), the
// console's `lfo`, `lfo=N:KEY:VALUE` (false: not an lfo command) and /status's "lfo":{...} (any core, plain reads).
void lfo_midi(uint8_t st, uint8_t d1, uint8_t d2);
void rytm_channel(int t, uint8_t st, uint8_t d1, uint8_t d2);   // transport t's channel messages: lfo_midi + poly_midi if its box is the Rytm
bool lfo_command(const char* p, char* out, int cap);
bool lfo_link_full();   // 0.5.0 LFO FINAL: the Rytm link full while an LFO is on it (core/lfo.h link_full): the banner
// the modulation layer (core/mod/mod.h): "mod" (the live targets), "mod=stats"; "\"mod\":{...}" for /status
bool mod_command(const char* p, char* out, int cap);
int mod_json(char* out, int cap);
bool scene_command(const char* p, char* out, int cap);   // scene, scene=...: the morph scenes (core/mod/scene.h)
// xy, xy=...: the XY pad (core/mod/xypad.h); out "" for xy=pos / xy=up (every 30 ms while a finger drags: not logged)
bool xy_command(const char* p, char* out, int cap);
bool learn_command(const char* p, char* out, int cap);   // learn, learn=...: the MIDI-learn routes (core/mod/learn.h)
int scene_json(char* out, int cap);
// the master looper (core/loop/loop.h): `loop`, `loop=...`; "\"loop\":{...}" for /status; the render frame count the IN completion
// stamps its blocks with (seq::frames(): the control core's block counter, an aligned 64-bit read)
bool loop_command(const char* p, char* out, int cap);
int loop_json(char* out, int cap);
uint64_t render_frames();
uint64_t render_frames(int slot);   // slot s's own pass's count (seq::frames(s)): each box's looper stamps its IN blocks with it
// Poly FM (core/poly.h): the Rytm's channel messages (its pads' notes: live chords), the console's `poly` (its stats;
// false: not a poly command)
void poly_midi(uint8_t st, uint8_t d1, uint8_t d2);
void all_notes_off(int slot = -1);   // slot s's CC 120 (STOP STOP, in its Scope): that box's notes and arps; -1 (the console's "panic"): every box's (core/voices.h)
bool poly_command(const char* p, char* out, int cap);   // (and the keyboards' `keys`, core/keys.h)
// The Pi's own keyboards (core/keys.h; src 0..3 the USB-A keyboards, 4 the computer on USB-C), on the control core:
// a channel message, a source plugged in / out, the Rytm-bound notes' sender (set once at begin). keys_computer_on and
// keys_line: any core, plain reads (a stale value at worst).
void keys_midi(int src, uint8_t st, uint8_t d1, uint8_t d2);
void keys_source(int src, bool present, const char* name);
void keys_set_forward(void (*f)(uint8_t st, uint8_t d1, uint8_t d2));
void midim_set_out(bool (*f)(int dest, const uint8_t* m, int n));   // the MIDI machine's USB destinations (core/midim/midim.h)
void rytm_gone();                                                   // the Rytm's USB MIDI removed: the MIDI machine's USB notes off, the arpeggios end
void rytm_resync();                                                 // records for the Rytm were lost: the remote UI sends what it owes again (remote_resync), DIN's recent note-offs too
void rytm_link(bool up);                                            // records can reach the Rytm (core 0's word, each control pass)
void midim_realtime(int slot, uint8_t status);                      // box slot's realtime bytes (USB-A: while its voices alone send there), the control core
// 3(c) step 10: transport t's realtime byte / song position (F8 FA FB FC F2, spp in 16ths) into its box's slot's clock
// (core::engine_realtime_link: its LFOs, its send FX's STUTTER grid); the slot, -1 none. The control core.
int realtime_link(int t, uint8_t status, uint16_t spp);
int base_slot();                                                    // the base box's slot (core::device::g_base)
// A reader's box selector (the web's "levels" / "spectrum" box, docs/web-ws.md): S as box=S: takes it (0, 1, rytm / a4 / dt,
// rytm2, a UID), "" the base box. Its slot now, -1 no such box attached. Any core (box_prefix reads only the slots' atomics).
int box_slot(const char* sel);
// The output stage slot's voices sound through now: 0 the base box's (g_Output), 1 the side stage (g_OutputSide,
// side_out.h), -1 neither (no box there). Any core.
int stage_of_slot(int slot);
int display_slot();
bool slot_held(int slot);                                           // a box holds voice slot slot (core::device::held)                                                 // the slot the touchscreen follows (core::ui::remote_display_slot: the base box's before any)
// box=S:<command> on core 0 (core/device/device.h box_prefix): S's slot and *rest the command; -1 no selector (*rest p);
// -2 a selector naming no box (*rest the reason)
int box_select(const char* p, const char** rest);
// The console's box selector (core/device/device.h box_prefix): "box=S:<command>" runs <command> through run(ctx, command)
// inside slot S's Scope (S 0..1, or rytm / a4 / dt). False: no selector (p is the base box's, as ever). A selector naming
// no box attached is logged and taken. The control core (CEngineCores::Command).
bool box_command(const char* p, void (*run)(void* ctx, const char* cmd), void* ctx);
int transport_slot(int t);                                          // the slot transport t's box is (core::device::slot_of), -1 none
int slot_in_hand();                                                 // the slot the console's command works on (box=S: sets it; else the base box's)
void asamp_set_midi_out(bool (*f)(int port, const uint8_t* m, int n));   // the auto-sampler's EXT outputs (core/samp/autosamp.h)
bool keys_computer_on();
const char* keys_line(char* b, int cap);   // "KEYS MPKMINI > SD POLY", null: no keyboard
// Settings > MIDI on the touchscreen (pi/ui/sidecar_ui.h keys_*, 0.5.0): the keyboards' route (0 the selected track, 1
// by channel), the Rytm's auto channel, the computer's notes (1 routed here), the USB-A devices' names ("A, B"; "" none),
// where the last key went ("MPKMINI > SD POLY", "" none yet), the MIDI-learn routes (-1: learn.txt is a newer build's, locked). Any core,
// plain reads (a stale value at worst), as keys_line.
void keys_ui(int* mode, int* auto_ch, int* mac, char* in, int in_cap, char* last, int last_cap, int* learn_routes);
// The SD card test (core/msamp/sdtest.h): `sdtest`, `sdtest=start[!]`, `sdtest=cancel` (busy: a take records), and
// /status's "sdtest":{...} (any core, plain reads)
bool sdtest_command(const char* p, bool busy, char* out, int cap);
// The card queue (core/msamp/cardq.h): card_worker(true) at boot (cmdline cardq=1, the default): core 0's loop runs
// the streams' card requests (card_service, at most n a call: the count run) before the recorder's writes, which hold
// off (and uploads wait) while card_busy(). Off: core 3 reads the streams itself, as before.
void card_worker(bool on);
int card_service(int n);
bool card_busy();
// the Pi 5's power-off (kernel.cpp): the idle saves without their settle waits (core::idle_flush); all on the card (idle_settled)
void save_flush(bool on);
bool save_settled();
// a planned reboot or power-off (kernel.cpp, core 0): FILL's claim on the Rytm's UP + RIGHT dropped (4A 7E 0) at the
// control core's next tick (core/ui/remote.h remote_going_down), before the USB stream stops
void going_down();
// SAMPLING and the AUTO-SAMPLER (core/samp/sampler.h, autosamp.h): the console's samp... / asamp... (core 3), MIDI
// realtime for the sampler's PLAY / bar starts and tempo (core 3), the producer's frames (core 0: the IN completion,
// the OUT fill), the card side (core 0's loop: true when it did a step), /status's ,"samp":{...},"asamp":{...}.
// Their control-core tick runs in tick().
bool samp_command(const char* p, char* out, int cap);
void samp_transport(int slot, uint8_t st);   // box slot's realtime byte: the sampler keeps every box's clock, a take follows its own
bool samp_wants_in();
int samp_slot();   // the box whose IN the sampler takes (its take's box: core::samp::clock_slot)
void samp_in(const int32_t* f, int n, int stride);
bool samp_wants_voices();
void samp_voices(const int16_t (*v)[kBoxVoices], int n, const int16_t (*lr)[2 * kBoxVoices] = nullptr, const float (*fx)[4] = nullptr);   // fx: the send FX returns (CHOP RESAMPLE)
void pool_mono(bool on);   // poolmono=1 (cmdline): stereo files summed at load (core/pool/pcache.h set_mono)
void stereo_trim(int pair, int db10);   // trimpre= / trimpost= (cmdline): the OUT route's pair trims (core/fx/out.h)
// the storage bench's result for volume vol (stor_pi.cpp): its 64 KB sequential reads (MB/s x 100) and 64 KB random
// reads' p99 (us) - the streaming budget (core/pool/stream_budget.h)
void stream_bench(int vol, unsigned mbps_x100, unsigned p99_us);   // poolmono=1 (cmdline): stereo files summed at load (core/pool/pcache.h set_mono)
bool samp_poll();
int samp_json(char* out, int cap);
int sdtest_json(char* out, int cap);
bool sdtest_running();   // the SD card test runs (the storage bench is refused meanwhile; any core, a plain read)
int lfo_json(char* out, int cap);
const int kLfoJsonCap = 12288;   // the /status LFO buffer: core::lfo::kJsonCap (26 LFOs with their names; bridge.cpp checks)
int poly_json(char* out, int cap);   // E0: "\"poly\":[..],\"inst\":{..},\"md\":{..}" - the seq tracks' poly configs, the instances (core/inst.h), the built-in MD's control-core cost (core/md/md.h)
int seqx_json(char* out, int cap);   // seqtop: "\"seqx\":{..}" - the pattern's key / scale / seed, the seq tracks' seqtop settings
// The remote UI's input tap (core/ui/extra.h: SCOPE's waveform, the meters), one per voice slot: tap_on(slot) while a
// page of that slot's box reads it, then each IN block's frames of that slot's box (channel c of frame i at
// f[i * stride + c], the box's 12 channels first) from its IN completion. Either box alike.
bool tap_on(int slot);
void tap_in(int slot, const int32_t* f, int n, int stride);
// GRANULAR's live sources (core/granular/granular.h): gr_live_on(slot) while a voice of slot's reads one, then each IN
// block's frames of that slot's box (as tap_in's) from the IN completion into its slot's capture ring (gap 3: each box
// its own, slot 0 and slot 1 the same)
bool gr_live_on(int slot);
void gr_live_in(int slot, const int32_t* f, int n, int stride);
// LIVE IN (core/livein/livein.h): livein_on(slot) while a voice of slot's plays it, then each IN block's frames of that
// slot's box (as tap_in's; d its stream's row) from the IN completion into its slot's ring (the box's AUDIO IN channels;
// gap 3: each box its own); the output FIFO's target for its latency estimate (core 3, once a second); a LIVE IN voice's
// STATUS words ("LIVE -18DB"; 0: the voice is not LIVE IN)
bool livein_on(int slot);
void livein_in(int slot, const core::out::Device* d, const int32_t* f, int n, int stride);
// 0.5.0 SIDECHAIN (core/fx/sidechain.h): sidechain_on() while an insert chain's stage reads a stem or AUDIO IN, then each IN block's
// frames (as livein_in's) into the key bus
bool sidechain_on(int slot);   // (each slot's chains key from their own box's IN)
void sidechain_in(int slot, const core::out::Device* d, const int32_t* f, int n, int stride);
void livein_fifo(unsigned frames);
int livein_status(int vi, char* b, int cap);
// seq-p2 (core/seq/seq.h, rytm_dump.h): cal_on() while the sequencer's latency click is due or on its way back, then each
// IN block's frames as tap_in's (an interrupt: the calibration only compares and stores); every byte of the Rytm's USB
// MIDI, as it comes (core 3), to the pattern dump's reader (its answer is longer than MidiIn's SysEx buffer).
bool cal_on();
int cal_slot();    // the box whose IN the latency click comes back on (the Rytm's slot: seq=cal is its; else the base box)
void cal_in(const int32_t* f, int n, int stride);
void rytm_byte(uint8_t b);   // transport 0's (g_MidiIn): rytm_byte(0, b) and SONG RECORD's link_byte(0, b)
// transport t's byte to the pattern dump's reader and FILL's writer while t carries the Rytm, whichever slot it holds: transport 0
// unless it is routed to another box's slot, transport 1 only while it is routed to its slot (core::device::rytm_at). Read in its
// slot's Scope (what it sends back goes to it). One parser each: only its transport feeds them.
void rytm_byte(int transport, uint8_t b);
void link_byte(int transport, uint8_t b);   // SONG RECORD's tap of a transport's whole MIDI stream (its slot's song)
// The remote UI's REC page (core/ui/extra.h RecInfo): the recorder's state from core 0 (rec_pi.cpp), and the page's
// request for it taken there: 0 none, 1 start, 2 stop, 3 arm, 4 disarm. state 0: no recorder (the page hidden).
struct RuiRec {
  int state;   // 0 none, 1 idle, 2 armed, 3 recording, 4 finishing
  unsigned secs, free_mb, total_mb, need_kbps, in_mask;
  char take[24], error[32];
  int ch_select;   // 1026: the trig keys pick the take's channels on the REC page
};
void rui_rec(const RuiRec& r);
int rui_rec_take();
unsigned rui_rec_toggles();   // 1026: the REC page's trig keys since the last call (bit k: T(k+1); core/ui/extra.h)
// The REC page's playback (core/ui/extra.h PlayInfo; rec_play.h): its state from core 0, the page's input taken there
// (B pushed: toggle; B / C / D turned: channel, take, level deltas). state 0: no take to play.
struct RuiPlay {
  int state;   // 0 none, 1 stopped, 2 playing, 3 stopping
  int level, ch_i, channels, take_i, takes;
  unsigned pos_ms, len_ms;
  char take[24], channel[12], error[32];
};
void rui_play(const RuiPlay& p);
bool rui_play_take(int* toggle, int* channel, int* take, int* level, int* slot);   // slot: the box whose REC page pushed B
void reinit_voices();                  // core::voices_init and every voice back on PLAITS (after the boot self-check)
// The boot bench (one core at a time, before the render loops start): voice 0 on the machine (the note adapter's
// defaults, note 48, a retrigger on note 55 halfway), 4000 blocks = 1 s of audio. Returns the render ticks (generic
// timer) in total; *worst_block the longest single block; *peak (if given) voice 0's largest |sample| (a machine
// that renders silence shows 0). Ends with the voices as at boot (reinit_voices).
uint64_t bench(const char* machine, uint32_t* worst_block, int* peak = nullptr, uint32_t* hash = nullptr);   // hash: FNV-1a of the output (two builds compared)
// fx-ins (core/fx/insert.h): the INSERT chains' cost on the calling core: 8 voice chains with TYPEs a / b in their two
// slots, 4000 12-frame blocks (1 s), an engine and values of its own (the live chains untouched). Returns the ticks in
// total, *worst_block the longest block. ins_bench_name: "FILTER" ..
uint64_t ins_bench(int a, int b, uint32_t* worst_block, uint32_t* hash = nullptr);
// SAT on every slot of the chains core 2 runs (buses, master), in stereo: the worst SAT can load it
uint64_t ins_bus_bench(uint32_t* worst_block, uint32_t* hash = nullptr);
// neon_bench.cpp: NEON kernel row (0..) against its C, ticks of the same work in each; its name, null past the last row
const char* neon_bench(unsigned row, uint64_t* c_ticks, uint64_t* neon_ticks);
const int kInsJsonCap = 12288;     // the buffer /status gives ins_json (core::ins::kInsJsonCap: bridge.cpp checks; the core test measures its worst case)
int ins_json(char* out, int cap);   // "\"ins\":{...}" (core/fx/insert.h json: the /status page's)
const char* ins_bench_name(int type);
// INSERT AMP (core/fx/amp.h): one NAM A2-Lite instance (a synthetic capture) over 4000 12-frame blocks (1 s); ticks as
// ins_bench
uint64_t amp_bench(uint32_t* worst_block);
uint64_t mfx_bench(uint32_t* worst_block);   // the master chain without AMP (core/fx/master.h bench); 0 when one is set
// 0.5.0: 4 send TYPE inserts at once across B1 / B2 / B3 / M1 (core/fx/master.h sfx_bench), set 0.. while its name is not null
uint64_t sfxins_bench(int set, uint32_t* worst_block);
const char* sfxins_bench_name(int set);
int sfxins_bench_type(int set);   // the send TYPE a set runs on all four slots, -1 a mixed set
uint64_t box_bench(uint32_t* worst_block);   // one box's chains as one row (core/fx/master.h box_bench): CPU admission
unsigned poly_voices();
int rytm_bpm10();                  // the Rytm's tempo x 10 (core/seq's last report), 0: not known
int rytm_pattern(int* transport);   // UX review T1: the Rytm's pattern (-1 not known) and transport (core/seq's view)   // UX review S1: bit vi - a Rytm track on voice vi is a poly track (the Sidecar sequences it)
uint32_t machine_gen(int voice);       // with machine_name, the guard's key: 0, or a user voice's slot + 1 and the
                                       // plugin loader's epoch (um::code_epoch): another plugin or a reload is new
const char* machine_name(int voice);   // the voice's current machine: PLAITS JUNO FM DAISY DSPS GRAIN DD USER MULTI WAVE GRAN
// 1025: each Rytm track's SRC machine as the Rytm itself reports it (33), not what we derive or force. Twelve entries
// in track order (BD SD RS CP BT LT MT HT CH OH CY CB): {"m": the short name, "vb": the raw voice byte}. "m" is
// "RYTM" when the track is not ours (0x7F: its own analog or sample voice) and "?" before the Rytm has reported.
// Writes "\"src\":[..]" without a leading comma, as poly_json does; returns the length, 0 if it does not fit.
int track_src_json(char* out, int cap);
// 2026-10-26: "store":{files,bytes,ready,unwritten,oldestMs,held,heapFree} (docs/pi-engine.md); heap_free: the kernel's
// CMemorySystem::GetHeapFreeSpace(HEAP_LOW), the heap core's new takes the store's buffers from
int store_json(char* out, int cap, unsigned long heap_free);
const char* stat_name(int k);          // core's kM* order: fm juno dsps daisy md plaits user
int card_folders();
const char* project();
int pool_slots();
uint32_t to_host_dropped();
}  // namespace bridge
