# SAMPLING, RESAMPLING, the AUTO-SAMPLER and the card queue (Sidecar Pi)

Status 2026-10-20, branch `sampling` (off `seq-mvp` 196f72e). Pi and Mac only (`CORE_MSAMP`); the Teensy (Sidecar Mini)
has none of it. No hardware was used. Tags as in `docs/MULTISAMPLE.md`:

- **[measured]**: run here (Mac unit tests and simulations) or read in our code / Circle's source.
- **[measured, Pi, earlier]**: figures measured on the Pi 4 before this work (`docs/pi-engine.md`, `docs/MULTISAMPLE.md`).
- **[inferred]**: follows from the above, not checked on a device.

## In short

| part | what | where |
|---|---|---|
| card queue | the MULTISAMPLE streams' opens and reads posted by core 3, run by core 0 before the recorder's writes (now 64 KB pieces, held back while a stream needs the card), uploads last | `core/msamp/cardq.{h,cpp}`, `core/msamp/msamp.cpp` (stream_step), `pi/engine/recorder.*`, `kernel.cpp`, `web.cpp`, `sdfiles.cpp` |
| 6-OP FM first note | a pool slot's first note was quieter: fixed (a free slot's voice re-initialised) | `core/poly.cpp` start() |
| chord before load | a sequenced chord on a MULTISAMPLE voice whose instrument still loads now plays when it is loaded (within 250 ms) | `core/msamp/msamp.cpp` live_on / loaded() |
| SAMPLING | one take from AUDIO IN L/R, MAIN, a Rytm voice output or a Sidecar voice into `/Samples/<project>/<name>.wav`, threshold / PLAY / next-bar start, pre-roll, bars at the Rytm's clock, trim, normalise, slices; MULTISAMPLE instruments at once | `core/samp/sampler.{h,cpp}`, `dsp.*`, `out.*` |
| AUTO-SAMPLER | the Sidecar's own FM / JUNO patches (offline, faster than real time), a Rytm track (MIDI notes, its Overbridge stem) or an external synth (MIDI notes out of the Pi, its audio on the Rytm's AUDIO IN) into `/MULTISAMPLE/<name>/` (WAV + .sfz, zones, layers, round robins, loops, one gain) | `core/samp/autosamp.{h,cpp}` |
| control | console `samp=...`, `asamp=...`; the web page's Record tab (Sample, Auto-sampler); the Rytm's remote SAMPLE page | `pi/engine/cores.cpp`, `www/index.html`, `core/ui/page_samp.cpp` |
| tests | `core/tests/test_sampling.cpp` (new), `test_msamp.cpp` (card queue simulation, chord before load), `test_poly.cpp` (first note), `pi/engine/tests/test_recorder.cpp` (pieces, yield) | |

## 1. Engine fixes

### a. One card-I/O queue (`core/msamp/cardq.h`)

The problem [measured: source]: Circle's EMMC driver transfers by PIO with busy-waits, FatFs holds a spin lock per volume
for a whole call. The streams read on core 3, the recorder wrote 192 KB at once on core 0 (worst write 100-137 ms
[measured, Pi, earlier]); a stream read during a write spun on core 3 until it ended (MIDI and SysEx waiting with it),
and who got the lock next was whoever spun first.

Now:

- **core 3 never touches the card for a stream.** `msamp`'s stream step posts a request (an open, or a read of up to
  32 KB into the request's own buffer) and takes the result on a later pass: one request per stream at most, 8 in flight,
  the neediest stream first; the conversion into the note's ring stays on core 3.
- **core 0 runs the queue** (`bridge::card_service(8)`) before and after the recorder's step in its loop.
- **the recorder writes 64 KB pieces** (a 192 KB chunk in three, still sector-aligned) and holds a piece back while
  `cardq::busy()` (a request waits, or the neediest stream is under half its read-ahead), unless its ring is half full;
  held-back pieces are counted (`yields` in the recorder's status).
- **uploads come last**: the web page's file writes (`web.cpp` BWrite) and the SD file port's (`sdfiles.cpp`) wait while
  `busy()`, 200 ms at most a write.
- **a held-up core 0** (a blocking TCP connect, ...): a request still waiting after 200 ms is taken back and run on core 3
  (`cardq::take_back`, counted `taken_back`), as before the queue. 200 ms is above the card's own pauses inside a write.
  MULTISAMPLE's only: DSP SAMPLE / SAMPLER never read on core 3 (0.6.0), a stream that runs dry is silent until its data comes.
- `cardq=0` on the cmdline: no card core, core 3 reads the streams itself (the old path). Without a card core (the Mac's
  library and tests by default) a posted request runs at once in `post()`: the old behaviour step for step (the existing
  bit-exact streaming tests pass unchanged).
- Not moved (still on core 3, contending as before but now against 64 KB pieces): an instrument's load (the .sfz, the
  heads), the SD card test, the project / sequencer saves.

