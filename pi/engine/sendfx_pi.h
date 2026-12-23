// pi/engine/sendfx_pi.h - the send FX (core/fx/send_fx.h) in the Pi engine: the Rytm's Overbridge IN voice stems
// (channels 2..9) in from the IN completion, core::fx::SendFx on render core 2 (after its voices, the block already
// published), the stereo return added in the OUT fill onto host -> Rytm 2/3 (MAIN FX, PRE: through the analog distortion
// + compressor) and 0/1 (MAIN, POST: clean), each FX on the pair its P1 (ROUTE: 0..63 PRE, 64..127 POST) names, and
// STUTTER's insert (the stems' sum, stutter_fx.h) on its slot's pair too. Measured 2026-10-16 on the real Rytm. The
// engine's own per-track voice output is untouched. Off (no work anywhere) while neither FX has a playable TYPE.
//
// Two SPSC rings: stems (core 0 IN -> core 2), returns (core 2 -> core 0 OUT). The return path holds kPrime frames
// before it starts (2 ms: the same margin as the voices' FIFO target, against core 3's longest pass between
// blocks); an empty return ring gives silence, is counted and primes again. Hosted (no Circle headers): ob_usb.cpp
// and cores.cpp call it.
#pragma once
#include <stdint.h>

namespace sendfx_pi {
const unsigned kRing = 1024, kPrime = 96, kMaxPerRender = 96;   // frames
// core 0, before the cores start: builds the SendFx in mem (Bytes() long, 64-byte aligned: kernel.cpp reserves it
// once at boot from Circle's heap, so its ~4.8 MB is not in the image's .bss). Hosted: Fx() builds it on first use.
unsigned long Bytes();
void Init(void* mem);
bool On();                                                // a playable TYPE on FX 1 or 2
void FromRytm(const int32_t (*stems)[8], unsigned n);    // core 0, IN completion: IN 2..9 (int32 full scale)
// Which track each shared voice plays (core/fx/voice_owner.h), all in core 0's USB interrupt: every IN block of the stream, also while
// the send FX are off, before its FromRytm (lost: frames the counter says never came before it; first: a stream just started, or a
// jump that is no loss), and the Rytm's MIDI bytes as they arrive. FromRytm hands each stem frame its owners with it.
const unsigned kOwnMax = 32;                              // frames a block
void OwnerBlock(unsigned n, unsigned lost, bool first);
void OwnerMidi(const uint8_t* p, unsigned n);
// fx-ins (core/fx/insert.h): core 0, the OUT fill: the Sidecar voices as rendered (after their INSERT chains) -> their
// sends to the 3 buses, queued on core 0 for FromRytm, which pairs them frame by frame with the stems (none queued:
// zeros; a backlog past kVoiceLag frames is dropped, so the two never drift apart). Bus 1 / 2 take them into send FX 1
// / 2's input, bus 3 (a dry bus with its own chain) on render core 2 after the send FX (Render).
// feed (optional; the output stage's Taps::feed): each voice's stand-in for its Rytm stem while it is routed OUT PRE /
// POST (core/fx/out.h: the stem is silent then), full scale 1.0, added into that stem in FromRytm, paired the same way:
// the track's FX1 / FX2 send levels apply to it as to the stem, with the same lag.
const unsigned kVoiceLag = 256;
void FromVoices(const int16_t (*v)[8], unsigned n, const float (*feed)[8] = nullptr);
void Render();                                            // core 2, after its block: the queued stems
// The buses' peaks since the last call, 0..1: B1 / B2 each send FX's own return, B3 the dry bus's input (its chain's
// output goes into the pairs). The web's level meters (peak_fan.h); core 0 (racy: a meter)
void TakeBusPeaks(float* pk);
void AddReturn(int32_t (*out)[12], unsigned n,            // core 0, OUT fill: onto 2/3 and 0/1 (saturating);
               float (*slots)[4] = nullptr,               // slots: each FX's own return as added (left as is when none)
               bool defer_stock = false);                 // defer_stock: the stock pair's return is not added here but held for AddStockReturn
// The stock pair's return (the block AddReturn deferred), added onto 2/3 (PRE, the pair the device names) and 0/1 (POST)
// times scale and, if given, gain[f] a frame, saturating. For the OUT fill AFTER the Rytm's 1/4 scale (retgain_scale_block,
// scale = retgain_out_scale()) and before the pair 2/3 is negated: a return that peaks past 1.0 before the scale (the
// stock's words x 6 do) is not cut at 1.0 first, only at the full scale it has after the scale. gain: the power-off fade.
void AddStockReturn(int32_t (*out)[12], unsigned n, float scale, const float* gain = nullptr);
// The stock pair's return of the block AddReturn deferred, as the recorder's SFX_PRE / SFX_POST channels take it (PRE L R, POST
// L R a frame; law units x K, before the Rytm's return scale, the fade and the sign; zeros while the pair renders nothing):
// core 0 after AddReturn(defer_stock). It is the same whether the pair is heard (console `stockfx on`) or only shadows.
void StockTap(float (*out)[4], unsigned n);
// The shadow (fx_switch.h: the wish 2 confirmed by the Rytm): the pair renders from the Rytm's report, DVOL / RVOL / LEV
// from the report too, and its return is heard nowhere: AddReturn / AddStockReturn add nothing of it; StockTap has it.
// The switch calls it on the control core; the console's `stockfx on` is the only thing that makes the pair audible.
void SetShadow(bool on);
bool Shadow();
// The switch's output (fx_switch.h, control core 3; the plan's X4.4): `render`: the pair renders from the Rytm's report (the
// Rytm's own FX stopped or about to be: ARMING, AUDIBLE, the ring-out, HOLD), `target` + `t_until` (ms): the pair may be heard
// until then; `pub_ms`: when core 3 published it. The OUT fill (core 0) fades the stock return toward target && now < t_until
// over kFadeMs, and to 0 when the publish is older than kCore3StaleMs. Nothing else makes the pair audible: the console's
// `stockfx on` renders it (a test) and it stays silent while the Rytm's own FX run.
void SetOutput(bool render, bool target, uint32_t t_until, uint32_t pub_ms);
bool StockReserved();   // the stock pair's memory was reserved at boot (stockfx=1)
bool Audible();   // the gate core 0 sees now (target, not past t_until, publish fresh)
// The console's sendfx commands (core 3, cores.cpp's Command); the answer logged; `sendfx` adds the stats since the
// last `sendfx`: frames, render-core 2 load, underruns, ring drops, the return's peak.
bool Command(const char* p);
// MIDI CC 120 with the note adapter off (with it on, core::NoteAdapter makes the same request): both FX fade out,
// clear and return (core::fx::all_sound_off); logged.
void AllSoundOff();
void NoteSeen();   // a note-on the NoteAdapter did not see (a modded Rytm): bumps control.tailsend
// What the Rytm's kit (or the console) set, for the display (any core, plain reads: a stale value at worst): each FX's TYPE
// name ("OFF" when none) and the 12 tracks' send levels (0..127) to FX 1 and FX 2. The console's `killfx` is the display's
// "kill tails": the same request as CC 120 (core::fx::all_sound_off), logged.
struct View {
  char type[2][12];
  uint8_t send[2][12];
  uint8_t post[2];   // 1 = this FX returns POST on 0/1 (P1 64..127, or forced), 0 = PRE on 2/3
  uint8_t bw[2][2];  // each FX's return filter as BASE, WIDTH (bus 1 / 2's POST EQ: core/fx/insert.h eq_bw; 0.5.0)
};
void Read(View* v);
// MIDI clock / Start / Continue / Stop / SPP from the Rytm (MidiIn's realtime callback): STUTTER's grid.
void Clock(uint8_t status, uint16_t spp);

// The stock-following delay and reverb (core/fx/stock_fx.h), not wired to the Rytm: a console override for tests only,
// off at boot. While off nothing of it runs and the output is what it was without it (pi/engine/tests/
// test_stockfx_off.cpp pins that). `stockfx on` runs it on render core 2 after the send FX, on the same stems, its
// return onto 2/3 (`stockfx pre`, the default) or 0/1 (`stockfx post`); `stockfx off`, `stockfx kill`, `stockfx core
// 0|1` (the network / the plate); the words as pairs, any number on one line: tim x wid fdb dhpf dlpf dov (the delay),
// rpre rdec rfrq gai rhpf rlpf (the reverb), drev dvol rvol lev, bpm (x 10), comp (frames); `stockfx del|rev|pan
// <stem 0..7> <v>` a stem's send or pan. `stockfx` alone logs the state.
// `stockfx follow on|off` (default off, shown in the state line): while on, every delay and reverb word, both routes, the
// tempo and the 8 stems' sends and pans come from the latest valid FX report of the Rytm (core/fx/stockfx_follow.h; the 12
// tracks onto the 8 stems by send_fx.h's stem_tracks: of a shared pair the heard track, the louder of two), and the console's words for those
// are not taken; DVOL, RVOL and LEV (`dvol`, `rvol`, `lev`), the reverb's `core` and `comp` stay the console's (the
// report's own VOLs are ignored: the Rytm's effects can be turned down without silencing this pair). The report parser
// (core/mod/rytm_fxrep.cpp, control core 3) calls OnReport through the report listener; the console's Command runs on core 3
// too, so one writer publishes the words by the sequence count below. No report yet, a stale one, a malformed one (never
// delivered) or a lost link: the words last published stay, the sound goes on; `follow off` leaves them as they are. The words reach core 2 through a sequence
// count (no lock: a line arriving while core 2 copies is taken on its next block). A line that does not parse changes
// nothing, logs the words and returns false.
// StockBytes / InitStock: as Bytes / Init, its own boot reservation (~4.9 MB), made only with the boot option
// stockfx=1; without it every `stockfx` line logs "not reserved" and nothing runs. `stockfx off` also clears the
// tails. StockBench: the boot bench row, core 0 before cores 1-3 start (busy ticks over 4000 12-frame blocks of a
// typical setting, the worst block in *worst; 0 when not reserved); core 0 the network, 1 the plate; cleared after it.
unsigned long StockBytes();
void InitStock(void* mem);
uint64_t StockBench(int core, uint32_t* worst);
}  // namespace sendfx_pi
