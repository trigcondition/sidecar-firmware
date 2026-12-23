// core/tests/test_samp_race.cpp - the sampler's control side against its producer (core/samp/sampler.cpp: on the Pi
// arm / stop / cancel run on the control core while in_block / voice_block run in core 0's audio interrupt).
//   0. The capture memory is taken once, at the first arm, at its largest, and never freed (no block over 512 KB given
//      back: on the Pi that is memory lost until the restart); without the room the arm is refused and nothing changes.
//   1. A feed in flight keeps its capture memory: the producer has passed its state check and has its frame's place in
//      the ring when the take is cancelled and a longer one armed (a longer take: other ring settings).
//      arm must not touch the take's settings until that block is out: it cannot here (the producer cannot finish
//      inside its own seam), and the frame lands where the producer took its place. Before the ring was fixed the write
//      went into freed memory (make test-samp-san: AddressSanitizer named it). The arm is not refused: it shows armed,
//      the next tick arms the take, and no line says busy or failed.
//   2. A cancel in the instant the producer starts the take stays a cancel.
//   3. Threads: one feeds blocks without a pause, one arms, cancels and stops takes, each longer than the one before;
//      every arm ends armed (the ticks retry one that met a block in flight).
//   4. The retry: the settings as asked (a second arm while one waits is refused, as while a take is armed), cancel
//      drops it, a busy refusal is not retried, a producer held through every retry fails the take ("audio input
//      stalled").
//   5. A waiting arm's end: one that waits on top of a failed take and one on top of a take written (done, its row
//      listed), each dropped once by cancel and once by stop, leaves the sampler idle with no last take, WAV, row or
//      error shown (as a cancel of an armed take does); status() never reads idle while the retry fails a take.
// make -C core test runs it plain; make -C core test-samp-san under ASan + UBSan and under TSan.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unistd.h>

#include "check.h"
#include "engine.h"
#include "lib/pools.h"
#include "msamp/msamp.h"
#include "samp/dsp.h"
#include "samp/sampler.h"

using namespace core;

namespace core {
namespace samp {
extern void (*test_feed_seam)();   // sampler.cpp, with CORE_TEST_SEAMS (core/Makefile)
}
extern int test_big_allocs;        // host/platform_host.cpp, with CORE_TEST_SEAMS: big_alloc's blocks handed out
}  // namespace core

static const int kFrames = 12, kStride = 12;
static int32_t g_in[kFrames * kStride];

// the sampler's log lines since the last clear (the sink: main)
static char g_log[4096];
static int g_log_n = 0;
static void log_sink(const char* s, int n) {
  if (g_log_n + n + 1 < (int)sizeof g_log) memcpy(g_log + g_log_n, s, n), g_log_n += n, g_log[g_log_n++] = '\n';
  g_log[g_log_n] = 0;
}
static void log_clear() { g_log_n = 0, g_log[0] = 0; }
static bool log_has(const char* w) { return strstr(g_log, w) != nullptr; }
static bool log_says_trouble() {   // a line the user would read as a failure
  return log_has("busy") || log_has("in flight") || log_has("fail") || log_has("error") || log_has("refus");
}

static int state() {
  samp::Status s;
  samp::status(&s);
  return s.state;
}

// Every block over 512 KB that operator new[] hands out and delete[] takes back (Circle's largest bucket: a freed
// block over it is never used again, so on the Pi each one is lost until the restart). The ring must be none of them.
static std::atomic<void*> g_big[16];
static std::atomic<int> g_big_freed{0};
void* operator new[](size_t n) {
  void* p = malloc(n ? n : 1);
  if (!p) abort();
  if (n > (512u << 10))
    for (auto& b : g_big) {
      void* z = nullptr;
      if (b.compare_exchange_strong(z, p)) break;
    }
  return p;
}
void operator delete[](void* p) noexcept {
  if (p)
    for (auto& b : g_big) {
      void* q = p;
      if (b.compare_exchange_strong(q, nullptr)) {
        ++g_big_freed;
        break;
      }
    }
  free(p);
}
void operator delete[](void* p, size_t) noexcept { operator delete[](p); }
// what status() shows the moment the sampler logs a retry's failure ("samp: arm: ..."; -1 none since the last clear)
static int g_fail_seen = -1;
static void log_probe(const char* s, int n) {
  log_sink(s, n);
  if (n >= 10 && !memcmp(s, "samp: arm:", 10)) g_fail_seen = state();
}
static void settings(uint32_t total_ms, samp::Src src = samp::kSrcIn) {   // a take whose ring holds total_ms + 1 s
  samp::Config c;
  c.src = src, c.start = samp::kManual;
  c.max_s = total_ms / 1000, c.pre_ms = total_ms % 1000;
  c.trim = false, c.normalise = false, c.slices = samp::kNoSlices;
  samp::configure(c);
}