**Test** (`test_msamp.cpp` test_card_queue) [measured, simulation]: one card timeline shared by the streams and a
recorder of 13 files (1.97 MB/s) on the Pi card's figures: reads 12 MB/s with 0.3..3 ms a read, writes 9.2 MB/s with a
100 ms pause every 2 s. MAJ7 chords on 4 voices every 2 s (16 held + 16 releasing stereo 24-bit streams, 32 at peak):

| order | underruns (note-blocks) | bandwidth steals | the recorder |
|---|---|---|---|
| the queue (streams first, 64 KB pieces) | **0**, output bit-exact with the RAM instrument | 0 | 203 pieces, held back 812 times, backlog at most 5 MB (its ring: 64 MB) |
| the recorder first, whole 192 KB chunks (the spin lock's worst order) | 5324 | 6 | - |

At 3 voices both orders pass on this card model: the queue matters when the streams need most of the card. On the Pi
the voice count with the recorder depends on the card (`sdtest`) [inferred].

### b. 6-OP FM: a pool slot's first note quieter (`core/poly.cpp`)

Root cause [measured]: `render_add` frees a released slot once it is quiet (-80 dB for 10 ms) and stops rendering it.
Its Plaits voice froze there: the DX7 operator envelopes mid-release (the modulators' often well above rest), the
operators' amplitudes and phases where they were. The slot's next note started its envelopes from those levels: a
faster, brighter, louder attack. A never-used slot starts from rest, so a slot's first note was the quieter one; the
later notes were the odd ones. Measured on the Mac (poly pool, CHD MAJ VOI 1, note 60, vel 127): ROM voice 10 with the
LPG (DEC 20): first note 6..8 dB under notes 2..4 over the first 10 ms; most voices 0.2..1.5 dB in the first 10 ms (the
attack's first 2 ms: 766 vs 2340 RMS); 200 ms windows within +-1 dB.

Fix: a note on a free slot that has played before re-initialises the slot's Plaits voice and FmMachine (Voice::Init:
6 us on the Mac; control core, between blocks, the slot not rendering). A retrigger of the same pitch or a steal keeps
the sounding state (no click). After it every note of a slot is sample-identical to its first (all 32 ROM voices of
bank 1: 0.00 dB; `test_poly` test_first_note checks the first 50 ms sample for sample on ROM voice 10, DEC 20).

### c. A sequenced chord before the sound has loaded (`core/msamp/msamp.cpp`)

The Sidecar sequencer plays a chord on a MULTISAMPLE voice note by note (`poly::seq_on` -> `msamp::live_on`); a trig
before the instrument was resident already waited (`pend`, 250 ms), but `live_on` dropped its notes. Now the voice's
live notes wait too (16 a voice, the newest of the same note kept), start when the instrument is loaded if within
`kLateMs` (250 ms; later ones counted `late`), and a note-off before that drops its note. Preloading is what selection
already did: a 0x03 report selects the instrument (`want`) and the loader starts it. `test_msamp`
test_seq_chord_before_load: three notes held and one released before the load; after it, three notes sound.
6-OP FM needs nothing: its DX7 voice is read when the voice is selected (the first report), before any note.

## 2. SAMPLING (`core/samp/sampler.h`)

| | |
|---|---|
| sources | AUDIO IN L/R (Overbridge IN 10/11, stereo), MAIN L/R (IN 0/1: resampling the whole Rytm, the Sidecar's voices and send FX in its mix), one Rytm voice output (IN 2..9: BD SD RS/CP BT LT MT/HT CH/OH CY/CB, mono), one Sidecar voice as rendered (mono; from the OUT fill) |
| start | now; a threshold (dBFS); the Rytm's PLAY; its next bar (MIDI clock, 96 ticks a 4/4 bar, PLAY starts bar 1) |
| pre-roll | 0..1000 ms kept from before the start (a ring while armed) |
| length | free (until stop, STOP for a PLAY start; at most max s, 120 at most) or N bars: with the clock running the take ends on the Rytm's bar line and is cut to exactly N bars at the tempo measured over it; without a clock N bars at `bpm:` |
| processing | free takes trimmed (the silence before: floor from the pre-roll + 12 dB, the start 2 ms before; after: + 10 ms, faded), normalised to -1 dBFS (one gain), 24-bit 48 kHz WAV |
| slices | transients (energy jumps in 5.3 ms hops, sensitivity `trans:SENSx10`, at least 60 ms apart) or a grid of N (zero crossings within 1 ms); none |
| files | `/Samples/<project>/<name>.wav` (name: `SMP_NNN` or `name:`); `/Samples/<project>/<name>.sfz`: the slice map (one region a slice: `offset`, `end`, keys 36.. = C1..; `loop_mode=one_shot`); `/MULTISAMPLE/<project>/<name>.sfz`: one zone over every key (root C4); `/MULTISAMPLE/<project>/<name>-slices.sfz`: the slices |
| available | the pools build (docs/POOLS.md section 8): the take goes into the **SAMPLES** POOL list, the first free row of the bank last shown (default A), else the next bank with room; the page and `/status` (`samp.row`) say `TAKE -> A012`; GRANULAR plays it from that row at once, DSP SAMPLE (any bank, rui1045) after the next boot (its card index of /Samples is built at boot, in Plaits' scratch before the voices take it: no rebuild at run time) [inferred: `pool_sync` finds no folder / file for it before]. The slice map (`<name>-slices.sfz`) goes into the **INSTRUMENTS** list the same way (a moment later: its .sfz is read on the card core); the one-zone `/MULTISAMPLE/<project>/<name>.sfz` is written but put in no row |

Cores [inferred: not run on the Pi]: the producer (`in_block` from the IN completion, `voice_block` from the OUT fill;
core 0) only copies frames into the take's ring and checks the start; the analysis and the files run on core 0's loop
(`samp::poll`, one 64 KB write a call, held back while the card queue is busy); settings, MIDI realtime (start, tempo)
and the POOL entries (`pools::add_take`) on core 3. The take's memory is taken once, at the first arm (not at boot), at
its largest: 120 s + 1 s of pre-roll + 1 s of stereo float, 44.7 MB (`core::big_alloc`: on the Pi the high heap while
64 MB of it stay free, else the low heap while 128 MB of it stay free). It is never freed (Circle never reuses a freed
block over 512 KB) and a take uses as much of it as its settings need. Without the room arm refuses, "no memory for the
sampler (44 MB)", and the next arm asks again; never Circle's out-of-memory halt. arm changes the take's settings only
once the producer's block in flight is out
(at most 2 ms): a block still in flight then is no refusal, the next control pass (`samp::tick`) arms the take with the
settings as they were asked, and it shows armed meanwhile: another arm then is refused as busy, as for an armed take
(so CHOP's RESAMPLE and a user's take never take each other's place); cancel / stop drop it and leave the sampler idle.
After 50 passes with the block still in flight the take fails, "audio input stalled".

Console:

```
samp                                   state, settings, the last take
samp=src:in|main|track:1..8|voice:1..8
samp=start:now|thr[:DB]|play|bar       samp=pre:MS   samp=len:BARS (0 free)   samp=max:S   samp=bpm:N
samp=slices:off|trans[:SENSx10]|grid:N samp=norm:on|off   samp=trim:on|off      samp=name:NAME|auto
samp=arm   samp=stop   samp=cancel
```

`/status` has `"samp":{state, src, sub, start, thr, preMs, bars, maxS, slices, grid, ms, level, peak, bpm, nSlices,
gainDb, wav, row, error}` (row: the take's SAMPLES row, `A012`; state 0 idle, 1 armed, 2 recording, 3 captured, 4 writing, 5 done, 6 failed).

Tests (`test_sampling.cpp`) [measured]: IN L/R, threshold -30 dB, 100 ms pre-roll, 8 hits after 0.5 s of floor:
trimmed to the hits (2 ms before the first), -1 dBFS, 8 slices each within 3 ms of its hit, the WAV's size exact, the
three .sfz written; the pools build: the take in SAMPLES A001, its slice map in INSTRUMENTS and played by
MULTISAMPLE (the one-zone .sfz stays on the card only, not in a row); MAIN, 2 bars from the next bar at a 125 bpm clock
(F8 every 20 ms): 3.84 s (+- 1 ms), the tempo measured 125, 8 grid slices; a Sidecar voice's JUNO note.

### The touch slicing page (pi/ui, later): what it needs

- **Data**: the slice map is the .sfz next to the WAV (`<region> sample=<name>.wav key=K offset=A end=B`, regions in
  order, key 36 + i). Reading it needs only the region lines; writing it back rewrites the file and the
  `/MULTISAMPLE/<project>/<name>-slices.sfz` copy (absolute sample path); the INSTRUMENTS row holding it would then read
  CHANGED (new content at its path) until accepted or replaced [inferred: not built].
- **Waveform**: a min/max overview per screen column of the WAV (24-bit stereo or mono); read on core 0 in pieces (the
  card queue's rules: after the streams). An endpoint to add: `/samp/peaks?path=&cols=` (not built).
- **Edits**: move a marker (snap to the nearest zero crossing within 1 ms, as `grid()`), add, delete, re-detect with a
  sensitivity or a grid count. An engine command to add: `samp=slice:PATH:trans:SENS|grid:N|set:A,B,C...` running
  `transients()` / `grid()` on the file and rewriting both .sfz (not built: the analysis functions exist in `dsp.h`).
- **Audition**: a slice plays through MULTISAMPLE (its key on the instrument's voice), or a preview path on the
  Overbridge return (rec_play-like) for a slice range: not built.
- **State**: `/status` "samp" gives the last take's path and slice count; the page lists `/Samples/<project>/*.sfz`.

## 3. AUTO-SAMPLER (`core/samp/autosamp.h`)

| | |
|---|---|
| (c) Sidecar voices | 6-OP FM (a DX7 voice by PAT: the ROM's 96, or the card's FM list) or JUNO (a factory patch by PAT), P1..P8 as given (`knob:K:V`; JUNO: the patch's own sliders), or a copy of what Sidecar voice V plays now (`voice:V`: its machine, knobs, DX7 voice / JUNO patch). Rendered offline on a private engine instance (the live voices untouched; on the Pi on core 0, whose `fm_user_bank` slot no render core uses): each take a fresh voice, note on, hold, note off, the release until 100 ms under -80 dBFS or `tail:` |
| (b) Rytm tracks | `track:T[:CH[:chro]]` (:main below): one of the 12 tracks (T 1..12: BD SD RS CP BT LT MT HT CH OH CY CB), a note on MIDI channel CH (default T: the Rytm's default track channels 1..12 [measured, emulator: docs/SONG.md 1.1]) through the host link (`core::to_rytm`, 3-byte channel messages as the LFOs' CCs), the track's Overbridge stem recorded in real time (`track_stem`: IN 2..9 = BD SD RS/CP BT LT MT/HT CH/OH CY/CB, so RS and CP, MT and HT, CH and OH, CY and CB share one) from note-on through hold + tail, a gap, the next. `chro`: the notes' own pitches. A Rytm track plays chromatically for MIDI 12..59 (C1..B4) only, on its own channel as on the AUTO channel [measured, emulator, OS 1.74, mods lts3: every note 0..127 on the track's channel, on channel 1 and 3, and on the AUTO channel 14: 12..59 sound the track (the pitch doubling every 12), 0..11 play tracks 1..12 whatever the channel, 60..127 nothing]; the Sound must be chromatic-enabled (the manual's 8.6; not tried with CHROMATIC off). So a chromatic run's LO / HI default to 12..59 (CHRO on) and stay inside it (the page; the console's `src:track:T:CH:chro` sets them, `notes:` after it overrides); the start holds a plan to the window (a line in the log) and refuses one wholly outside ("notes outside C1..B4", OUTSIDE C1-B4). When every take of the first note stays silent the run stops with "not chromatic: set CHROMATIC in the Sound settings" (NOT CHROMATIC). Notes none of whose takes sounded are left out and named: the DONE view ("SILENT C1 C#1 +4"), the console line, `/status` (`"silent":[..]`) and the log; else note 36 every take, the note a track's own pad plays on its channel [measured, emulator: docs/SONG.md], the sample mapped on key 60 (velocity layers and round robins only). A run whose first note (every velocity layer and round robin of it) peaks under -60 dBFS raw stops after that note ("no signal", NO SIGNAL on the page; Rytm tracks only: an external synth that does not sound a note just leaves that take out): no gain, no file, the empty folders removed. Latency: auto = the onset (a tenth of its peak) of the first note's top-velocity take, one cut for all takes (2 ms before it); or `lat:MS` |
| (b2) Rytm track as MAIN L+R | `track:T[:CH][:chro][:main][:hold=MS]`, A pushed on the AUTO page (the SRC cell says TRK M): the Rytm's main out (Overbridge IN 0 / 1: the track with its pan and its FX) recorded in stereo, the instrument named like a stem run's with "-M" after the base (below). **Mutes:** only when the Pi has seen a mute report (2D 05) from the Rytm (a modded one; `seq::stats().mute_reports`, forgotten with the mutes on a sequencer reset) it mutes the other 11 tracks for the run (CC 94 on each track's channel as the song replay sends it: RAM only on the Rytm; the played track unmuted) and puts the user's mask back; a Rytm it has never heard mutes from is **not touched at all** (it could not put back what it does not know): the run goes on with no mute, and the AUTO page says MUTES UNKNOWN, the console answer "MUTES NOT KNOWN: mute the other tracks yourself", `/status` `mutesUnknown` and the web card the same, already when MAIN is selected, before Start. The start is refused while the Rytm plays (STOP THE RYTM), and a play started during the run stops it (RYTM PLAYING; the mutes go back). With reports: the user's mask and the run's own target (all muted but the played track) are written to `/MULTISAMPLE/asamp-mutes.pending` (atomic) before the first CC and removed when the restore is confirmed, so a restart of the Pi in the middle of a run puts the mask back at the Rytm's first report **only if that report still equals the target** (the run's mutes are still in place); any other report (the Rytm was power-cycled, the user moved on) drops the pending restore (file removed, one log line); the same rule drops a mask held after a restore that gave up; if the file cannot be written nothing is muted (the run goes on as "mutes unknown"); the restore is a state of its own (sent, resent 500 ms later, retried every 500 ms until the report shows the mask, 2 minutes at most; the mask stays held and on the card if it gave up, a next run restores to it), on every way out (done, cancel, error, no signal). Limits: two tracks on one MIDI channel (the Pi's idea of the Rytm's channels, `song::midi_config`) get their CCs in track order; a SOLO on another track silences the played one; the AUTO channel as CH plays the Rytm's active track. **Tail:** adaptive: it ends once both channels stayed under -75 dBFS (raw; the unit's floor about -84) for the quiet hold after the note-off, at most the plan's tail (the room each take has in the arena). The hold is one beat plus 10 % at the Rytm's tempo (600..2000 ms; 1000 ms when it is not known), or `:hold=MS` (0, or 100..10000 ms; anything else is refused): a delay whose repeats are further apart than the hold is cut (and TAIL CUT does not count it: it only counts takes that reached the maximum still loud: a tail above -60 dBFS in its last 50 ms, shown TAIL CUT n TAKES on the DONE view, console `tail cut n`). One gain for both channels (the pan is kept), "no signal" and silent notes judged on the louder channel, a loop found on the louder channel and scored on the other at the same points (the worse of the two decides: a decorrelated sound may not loop; a channel more than 36 dB under the louder one, a hard-panned sound's noise floor, is not judged), cut into both (one smpl chunk). Arena: each take holds (hold + tail + 0.1 s) x 2 channels: 48 takes at hold 1.5 s / tail 2.5 s are 73 MiB, at tail 4 s 99 MiB (over the 96 MiB: refused, "48 takes need 99 MB (96 max): 46 fit") |
| (a) external synth (EXT) | `ext[:usb\|dev\|rytm][:CH][:lr\|l\|r]`: the notes lo..hi (their own pitches) on a MIDI output, channel CH, and the synth's audio on the Rytm's AUDIO IN recorded from Overbridge IN 11/12 (L, R, or both: a stereo instrument, the WAVs 2-channel), in real time as (b), the latency measured the same way. Outputs: `usb` the computer on the Sidecar's USB-C MIDI (a DAW or the OS routes it to the synth; the start refuses until a computer has configured the port: "no computer on USB-C MIDI", NO USB HOST on the page; the Pi's flag is `CSidecarGadget::HostOn`, /status `usbHost`), `dev` the first USB MIDI device on the Pi's USB-A ports (a synth or a MIDI interface there; the start refuses without one), `rytm` the Rytm's USB MIDI (reaches a synth only if the Rytm passes USB MIDI on to its MIDI OUT [inferred: no such routing known on the MKII; not checked]; its track channels play its own tracks). The outputs are the platform's (`asamp_set_midi_out`: the Pi's `cores.cpp`, sent on core 0's loop); a build without one refuses `usb` / `dev` ("no MIDI out ... on this build") rather than record silence. An EXT run is judged on its first two notes (as a Rytm track on its first): when every take of both stays under -60 dBFS raw (nothing on AUDIO IN) it stops there with "no signal: the first two notes peaked at ... (raise LO?)" (a synth that lacks only its lowest note still runs, as does one that drops out later: those notes are named SILENT), no file, the empty folders removed |
| plan | notes lo..hi every step (names as the Rytm shows them, C0 = 0, C5 = 60, or numbers), 1..8 velocities, 1..4 round robins, hold (50 ms..20 s), tail and gap (at most 20 s each), loop on/off (off by default for a Rytm track source, E pushed on the page, `loop:on` on the console; on for the others), name; at most 512 takes and 96 MB of takes (float mono): one arena of 96 MB, taken at the first start at that size and never freed (as the sampler's memory above; without the room the start refuses, "no memory for the auto-sampler (96 MB)") |
| per take | trimmed at the end (-60 dBFS after the gain, + 10 ms faded); silent takes left out ("no sound") |
| gain | one for the instrument: the loudest take to -1 dBFS (velocity layers keep their relation) |
| loops | when the hold part (from a quarter in to 20 ms before the note-off) is sustained (RMS in 8 parts within 3 dB of their mean, over -50 dBFS, at least -16 dB of the take's raw peak so that a hit with a quiet plateau is no pad, and not falling: the last three parts within 1 dB of the first three, so that even a slow decay is none) the sound still holds at the note-off: the period by autocorrelation, a loop of whole periods (>= 100 ms) at rising zero crossings scored by the seam's waveform and RMS match; a crossfade (equal power, the loop's last third, at most 50 ms) when the seam is not clean already; `loop_mode=loop_sustain loop_start loop_end` and the WAV's smpl chunk |
| mapping | zones split halfway between the sampled notes, velocity layers between the velocities, `seq_length / seq_position` for round robins, `ampeg_release` = the longest release captured |
| files | `/MULTISAMPLE/<name>/<name>.sfz`, `samples/<name>_<C5|Cs5>_v<vel>_rr<n>.wav` (24-bit mono 48 kHz); the .sfz names its source in a comment; the instrument goes into the INSTRUMENTS POOL list (the bank last shown). The folder is made by core 0's loop before the first take, not by the start on the control core; one that cannot be made fails the run ("cannot make ...") before any note is sent |
| progress / cancel | `asamp`: "taking C5 v100 3/24"; `asamp=cancel` stops after the current take; the files written so far removed, no .sfz |

Console:

```
asamp                                       state and plan
asamp=src:fm:PAT|juno:PAT|voice:V|track:T[:CH[:chro]]|ext[:usb|dev|rytm][:CH][:lr|l|r]   (V 1..8, T 1..12, CH 1..16)
asamp=notes:LO:HI[:STEP]  asamp=vel:V[,V..]  asamp=rr:N  asamp=hold:MS  asamp=tail:MS  asamp=gap:MS
asamp=loop:on|off  asamp=lat:MS|auto  asamp=knob:K:V  asamp=name:NAME|auto  asamp=start  asamp=cancel

The DONE view's size row ends STEREO or MONO, the console's `asamp` line says ", stereo" / ", mono" after the loops and `/status` has `"channels":2|1`: the channels of the files as written (the first WAV's header read back after the run), not the plan's; 0 before a run wrote one.

The instrument's name (AUTO page title bar, console `name ...` in the `asamp` line, `/status` `asamp.defaultName`, the web card's prefilled Name field) is generated as `<BASE>-NN` unless one is typed (`asamp=name:NAME`; `name:auto`, `name:` or `name:reset` return to the generated one; an explicit name is used as typed and never renumbered, and overwrites what it names). BASE: FM, JUNO (a voice copy: its machine), EXT (the computer), DEV, RYTMOUT; a Rytm track: the machine's name when the Rytm has reported it for the SELECTED track (the remote UI's `49 2` report, e.g. "SY RAW" -> SYRAW; the Sound's own name is not sent to the Pi), else the track's (BD ... CB); MAIN adds "-M" (SYRAW-M-01: its numbers are its own). Letters and digits only, upper case, at most 12 characters (the file layer allows A-Z a-z 0-9 _ -, 31 in all; a generated name is at most 20). NN: one more than the highest `<BASE>-NN` among the folders, `.sfz` and `.sfz.old` in `/MULTISAMPLE`, two digits, three from 100; scanned by the card core (names compared without regard to case), shown from a scan at most 5 s old, scanned again after a run and at the start (a number taken meanwhile moves on); the card is scanned when the sampler is looked at (the AUTO page, a console command, the web card once when it opens and when the source changes, a start; again only if the last scan is 5 s old) and once after a run, never by /status polls (which show the last scan). The page's title bar shows ten characters of it; the Rytm's page has no text entry: edit the name on the console or the web card (empty: back to the default). Names made by the older versions (`RYTM_BD`, `FM_<patch>`, `EXT_CH5`) keep working as instruments; a run no longer reuses them unless that name is typed.
```

`/status` has `"asamp":{state, done, total, written, label, name, sfz, loops, latMs, error}` (state 0 idle, 1 taking,
2 writing, 3 done, 4 failed, 5 cancelled).

Tests (`test_sampling.cpp`) [measured]:

- 6-OP FM ROM 1, C3..C7 every 12, velocities 64 / 120: 10 samples, zones 0..42 / ... / 79..127, layers 1..92 / 93..127,
  played by MULTISAMPLE. JUNO "A15 Moving Strings" C3..C7 every 6, hold 1.8 s: 9 samples, **9 loops** (4 of 9 met the
  seam score alone; the chorus and LFO move the waveform, the crossfade takes the rest), smpl chunks written.
- Speed on the Mac: the JUNO plan's 39 s of takes rendered, trimmed, looped and written in 0.19 s (~200x real time);
  on the Pi 4 about 10-40x [inferred: the voices' render cost, docs/pi-engine.md bench, one core].
- A Rytm track (a fake Rytm in the test answering the notes 6 ms late on IN 3): 2 velocities x 2 round robins, the
  notes on the given channel (CH 11), 4 note-ons and 4 note-offs, **latency measured 5.8 ms** (6 ms simulated, the
  onset at a tenth of the peak), `seq_length=2` on every region, layers 1..93 / 94..127.

Measured vs inferred for (b) on a real Rytm: nothing was run on the Rytm or in the emulator for this (rytm-emu stubs
the analog voices: its Overbridge stems carry no track audio). Inferred: a note on a track's MIDI channel triggers that
track (the Rytm's per-track channels); the track's stem on IN 2..9 carries it after ~6 ms (the Overbridge round trip
[measured, Pi, earlier: "about 6 ms"]); `chro` plays on the track's own channel (and the AUTO channel's active track alike), MIDI 12..59.

### Fixes 2026-10-21 (branch `asamp`): the source list, EXT, "no sound"

Reported on the hardware: (1) the AUTO page's source list had no clear ends: turned all the way left it showed VOICE,
6-OP FM, JUNO ... at random; (2) no external synth; (3) no notes heard when the run started, and "err: no sound" after.
Reproduced on the Mac through the page itself (`core/tests/test_asamp.cpp` drives `kAutoPage` as the Rytm does).

| | root cause [measured: Mac, the page's code] | fix |
|---|---|---|
| 1 | `page_auto.cpp` stepped SRC as `(src + delta + 4) & 3`: it wrapped, and the Rytm's encoder deltas are relative and grow with the turn's speed (`remote.cpp`: `b[1] - 64`), so a fast turn left of -2, -5, -7 landed on TRK, VOICE, JUNO ... each time another (measured: JUNO, then -1 -1 -1 -2 -5 gave TRK VOICE JUNO TRK VOICE). Every change also reset B. SAMPLE's A, B and D wrapped the same way (`wrap()`). | SRC is an ordered list 6-OP FM, JUNO, VOICE, TRK, EXT, one kind a detent, clamped at both ends as every other Sidecar list knob (`pages.cpp` `step_value`, SCOPE); B is reset only when the kind really changes. SAMPLE's knobs clamp too. |
| 3 | TRK listed the 8 Overbridge stems and sent the note to channel stem + 1: right for BD and SD only. BT (stem 3) sent its note to channel 4 = CP, LT to BT, MT/HT to LT, CH/OH to MT, CY/CB to HT: the track that played was another one, on another stem, and the stem recorded stayed silent: every take silent, "no sound in any take". | TRK lists the Rytm's 12 tracks; the note goes to the track's channel (track N on N), the recording reads that track's stem (`track_stem`). |
| 3 | The Sidecar's engines (6-OP FM, JUNO, VOICE) render offline on a private engine instance: nothing is heard by design, while the page said RUNNING. | The running view's title says OFFLINE for them (RUNNING for TRK and EXT, which play out loud); on DONE, YES with no MULTISAMPLE track to audition on says NO MULTISAMPLE TRACK instead of doing nothing. |
| 2 | no source for an external synth (designed only). | EXT (above): MIDI out on USB-C (the computer), USB-A (a device) or the Rytm, AUDIO IN L / R / L+R. |

Not reproduced: an offline render coming out silent on the Pi (on the Mac all three engine sources record sound,
through the console and through the page). If a 6-OP FM / JUNO / VOICE run still ends "no sound" on the Pi, that is a
Pi-only difference (core 0's render) still to find.

The AUTO page now: A SRC (6-OP FM, JUNO, VOICE, TRK, EXT); B the entry: PATCH (FM, JUNO; FUNC: 8 a detent), VOICE
1..8, TRACK BD..CB, or for EXT MIDI: USB 1..16, DEV 1..16, RYTM 1..16 (FUNC: 16 a detent, the next output); B pushed:
EXT's input L+R, L, R (in the bottom bar: "YES 13T IN L+R LOOP", with the input's live level). A fresh EXT picks DEV
when a USB-A device is plugged in, else USB.

Tests (`core/tests/test_asamp.cpp`) [measured, Mac]: the list knobs (SRC from any state and any delta turned left is
6-OP FM, right EXT; one kind a detent in order; B of TRK 0..11 with its channel, of EXT 0..47, of FM 0..95, clamped;
SAMPLE's A, B, D clamped); a whole run per source kind started with YES on the page, every take's WAV checked for
sound (RMS) per channel: 6-OP FM, JUNO, a VOICE copy, TRK CP (channel 4, recorded from IN 4) and CY (channel 11, IN 9,
2 round robins) answered by a fake Rytm that sounds the track of the channel the note came on, EXT on DEV 5 L+R
(stereo WAVs, R = -L/2 frame for frame as the fake synth sends it) and on USB 1 R (mono); EXT without an output or
DEV without a device refuses to start. `test_samp_view` adds the EXT plan view (`13_auto_plan_ext.png`).

Measured vs inferred on the hardware: nothing here was run on the Rytm or the Pi. Inferred: the Rytm's tracks answer a
note on their default channels 1..12 (its stock CHANNELS [measured, emulator]); the computer's DAW must route the
Sidecar's MIDI port to the synth (and should not echo it back: the computer's notes on USB-C also play the Rytm's
selected track, `core/keys.h`); a USB-A synth takes event packets on cable 0.

### The demo

`SAMP_DEMO=out.wav core/build/test_sampling` writes the auto-sampled JUNO strings playing Cmaj7 Am7 Dsus4 G held 3 s
(longer than the 1.8 s sampled: the loops carry the sustain), then the 6-OP FM instrument's short chords, on
MULTISAMPLE (16-bit mono 48 kHz, 20 s; no clipping, sustained through the holds) [measured]. The m4a of it is
`autosampled_chords.m4a` (afconvert, AAC 192 kb/s), handed over with this branch's report.

## 4. Control surfaces

- **Console** (serial or the web page's console, `:samp...`, `:asamp...`): run on core 3 (`cores.cpp`).
- **Web page**, Record tab: "Sample" (source, start, threshold, bars, slices, Arm / Stop, the state and last take) and
  "Auto-sampler" (source, notes, velocities, hold, release, name, Start / Cancel, progress), both through `/cmd` and
  `/status`.
- **Rytm remote UI**: a SAMPLE page next to SCOPE, shown where REC is (the Pi): A source, B start, C bars, D slices,
  YES arm / record / stop, A pushed cancels (the take, else the auto-sampler); the take's time, the level, the last take
  and the tempo; the bottom bar shows the auto-sampler's progress. A separate page rather than REC's: REC's keys are all
  taken (T1..T11 channels, A arming, B..D playback).

## 5. Files changed

New: `core/msamp/cardq.{h,cpp}`, `core/samp/{dsp,out,sampler,autosamp}.{h,cpp}`, `core/ui/page_samp.cpp`,
`core/tests/test_sampling.cpp`, `docs/SAMPLING.md`.

Shared files (minimal edits): `core/msamp/msamp.cpp` (stream_step over the queue, live notes waiting for a load),
`core/poly.cpp` (start(): the slot's re-init), `core/voices.{h,cpp}` (`voice_sound`, `fm_bytes`: the auto-sampler's
copy of a voice), `core/ui/extra.h`, `core/ui/page_scope.cpp` (the page list), `core/Makefile`, `pi/engine/Makefile`,
`pi/engine/{bridge.h,bridge.cpp,cores.cpp,kernel.cpp,ob_usb.cpp,rec_pi.cpp,recorder.h,recorder.cpp,web.cpp,sdfiles.cpp}`,
`pi/engine/www/index.html`; tests `core/tests/{test_poly,test_msamp,test_ui_live}.cpp`,
`pi/engine/tests/test_recorder.cpp`. Not touched: `pi/ui/*`, `core/wavetable`, `core/granular`, `core/seq`.

## 6. Not done / next

- Run on the Pi: the queue's latencies under a real recorder take and an upload (`msamp` stats, the recorder's
  `yields`, `cardq` stats are logged / in `/status` only as described above; a `cardq` console line is not there yet).
- DSP SAMPLE at once (a run-time index append for one folder), GRANULAR's hook, the slicing page's engine commands.
- The Rytm per-note pitch by a host-link trig message (a rytm-mods change); EXT on the hardware (the Pi's USB-A synth,
  the computer's routing); the Rytm's MIDI OUT as an EXT output (does the MKII pass USB MIDI on?).
- The instrument loads (msamp's .sfz and heads) and DSP SAMPLE's refills through the queue too.
