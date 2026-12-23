// core/tests/test_card_wait.cpp - the control core never waits for the card while a sampler voice plays (0.6.0, the owner's
// Pi 4, 2026-12-23: 273 underrun frames, "slowest step streams, card here 6917 us", the SAMPLES pool filled while an LFO
// stepped a SAMPLER track through its slots). Two cores by turns on a fake clock: the control core's pass every 250 us (a
// trig, the three idle steps, a block), the card core one request at a time, 8 ms each, FatFs's lock held all through
// (host_card_hold: a file call on the control core waits). The pool fills meanwhile, empty slots among the trigs, a slot
// given another file while its first loads. Then the card core away for 300 ms with a stream playing: silence in that
// voice, never a wait, and the sample goes on where it was.
// The stream plays the slot's own file, an empty slot nothing. A trig whose sample comes too late is dropped, the next one
// plays; a cold LOOP whose gate closed before it started stays silent; the silence of a dry stream is counted and logged.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>

#include "check.h"
#include "engine.h"
#include "lib/pools.h"
#include "machines.h"
#include "msamp/cardq.h"
#include "pool/pool.h"
#include "voices.h"
#include "wg_util.h"

using namespace core;
static constexpr int kV = 1;
static constexpr int kFiles = 21, kPooled = 11;
static constexpr uint32_t kPassUs = 250, kCardUs = 8000;
static void out(const uint8_t*, int) {}
static std::vector<std::string> g_log;
static void lg(const char* l, int n) { g_log.emplace_back(l, (size_t)n); }
static int logged(const char* what) {   // the lines with it so far
  int k = 0;
  for (const std::string& l : g_log) k += l.find(what) != std::string::npos;
  return k;
}

// ---- the two cores
static uint64_t g_us = 1000000, g_card_free = 0;
static bool g_away = false;            // the card core does something else (the volume held)
static uint32_t g_longest = 0;         // the control core's longest pass on the fake clock
static int16_t ring[kBlock * 64][kVoices];
static int g_w = 0;
static float g_peak = 0;               // the voice's, since cleared
static std::vector<int16_t> g_rec;
static bool g_recording = false;

static void pass(const std::vector<uint8_t>* m = nullptr) {
  if (!g_away && g_us >= g_card_free) {   // its request ends (the next begins)
    host_card_core(0);
    if (cardq::service()) g_card_free = g_us + kCardUs;
    host_card_core(3);
  }
  host_fake_time(true, g_us);
  uint32_t t0 = now_us();
  if (m) engine_sysex(m->data(), (int)m->size());
  if (!idle_prepare() && !idle_save()) idle_stream();
  uint32_t took = now_us() - t0;       // (the fake clock goes on in a wait only)
  if (took > g_longest) g_longest = took;
  g_us += took;
  uint64_t mach[kMachines] = {0};
  render_voices(ring, kBlock * 64, g_w, 0, kVoices, mach);
  for (int i = 0; i < kBlock; ++i) {
    int16_t s = ring[(g_w + i) % (kBlock * 64)][kV];
    if (fabsf((float)s) > g_peak) g_peak = fabsf((float)s);
    if (g_recording) g_rec.push_back(s);
  }
  g_w = (g_w + kBlock) % (kBlock * 64);
  g_us += kPassUs;
}
static void run_ms(int ms) { for (int i = 0; i < ms * 4; ++i) pass(); }