// ---- 0
static void test_ring_memory() {
  char err[64];
  uint32_t n;
  int ch;
  samp::reset();
  const int freed0 = g_big_freed, big0 = test_big_allocs;   // (what the start-up freed and took)
  // the board without the room: the arm says so and changes nothing (on the Pi: never Circle's out-of-memory halt)
  setenv("CORE_BIG_RAM_MB", "40", 1);   // (the ring at its largest is 44.7 MB)
  settings(10000);
  CHECK(!samp::arm(err, sizeof err) && strstr(err, "no memory") && !samp::arm_pending());
  CHECK(state() == samp::kIdle && !samp::take_audio(&n, &ch));
  unsetenv("CORE_BIG_RAM_MB");
  // the room back: one ring for every take, short and long, mono and stereo; none freed
  CHECK(samp::arm(err, sizeof err) && state() == samp::kArmed);
  const float* ring0 = samp::take_audio(&n, &ch);
  CHECK(ring0);
  samp::cancel();
  const uint32_t lens[] = {120999, 30050, 120999, 1000};
  for (int i = 0; i < 4; ++i) {
    settings(lens[i], i & 1 ? samp::kSrcTrack : samp::kSrcIn);
    CHECK(samp::arm(err, sizeof err) && state() == samp::kArmed);
    CHECK(samp::take_audio(&n, &ch) == ring0);
    samp::cancel();
  }
  CHECK(g_big_freed == freed0 && test_big_allocs == big0 + 1);   // (one block from big_alloc, for every take)
  // the largest take, stereo, armed on a threshold it never reaches: the pre-roll wraps the whole ring (ASan: in
  // bounds)
  samp::Config c;
  c.src = samp::kSrcIn, c.start = samp::kThreshold, c.thr_db = 0;
  c.max_s = 120, c.pre_ms = 1000;
  samp::configure(c);
  CHECK(samp::arm(err, sizeof err) && state() == samp::kArmed);
  for (uint32_t f = 0; f < 122 * samp::kRate + 2 * kFrames; f += kFrames) samp::in_block(g_in, kFrames, kStride);
  CHECK(state() == samp::kArmed && samp::take_audio(&n, &ch) == ring0 && test_big_allocs == big0 + 1);
  samp::cancel();
  printf("test_samp_race: one ring, taken once at its largest and never freed; no room is a refusal PASS\n");
}

// ---- 1
static bool g_seam_armed = false, g_seam_ok = false;
static char g_seam_err[64];
static int g_seam_state = -1;
static void seam_rearm() {
  samp::test_feed_seam = nullptr;
  samp::cancel();
  g_seam_state = state();
  settings(3000);   // longer than the armed take's
  g_seam_armed = true;
  g_seam_ok = samp::arm(g_seam_err, sizeof g_seam_err);
}
static void test_feed_in_flight() {
  char err[64];
  samp::reset();
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  uint32_t n;
  int ch;
  const float* ring0 = samp::take_audio(&n, &ch);
  CHECK(ring0);
  samp::test_feed_seam = seam_rearm;
  log_clear();
  samp::in_block(g_in, kFrames, kStride);   // (on the base: the frame is written into the freed ring here)
  CHECK(g_seam_armed && g_seam_state == samp::kIdle);
  CHECK(samp::take_audio(&n, &ch) == ring0);              // the ring it writes is still the sampler's
  // not refused: the arm waits for the next tick, and says so to nobody
  CHECK(g_seam_ok && !g_seam_err[0]);
  CHECK(samp::arm_pending() && !samp::wants_in());        // (nothing armed yet: the producer leaves it alone)
  samp::Status s;
  samp::status(&s);
  CHECK(s.state == samp::kArmed && !s.error[0] && s.cfg.max_s == 3);
  CHECK(!log_says_trouble());
  samp::in_block(g_in, kFrames, kStride);                 // (still no take: nothing fed)
  CHECK(samp::take_audio(&n, &ch) == ring0);
  samp::tick();                                           // the block is out: the longer take arms
  CHECK(!samp::arm_pending() && samp::wants_in());
  samp::status(&s);
  CHECK(s.state == samp::kArmed && !s.error[0] && s.cfg.max_s == 3);
  CHECK(log_has("samp: armed") && !log_says_trouble());
  samp::in_block(g_in, kFrames, kStride);
  CHECK(state() == samp::kRecording);
  samp::cancel();
  CHECK(state() == samp::kIdle);
  printf("test_samp_race: a feed in flight keeps its ring, the arm follows on the next tick PASS\n");
}

