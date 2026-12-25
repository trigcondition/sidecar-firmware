// core/samp/autosamp.cpp - see autosamp.h.
#include "../voices.h"   // first (platform.h, the engines)

#include "autosamp.h"

#include <math.h>
#include <stdarg.h>
#include <string.h>

#include "../fmt/fmt.h"
#include "../granular/granular.h"
#include "../lib/pools.h"
#include "../keys.h"
#include "../msamp/msamp.h"
#include "../notename.h"
#include "../ui/remote.h"
#include "../presets/dx7_lib.h"
#if CORE_POLY
#include "../seq/seq.h"
#include "../song/song.h"
#endif
#include "dsp.h"
#include "out.h"

namespace core {
namespace samp {

namespace {

constexpr int kMaxTakes = 512;
constexpr uint64_t kArenaMax = 96ull << 20;   // the takes' audio (float mono) at most: 96 MB, ~8.7 minutes
constexpr uint32_t kRenderChunk = 4800;       // offline: 100 ms of audio a poll
constexpr uint8_t kTrackTrigNote = 36;        // the note that plays a Rytm track's own sound on its channel (its pad's)
constexpr float kMainQuietDb = -75.0f;         // MAIN's adaptive tail: under this raw peak (the unit's floor: -84 dBFS) ...
                                                 // ... for quiet_hold_ms() after the note-off ends the take (the plan's tail_ms is the maximum)
constexpr float kNoSignalDb = -60.0f;         // a Rytm track run's first note, every take under this raw peak: nothing was heard

struct Take {
  uint8_t note, vel, layer, rr;
  uint32_t off, cap, len;   // in the arena: its first float, room (frames), recorded (frames); stereo: L then R planes
  uint32_t a, n;            // trimmed: first frame, count
  uint32_t note_off;        // the frame the note was released (from off)
  bool loop, silent;
  uint32_t ls, le;          // the loop (relative to a), inclusive end
};

Plan plan, cfg;
int wrote_ch = 0;   // the channels of the files written: read back from the first WAV's header (sfz_step)
// the generated instrument name's state (see gen_name_for)
char gen_req[24] = "", gen_done[24] = "";
volatile int gen_num = 1;
uint32_t gen_t = 0;   // when the number was scanned (a default shown a while, 5 s, is scanned again); the card is scanned only while someone looks
int gen_scans = 0;                       // (the page, the console, the web card, a start: 60 s after), never on idle /status polls
const bool kGenLook = true;       // when the number was scanned: a default shown a while (5 s) is scanned again (the card may have changed)
bool plan_auto = false;   // the running plan's name was generated: taken again when its folder is made
Take takes[kMaxTakes];
int ntakes = 0;
float* arena = nullptr;      // kArenaMax bytes (asamp_start)
int nch = 1;                 // the takes' channels: 2 for EXT L+R (each take two planes of cap frames, L then R)
AMidiOut midi_out = nullptr;
const char* const kTrackNames[kATracks] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
const char* const kPortNames[kAPorts] = {"USB", "DEV", "RYTM"};
const char* const kInNames[3] = {"L+R", "L", "R"};
volatile int state = kAIdle;
volatile uint8_t cancel_req = 0;
volatile int cur = 0;            // the take being taken
volatile uint8_t no_signal = 0;  // every take of a Rytm track run's first note stayed under kNoSignalDb (set by the tick)
uint8_t silent_notes[128];       // the notes none of whose takes sounded, ascending (gain_step)
constexpr int kJsonSilent = 24, kLineSilent = 16;   // how many of them /status and the console line name (the rest as a count: both buffers are fixed)
volatile int nsilent = 0;
float first_peak = 0;            // the largest raw peak among the first note's takes so far (the tick)
int signal_db = 0;               // ... its peak, dBFS
char label[24] = "", name[32] = "", sfz[112] = "", error[64] = "", dir[96] = "", srcdesc[80] = "";
float gain = 1, gain_db = 0, lat_ms_used = 0, speed = 0;
int loops = 0, written = 0;
uint32_t out_kb = 0;
// the offline engine (the card core's)
plaits::Voice* ov = nullptr;
char* oscratch = nullptr;
uint8_t* ostage = nullptr;
plaits::Patch opatch;
plaits::Modulations omod;
rytm::FmMachine ofm;
juno::Voice* oj = nullptr;
uint8_t dx7[128];
bool has_dx7 = false;
uint8_t jb[18];
bool jext = false;
bool use_juno = false;
uint32_t r_pos = 0, r_quiet = 0;   // the take's rendered frames, frames in a row under -80 dBFS after the note-off
uint32_t t_start_ms = 0;
uint64_t rendered = 0;
// a Rytm take (the control core's timing, core 0's frames)
enum TPhase : uint8_t { kTNext, kTHold, kTTail, kTGap };
TPhase tph = kTNext;
uint32_t t0 = 0;
volatile uint8_t capturing = 0;
volatile uint32_t cap_w = 0;
// the instrument's folder still to make: by core 0's loop (asamp_poll), not by asamp_start on the control core (a card
// wait there); the first take waits for it
volatile uint8_t dir_req = 0;
bool sfz_aside = false;   // the earlier .sfz has been moved aside (at the first take file written)
// processing (the card core's)
enum PPhase : uint8_t { kPNone, kPGain, kPTake, kPWav, kPSfz, kPCancel };
PPhase pph = kPNone;
int pi = 0;
WavWriter wr;
volatile uint8_t rescan_req = 0;
char paths[kMaxTakes][64];   // each take's file name (no folder)
#if CORE_TEST_SEAMS
}  // namespace
// tests (core/Makefile's builds define CORE_TEST_SEAMS; tests/test_asamp.cpp declares it): called by asamp_start once
// the plan is in place, as another core's asamp_status may read it then; nullptr: none.
void (*test_start_seam)() = nullptr;
bool test_pending_write_fails = false;   // tests: the pending mutes file cannot be written
const float* test_arena();   // tests: where the takes' arena is (nullptr: not taken yet)
namespace {
#endif

inline int st() { return __atomic_load_n(&state, __ATOMIC_ACQUIRE); }
inline void set_state(int s) { __atomic_store_n(&state, s, __ATOMIC_RELEASE); }

CORE_COLD int put(char* o, int cap, int k, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
CORE_COLD int put(char* o, int cap, int k, const char* fmt, ...) {
  if (k >= cap) return k;
  va_list ap;
  va_start(ap, fmt);
  int n = vsniprintf(o + k, cap - k, fmt, ap);
  va_end(ap);
  return n > 0 ? (k + n < cap ? k + n : cap - 1) : k;
}

CORE_COLD void fail(const char* why) {
  strncpy(error, why, sizeof error - 1);
  error[sizeof error - 1] = 0;
  log(CORE_STR("asamp: %s: %s"), name[0] ? name : "-", why);
  pph = kPNone;
  capturing = 0;
  set_state(kAFailed);   // (last, as cancel_step)
}

CORE_COLD void set_label(int i) {
  char nn[8];
  note_name(takes[i].note, nn);
  sniprintf(label, sizeof label, "%s v%d %d/%d", nn, takes[i].vel, i + 1, ntakes);
}

CORE_COLD bool offline() { return plan.src != kATrack && plan.src != kAExt; }
// take t's plane c (0 L / mono, 1 R)
inline float* plane(const Take& t, int c) { return arena + t.off + (size_t)c * t.cap; }

// A fresh offline voice for take i (the card core's), its note on
CORE_COLD void voice_on(const Take& t) {
  float k[8];
  for (int j = 0; j < 8; ++j) k[j] = plan.knobs[j];
  k[7] = 127;   // LEN: the gate held until the note-off
  if (use_juno) {
    oj->Init(48000.0f);
    oj->UsePatch(jext ? jb : nullptr, name);
    oj->SetKnobs(k);
    oj->NoteOn((float)t.note, (t.vel < 1 ? 1 : t.vel) / 127.0f);
  } else {
    stmlib::BufferAllocator a(oscratch, 16384);
    ov->Init(&a);
    memset(&opatch, 0, sizeof opatch);
    memset(&omod, 0, sizeof omod);
    omod.trigger_patched = true;
    ofm.Init();
    ofm.SetVoice(has_dx7 ? dx7 : nullptr);
    ofm.SetKnobs(k);
    ofm.NoteOn((float)t.note, (t.vel < 1 ? 1 : t.vel) / 127.0f);
  }
}
CORE_COLD void voice_off() {
  if (use_juno) oj->NoteOff();
  else ofm.NoteOff();
}
CORE_COLD void voice_render(float* o, int n) {
  if (use_juno) oj->Render(o, n);
  else ofm.Render(ov, &opatch, &omod, ostage, o, n);
}

// One offline step: up to kRenderChunk frames of take cur; the next take when it is done
CORE_COLD void render_step() {
  Take& t = takes[cur];
  if (r_pos == 0) {
    set_label(cur);
    voice_on(t);
  }
  uint32_t hold = plan.hold_ms * kRate / 1000;
  float* x = arena + t.off;
  uint32_t todo = kRenderChunk;
  bool end = false;
  while (todo && !end) {
    uint32_t n = todo < 480 ? todo : 480;
    if (r_pos < hold && r_pos + n > hold) n = hold - r_pos;
    if (r_pos + n > t.cap) n = t.cap - r_pos;
    voice_render(x + r_pos, (int)n);
    for (uint32_t i = 0; i < n; ++i) {
      float v = x[r_pos + i] < 0 ? -x[r_pos + i] : x[r_pos + i];
      r_quiet = r_pos + i >= hold && v < 1e-4f ? r_quiet + 1 : 0;
    }
    r_pos += n, todo -= n, rendered += n;
    if (r_pos == hold) voice_off(), t.note_off = hold;
    if (r_pos >= t.cap || (r_pos > hold && r_quiet >= kRate / 10)) end = true;
  }
  if (!end) return;
  t.len = r_pos;
  r_pos = r_quiet = 0;
  if (++cur >= ntakes || cancel_req) {
    uint32_t ms = now_ms() - t_start_ms;
    speed = ms ? (float)rendered / kRate / (ms / 1000.0f) : 0;
    pph = cancel_req ? kPCancel : kPGain;
    set_state(kAWriting);   // (a cancel too: cancelled once cancel_step has run, so no start comes between)
  }
}

// The global gain: one normalisation for the instrument (peak -1 dBFS), so velocity layers keep their relation
CORE_COLD void gain_step() {
  float p = 0;
  for (int i = 0; i < ntakes; ++i)
    for (int c = 0; c < nch; ++c) {
      float q = peak(plane(takes[i], c), 1, takes[i].len);
      if (q > p) p = q;
    }
  if (no_signal) {   // the tick stopped the run after the first note's takes: no gain, no file, the empty folders removed
    char why[64];
    if (plan.src == kATrack && plan.chro)   // the usual cause: the Sound is not chromatic (the notes then play nothing)
      sniprintf(why, sizeof why, "not chromatic: set CHROMATIC in the Sound settings (%d dBFS)", signal_db);
    else if (plan.src == kAExt) sniprintf(why, sizeof why, "no signal: the first two notes peaked at %d dBFS (raise LO?)", signal_db);
    else sniprintf(why, sizeof why, "no signal: the first note peaked at %d dBFS", signal_db);
    char sd[110];
    sniprintf(sd, sizeof sd, "%s/samples", dir);
    cards.sd().remove(sd);   // (a directory only when empty: an instrument already there keeps its files)
    cards.sd().remove(dir);
    fail(why);
    return;
  }
  if (p < 1e-6f) {
    fail("no sound in any take");
    return;
  }
  gain = 0.891f / p;
  if (gain > 1000) gain = 1000;
  gain_db = 20 * log10f(gain);
  // the latency (a Rytm track): the first take at the top velocity's onset (above a tenth of its peak), less 2 ms
  uint32_t lat = 0;
  if (!offline()) {
    if (plan.lat_ms >= 0) lat = (uint32_t)plan.lat_ms * kRate / 1000;
    else {
      int best = 0;
      for (int i = 0; i < ntakes; ++i)
        if (takes[i].note == takes[0].note && takes[i].vel > takes[best].vel) best = i;
      const Take& t = takes[best];
      uint32_t on = t.len;
      for (int c = 0; c < nch; ++c) {
        float q = peak(plane(t, c), 1, t.len);
        uint32_t o = q > 0 ? first_above(plane(t, c), 1, t.len, q * 0.1f) : t.len;
        if (o < on) on = o;
      }
      lat = on < t.len ? on : 0;
    }
    lat_ms_used = lat * 1000.0f / kRate;
    log(CORE_STR("asamp: latency %lu.%lu ms (%s)"), (unsigned long)(lat * 1000 / kRate),
        (unsigned long)(lat * 10000 / kRate % 10), plan.lat_ms >= 0 ? "given" : "measured on the first take");
  }
  uint32_t cut = lat > kRate / 500 ? lat - kRate / 500 : 0;
  float floor = db_to_lin(-60.0f) / gain;   // -60 dBFS after the gain
  loops = 0;
  for (int i = 0; i < ntakes; ++i) {
    Take& t = takes[i];
    // the loop is found on L (mono: the take), the same loop cut into R; a MAIN take on its louder channel (one loop point for
    // both: the sum could cancel, a loop point good on the louder one is good on the other, the two being one sound panned)
    int lp = 0;
    if (plan.main && nch == 2 && t.len > kRate / 4 && rms(plane(t, 1), 1, 0, t.len) > rms(plane(t, 0), 1, 0, t.len)) lp = 1;
    const float* x = plane(t, lp);
    t.a = cut < t.len ? cut : 0;
    uint32_t e = 0;
    for (int c = 0; c < nch; ++c) {
      uint32_t ec = last_above(plane(t, c), 1, t.len, floor);
      if (ec > e) e = ec;
    }
    t.silent = e <= t.a;
    e = e + kRate / 100 < t.len ? e + kRate / 100 : t.len;   // + 10 ms (faded)
    t.n = e > t.a ? e - t.a : 0;
    t.loop = false;
    uint32_t hold = t.note_off > t.a ? t.note_off - t.a : 0;
    if (plan.loop && !t.silent && hold > kRate / 4) {
      uint32_t s0 = t.a + hold / 4, s1 = t.a + hold - kRate / 50;
      if (sustained(x, s0, s1, sustain_peak(x, t.a, t.len))) {
        // the best seam; a crossfade over the loop's last third (at most 50 ms) when it is not clean already
        Loop L = find_loop(x, s0, s1, 100, 0.3f);
        if (L.ok && plan.main && nch == 2) {   // the other channel's seam at the same points: the worse of the two decides (a decorrelated sound may not loop on it)
          // (a channel that carries only the noise floor, over 36 dB under the louder one, is not judged: a hard-panned dry sound loops)
          if (rms(plane(t, 1 - lp), 1, s0, s1) * 63.1f >= rms(plane(t, lp), 1, s0, s1)) {
            float other = seam_score(plane(t, 1 - lp), s0, s1, L.s, L.e);
            if (other > L.score) L.score = other;
            if (L.score >= 0.3f) L.ok = false;
          }
        }
        if (L.ok) {
          if (L.score > 0.003f) {
            uint32_t xf = (L.e - L.s) / 3 < kRate / 20 ? (L.e - L.s) / 3 : kRate / 20;
            for (int c = 0; c < nch; ++c) crossfade_loop(plane(t, c), L.s, L.e, xf);
          }
          t.loop = true, t.ls = L.s - t.a, t.le = L.e - 1 - t.a, ++loops;
        }
      }
    }
  }
  // the notes none of whose takes sounded: named (the DONE view, the status), not left out quietly
  uint8_t seen[128] = {0};   // 1: a silent take, 2: a take that sounded
  for (int i = 0; i < ntakes; ++i) seen[takes[i].note & 127] |= takes[i].silent ? 1 : 2;
  int ns = 0;
  for (int n = 0; n < 128; ++n)
    if (seen[n] == 1) silent_notes[ns++] = (uint8_t)n;
  __atomic_store_n(&nsilent, ns, __ATOMIC_RELEASE);
  pi = 0;
  pph = kPTake;
}

CORE_COLD void take_file(int i, char* out, int cap) {
  char nn[8];
  note_name(takes[i].note, nn);
  for (char* c = nn; *c; ++c) if (*c == '#') *c = 's';   // C#5 -> Cs5 (a safe file name)
  sniprintf(out, cap, "%s_%s_v%d_rr%d.wav", name, nn, takes[i].vel, takes[i].rr + 1);
}

CORE_COLD void take_step() {
  if (cancel_req) {
    pph = kPCancel;
    return;
  }
  while (pi < ntakes && takes[pi].silent) ++pi;   // "no sound": left out of the instrument
  if (pi >= ntakes) {
    pph = kPSfz;
    return;
  }
  if (!sfz_aside) {
    // An instrument already in the folder: its .sfz goes aside when the first take file is about to be written, not before (a
    // run that ends earlier leaves the folder as it was). The take file names carry the Rytm's note names now (C4 is another
    // pitch than before), so this run may overwrite files that .sfz maps; it must not stay behind pointing at them.
    char old[112], aside[120];
    sniprintf(old, sizeof old, "%s/%s.sfz", dir, name);
    sniprintf(aside, sizeof aside, "%s.old", old);
    if (cards.sd().exists(old)) {
      cards.sd().remove(aside, old);
      if (!cards.sd().rename(old, aside)) {
        log(CORE_STR("asamp: %s: cannot move the earlier .sfz to %s.sfz.old"), name, name);
        fail("cannot move the earlier .sfz aside");
        return;
      }
      log(CORE_STR("asamp: %s: the earlier .sfz kept as %s.sfz.old"), name, name);
    }
    sfz_aside = true;
  }
  Take& t = takes[pi];
  set_label(pi);
  take_file(pi, paths[pi], sizeof paths[pi]);
  char path[160];
  sniprintf(path, sizeof path, "%s/samples/%s", dir, paths[pi]);
  if (nch == 2) {   // the planes interleaved in place for the writer (R through the arena's spare take, then from the end)
    float* x = arena + t.off;
    float* r = arena + (size_t)ntakes * t.cap * 2;
    memcpy(r, x + t.cap, t.len * sizeof(float));
    for (uint32_t i = t.len; i-- > 0;) {
      float l = x[i];
      x[2 * i + 1] = r[i], x[2 * i] = l;
    }
  }
  if (!wr.begin(path, arena + t.off, nch, t.a, t.n, gain, 0, kRate / 100, t.loop, t.ls, t.le, t.note)) {
    fail("cannot create a sample file");
    return;
  }
  pph = kPWav;
}

CORE_COLD void sfz_step() {
  static char txt[65536];
  int notes[128], nn = 0;
  uint64_t wavb = 0;
  for (int i = 0; i < ntakes; ++i)
    if (!takes[i].silent) wavb += 44 + (uint64_t)takes[i].n * 3 * nch;   // 24-bit
  out_kb = (uint32_t)(wavb / 1024);
  wrote_ch = 0;
  for (int i = 0; i < ntakes && !wrote_ch; ++i)   // what the files say, not the plan: the 'channels' of the first WAV's fmt chunk (the header is at the start)
    if (!takes[i].silent && paths[i][0]) {
      char wp[160];
      sniprintf(wp, sizeof wp, "%s/samples/%s", dir, paths[i]);
      File wf;
      uint8_t h[24];
      if (wf.open(wp, kRead)) {
        if (wf.read(h, sizeof h) == sizeof h && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVEfmt ", 8)) wrote_ch = h[22] | h[23] << 8;
        wf.close();
      }
    }
  for (int i = 0; i < ntakes; ++i) {
    bool seen = false;
    for (int j = 0; j < nn; ++j) seen = seen || notes[j] == takes[i].note;
    if (!seen && !takes[i].silent) notes[nn++] = takes[i].note;
  }
  for (int i = 1; i < nn; ++i)   // ascending
    for (int j = i; j > 0 && notes[j] < notes[j - 1]; --j) { int t = notes[j]; notes[j] = notes[j - 1], notes[j - 1] = t; }
  // the release: the loudest take's time from its note-off down to -60 dBFS (after the gain)
  float rel = 0.25f;
  for (int i = 0; i < ntakes; ++i)
    if (!takes[i].silent && takes[i].a + takes[i].n > takes[i].note_off) {
      float r = (float)(takes[i].a + takes[i].n - takes[i].note_off) / kRate;
      if (r > rel) rel = r;
    }
  if (rel > 10) rel = 10;
  char range[64];   // (a track's one take is its own note: the plan's lo / hi / step are not used)
  if (plan.src == kATrack && !plan.chro) sniprintf(range, sizeof range, "one note (MIDI note %d, mapped to key 60)", kTrackTrigNote);
  else sniprintf(range, sizeof range, "notes %d..%d every %d", plan.lo, plan.hi, plan.step);
  int k = put(txt, sizeof txt, 0, "// Auto-sampled by the Sidecar: %s\n// %s, %d velocity layer%s, %d round "
              "robin%s, hold %lu ms; normalised %d dB (one gain), %d loops\n", srcdesc, range,
              plan.nvel, plan.nvel > 1 ? "s" : "", plan.rr, plan.rr > 1 ? "s" : "", (unsigned long)plan.hold_ms,
              (int)gain_db, loops);
  k = put(txt, sizeof txt, k, "<control> default_path=samples/\n<global> ampeg_release=%d.%02d\n", (int)rel,
          (int)(rel * 100) % 100);
  for (int ni = 0; ni < nn; ++ni) {
    int key = notes[ni];
    int lo = ni == 0 ? 0 : (notes[ni - 1] + key) / 2 + 1, hi = ni == nn - 1 ? 127 : (key + notes[ni + 1]) / 2;
    for (int i = 0; i < ntakes; ++i) {
      const Take& t = takes[i];
      if (t.note != key || t.silent) continue;
      int L = t.layer;
      int lv = L == 0 ? 1 : (plan.vels[L - 1] + plan.vels[L]) / 2 + 1;
      int hv = L == plan.nvel - 1 ? 127 : (plan.vels[L] + plan.vels[L + 1]) / 2;
      k = put(txt, sizeof txt, k, "<region> sample=%s lokey=%d hikey=%d pitch_keycenter=%d lovel=%d hivel=%d", paths[i], lo, hi,
              key, lv, hv);
      if (plan.rr > 1) k = put(txt, sizeof txt, k, " seq_length=%d seq_position=%d", plan.rr, t.rr + 1);
      if (t.loop) k = put(txt, sizeof txt, k, " loop_mode=loop_sustain loop_start=%lu loop_end=%lu", (unsigned long)t.ls,
                          (unsigned long)t.le);
      else k = put(txt, sizeof txt, k, " loop_mode=no_loop");
      k = put(txt, sizeof txt, k, "\n");
    }
  }
  sniprintf(sfz, sizeof sfz, "%s/%s.sfz", dir, name);
  if (!write_text(sfz, txt, k)) {
    fail("cannot write the .sfz");
    return;
  }
  log(CORE_STR("asamp: %s: %d samples (%d silent left out), %d loops, gain %d dB%s"), sfz, written, ntakes - written,
      loops, (int)gain_db, offline() ? "" : "");
  if (nsilent) {   // every note named (up to the line's room)
    char sl[160];
    int n = 0;
    for (int i = 0; i < nsilent; ++i) {
      char nn[8];
      note_name(silent_notes[i], nn);
      if (n + (int)strlen(nn) + 6 > (int)sizeof sl) {
        put(sl, sizeof sl, n, " +%d", nsilent - i);
        break;
      }
      n = put(sl, sizeof sl, n, "%s%s", i ? " " : "", nn);
    }
    log(CORE_STR("asamp: %s: silent notes: %s (not in the instrument)"), name, sl);
  }
  rescan_req = 1;
  gen_done[0] = 0;   // (the default's number moves on)
  pph = kPNone;
  set_state(kADone);
}

CORE_COLD void cancel_step() {   // the files written so far removed, no .sfz
  char path[160];
  for (int i = 0; i < pi && i < ntakes; ++i) {
    if (takes[i].silent || !paths[i][0]) continue;
    sniprintf(path, sizeof path, "%s/samples/%s", dir, paths[i]);
    cards.sd().remove(path);
  }
  log(CORE_STR("asamp: %s cancelled (%d takes, nothing kept)"), name, cur);
  pph = kPNone;
  capturing = 0;
  set_state(kACancelled);   // (last: a start may follow at once on the control core)
}

CORE_COLD void send_note(bool on, const Take& t) {
  uint8_t ch = (uint8_t)(plan.midi_ch & 15);
  bool pitched = plan.src == kAExt || plan.chro;
  uint8_t m[3] = {(uint8_t)((on ? 0x90 : 0x80) | ch), (uint8_t)(pitched ? t.note : kTrackTrigNote), (uint8_t)(on ? t.vel : 0)};
  if (plan.src == kAExt && plan.port != kPortRytm) {
    if (midi_out) midi_out(plan.port, m, 3);
  } else {
    to_rytm(m, 3);
  }
}

// The Overbridge IN channel a real-time take records (plane c): a track's stem, AUDIO IN L / R
CORE_COLD int in_channel(int c) {
  if (plan.src == kATrack) return plan.main ? c : 2 + track_stem(plan.track);   // MAIN L / R: IN 0 / 1
  if (plan.in == kInR) return 11;
  return plan.in == kInL ? 10 : 10 + c;
}


// ---- MAIN: the other tracks muted for the run (CC 94 on each track's channel, as the song replay sends them), the user's own
// mutes put back after it. RAM only on the Rytm. The Pi knows the Rytm's mutes only from the 2D 05 reports of a modded Rytm
// (seq::muted, seq::stats().mute_reports). Without one ever seen it does NOT touch the mutes at all (it cannot put back what
// it does not know): the run goes on unmuted and says so (page, console, status), so the user mutes by hand. With one:
//  - the user's mask is kept on the card (fmt::write_atomic) before the first CC and removed when the restore is confirmed,
//    so a restart of the Pi mid-run puts them back at boot (the first mute report after it);
//  - the restore is a state of its own, independent of the run: sent at once and again 500 ms later, then retried every
//    500 ms until the Rytm's report shows the mask (the link may be down), for 2 minutes at most; while it is not confirmed
//    the user's mask is kept (a next run restores to it, not to the run's own mutes);
//  - it fires on every way out of a run: done, cancel, error, no signal, the Rytm starting to play.
enum MPhase : uint8_t { kMNone, kMSaving, kMApplying, kMActive, kMRestoring };
MPhase mph = kMNone;
uint16_t m_restore = 0;      // the user's mask to put back (bit k: track k + 1 muted), valid while m_have
bool m_have = false;         // a user's mask is held and not yet confirmed back
uint16_t m_target = 0;       // the run's: every track but the played one muted
uint16_t m_held_target = 0;  // the target of the run that holds m_restore
bool m_skip = false;         // this run goes on without muting (no mute report was ever seen, or the pending file could not be written)
bool m_unsafe = false;       // ... the latter: stays until a pending file is written again (the page and the console say MUTES UNKNOWN meanwhile)
uint32_t m_next = 0, m_rep0 = 0;
int m_tries = 0;
// the pending file (the card core's: asamp_poll does the card work)
constexpr char kMuteFile[] = "/MULTISAMPLE/asamp-mutes.pending";
volatile uint8_t pz_req = 0, pz_done = 0, pz_ok = 0;   // 1 write pz_mask, 2 remove it; done / ok: the poll's answer
volatile uint16_t pz_mask = 0, pz_target = 0;
bool pz_boot_loaded = false;
volatile uint8_t boot_found = 0;                        // the poll found a pending file at boot: its mask in boot_mask
volatile uint16_t boot_mask = 0, boot_target = 0;
volatile uint32_t quiet_frames = 0;   // MAIN, after the note-off: frames in a row under kMainQuietDb on both channels (core 0)
volatile uint8_t released = 0;        // the note-off has been sent (the quiet count runs)
uint32_t quiet_need = 0;              // the frames of quiet that end this take (from the tempo, or the plan's)
int tail_cuts = 0;                    // MAIN takes whose tail was still above -60 dBFS at the maximum

#if CORE_POLY
CORE_COLD void send_mutes(uint16_t mask) {   // all 12 tracks' CC 94: a lost message must not leave one behind
  const song::MidiConfig& c = song::midi_config();
  for (int k = 0; k < kATracks; ++k) {
    uint8_t m[3] = {(uint8_t)(0xB0 | (((c.track_ch[k] ? c.track_ch[k] : k + 1) - 1) & 15)), 94, (uint8_t)(mask >> k & 1)};
    to_rytm(m, 3);
  }
}
CORE_COLD uint16_t rytm_mutes() { return (uint16_t)(seq::muted() & 0x0FFF); }
CORE_COLD uint32_t rytm_reports() { return seq::stats().mute_reports; }
CORE_COLD bool rytm_playing() { return seq::transport_now() == seq::kPlay; }
CORE_COLD double rytm_bpm() { return seq::tempo(); }
#else
CORE_COLD void send_mutes(uint16_t) {}
CORE_COLD uint16_t rytm_mutes() { return 0; }
CORE_COLD uint32_t rytm_reports() { return 0; }
CORE_COLD bool rytm_playing() { return false; }
CORE_COLD double rytm_bpm() { return 0; }
#endif

// MAIN's quiet hold: one beat plus 10 % at the Rytm's tempo (a delay repeat is at most about a beat later), 600..2000 ms; 1000 ms
// when the tempo is not known; the plan's own (`:hold=MS`) when given
CORE_COLD uint32_t quiet_hold_ms() {
  if (plan.quiet_ms) return plan.quiet_ms;
  double bpm = rytm_bpm();
  if (!(bpm > 1.0)) return 1000;
  double ms = 60000.0 / bpm * 1.1;
  return ms < 600 ? 600 : ms > 2000 ? 2000 : (uint32_t)ms;
}

CORE_COLD bool mutes_known() { return rytm_reports() > 0 && !m_unsafe; }   // MAIN can mute the other tracks and put the user's mutes back

CORE_COLD void mutes_apply_begin(uint32_t now) {
  if (rytm_reports() == 0) {   // never reported: not touched, said so
    m_skip = true;
    log(CORE_STR("asamp: %s: MAIN: no mute report was ever seen from the Rytm: the other tracks are NOT muted, mute them yourself"), name);
    return;
  }
  m_target = (uint16_t)(0x0FFF & ~(1u << plan.track));
  // a mask held from an earlier run that never confirmed its restore is the user's only while the Rytm still shows that run's
  // mutes (its target); anything else, the user has moved on: dropped
  if (m_have && rytm_mutes() != m_held_target) {
    log(CORE_STR("asamp: the held mutes of an earlier run are dropped: the Rytm's mutes are no longer that run's"));
    m_have = false;   // (the new file written below replaces the old one)
  }
  if (!m_have) m_restore = rytm_mutes(), m_have = true;   // (a mask still unconfirmed back is the user's, not the Rytm's now)
  m_held_target = m_target;
  pz_mask = m_restore, pz_target = m_target, pz_ok = pz_done = 0;
  __atomic_store_n(&pz_req, (uint8_t)1, __ATOMIC_RELEASE);
  mph = kMSaving;
  (void)now;
}
CORE_COLD void mutes_restore_begin(uint32_t now) {
  send_mutes(m_restore);
  m_rep0 = rytm_reports(), m_next = now + 500, m_tries = 1;
  mph = kMRestoring;
}
CORE_COLD void mutes_forget() {   // the restore is confirmed (or given up on by hand): the card's note goes
  mph = kMNone, m_have = false;
  pz_done = 0;
  __atomic_store_n(&pz_req, (uint8_t)2, __ATOMIC_RELEASE);
}
// The pending states, every control-core pass (before the run's own timeline)
CORE_COLD void mutes_tick(uint32_t now) {
  if (boot_found && mph == kMNone && !m_have && rytm_reports() > 0) {   // a restart in the middle of a run: the user's mask from the card
    boot_found = 0;
    if (rytm_mutes() != boot_target) {   // not the run's mutes any more (the Rytm was power-cycled, or the user moved on): the old mask is stale
      log(CORE_STR("asamp: a pending mute restore from before is dropped: the Rytm's mutes are not the run's any more"));
      pz_done = 0;
      __atomic_store_n(&pz_req, (uint8_t)2, __ATOMIC_RELEASE);
      return;
    }
    m_restore = boot_mask, m_held_target = boot_target, m_have = true;
    log(CORE_STR("asamp: a MAIN run was cut short before: putting the Rytm's mutes back (%u)"), (unsigned)m_restore);
    mutes_restore_begin(now);
    return;
  }
  if (mph == kMSaving) {
    if (!__atomic_load_n(&pz_done, __ATOMIC_ACQUIRE)) return;
    if (!pz_ok) {   // no mute without the safety net: this run goes on unmuted, and says so
      log(CORE_STR("asamp: %s: cannot keep the Rytm's mutes on the card: the other tracks are NOT muted, mute them yourself"), name);
      m_have = false, m_skip = true, m_unsafe = true, mph = kMNone;
      return;
    }
    m_unsafe = false;
    send_mutes(m_target);
    m_rep0 = rytm_reports(), m_next = now + 500, m_tries = 1;
    mph = kMApplying;
    return;
  }
  if ((mph != kMApplying && mph != kMRestoring) || (int32_t)(now - m_next) < 0) return;
  if (mph == kMApplying) {
    bool on = rytm_mutes() == m_target && (rytm_reports() > m_rep0 || m_tries >= 2);   // a report after the send, or a resend
    if (m_tries >= 10 && rytm_reports() == m_rep0) on = true;                          // (no report answered a CC at all: sent blind)
    if (on) {
      if (rytm_mutes() != m_target) log(CORE_STR("asamp: %s: the Rytm sent no mute report after 10 tries: going on unconfirmed"), name);
      mph = kMActive;
      return;
    }
    if (m_tries >= 10) {
      fail("the Rytm did not confirm the mutes");
      mutes_restore_begin(now);
      return;
    }
    send_mutes(m_target), ++m_tries, m_next = now + 500;
    return;
  }
  // kMRestoring
  if (rytm_mutes() == m_restore && (rytm_reports() > m_rep0 || m_tries >= 2)) {
    if (rytm_reports() > m_rep0) log(CORE_STR("asamp: the other tracks' mutes are back as they were (%u)"), (unsigned)m_restore);
    else log(CORE_STR("asamp: the mutes were sent back (%u); the Rytm sent no report to confirm it"), (unsigned)m_restore);
    mutes_forget();
    return;
  }
  if (m_tries >= 240) {   // 2 minutes: the user's mask stays held (and on the card) for the next run
    mph = kMNone;
    log(CORE_STR("asamp: the Rytm never confirmed the mutes back: unmute the tracks on the Rytm"));
    return;
  }
  send_mutes(m_restore), ++m_tries, m_next = now + 500;
}
// The card core's side (asamp_poll): the pending file written / removed on request, read once at boot
CORE_COLD bool mutes_poll() {
  uint8_t r = __atomic_load_n(&pz_req, __ATOMIC_ACQUIRE);
  if (r == 1) {
    char t[48];
    int n = sniprintf(t, sizeof t, "sidecar-asamp-mutes 2 %u %u\n", (unsigned)pz_mask, (unsigned)pz_target);
    pz_ok = fmt::write_atomic(kMuteFile, t, (uint32_t)n) ? 1 : 0;
#if CORE_TEST_SEAMS
    if (test_pending_write_fails) pz_ok = 0;   // (tests: the card refuses the file)
#endif
    __atomic_store_n(&pz_done, (uint8_t)1, __ATOMIC_RELEASE);
    __atomic_store_n(&pz_req, (uint8_t)0, __ATOMIC_RELEASE);
    return true;
  }
  if (r == 2) {
    cards.sd().remove(kMuteFile);
    __atomic_store_n(&pz_req, (uint8_t)0, __ATOMIC_RELEASE);
    return true;
  }
  if (!pz_boot_loaded && card_ok) {
    pz_boot_loaded = true;
    File f;
    if (f.open(kMuteFile, kRead)) {
      char t[48] = "";
      int n = (int)f.read(t, sizeof t - 1);
      f.close();
      t[n > 0 && n < (int)sizeof t ? n : 0] = 0;
      const char kHead[] = "sidecar-asamp-mutes 2 ";
      if (!strncmp(t, kHead, sizeof kHead - 1)) {
        unsigned m = 0, g = 0;
        int dm = 0, dg = 0;
        const char* p = t + sizeof kHead - 1;
        for (; *p >= '0' && *p <= '9'; ++p, ++dm) m = m * 10 + (unsigned)(*p - '0');
        for (p += *p == ' '; *p >= '0' && *p <= '9'; ++p, ++dg) g = g * 10 + (unsigned)(*p - '0');
        if (dm && dg && (g & 0x0FFF)) {   // both numbers, and a target that is a run's (0 would equal a Rytm with no mutes)
          boot_mask = (uint16_t)(m & 0x0FFF), boot_target = (uint16_t)(g & 0x0FFF);
          __atomic_store_n(&boot_found, (uint8_t)1, __ATOMIC_RELEASE);
        } else {
          cards.sd().remove(kMuteFile);
          log(CORE_STR("asamp: a pending mute file without a usable target was removed"));
        }
      } else {
        cards.sd().remove(kMuteFile);
        log(CORE_STR("asamp: an unreadable pending mute file was removed"));
      }
    }
    return true;
  }
  return false;
}


// ---- generated instrument names: <BASE>-NN. The base: the source (FM, JUNO, EXT, DEV ...); a Rytm track: its machine's name when
// the Rytm has told the Pi which machine the SELECTED track plays (the remote UI's 49 2 report: the machine's name, e.g.
// "SY RAW"; the Sound's own name is not sent to the Pi), else the track's (BD ... CB); MAIN adds "-M". Letters and digits only,
// upper case, at most 12 characters (the file layer allows A-Z a-z 0-9 _ -, 31 characters in all: a generated name is at most 20).
// NN: the next after the highest <BASE>-NN in /MULTISAMPLE (a folder, an .sfz, an .sfz.old), two digits, three from 100. The scan
// is the card core's (asamp_poll): the answer is cached for the base, and asked again after a run and at every start.

CORE_COLD void clean_base(const char* in, char* out, int cap) {
  int k = 0;
  for (; *in && k < 12 && k < cap - 1; ++in) {
    char c = *in;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out[k++] = c;
  }
  out[k] = 0;
}
CORE_COLD void gen_base(const Plan& p, char* out, int cap) {
  char b[16] = "";
  if (p.src == kAFm) strcpy(b, "FM");
  else if (p.src == kAJuno) strcpy(b, "JUNO");
  else if (p.src == kAVoice) {
    VoiceSound vs;
    strcpy(b, voice_sound(p.voice, &vs) ? (vs.machine == kJuno ? "JUNO" : "FM") : "VOICE");
  } else if (p.src == kATrack) {
    int t = p.track < 0 ? 0 : p.track >= kATracks ? kATracks - 1 : p.track, track = -1, machine = 0;
    char mn[13] = "";
    ui::remote_track_info(&track, &machine, mn, nullptr, nullptr);
    if (track == t) clean_base(mn, b, sizeof b);
    if (!b[0]) strcpy(b, kTrackNames[t]);
    if (p.main) strcat(b, "-M");
  } else {
    strcpy(b, p.port == kPortDev ? "DEV" : p.port == kPortRytm ? "RYTMOUT" : "EXT");
  }
  sniprintf(out, cap, "%s", b);
}
// The next free number for base: the highest "<base>-<digits>" (then nothing, ".sfz" or ".sfz.old") in the instruments' folder + 1
CORE_COLD int scan_next(const char* base) {
  int best = 0, bl = (int)strlen(base);
  File d, e;
  if (d.open(msamp::kDir, kRead) && d.isDir()) {
    while (e.openNext(&d, kRead)) {
      char nm[80];
      e.getName(nm, sizeof nm);
      e.close();
      if (strncasecmp(nm, base, (size_t)bl) || nm[bl] != '-' || nm[bl + 1] < '0' || nm[bl + 1] > '9') continue;
      int v = 0, i = bl + 1;
      for (; nm[i] >= '0' && nm[i] <= '9' && v < 100000; ++i) v = v * 10 + (nm[i] - '0');
      if (nm[i] && strcasecmp(nm + i, ".sfz") && strcasecmp(nm + i, ".sfz.old")) continue;
      if (v > best) best = v;
    }
    d.close();
  }
  return best + 1;
}
// look: the page, the console, a start (the web card: on open, on a source change, at the start, through the console's "asamp"): asks
// the card when the number is not known for this base or was scanned 5 s ago; a status poll (look false) only reads what is cached and
// asks only for a base that changed since the last look (once, after the card was looked at) and never for the same base again (a run's end asks once, itself)
CORE_COLD void gen_name_for(const Plan& p, char* out, int cap, bool look = true) {   // any core: the cached number, or 01 until the scan answers
  char base[24];
  gen_base(p, base, sizeof base);
  const uint32_t now = now_ms();
  int n = 1;
  if (!strcmp(base, gen_done)) {
    n = gen_num;
    if (look && now - gen_t >= 5000) gen_done[0] = 0, strncpy(gen_req, base, sizeof gen_req - 1), gen_req[sizeof gen_req - 1] = 0;   // a look at a number scanned 5 s ago: asked again
  } else if (look) {
    strncpy(gen_req, base, sizeof gen_req - 1), gen_req[sizeof gen_req - 1] = 0;
  } else if (gen_done[0] && strcmp(base, gen_req) && now - gen_t >= 1000 && st() != kATaking && st() != kAWriting) {
    // the base changed without a command (the Rytm reports another machine for the selected track) after the card was looked at
    // once: this base is scanned once (gen_req names it, so a poll does not ask again), at most one scan a second, and not
    // while a run takes or writes (the card is the run's; the run's end asks once itself)
    strncpy(gen_req, base, sizeof gen_req - 1), gen_req[sizeof gen_req - 1] = 0;
  }
  sniprintf(out, cap, "%s-%02d", base, n);
}
// The card core's: the scan asked for, once
CORE_COLD bool gen_poll() {
  if (!gen_req[0] || !strcmp(gen_req, gen_done)) return false;
  char base[24];
  strncpy(base, gen_req, sizeof base - 1), base[sizeof base - 1] = 0;
  gen_num = scan_next(base);
  ++gen_scans;
  gen_t = now_ms();
  strcpy(gen_done, base);
  return true;
}

CORE_COLD bool parse_note(const char* s, int* v) {   // typed as the Rytm names notes (c5 = 60), not the SFZ's (c4 = 60)
  int n = sc_note_parse(s);
  if (n < 0) return false;
  *v = n;
  return true;
}

CORE_COLD int scan_int(const char*& s) {
  int v = 0, sg = 1;
  if (*s == '-') sg = -1, ++s;
  while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
  return v * sg;
}

}  // namespace

CORE_COLD int track_stem(int track) {
  static const uint8_t kStem[kATracks] = {0, 1, 2, 2, 3, 4, 5, 5, 6, 6, 7, 7};
  return kStem[track < 0 ? 0 : track >= kATracks ? kATracks - 1 : track];
}
CORE_COLD void asamp_set_midi_out(AMidiOut f) { midi_out = f; }
CORE_COLD const char* asamp_port_name(int port) { return kPortNames[port < 0 || port >= kAPorts ? 0 : port]; }

CORE_COLD const Plan& asamp_plan() { return cfg; }
CORE_COLD void asamp_configure(const Plan& p) { cfg = p; }

CORE_COLD int asamp_entries(ASrc s) {
  if (s == kAFm) {
    int nl = dxlib.listed();
    return nl ? nl : dx7::kRomVoices;
  }
  return s == kAJuno ? 128 : s == kATrack ? kATracks : s == kAExt ? 16 * kAPorts : 8;
}

CORE_COLD void asamp_names(const Plan& p, char* srcn, int scap, char* inst, int icap) {
  char nm[32];
  if (p.src == kAFm) {
    uint8_t d[128];
    int e = p.pat < 0 ? 0 : p.pat;
    int total = asamp_entries(kAFm);
    e = e >= total ? total - 1 : e;
    bool ok = true;
    if (!dxlib.listed()) memcpy(d, dx7::rom_bank(e / 32) + 128 * (e % 32), 128);
    else ok = dxlib.voice(e, d);
    if (ok) sniprintf(nm, sizeof nm, "%.10s", (const char*)d + 118);
    else strcpy(nm, "(EMPTY)");
    if (srcn) sniprintf(srcn, scap, "%s", nm);
  } else if (p.src == kAJuno) {
    int e = p.pat < 0 ? 0 : p.pat > 127 ? 127 : p.pat;
    if (srcn) sniprintf(srcn, scap, "%.12s", juno::kPatches[e].name);
  } else if (p.src == kAVoice) {
    if (srcn) sniprintf(srcn, scap, "VOICE %d", p.voice + 1);
  } else if (p.src == kATrack) {
    int t = p.track < 0 ? 0 : p.track >= kATracks ? kATracks - 1 : p.track;
    if (srcn) sniprintf(srcn, scap, "%s", kTrackNames[t]);
  } else {
    if (srcn) sniprintf(srcn, scap, "%s %d", asamp_port_name(p.port), (p.midi_ch & 15) + 1);
  }
  if (p.name[0]) sniprintf(inst, icap, "%s", p.name);
  else gen_name_for(p, inst, icap);   // the generated default (an explicit name is used as typed)
}

CORE_COLD bool asamp_start(const Plan& p0, char* err, int cap) {
  int s = st();
  if (s == kATaking || s == kAWriting) {
    sniprintf(err, cap, "busy: %s", label);
    return false;
  }
  // the plan clamped in a copy, then put in place whole: asamp_status (core 0) reads it meanwhile (zones: / step)
  Plan q = p0;
  if (q.step < 1) q.step = 1;
  if (q.lo < 0) q.lo = 0;
  if (q.hi > 127) q.hi = 127;
  if (q.hi < q.lo) q.hi = q.lo;
  if (q.nvel < 1) q.nvel = 1, q.vels[0] = 100;
  if (q.nvel > 8) q.nvel = 8;
  for (int i = 1; i < q.nvel; ++i)   // ascending velocities
    for (int j = i; j > 0 && q.vels[j] < q.vels[j - 1]; --j) { uint8_t t = q.vels[j]; q.vels[j] = q.vels[j - 1], q.vels[j - 1] = t; }
  if (q.rr < 1) q.rr = 1;
  if (q.rr > 4) q.rr = 4;
  if (q.src != kATrack) q.main = false;
#if CORE_POLY
  if (q.main && seq::transport_now() == seq::kPlay) {   // the Rytm's own trigs would sound in the take
    sniprintf(err, cap, "stop the Rytm: its own trigs would play into the take");
    return false;
  }
#endif
  if (q.src == kATrack && q.chro) {   // a Rytm track sounds chromatically for MIDI kChroLo..kChroHi only: 0..11 play other tracks, 60 and up nothing
    if (q.lo > kChroHi || q.hi < kChroLo) {
      char a[8], b[8];
      note_name(kChroLo, a), note_name(kChroHi, b);
      sniprintf(err, cap, "notes outside %s..%s (MIDI %d..%d)", a, b, kChroLo, kChroHi);
      return false;
    }
    if (q.lo < kChroLo || q.hi > kChroHi) {
      int lo = q.lo < kChroLo ? kChroLo : q.lo, hi = q.hi > kChroHi ? kChroHi : q.hi;
      log(CORE_STR("asamp: notes %d..%d held to the chromatic window %d..%d (a Rytm track plays nothing else)"), q.lo, q.hi, lo, hi);
      q.lo = lo, q.hi = hi;
    }
  }
  if (q.hold_ms < 50) q.hold_ms = 50;
  if (q.hold_ms > 20000) q.hold_ms = 20000;
  if (q.tail_ms > 20000) q.tail_ms = 20000;
  if (q.gap_ms > 20000) q.gap_ms = 20000;   // (asamp=gap:-1 was 49 days: a Rytm run that could not be ended)
  if (q.quiet_ms && (q.quiet_ms < 100 || q.quiet_ms > 10000)) q.quiet_ms = q.quiet_ms < 100 ? 100 : 10000;   // (a plan built another way)
  plan = q;
#if CORE_TEST_SEAMS
  if (test_start_seam) test_start_seam();
#endif
  // the source
  use_juno = false, has_dx7 = false, jext = false;
  char nm[32] = "";
  if (plan.src == kAVoice) {
    VoiceSound vs;
    if (!voice_sound(plan.voice, &vs)) {
      sniprintf(err, cap, "voice %d plays neither 6-OP FM nor JUNO", plan.voice + 1);
      return false;
    }
    for (int j = 0; j < 8; ++j) plan.knobs[j] = vs.p[j];
    if (vs.machine == kJuno) {
      use_juno = true, memcpy(jb, vs.juno, 18), jext = vs.juno_ext;
      sniprintf(srcdesc, sizeof srcdesc, "Sidecar voice %d, JUNO \"%s\"", plan.voice + 1, vs.name);
      sniprintf(nm, sizeof nm, "JUNO_%s", vs.name);
    } else {
      has_dx7 = vs.has_dx7, memcpy(dx7, vs.dx7, 128);
      sniprintf(srcdesc, sizeof srcdesc, "Sidecar voice %d, 6-OP FM \"%.10s\"", plan.voice + 1, (const char*)dx7 + 118);
      sniprintf(nm, sizeof nm, "FM_%.10s", (const char*)dx7 + 118);
    }
  } else if (plan.src == kAFm) {
    int e = plan.pat < 0 ? 0 : plan.pat > 127 ? 127 : plan.pat;
    int nl = dxlib.listed(), total = nl ? nl : dx7::kRomVoices;
    e = e >= total ? total - 1 : e;
    if (!nl) memcpy(dx7, dx7::rom_bank(e / 32) + 128 * (e % 32), 128), has_dx7 = true;
    else has_dx7 = dxlib.voice(e, dx7);
    if (!has_dx7) {
      sniprintf(err, cap, "FM entry %d: empty or not on the card", e);
      return false;
    }
    plan.knobs[0] = (float)e;
    sniprintf(srcdesc, sizeof srcdesc, "6-OP FM entry %d \"%.10s\"", e, (const char*)dx7 + 118);
    sniprintf(nm, sizeof nm, "FM_%.10s", (const char*)dx7 + 118);
  } else if (plan.src == kAJuno) {
    int e = plan.pat < 0 ? 0 : plan.pat > 127 ? 127 : plan.pat;
    use_juno = true;
    memcpy(jb, juno::kPatches[e].b, 18);
    jext = false;
    plan.knobs[0] = (float)e;
    static const int kb[6] = {5, 6, 7, 11, 12, 14};   // CUT RES ENV ATK DEC REL: the patch's own sliders
    for (int j = 0; j < 6; ++j) plan.knobs[1 + j] = jb[kb[j]];
    sniprintf(srcdesc, sizeof srcdesc, "JUNO factory patch \"%s\"", juno::kPatches[e].name);
    sniprintf(nm, sizeof nm, "JUNO_%.20s", juno::kPatches[e].name);
  } else if (plan.src == kATrack) {
    if (plan.track < 0 || plan.track >= kATracks) plan.track = 0;
    if (plan.main)
      sniprintf(srcdesc, sizeof srcdesc, "the Rytm's track %s as MAIN L+R (Overbridge IN 0/1, pan and FX; the other tracks muted), MIDI channel %d%s",
                kTrackNames[plan.track], plan.midi_ch + 1, plan.chro ? ", chromatic" : "");
    else
      sniprintf(srcdesc, sizeof srcdesc, "the Rytm's track %s (Overbridge IN %d), MIDI channel %d%s", kTrackNames[plan.track],
                2 + track_stem(plan.track), plan.midi_ch + 1, plan.chro ? ", chromatic" : "");
    sniprintf(nm, sizeof nm, plan.main ? "RYTM_%s_MAIN" : "RYTM_%s", kTrackNames[plan.track]);
  } else if (plan.src == kAExt) {
    if (plan.port >= kAPorts) plan.port = kPortUsb;
    if (plan.in > kInR) plan.in = kInLR;
    // the output must be there: the Rytm's always (the host link), the others the platform's
    if (plan.port != kPortRytm && !midi_out) {
      sniprintf(err, cap, "no MIDI out %s on this build", kPortNames[plan.port]);
      return false;
    }
    if (plan.port != kPortRytm && !midi_out(plan.port, nullptr, 0)) {
      if (plan.port == kPortUsb) sniprintf(err, cap, "no computer on USB-C MIDI: no host has set the port up");   // (the Pi: /status usbHost)
      else sniprintf(err, cap, "no MIDI out %s on this build", kPortNames[plan.port]);
      return false;
    }
#if CORE_POLY
    if (plan.port == kPortDev && !(keys::view().present & 0x0F)) {
      sniprintf(err, cap, "no USB MIDI device on the USB-A ports");
      return false;
    }
#endif
    sniprintf(srcdesc, sizeof srcdesc, "an external synth: MIDI %s channel %d, AUDIO IN %s (Overbridge IN %s)",
              kPortNames[plan.port], plan.midi_ch + 1, kInNames[plan.in],
              plan.in == kInLR ? "11/12" : plan.in == kInL ? "11" : "12");
    sniprintf(nm, sizeof nm, "EXT_CH%d", plan.midi_ch + 1);
  } else {
    sniprintf(err, cap, "unknown source %d", (int)plan.src);
    return false;
  }
  nch = (plan.src == kAExt && plan.in == kInLR) || (plan.src == kATrack && plan.main) ? 2 : 1;
  char gen[32];
  asamp_names(plan, nullptr, 0, gen, sizeof gen);   // the name: typed, or the generated default (taken again when the folder is made)
  plan_auto = !plan.name[0];
  gen_done[0] = 0;
  safe_name(gen, name, sizeof name);
  (void)nm;
  // the takes
  ntakes = 0;
  uint32_t per = (plan.hold_ms + plan.tail_ms) * kRate / 1000 + kRate / 10;   // + 100 ms (the latency's room)
  int notes = plan.src == kATrack && !plan.chro ? 1 : (plan.hi - plan.lo) / plan.step + 1;
  for (int ni = 0; ni < notes; ++ni)
    for (int L = 0; L < plan.nvel; ++L)
      for (int r = 0; r < plan.rr; ++r) {
        if (ntakes >= kMaxTakes) {
          sniprintf(err, cap, "more than %d takes", kMaxTakes);
          return false;
        }
        Take& t = takes[ntakes];
        memset(&t, 0, sizeof t);
        t.note = (uint8_t)(plan.src == kATrack && !plan.chro ? 60 : plan.lo + ni * plan.step);   // (60: the key it is mapped on)
        t.vel = plan.vels[L], t.layer = (uint8_t)L, t.rr = (uint8_t)r;
        t.off = (uint32_t)(ntakes * (uint64_t)per * nch), t.cap = per;
        paths[ntakes][0] = 0;
        ++ntakes;
      }
  uint64_t need = (uint64_t)ntakes * per * nch + (nch == 2 ? per : 0);   // stereo: a spare plane (the interleave)
  if (need * 4 > kArenaMax && plan.main) {   // (how many takes fit: the plan's tail_ms is the room of each)
    uint64_t one = (uint64_t)per * nch * 4, fit = kArenaMax > per * 4 ? (kArenaMax - (uint64_t)per * 4) / one : 0;
    sniprintf(err, cap, "%d takes need %lu MB (%lu max): %lu fit", ntakes, (unsigned long)(need * 4 >> 20), (unsigned long)(kArenaMax >> 20), (unsigned long)fit);
    return false;
  }
  if (need * 4 > kArenaMax) {
    sniprintf(err, cap, "%d takes need %lu MB (at most %lu): fewer notes, layers or a shorter hold / tail", ntakes,
              (unsigned long)(need * 4 >> 20), (unsigned long)(kArenaMax >> 20));
    return false;
  }
  // the arena: taken at the first start that passes every other check (a start refused anyway takes nothing), at its
  // largest and never freed (Circle never reuses a freed block over 512 KB). Nothing the start wrote above is seen
  // before kATaking.
  if (!arena && !(arena = (float*)big_alloc(kArenaMax))) {
    sniprintf(err, cap, "no memory for the auto-sampler (%lu MB)", (unsigned long)(kArenaMax >> 20));
    return false;
  }
  if (offline() && !ov) {
    ov = new plaits::Voice;
    oscratch = new char[16384 + 64];
    ostage = new uint8_t[rytm::FmMachine::kStageBytes];
    oj = new juno::Voice;
  }
  sniprintf(dir, sizeof dir, "%s/%s", msamp::kDir, name);
  dir_req = 1;   // (made by asamp_poll before the first take)
  cur = 0, pi = 0, written = 0, loops = 0, out_kb = 0;
  r_pos = r_quiet = 0, rendered = 0;
  cancel_req = 0, capturing = 0, cap_w = 0, no_signal = 0, nsilent = 0, tail_cuts = 0, wrote_ch = 0, quiet_frames = 0, released = 0, m_skip = false;
  tph = kTNext;
  sfz_aside = false;
  error[0] = sfz[0] = 0;
  gain = 1, gain_db = 0, lat_ms_used = 0, speed = 0;
  pph = kPNone;
  t_start_ms = now_ms();
  set_label(0);
  set_state(kATaking);
  log(CORE_STR("asamp: %s from %s: %d takes (%d notes x %d velocities x %d round robins), %lu MB"), name, srcdesc, ntakes,
      notes, plan.nvel, plan.rr, (unsigned long)(need * 4 >> 20));
  return true;
}

CORE_COLD void asamp_cancel() {
  if (st() == kATaking || st() == kAWriting) cancel_req = 1;
}

CORE_COLD bool asamp_poll() {
  if (mutes_poll()) return true;
  int s = st();
  if (s == kATaking && __atomic_load_n(&dir_req, __ATOMIC_ACQUIRE)) {   // the folder first (asamp_tick waits for it)
    char sd[110];
    if (plan_auto) {   // a number taken since the start (or since the default was shown) moves on
      char base[24];
      gen_base(plan, base, sizeof base);
      sniprintf(name, sizeof name, "%s-%02d", base, scan_next(base));
      sniprintf(dir, sizeof dir, "%s/%s", msamp::kDir, name);
      plan_auto = false;
    }
    sniprintf(sd, sizeof sd, "%s/samples", dir);
    if (mkdirs(sd)) {
      __atomic_store_n(&dir_req, (uint8_t)0, __ATOMIC_RELEASE);
    } else {   // (the flag stays: the tick sends no note, the run has failed)
      char why[64];
      sniprintf(why, sizeof why, "cannot make %s", sd);
      fail(why);
    }
    return true;
  }
  if (s == kATaking && offline()) {
    render_step();
    return true;
  }
  if (s == kATaking && !offline() && cur >= ntakes && pph == kPNone) {
    pph = cancel_req ? kPCancel : kPGain;
    set_state(kAWriting);   // (a cancel too, as render_step)
  }
  switch (pph) {
    case kPNone: return gen_poll();   // (the name scan: only when nothing else is to do)
    case kPGain: gain_step(); return true;
    case kPTake: take_step(); return true;
    case kPWav: {
      int r = wr.step();
      if (r < 0) fail("write failed (card full?)");
      else if (r == 0) ++written, ++pi, pph = kPTake;
      return true;
    }
    case kPSfz: sfz_step(); return true;
    case kPCancel: cancel_step(); return true;
  }
  return false;
}

// A Rytm take's timeline (the control core): note on (capture on), hold, note off, tail, capture off, gap
CORE_COLD void asamp_tick() {
  if (rescan_req) {   // the instrument into the INSTRUMENTS pool (the bank last shown; its .sfz read on the card core)
    rescan_req = 0;
    int out = -1;
    int r = sfz[0] ? pools::add_take(pools::kInstr, sfz, &out) : pools::kErrPath;
    log(CORE_STR("asamp: %s -> the INSTRUMENTS pool: %s"), sfz, pools::result_text(r));
    msamp::rescan();
    gr::rescan();
  }
  const uint32_t now = now_ms();
  mutes_tick(now);
  // MAIN: the user's mutes go back on every way out of a run (done, cancelled, failed, no signal): the takes are over or the state left taking
  if (plan.main && (mph == kMSaving || mph == kMApplying || mph == kMActive) && (st() != kATaking || cur >= ntakes)) mutes_restore_begin(now);
  // a play started in the middle of the run: its trigs are in the takes now; stop (the mutes go back)
  if (plan.main && st() == kATaking && !offline() && cur < ntakes && (mph == kMActive || m_skip) && rytm_playing()) {
    fail("the Rytm started playing: its trigs are in the take");
    cur = ntakes;
    return;
  }
  if (st() != kATaking || offline() || cur >= ntakes) return;
  Take& t = takes[cur];
  switch (tph) {
    case kTNext:
      if (cancel_req) {
        cur = ntakes;
        return;
      }
      if (__atomic_load_n(&dir_req, __ATOMIC_ACQUIRE)) break;   // (the folder not made yet: core 0's loop)
      if (plan.main && !m_skip && mph != kMActive) {   // the other tracks muted first (and confirmed, where the Rytm reports): no note before
        if (mph == kMNone || mph == kMRestoring) mutes_apply_begin(now);
        break;
      }
      set_label(cur);
      __atomic_store_n(&released, (uint8_t)0, __ATOMIC_RELEASE);
      __atomic_store_n(&cap_w, 0u, __ATOMIC_RELEASE);
      __atomic_store_n(&capturing, (uint8_t)1, __ATOMIC_RELEASE);
      send_note(true, t);
      t0 = now, tph = kTHold;
      break;
    case kTHold:
      if (now - t0 < plan.hold_ms) break;
      send_note(false, t);
      t.note_off = __atomic_load_n(&cap_w, __ATOMIC_ACQUIRE);
      quiet_need = quiet_hold_ms() * kRate / 1000;
      __atomic_store_n(&quiet_frames, 0u, __ATOMIC_RELEASE);
      __atomic_store_n(&released, (uint8_t)1, __ATOMIC_RELEASE);
      t0 = now, tph = kTTail;
      break;
    case kTTail:
      // MAIN's tail is adaptive: it ends once both channels have stayed under kMainQuietDb for quiet_need frames after the note-off; the
      // plan's tail_ms is the maximum (and the room each take has in the arena)
      if (now - t0 < plan.tail_ms && __atomic_load_n(&cap_w, __ATOMIC_ACQUIRE) < t.cap &&
          !(plan.main && __atomic_load_n(&quiet_frames, __ATOMIC_ACQUIRE) >= quiet_need))
        break;
      __atomic_store_n(&capturing, (uint8_t)0, __ATOMIC_RELEASE);
      t.len = __atomic_load_n(&cap_w, __ATOMIC_ACQUIRE);
      if (plan.main && __atomic_load_n(&quiet_frames, __ATOMIC_ACQUIRE) < quiet_need && t.len > kRate / 20) {   // the maximum: still sounding?
        float lp = 0;
        for (int c = 0; c < nch; ++c) lp = fmaxf(lp, peak(plane(t, c) + t.len - kRate / 20, 1, kRate / 20));
        if (lp > db_to_lin(kNoSignalDb)) ++tail_cuts;
      }
      // The first note's takes are all held (nothing is written before the gain step): if not one of them (every
      // velocity layer, every round robin) was heard, stop here; the rest would only be noise, boosted by the gain.
      // A quiet low layer is not enough. An external synth is judged on its first TWO notes: it may not sound its
      // lowest (that take is left out, the run goes on), but with nothing heard from either (no computer on the USB-C
      // port, no cable on AUDIO IN) the run would only record silence: it stops after them. A Rytm track's one note is
      // the thing the run can get wrong, so it alone is judged.
      int per_note, judged;   // (assigned, not initialised: the cases below the switch's labels)
      per_note = plan.nvel * plan.rr;
      judged = plan.src == kAExt ? (ntakes < 2 * per_note ? ntakes : 2 * per_note) : per_note;
      if ((plan.src == kATrack || plan.src == kAExt) && cur < judged) {
        if (cur == 0) first_peak = 0;
        for (int c = 0; c < nch; ++c) {
          float pc = peak(plane(t, c), 1, t.len);
          if (pc > first_peak) first_peak = pc;
        }
        if (cur == judged - 1 && first_peak < db_to_lin(kNoSignalDb)) {
          signal_db = first_peak > 1e-6f ? (int)floorf(20 * log10f(first_peak)) : -120;
          __atomic_store_n(&no_signal, (uint8_t)1, __ATOMIC_RELEASE);
          cur = ntakes;   // (as a cancel: the poll goes on to its gain step, which fails the run)
          return;
        }
      }
      t0 = now, tph = kTGap;
      break;
    case kTGap:
      if (now - t0 < plan.gap_ms) break;
      ++cur, tph = kTNext;
      break;
  }
}

CORE_COLD void asamp_in_block(const int32_t* f, int n, int stride) {
  if (!__atomic_load_n(&capturing, __ATOMIC_ACQUIRE)) return;
  int c = cur;
  if (c >= ntakes) return;
  Take& t = takes[c];
  uint32_t w = cap_w;
  int c0 = in_channel(0), c1 = nch == 2 ? in_channel(1) : -1;
  float* x0 = plane(t, 0);
  float* x1 = nch == 2 ? plane(t, 1) : nullptr;
  const bool main_tail = plan.main && __atomic_load_n(&released, __ATOMIC_ACQUIRE);
  uint32_t quiet = quiet_frames;
  const float floor_lin = db_to_lin(kMainQuietDb);
  for (int i = 0; i < n && w < t.cap; ++i, ++w) {
    x0[w] = (float)f[i * stride + c0] * (1.0f / 2147483648.0f);
    if (x1) x1[w] = (float)f[i * stride + c1] * (1.0f / 2147483648.0f);
    if (main_tail) {
      float v = fabsf(x0[w]) > fabsf(x1[w]) ? fabsf(x0[w]) : fabsf(x1[w]);
      quiet = v < floor_lin ? quiet + 1 : 0;
    }
  }
  if (main_tail) __atomic_store_n(&quiet_frames, quiet, __ATOMIC_RELEASE);
  __atomic_store_n(&cap_w, w, __ATOMIC_RELEASE);
}

#if CORE_TEST_SEAMS
const float* test_arena() { return arena; }
int asamp_name_scans() { return gen_scans; }
#endif
CORE_COLD bool asamp_mutes_known() { return mutes_known(); }
CORE_COLD bool asamp_wants_in() { return __atomic_load_n(&capturing, __ATOMIC_ACQUIRE) != 0; }

CORE_COLD void asamp_status(AStatus* o) {
  memset(o, 0, sizeof *o);
  o->state = st();
  o->done = st() == kATaking ? cur : ntakes;
  o->total = ntakes;
  o->written = written;
  memcpy(o->label, label, sizeof o->label);
  memcpy(o->name, name, sizeof o->name);
  memcpy(o->sfz, sfz, sizeof o->sfz);
  memcpy(o->error, error, sizeof o->error);
  o->lat_ms = lat_ms_used;
  o->speed = speed;
  o->loops = loops;
  o->gain_db = gain_db;
  o->kb = out_kb;
  o->zones = plan.src == kATrack && !plan.chro ? 1 : (plan.hi - plan.lo) / plan.step + 1;
  o->offline = offline();
  o->layers = plan.nvel;
  o->rr = plan.rr;
  o->lo = plan.lo, o->hi = plan.hi;
  o->tail_cut = tail_cuts;
  o->channels = wrote_ch;
  o->mutes_pending = mph == kMSaving || mph == kMApplying || mph == kMRestoring;
  o->mutes_unknown = plan.main && !mutes_known();
  int ns = __atomic_load_n(&nsilent, __ATOMIC_ACQUIRE);
  o->nsilent = ns;
  memcpy(o->silent, silent_notes, (size_t)ns);
}

CORE_COLD int asamp_json(char* out, int cap) {
  AStatus s;
  asamp_status(&s);
  int k = put(out, cap, 0, "{\"state\":%d,\"done\":%d,\"total\":%d,\"written\":%d,\"label\":\"%s\",\"name\":\"%s\","
              "\"sfz\":\"%s\",\"loops\":%d,\"latMs\":%d,\"lo\":%d,\"hi\":%d,\"silent\":[", s.state, s.done, s.total, s.written,
              s.label, s.name, s.sfz, s.loops, (int)(s.lat_ms + 0.5f), s.lo, s.hi);
  for (int i = 0; i < s.nsilent && i < kJsonSilent; ++i) k = put(out, cap, k, "%s%d", i ? "," : "", s.silent[i]);
  char dn[32];
  if (cfg.name[0]) sniprintf(dn, sizeof dn, "%s", cfg.name);   // what the next run will be called
  else gen_name_for(cfg, dn, sizeof dn, false);   // (a status poll never asks the card)
  return put(out, cap, k, "],\"silentMore\":%d,\"mutesUnknown\":%d,\"defaultName\":\"%s\",\"channels\":%d,\"error\":\"%s\"}",
             s.nsilent > kJsonSilent ? s.nsilent - kJsonSilent : 0, (s.state == kATaking || s.state == kAWriting ? s.mutes_unknown : cfg.src == kATrack && cfg.main && !mutes_known()) ? 1 : 0, dn, s.channels, s.error);
}

CORE_COLD void asamp_reset() {
  set_state(kAIdle);
  cfg = Plan();
  pph = kPNone;
  capturing = 0;
  cancel_req = 0;
  rescan_req = 0;
  mph = kMNone;
  m_have = m_skip = m_unsafe = false;
  boot_found = 0, pz_boot_loaded = false;   // (as after a restart: the pending file is read again)
  gen_done[0] = gen_req[0] = 0;
}

// asamp                                  the state and the plan
// asamp=src:fm:PAT|juno:PAT|voice:V|track:T[:CH[:chro]]|ext[:usb|dev|rytm][:CH][:lr|l|r]   (V 1..8, T 1..12, CH 1..16)
// asamp=notes:LO:HI[:STEP]  (numbers or names as the Rytm shows them, C0 = 0, C5 = 60: c3:c7:3)   asamp=vel:V[,V..]   asamp=rr:N
// asamp=hold:MS  asamp=tail:MS  asamp=gap:MS  asamp=loop:on|off  asamp=lat:MS|auto  asamp=knob:K:V (P1..P8)
// asamp=name:NAME|auto   asamp=start   asamp=cancel
CORE_COLD bool asamp_command(const char* p, char* out, int cap) {
  if (strncmp(p, "asamp", 5) || (p[5] && p[5] != '=')) return false;
  char err[100] = "";
  bool ok = true;
  if (p[5] == '=') {
    const char* v = p + 6;
    if (!strncmp(v, "src:", 4)) {
      const char* a = v + 4;
      const ASrc was = cfg.src;
      const Plan saved = cfg;   // (a refused src: leaves the plan as it was)
      if (!strncmp(a, "fm:", 3)) a += 3, cfg.src = kAFm, cfg.pat = scan_int(a);
      else if (!strncmp(a, "juno:", 5)) a += 5, cfg.src = kAJuno, cfg.pat = scan_int(a);
      else if (!strncmp(a, "voice:", 6)) a += 6, cfg.src = kAVoice, cfg.voice = (scan_int(a) - 1) & 7;
      else if (!strncmp(a, "track:", 6)) {
        a += 6;
        const bool was_chro = cfg.src == kATrack && cfg.chro;
        int t = scan_int(a) - 1;
        cfg.src = kATrack, cfg.track = t < 0 ? 0 : t >= kATracks ? kATracks - 1 : t, cfg.midi_ch = cfg.track;
        if (*a == ':' && a[1] >= '0' && a[1] <= '9') ++a, cfg.midi_ch = (scan_int(a) - 1) & 15;   // (a number after the colon: the channel)
        cfg.chro = cfg.main = false, cfg.quiet_ms = 0;
        for (;;) {   // :chro, :main, in either order
          if (!strncmp(a, ":chro", 5)) cfg.chro = true, a += 5;
          else if (!strncmp(a, ":main", 5)) cfg.main = true, a += 5;
          else if (!strncmp(a, ":hold=", 6)) {   // MAIN's quiet hold in ms: 0 (from the tempo) or 100..10000
            a += 6;
            long long hv = 0;
            int nd = 0;
            for (; *a >= '0' && *a <= '9'; ++a, ++nd) hv = hv * 10 + (*a - '0'), hv = hv > 1000000 ? 1000000 : hv;
            if (!nd || (hv != 0 && (hv < 100 || hv > 10000))) {
              ok = false, strcpy(err, "hold 100..10000 ms (0: from the tempo)");
              a += strlen(a);
              break;
            }
            cfg.quiet_ms = (uint32_t)hv;
          }
          else break;
        }
        if (*a) ok = false, strcpy(err, "src:track:T[:CH][:chro][:main][:hold=MS]");
        if (cfg.chro && !was_chro) cfg.lo = kChroLo, cfg.hi = kChroHi;   // (what is typed after, notes:, stays)
      } else if (!strcmp(a, "ext") || !strncmp(a, "ext:", 4)) {   // ext[:usb|dev|rytm][:CH][:lr|l|r]
        a += 3;
        cfg.src = kAExt;
        while (*a == ':') {
          ++a;
          if (!strncmp(a, "usb", 3)) cfg.port = kPortUsb, a += 3;
          else if (!strncmp(a, "dev", 3)) cfg.port = kPortDev, a += 3;
          else if (!strncmp(a, "rytm", 4)) cfg.port = kPortRytm, a += 4;
          else if (!strncmp(a, "lr", 2)) cfg.in = kInLR, a += 2;
          else if (*a == 'l') cfg.in = kInL, ++a;
          else if (*a == 'r') cfg.in = kInR, ++a;
          else if (*a >= '0' && *a <= '9') cfg.midi_ch = (scan_int(a) - 1) & 15;
          else break;
        }
        if (*a) ok = false, strcpy(err, "src:ext[:usb|dev|rytm][:CH][:lr|l|r]");
      } else ok = false, strcpy(err, "src:fm:PAT|juno:PAT|voice:V|track:T[:CH[:chro]]|ext[:PORT][:CH][:IN]");
      if (!ok) cfg = saved;
      else if (cfg.src != was && (cfg.src == kATrack || was == kATrack)) cfg.loop = cfg.src != kATrack;   // as the page: LOOP is off for a Rytm track source (a hit has no loop to find), on when it leaves one; any other change keeps the user's choice
    } else if (!strncmp(v, "notes:", 6)) {
      char b[3][8] = {"", "", ""};
      int k = 0, j = 0;
      for (const char* c = v + 6; *c && k < 3; ++c) {
        if (*c == ':') { ++k, j = 0; continue; }
        if (j < 7) b[k][j++] = *c, b[k][j] = 0;
      }
      int lo, hi;
      if (parse_note(b[0], &lo) && parse_note(b[1], &hi)) {
        cfg.lo = lo, cfg.hi = hi;
        const char* s3 = b[2];
        if (*s3) cfg.step = scan_int(s3);
      } else ok = false, strcpy(err, "notes:LO:HI[:STEP] (c3:c7:3 or 36:84:3)");
    } else if (!strncmp(v, "vel:", 4)) {
      const char* a = v + 4;
      int n = 0;
      while (*a && n < 8) {
        int x = scan_int(a);
        if (x >= 1 && x <= 127) cfg.vels[n++] = (uint8_t)x;
        if (*a == ',') ++a;
        else break;
      }
      if (n) cfg.nvel = n;
      else ok = false, strcpy(err, "vel:V[,V..] (1..127, up to 8)");
    } else if (!strncmp(v, "rr:", 3)) { const char* a = v + 3; cfg.rr = scan_int(a); }
    else if (!strncmp(v, "hold:", 5)) { const char* a = v + 5; cfg.hold_ms = (uint32_t)scan_int(a); }
    else if (!strncmp(v, "tail:", 5)) { const char* a = v + 5; cfg.tail_ms = (uint32_t)scan_int(a); }
    else if (!strncmp(v, "gap:", 4)) { const char* a = v + 4; cfg.gap_ms = (uint32_t)scan_int(a); }
    else if (!strncmp(v, "loop:", 5)) cfg.loop = !strcmp(v + 5, "on");
    else if (!strncmp(v, "lat:", 4)) { const char* a = v + 4; cfg.lat_ms = !strcmp(a, "auto") ? -1 : scan_int(a); }
    else if (!strncmp(v, "knob:", 5)) {
      const char* a = v + 5;
      int kk = scan_int(a);
      if (*a == ':' && kk >= 1 && kk <= 8) ++a, cfg.knobs[kk - 1] = (float)scan_int(a);
      else ok = false, strcpy(err, "knob:K:V (K 1..8)");
    } else if (!strncmp(v, "name:", 5)) {
      if (!strcmp(v + 5, "auto") || !v[5] || !strcmp(v + 5, "reset")) cfg.name[0] = 0;   // back to the generated default
      else safe_name(v + 5, cfg.name, sizeof cfg.name);
    } else if (!strcmp(v, "start")) ok = asamp_start(cfg, err, sizeof err);
    else if (!strcmp(v, "cancel")) asamp_cancel();
    else ok = false, strcpy(err, "asamp=src:|notes:|vel:|rr:|hold:|tail:|loop:|lat:|name:|start|cancel");
  }
  AStatus s;
  asamp_status(&s);
  static const char* const names[] = {"idle", "taking", "writing", "done", "failed", "cancelled"};
  static const char* const srcs[] = {"fm", "juno", "voice", "track", "ext"};
  const Plan& c = cfg;
  char rng[56];   // a chromatic Rytm track runs inside 12..59 whatever was typed: say so
  if (c.src == kATrack && c.chro && c.hi >= kChroLo && c.lo <= kChroHi && (c.lo < kChroLo || c.hi > kChroHi))
    sniprintf(rng, sizeof rng, "%d..%d (typed %d..%d, held to %d..%d)", c.lo < kChroLo ? kChroLo : c.lo, c.hi > kChroHi ? kChroHi : c.hi,
              c.lo, c.hi, kChroLo, kChroHi);
  else sniprintf(rng, sizeof rng, "%d..%d", c.lo, c.hi);
  int k = sniprintf(out, cap, "asamp%s%s: %s %s, src %s:%d, notes %s step %d, %d vel, %d rr, hold %lu ms, tail %lu ms, "
                    "loop %s", ok ? "" : ": ", ok ? "" : err, names[s.state % 6], s.state == kATaking || s.state == kAWriting ? s.label : "",
                    srcs[c.src < kASources ? c.src : 0], c.src == kAFm || c.src == kAJuno ? c.pat : c.src == kAVoice ? c.voice + 1 :
                    c.src == kATrack ? c.track + 1 : c.midi_ch + 1,
                    rng, c.step, c.nvel, c.rr, (unsigned long)c.hold_ms, (unsigned long)c.tail_ms, c.loop ? "on" : "off");
  if (k > 0 && k < cap) {   // the name the run will have: typed, or the generated default
    char nm2[32];
    asamp_names(c, nullptr, 0, nm2, sizeof nm2);
    k += sniprintf(out + k, cap - k, ", name %s", nm2);
  }
  if (k > 0 && k < cap && c.src == kATrack && c.main) k += sniprintf(out + k, cap - k, ", main L+R");
  if (k > 0 && k < cap && c.src == kATrack && c.main && !mutes_known()) k += sniprintf(out + k, cap - k, ", MUTES NOT KNOWN: mute the other tracks yourself");
  if (k > 0 && k < cap && s.mutes_pending) k += sniprintf(out + k, cap - k, ", restoring mutes");
  if (k > 0 && k < cap && s.tail_cut) k += sniprintf(out + k, cap - k, ", tail cut %d", s.tail_cut);
  if (k > 0 && k < cap && c.src == kAExt)
    k += sniprintf(out + k, cap - k, ", midi %s ch %d, in %s", kPortNames[c.port % kAPorts], c.midi_ch + 1, kInNames[c.in % 3]);
  if (k > 0 && k < cap && s.sfz[0])
    k += sniprintf(out + k, cap - k, ", last %s (%d samples, %d loops%s, gain %d dB, x%d real time)", s.sfz, s.written,
                   s.loops, s.channels == 2 ? ", stereo" : s.channels == 1 ? ", mono" : "", (int)s.gain_db, (int)s.speed);
  if (k > 0 && k < cap && s.nsilent) {   // the notes that never sounded
    k += sniprintf(out + k, cap - k, ", silent");
    for (int i = 0; i < s.nsilent && i < kLineSilent && k < cap; ++i) {
      char nn[8];
      note_name(s.silent[i], nn);
      k += sniprintf(out + k, cap - k, " %s", nn);
    }
    if (s.nsilent > kLineSilent && k < cap) k += sniprintf(out + k, cap - k, " +%d", s.nsilent - kLineSilent);
  }
  if (k > 0 && k < cap && s.error[0]) sniprintf(out + k, cap - k, ", error: %s", s.error);
  return true;
}

}  // namespace samp
}  // namespace core