// ---- the Rytm's messages
static std::vector<uint8_t> msg(std::vector<uint8_t> body) {
  std::vector<uint8_t> m = {0xf0, 0x7d, 0x52, 0x54};
  m.insert(m.end(), body.begin(), body.end());
  m.push_back(0xf7);
  return m;
}
static std::vector<uint8_t> trig(int slot, int play = 0) {   // SAMPLER, SMP the pool slot, PLAY (0 FWD)
  std::vector<uint8_t> b = {0x04, (uint8_t)(kDspSample | kV), 60, 100};
  int p[16] = {0, 64, 64, 64, 64, 64, 64, 100, 64, 64, slot, play, 0, 120, 0, 100};
  for (int k = 0; k < 16; ++k) b.push_back((uint8_t)p[k]), b.push_back(0);
  b.push_back(kSmplTag >> 7), b.push_back(kSmplTag & 127);   // (the sound tag: SAMPLER)
  return msg(b);
}
static int g_folder = -1;
static void put(int slot, int file) {   // the pool's next free slot (0), or that one
  uint8_t fh = (uint8_t)(g_folder >> 7), fl = (uint8_t)(g_folder & 127);
  auto m = slot ? msg({0x12, (uint8_t)slot, fh, fl, 0, (uint8_t)file}) : msg({0x0F, fh, fl, 0, (uint8_t)file});
  pass(&m);
}
// what the stream plays is the slot's file (an empty slot, or past the pool: nothing)
static int g_wrong = 0;
static void right_file(int slot) {
  if (!streams[kV].playing()) return;
  const char* p = slot <= npool ? pool[slot - 1].path : "";
  const char* b = strrchr(p, '/');
  if (strcmp(streams[kV].name(), b ? b + 1 : p) && !g_wrong++) printf("slot %d played %s, not %s\n", slot, streams[kV].name(), p[0] ? p : "nothing");
}
static void no_waits(const char* where) {
  const char* what = "";
  uint32_t n = host_card_waits(&what);
  if (n) printf("%s: %u file calls on the control core waited for the card, the first: %s; the longest pass %u us\n", where, n, what, g_longest);
  CHECK(n == 0);
  CHECK(g_longest == 0);
}