// ---- 2
static void seam_cancel() {
  samp::test_feed_seam = nullptr;
  samp::cancel();
}
static void test_cancel_sticks() {
  char err[64];
  samp::reset();
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  samp::test_feed_seam = seam_cancel;       // the first frame: the manual start's, armed -> recording
  samp::in_block(g_in, kFrames, kStride);
  CHECK(state() == samp::kIdle);            // (on the base: recording, the cancel lost)
  CHECK(!samp::poll());
  printf("test_samp_race: a cancel as the take starts stays PASS\n");
}

// ---- 3
static void test_threads() {
  samp::reset();
  std::atomic<bool> run{true};
  std::atomic<uint32_t> blocks{0};
  std::thread feeder([&] {
    while (run.load(std::memory_order_relaxed)) {
      samp::in_block(g_in, kFrames, kStride);
      blocks.fetch_add(1, std::memory_order_relaxed);
    }
  });
  const int kCycles = getenv("SAMP_RACE_CYCLES") ? atoi(getenv("SAMP_RACE_CYCLES")) : 3000;
  int armed = 0, retried = 0;
  uint32_t seed = 1;
  for (int i = 0; i < kCycles; ++i) {
    settings(1000 + (uint32_t)i * 10, i & 1 ? samp::kSrcTrack : samp::kSrcIn);   // each longer; mono / stereo
    char err[64] = "";
    CHECK(samp::arm(err, sizeof err) && !err[0]);   // never refused: idle here
    // the feeder held by the scheduler mid-block for 2 ms (a loaded machine): the ticks arm it. Each retry waits up
    // to 2 ms itself; 50 in a row with the block still in flight (a stall of 100 ms or more) fail the take: then the
    // request again. Bounded. (status() is not read here: its meter decay is a write the feeder races, by design.)
    if (samp::arm_pending()) ++retried;
    bool ok = false;
    for (int r = 0; r < 200 && !ok; ++r) {
      if (samp::arm_pending()) samp::tick(), std::this_thread::yield();
      else if (samp::wants_in()) ok = true;   // armed or recording
      else if (!samp::arm(err, sizeof err)) ok = strstr(err, "busy: a take") != nullptr;   // (it armed and is already past recording)
      else CHECK(!err[0]);   // (the retries had run out: asked again)
    }
    CHECK(ok);
    ++armed;
    seed = seed * 1664525u + 1013904223u;
    uint32_t b0 = blocks.load(std::memory_order_relaxed), want = (seed >> 24) & 7;   // 0..7 blocks into the take
    while (blocks.load(std::memory_order_relaxed) - b0 < want) std::this_thread::yield();
    if (i % 5 == 4) samp::stop();   // (armed: disarmed; recording: it ends in the producer's next frame, unless the cancel is first)
    samp::cancel();
  }
  run = false;
  feeder.join();
  samp::cancel();
  CHECK(state() == samp::kIdle);
  CHECK(armed == kCycles);
  char err[64];
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  samp::in_block(g_in, kFrames, kStride);
  CHECK(state() == samp::kRecording);
  samp::cancel();
  printf("test_samp_race: threads: %d takes armed (%d after a retry, %u blocks fed) PASS\n", armed, retried, blocks.load());
}

