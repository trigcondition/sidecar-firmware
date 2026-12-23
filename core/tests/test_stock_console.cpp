// core/tests/test_stock_console.cpp - the stock-layer voices' test entry (core/stock/stock_control.h) through the whole
// engine on the Mac: a 16-bit mono WAV in a SAMPLES pool row; "stock=trig:V:ROW..." asks for it in the sample RAM,
// plays it once it is there (its plane in render_voices = 2 x S of the same note on a voice of its own), pins the sample
// while it plays and lets go after; "stock=release", "stock=silence", "stock". The old report form's adapter drops the
// words' last bit, so a STA / END word from it can be a frame off: the reason the Rytm's reports must carry whole words.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>   // mkdtemp
#include <vector>

#include "check.h"
#include "core_port.h"   // host_fake_time
#include "engine.h"
#include "lib/library.h"
#include "lib/pools.h"
#include "pool/pcache.h"
#include "pool/pool.h"
#include "stock/stock_control.h"
#include "voices.h"
#include "wav.h"

using namespace core;
namespace core {
int ram_key(int slot, int* smp);   // voices.cpp
}

static uint64_t g_us = 1000000;
static void pump(int n) {
  for (int i = 0; i < n; ++i) {
    idle_prepare();
    for (int k = 0; k < 4; ++k) idle_stream();
    g_us += 1000, host_fake_time(true, g_us);
  }
}
static std::vector<int16_t> g_pcm;
static void tone_wav(const char* card_path, int frames) {
  std::vector<uint8_t> b = {'R', 'I', 'F', 'F'};
  put32(b, 36 + 2 * frames);
  b.insert(b.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
  put32(b, 16), put16(b, 1), put16(b, 1), put32(b, 48000), put32(b, 96000), put16(b, 2), put16(b, 16);
  b.insert(b.end(), {'d', 'a', 't', 'a'});
  put32(b, 2 * frames);
  g_pcm.resize(frames);
  for (int i = 0; i < frames; ++i) {
    g_pcm[i] = (int16_t)lrint(15000 * sin(2 * M_PI * 311.0 * i / 48000.0));
    b.push_back((uint8_t)g_pcm[i]), b.push_back((uint8_t)(g_pcm[i] >> 8));
  }
  FILE* f = fopen(host_path(card_path).c_str(), "wb");
  CHECK(f && fwrite(b.data(), 1, b.size(), f) == b.size());
  fclose(f);
}
static std::string cmd(const char* c) {
  char out[256];
  CHECK(stock::command(c, out, sizeof out));
  return out;
}

static void adapter_words() {
  CHECK(stock::word_of_report(64.0f) == 16384 && stock::word_of_report(0.0f) == 0);
  CHECK(stock::word_of_report(127.9921875f) == 32766);
  for (int k = 0; k < 128 * 128; ++k) {
    uint16_t w = stock::word_of_report(k / 128.0f);
    CHECK((w & 1) == 0 && w == (uint16_t)(2 * k));
  }
  // the frame error it can cause: STA word 1 (a 1/256 step) on a 60000-frame sample is 1.95 frames that the old form
  // cannot say
  CHECK(stock::frame_of(1, 60000) == 1 && stock::frame_of(stock::word_of_report(1 / 256.0f), 60000) != 1);
  printf("stock console: the old report form drops the last bit (a STA / END frame or two on a long sample)\n");
}

int main() {
  adapter_words();
  char tmpl[] = "/tmp/core-stockcon-XXXXXX";
  CHECK(mkdtemp(tmpl));
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  Fs fs;
  CHECK(fs.begin() && fs.mkdir("/Samples/S") && fs.mkdir("/.rytm/projects/STK"));
  tone_wav("/Samples/S/tone.wav", 24000);
  std::vector<int16_t> first = g_pcm;
  tone_wav("/Samples/S/tone2.wav", 20000);
  g_pcm = first;
  FILE* f = fopen(host_path("/.rytm/project").c_str(), "wb");
  fputs("STK", f);
  fclose(f);
  setenv("CORE_POOL_RAM_MB", "64", 1);
  setenv("CORE_SAMPLE_RAM_MB", "16", 1);
  hooks.to_rytm = [](const uint8_t*, int) {};
  CHECK(engine_begin() && card_ok && psram);
  pump(3000);
  int out = -1;
  CHECK(pools::set_file(pools::kSamples, pools::code(0, 1), "/Samples/S/tone.wav", &out, pools::kConfirmed) == pools::kOk);
  pump(2000);
  CHECK(npool >= 1);
  // the first trig may find the row still loading: it asks for it, and plays on a later try
  std::string r = cmd("stock=trig:3:1");
  for (int i = 0; i < 50 && r.find("not in RAM") != std::string::npos; ++i) pump(200), r = cmd("stock=trig:3:1");
  CHECK(r == "stock: trig voice 3 row 1");
  int smp, fk = ram_key(1, &smp);
  CHECK(fk != -1);
  // the plane through render_voices against the same note on a voice of its own
  stock::Voice ref;
  stock::Sample s;
  s.pcm = g_pcm.data(), s.frames = (uint32_t)g_pcm.size();
  ref.trig(s, stock::Words(), 36);
  static int16_t ring[kBlock][kVoices];
  static int32_t plane[kBlock][kVoices];
  uint64_t mach[kMachines] = {0};
  double o[kBlock];
  int sounding = 0;
  for (int b = 0; b < 600; ++b) {
    render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
    ref.render(o, kBlock);
    for (int k = 0; k < kBlock; ++k) {
      CHECK(std::fabs(plane[k][3] - 2.0 * o[k]) <= 0.5);
      sounding += plane[k][3] != 0;
    }
  }
  CHECK(sounding > 6000);
  CHECK(cmd("stock").find("voices - - - P") == 0 + 7);
  // the sample stays pinned while it plays; the note's end lets it go at the next control pass
  CHECK(!stock::sv[3].done());
  for (int b = 0; b < 3000 && !stock::sv[3].idle(); ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(stock::sv[3].idle() && stock::sv[3].done());
  pump(1);
  CHECK(!stock::sv[3].done());   // (control_pass unpinned it)
  // release: one stock block to 0
  CHECK(cmd("stock=trig:5:1:76").find("trig voice 5") != std::string::npos);
  for (int b = 0; b < 100; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(!stock::sv[5].idle());
  cmd("stock=release:5");
  for (int b = 0; b < 6; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(stock::sv[5].idle());
  // silence: every stock voice ramps out in 5 ms
  cmd("stock=trig:1:1:64:64:0:0:120:127");   // looping
  for (int b = 0; b < 100; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(!stock::sv[1].idle());
  cmd("stock=silence");
  for (int b = 0; b < 21; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(stock::sv[1].idle());
  for (int k = 0; k < kBlock; ++k) CHECK(plane[k][1] == 0);
  // a retrig keeps the old note's sample pinned until its fade block has played (the block reads it), then lets it go
  CHECK(pools::set_file(pools::kSamples, pools::code(0, 2), "/Samples/S/tone2.wav", &out, pools::kConfirmed) == pools::kOk);
  pump(2000);
  auto pins_of = [](const char* path) {
    lib::Ref rf;
    lib::ref_for_path(path, &rf);
    int e = pcache::find(rf, pcache::kWhole);
    pcache::Info in;
    return e >= 0 && pcache::get(e, &in) ? pcache::pins(in.blk) : -1;
  };
  CHECK(cmd("stock=trig:4:1:64:64:0:0:120:127").find("trig voice 4") != std::string::npos);   // a loop on tone
  for (int b = 0; b < 50; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(pins_of("/Samples/S/tone.wav") == 1);
  r = cmd("stock=trig:4:2");
  for (int i = 0; i < 50 && r.find("not in RAM") != std::string::npos; ++i) pump(200), r = cmd("stock=trig:4:2");
  CHECK(r == "stock: trig voice 4 row 2");
  pump(1);   // a control pass before the fade block: the old pin holds
  CHECK(pins_of("/Samples/S/tone.wav") == 1 && pins_of("/Samples/S/tone2.wav") == 1);
  for (int b = 0; b < 6; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);   // the fade block, the new note
  pump(1);
  CHECK(pins_of("/Samples/S/tone.wav") == 0 && pins_of("/Samples/S/tone2.wav") == 1);
  // panic (CC 120's path) reaches the stock voices: the loop ramps out
  CHECK(!stock::sv[4].idle());
  char pa[64];
  CHECK(panic_command("panic", pa, sizeof pa));
  for (int b = 0; b < 21; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  CHECK(stock::sv[4].idle());
  pump(1);
  CHECK(pins_of("/Samples/S/tone2.wav") == 0);
  auto blocks = [&](int n) {
    for (int b = 0; b < n; ++b) render_voices(ring, kBlock, 0, 0, kVoices, mach, nullptr, nullptr, plane);
  };
  // a retrig with the same sample takes no second pin (the note's pin carries on)
  CHECK(cmd("stock=trig:6:1:64:64:0:0:120:127").find("trig voice 6") != std::string::npos);
  blocks(20);
  CHECK(cmd("stock=trig:6:1:64:64:0:0:120:127").find("trig voice 6") != std::string::npos);
  CHECK(pins_of("/Samples/S/tone.wav") == 1);
  blocks(20);
  pump(1);
  CHECK(pins_of("/Samples/S/tone.wav") == 1 && !stock::sv[6].idle());
  // a quick second retrig, the first one's old pin not yet let go (no control pass between): the sounding note's
  // sample stays pinned for its own fade block
  CHECK(cmd("stock=trig:6:2:64:64:0:0:120:127").find("trig voice 6") != std::string::npos);   // tone -> tone2
  blocks(6);   // tone's fade block played, tone2 sounding; no control pass
  CHECK(cmd("stock=trig:6:1:64:64:0:0:120:127").find("trig voice 6") != std::string::npos);   // tone2 -> tone
  CHECK(pins_of("/Samples/S/tone2.wav") == 1);   // tone2's fade block is still to come
  blocks(6);
  pump(1);
  CHECK(pins_of("/Samples/S/tone2.wav") == 0 && pins_of("/Samples/S/tone.wav") == 1);
  cmd("stock=silence");
  blocks(25);
  pump(1);
  CHECK(pins_of("/Samples/S/tone.wav") == 0);
  // a release before the note started lets its pin go at the next control pass
  CHECK(cmd("stock=trig:7:2").find("trig voice 7") != std::string::npos);
  cmd("stock=release:7");
  pump(1);
  CHECK(stock::sv[7].idle() && pins_of("/Samples/S/tone2.wav") == 0);
  // the pin table holds the worst case (each voice: DSP SAMPLE, a user machine's sample, a stock note and a retrig's old
  // note) and counts a full table, never silently
  {
    int smp2, f2 = ram_key(2, &smp2);
    const uint32_t full0 = psram->pin_full();
    for (int i = 0; i < 4 * kVoices; ++i) psram->pin(f2, smp2);
    CHECK(pins_of("/Samples/S/tone2.wav") == 4 * kVoices && psram->pin_full() == full0);
    psram->pin(f2, smp2);
    CHECK(pins_of("/Samples/S/tone2.wav") == 4 * kVoices && psram->pin_full() == full0 + 1);
    for (int i = 0; i < 4 * kVoices; ++i) psram->unpin(f2, smp2);
    CHECK(pins_of("/Samples/S/tone2.wav") == 0);
    CHECK(cmd("stock").find("1 pins refused") != std::string::npos);
  }
  CHECK(cmd("stock=trig:9:1").find("trig:V:ROW") != std::string::npos);   // no such voice: the usage
  CHECK(cmd("stock=trig:2:40").find("not in RAM") != std::string::npos);   // no such row
  char x[64];
  CHECK(!stock::command("stockx", x, sizeof x));
  printf("test_stock_console: OK\n");
  return 0;
}
