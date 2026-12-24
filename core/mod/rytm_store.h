// core/mod/rytm_store.h - the Rytm sample store and the slot map (offload plan S2; the design: V2 3.1 item 2).
// With SAMPLE OFFLOAD on (core/mod/scmode.h) and a link to the Rytm's `slot info` / `slot pull` ops
// (core/mod/rytm_slotwire.h; stage S4 puts the real transport under it, until then only a test double answers), the Pi
//   1. asks `slot info` for the slots 1..127 (a fingerprint each) at a project load, after a hello and when the Rytm says a
//      slot changed;
//   2. looks every identity (length, fingerprint CRC and the full CRC of every byte, 2026-12-06 decision) up in its library: the sample is
//      stored once, as a 16-bit mono WAV /Samples/Rytm/R<frames>-<fingerprint>-<full>.wav, known to the library by its sha256; a sample
//      two projects use is pulled once; a slot whose full CRC the Rytm has not computed yet waits (never held on the fingerprint alone);
//   3. pulls what it lacks, one slot at a time, chunk by chunk, only while the transport is stopped (a NACK "playing" or the
//      Pi's own transport state pauses it and it goes on where it was); a cut link drops the pull in progress and starts it again;
//      the chunks are appended to <name>.part a 32 KB piece at a time (no big buffer: the Pi's heap never takes one back) and the
//      file is named only when every byte matches the full CRC the Rytm reported (a half or wrong pull is never a file); a lost
//      reply is asked again, only a hello restarts a pull; every failure is bounded (3 tries, a growing wait, then shown as failed);
//   4. loads each stored sample into the pool RAM (core/pool/pcache.h) and PINS it there; a slot's bit in the 128-bit held map
//      is set only then, and only when the resident sample is mono, whole (not cut at 87 s) and its every byte checked against the full CRC
//      (a slice a tick, after the pin). No RAM gate: a sample that finds no room is stored but not held. A slot
//      over the pool's cut (kMaxFrames) is never pulled nor held. When a slot changes (the event, or a new fingerprint: the same
//      length with other content too) its bit is cleared at once, the pin let go, and the new sample pulled.
//   5. keeps the slot map of the project: /.rytm/projects/K/rytm-slots.txt, "S <slot> <frames> <fingerprint crc> <full crc> <sha256>"
//      (format "rytmmap"): a record, written and not read back (the stored files' names carry the identity).
// The progress line `RYTM SAMPLES 37 / 112`, a bar while pulling and `PAUSED: PLAYING`, for the PROJECT page and /status.
// Nothing here changes the sound: S3's voice reads the held map. Control side (core 3 on the Pi), cold; every card operation
// is a card-queue request (core 0), and what it reads from is never reused until it is collected; the sha256 and the CRCs run a chunk a tick.
#pragma once
#include <stdint.h>

#include "rytm_slotwire.h"

namespace core {
namespace rstore {

constexpr uint32_t kMaxFrames = 1u << 22;   // pcache::kMaxFrames: a longer sample is never held (the pool RAM cuts it at 87 s)

void set_link(slotwire::Link* l);       // the Rytm's ops (null: none; nothing is sent, nothing runs)
void link_event(bool up);               // the link came up (a hello) or went down: a pull in progress starts again
void project_changed();                 // the project changed (pool.cpp's fill): the old one's pins let go, this one's map read
void tick();                            // mod::tick: one bounded piece of work, never a card wait
bool save();                            // idle_save: the slot map written (a second after the last change); true when it posted
void save_due();                        // a restart or power-off is coming
void reset();                           // mod::reset and the tests: everything forgotten, pins let go

// the held map: slot 1..127 (bit s of word s / 32)
bool held(int slot);
void held_map(uint32_t out[4]);
// A trig of this slot is about to be played by the Pi's own player (S3): true when the sample is resident and pinned. A slot whose
// bit is set but whose sample is not there counts a late start (it must stay 0) and its bit is cleared.
bool trig(int slot);
uint32_t late_starts();

struct Progress {
  int done;        // slots whose sample is on the Pi (stored as a WAV in the library)
  int total;       // slots to import (a sample over the pool's cut is not counted)
  int held;        // slots whose sample is resident and pinned (the bit set)
  int toolong;     // slots over the cut: they stay on the Rytm
  int failed;      // slots that failed kMaxFails times (counted in the total, not done, not held)
  int pct;         // 0..100: the whole import, the sample in progress included
  bool pulling;    // a pull or a write runs
  bool paused;     // waiting for the transport to stop
  bool active;     // the store runs (SAMPLE OFFLOAD on, a link)
  const char* why; // "PLAYING" while paused, else ""
};
Progress progress();
int line(char* o, int cap);             // "RYTM SAMPLES 37 / 112" ("" while the store is not active)
int bar(char* o, int cap);              // "[#####-----]" while pulling, else ""
int json(char* o, int cap);             // {"active":true,"done":37,"total":112,"held":30,"toolong":0,"failed":0,"pct":33,"pulling":true,"paused":false,"why":""}

// where a sample is stored: /Samples/Rytm/R<frames hex8>-<fingerprint crc hex8>-<full crc hex8>.wav (its identity); the WAV is 44 + 2 x frames bytes
int sample_path(const slotwire::Fp& fp, char* out, int cap);
uint8_t request_id();                   // the id of the request waited for (tests)
bool writing();                         // a card-queue request of the pull is posted and not collected

// tests: the progress shown is this one (null: the real one)
void force_progress(const Progress* p);

// counters for the tests and the console
uint32_t pulled_samples();              // samples pulled and stored since reset
uint32_t pulled_chunks();
uint32_t requests_sent();               // messages sent to the Rytm

}  // namespace rstore
}  // namespace core