// ---- 4
static int g_seam_mode = 0;
static void seam_retry() {
  samp::test_feed_seam = nullptr;
  char err[64] = "";
  samp::cancel();
  if (g_seam_mode == 0) {   // a second arm while one waits is refused (as while a take is armed): the first one stays
    settings(3000);
    CHECK(samp::arm(err, sizeof err) && samp::arm_pending());
    settings(2000, samp::kSrcTrack);
    CHECK(!samp::arm(err, sizeof err) && strstr(err, "busy: a take is armed") && samp::arm_pending());
    settings(5000);   // (the settings change after the request: the take keeps the request's)
  } else if (g_seam_mode == 1) {   // cancel drops it
    settings(3000);
    CHECK(samp::arm(err, sizeof err) && samp::arm_pending());
    samp::cancel();
    CHECK(!samp::arm_pending());
  } else {   // the producer held through every retry
    settings(3000);
    CHECK(samp::arm(err, sizeof err) && samp::arm_pending());
    for (int i = 0; i < 49; ++i) samp::tick();
    CHECK(samp::arm_pending() && state() == samp::kArmed && !log_says_trouble());
    samp::tick();   // the 50th
    CHECK(!samp::arm_pending());
  }
}
static void test_retry() {
  char err[64];
  samp::Status s;
  // the settings as asked; a second arm while one waits is refused as busy, and the waiting one keeps its settings
  samp::reset();
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  g_seam_mode = 0, samp::test_feed_seam = seam_retry;
  log_clear();
  samp::in_block(g_in, kFrames, kStride);
  samp::status(&s);
  CHECK(s.state == samp::kArmed && s.cfg.src == samp::kSrcIn && s.cfg.max_s == 3);
  samp::tick();
  samp::status(&s);
  CHECK(!samp::arm_pending() && s.state == samp::kArmed && s.cfg.src == samp::kSrcIn && s.cfg.max_s == 3);
  CHECK(samp::config().max_s == 5 && !log_says_trouble());
  samp::cancel();
  // cancel drops a waiting arm: the tick arms nothing
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  g_seam_mode = 1, samp::test_feed_seam = seam_retry;
  samp::in_block(g_in, kFrames, kStride);
  samp::tick();
  CHECK(!samp::arm_pending() && state() == samp::kIdle && !samp::wants_in());
  // a refusal that is not a block in flight (a take armed) stays a refusal and is not tried again
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  CHECK(!samp::arm(err, sizeof err) && strstr(err, "busy: a take is armed") && !samp::arm_pending());
  samp::cancel();
  samp::tick();
  CHECK(state() == samp::kIdle && !samp::arm_pending());
  // the bound: 50 tries with the block still in flight: the take fails where the user sees it
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  g_seam_mode = 2, samp::test_feed_seam = seam_retry;
  log_clear();
  samp::in_block(g_in, kFrames, kStride);
  samp::status(&s);
  CHECK(s.state == samp::kFailed && strstr(s.error, "audio input stalled") && log_has("audio input stalled"));
  CHECK(samp::arm(err, sizeof err) && !samp::arm_pending() && state() == samp::kArmed);   // the producer out: it arms
  samp::cancel();
  // reset() after a failed take: idle with no error or last take shown (as a dropped waiting arm leaves it)
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  g_seam_mode = 2, samp::test_feed_seam = seam_retry;
  samp::in_block(g_in, kFrames, kStride);
  samp::status(&s);
  CHECK(s.state == samp::kFailed && s.error[0]);
  samp::reset();
  samp::status(&s);
  CHECK(s.state == samp::kIdle && !s.error[0] && !s.take[0] && !s.wav[0] && !s.row[0] && s.frames == 0 && s.slices == 0);
  printf("test_samp_race: the retry (settings as asked, cancel, no retry of busy, the bound), reset PASS\n");
}