int main() {
  setenv("CORE_SAMPLE_RAM_MB", "64", 1);
  char tmpl[] = "/tmp/core-cardwait-XXXXXX";
  CHECK(mkdtemp(tmpl));
  host_set_card(tmpl);
  host_set_log_sink(lg);
  Fs fs;
  CHECK(fs.begin() && fs.mkdir("/Samples") && fs.mkdir("/Samples/S"));
  std::string card = tmpl;
  // 4 s each, a level of its own and a slow ramp in it (a jump or another file's data shows)
  for (int f = 0; f < kFiles; ++f) {
    char nm[32];
    snprintf(nm, sizeof nm, "/Samples/S/f%02d.wav", f);
    wg::write_file(card + nm, wg::wav_bytes(4 * 48000, 1, 16, 48000, 1, "", [f](int i, int) { return 0.03f * (f + 1) + 0.04f * (float)i / 192000.0f; }));
  }
  hooks.to_rytm = out;
  CHECK(engine_begin() && psram);
  host_fake_time(true, g_us);
  cardq::reset();
  cardq::set_worker(true);
  set_project((const uint8_t*)"PROJ\xf7", 5);
  run_ms(4000);
  CHECK(pools::ready());
  for (int k = 0; k < cards.folders(); ++k)
    if (!strcmp(cards.folder(k).name, "S")) g_folder = k;
  CHECK(g_folder >= 0);
  put(0, 0), put(0, 1);
  run_ms(1000);
  CHECK(npool == 2);

  // ---- the pool fills while the voice steps through its slots, 125 ms a step; slots past the pool among them
  host_card_hold(kCardUs);
  g_longest = 0;
  static const int kSteps[] = {1, 14, 2, 15, 3, 4, 13, 5, 16, 2, 6, 7, 14, 8, 9, 15, 10};
  int added = 2, step = 0;
  g_peak = 0;
  for (int bar = 0; bar < 6; ++bar)
    for (int s : kSteps) {
      auto m = trig(s);
      pass(&m);
      run_ms(40);
      right_file(s);
      if (step % 5 == 2 && added < kPooled) put(0, added++);
      if (step == 40) put(3, kPooled);   // a slot given another file while it is in use
      run_ms(84);
      if (step != 40 || s != 3) right_file(s);
      ++step;
    }
  CHECK(npool >= 10 && g_peak > 0);
  no_waits("the pool filled while a SAMPLER voice played");
  CHECK(!g_wrong);

  // ---- a cold sample streams from the card, then core 0 is away for 300 ms (a long write): the voice silent, no wait
  auto cold = [](int file) {
    put(1, file);
    run_ms(60);
    auto m = trig(1);
    pass(&m);
    for (int i = 0; i < 4000 && !streams[kV].playing(); ++i) pass();
    CHECK(streams[kV].playing());
  };
  cold(13);
  run_ms(1100);   // (a line before this one out)
  uint32_t u0 = streams[kV].underruns(), s0 = stream_silent;
  g_log.clear();
  g_away = true;
  run_ms(300);
  CHECK(streams[kV].playing() && streams[kV].underruns() > u0);
  g_away = false;
  run_ms(60);
  uint32_t u1 = streams[kV].underruns();
  g_peak = 0;
  run_ms(60);
  CHECK(streams[kV].playing() && streams[kV].underruns() == u1 && g_peak > 0);   // on where it was
  right_file(1);
  CHECK(!g_wrong);
  no_waits("core 0 away for 300 ms");
  // its silence: counted, one line a second at most, none once it plays
  run_ms(1000);
  CHECK(logged("stream silent:") == 1);
  CHECK(stream_silent - s0 == u1 - u0);
  char want[64];
  snprintf(want, sizeof want, "V%d slot 1 %u ms", kV, (unsigned)((u1 - u0 + 47) / 48));
  CHECK(logged(want) == 1);
  run_ms(3000);
  CHECK(logged("stream silent:") == 1);

  // ---- the card fails under a playing stream (pulled), then the slot is emptied by a trig past the pool: no wait
  cold(14);
  host_fail_read("/Samples/S/f14.wav", 0, true);
  run_ms(500);
  { auto m = trig(100); pass(&m); }
  run_ms(200);
  CHECK(!streams[kV].playing());
  host_fail_read(nullptr, 0, false);
  no_waits("the card pulled under a stream");

  // ---- another project while it plays
  cold(15);
  CHECK(streams[kV].playing());
  project_switch("NEXT");   // (what the Rytm's new name leads to, once its question is answered)
  run_ms(3000);
  CHECK(!strcmp(project, "NEXT") && npool == 0);
  no_waits("a project change under a stream");
  // ---- a trig waits for its sample for so long only
  run_ms(1000);
  auto at = [](int slot, int play) { auto m = trig(slot, play); pass(&m); };
  put(1, 16), put(2, 17), put(3, 18), put(4, 19);
  run_ms(20);
  uint32_t l0 = trig_late;
  g_away = true;    // a card's own pause (137 ms at most measured) and some: a first play still sounds
  at(1, 0);
  run_ms(200);
  g_away = false;
  run_ms(60);
  CHECK(streams[kV].playing() && trig_late == l0);
  right_file(1);
  at(100, 0);
  run_ms(50);
  g_away = true;    // away for 750 ms: silent, not a note 750 ms late
  at(2, 0);
  CHECK(trig_pending[kV]);
  run_ms(750);
  CHECK(!trig_pending[kV] && trig_late == l0 + 1);
  g_away = false;
  g_peak = 0;
  run_ms(60);
  CHECK(!streams[kV].playing() && g_peak == 0 && !prep_pending[kV]);   // its card work ended, nothing left waiting
  at(2, 0);         // the next trig plays
  run_ms(20);
  CHECK((streams[kV].playing() || from_ram[kV]) && g_peak > 0 && trig_late == l0 + 1);
  right_file(2);
  at(100, 0);
  run_ms(50);
  g_away = true;    // retrigs while it waits: the newest one's age counts
  at(3, 0);
  run_ms(150);
  at(3, 0);
  run_ms(150);
  CHECK(trig_pending[kV]);
  g_away = false;
  run_ms(60);
  CHECK(streams[kV].playing() && trig_late == l0 + 1);
  right_file(3);
  at(100, 0);
  run_ms(50);
  // ---- a cold LOOP (FLP), its gate closed before it could start: nothing starts afterwards; a one-shot still does
  g_away = true;
  at(4, 32);
  CHECK(dsp_mode(v[kV]) == rytm::SampleModes::kLoop && trig_pending[kV]);
  run_ms(100);
  voice_note_off(kV);
  run_ms(50);
  g_away = false;
  g_peak = 0;
  run_ms(300);
  CHECK(!streams[kV].playing() && g_peak == 0);
  at(4, 32);
  run_ms(20);
  CHECK((streams[kV].playing() || from_ram[kV]) && g_peak > 0);
  put(5, 20);
  run_ms(20);
  g_away = true;
  at(5, 0);
  run_ms(50);
  voice_note_off(kV);
  g_away = false;
  run_ms(60);
  CHECK(streams[kV].playing());
  CHECK(!g_wrong);
  no_waits("trigs that wait");
  host_card_hold(0);

  printf("test_card_wait: PASS\n");
  return 0;
}