// ---- 5
static bool g_drop_by_stop = false;
static int g_seam_runs = 0;
// A waiting arm (the caller's, made while the producer's block is still in flight) shown armed with nothing of the
// earlier take, then dropped by cancel or stop: idle, and the earlier take's name, WAV, row and error gone.
static void drop_and_check() {
  samp::Status s;
  samp::status(&s);
  CHECK(samp::arm_pending() && s.state == samp::kArmed && !s.error[0] && !s.take[0] && !s.wav[0] && !s.row[0]);
  if (g_drop_by_stop) samp::stop();
  else samp::cancel();
  samp::status(&s);
  CHECK(!samp::arm_pending() && s.state == samp::kIdle);
  CHECK(!s.error[0] && !s.take[0] && !s.wav[0] && !s.row[0] && s.slices == 0);
}
// After a failed take: the bound fails a waiting arm (the producer still held), a new arm waits on top of that failed
// take and is cancelled; then a fresh failure the same way, and that waiting arm stopped.
static void seam_after_failed() {
  samp::test_feed_seam = nullptr;
  ++g_seam_runs;
  char err[64] = "";
  samp::Status s;
  samp::cancel();
  for (int k = 0; k < 2; ++k) {
    settings(3000);
    CHECK(samp::arm(err, sizeof err) && samp::arm_pending());
    g_fail_seen = -1;
    host_set_log_sink(log_probe);
    for (int i = 0; i < 50; ++i) samp::tick();
    host_set_log_sink(log_sink);
    samp::status(&s);
    CHECK(!samp::arm_pending() && s.state == samp::kFailed && strstr(s.error, "audio input stalled"));
    // (status() read while the 50th tick failed the take: never idle in between; armed or failed)
    CHECK(g_fail_seen == samp::kArmed || g_fail_seen == samp::kFailed);
    CHECK(samp::arm(err, sizeof err) && !err[0]);   // (the block still in flight: it waits, on top of the failed take)
    g_drop_by_stop = k == 1;
    drop_and_check();
  }
}
// the card side's steps: the take written, its row listed
static void card_steps() {
  samp::poll();
  for (int i = 0; i < 64 && msamp::step(); ++i) {}
  for (int i = 0; i < 8 && pools::step(); ++i) {}
}
// After a take written: the recording take is stopped and a nested block (the outer one still in flight) captures it;
// poll writes it (done), tick lists it (its row); a new arm then waits on top of the done take and is dropped.
static void seam_after_done() {
  samp::test_feed_seam = nullptr;
  ++g_seam_runs;
  char err[64] = "";
  samp::Status s;
  samp::stop();                                // (recording: it ends in the next frame)
  samp::in_block(g_in, kFrames, kStride);
  CHECK(state() == samp::kCaptured);
  for (int i = 0; i < 100000 && state() != samp::kDone && state() != samp::kFailed; ++i) card_steps();
  samp::tick();                                // (the rescan: the take's row)
  for (int i = 0; i < 100; ++i) card_steps();
  samp::status(&s);
  CHECK(s.state == samp::kDone && s.take[0] && s.wav[0] && s.row[0] && !s.error[0]);
  CHECK(samp::arm(err, sizeof err) && !err[0]);   // (the outer block still in flight: it waits, on top of the done take)
  drop_and_check();
}
static void test_waiting_ends() {
  char err[64];
  samp::reset();
  settings(1000);
  CHECK(samp::arm(err, sizeof err));
  g_seam_runs = 0, samp::test_feed_seam = seam_after_failed;
  samp::in_block(g_in, kFrames, kStride);
  samp::tick();
  CHECK(g_seam_runs == 1 && state() == samp::kIdle && !samp::wants_in() && !samp::arm_pending());
  // a card (a folder) for the takes written
  char dir[] = "/tmp/core_samp_race_XXXXXX";
  CHECK(mkdtemp(dir));
  CHECK(system((std::string("mkdir -p '") + dir + "/Samples' '" + dir + "/MULTISAMPLE'").c_str()) == 0);
  setenv("CORE_MSAMP_RAM_MB", "64", 1);
  host_set_card(dir);
  CHECK(engine_begin());
  host_set_log_sink(log_sink);
  for (int i = 0; i < 4000 && msamp::step(); ++i) {}
  for (int k = 0; k < 2; ++k) {   // cancel, then stop
    samp::reset();
    settings(1000);
    CHECK(samp::arm(err, sizeof err));
    samp::in_block(g_in, kFrames, kStride);
    CHECK(state() == samp::kRecording);
    g_drop_by_stop = k == 1;
    g_seam_runs = 0, samp::test_feed_seam = seam_after_done;
    samp::in_block(g_in, kFrames, kStride);
    samp::tick();
    CHECK(g_seam_runs == 1 && state() == samp::kIdle && !samp::wants_in() && !samp::arm_pending());
  }
  system((std::string("rm -rf '") + dir + "'").c_str());
  printf("test_samp_race: a waiting arm after a failed or a written take, cancelled or stopped, leaves idle with "
         "nothing of that take; its failure never reads idle PASS\n");
}

int main() {
  host_set_log_sink(log_sink);
  for (int i = 0; i < kFrames; ++i) g_in[i * kStride + 10] = g_in[i * kStride + 11] = g_in[i * kStride + 2] = 0x20000000;
  test_ring_memory();   // (first: the ring is taken at the first arm)
  test_feed_in_flight();
  test_cancel_sticks();
  test_threads();
  test_retry();
  test_waiting_ends();
  printf("test_samp_race: ALL PASS\n");
  return 0;
}
