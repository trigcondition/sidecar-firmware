// core/tests/test_stereo_slot.cpp - a WAV put on the card while the engine runs (a web upload) and loaded into the
// SAMPLES pool is a slot with a file: the SAMPLER / DSP SAMPLE page has its waveform (not EMPTY SLOT) and the voice its
// stream. Reported for a 24-bit 48 kHz stereo WAV with JUNK and FLLR chunks before its data (data at 4096): the same
// file there at boot loads fine (the control), and so does a mono one; written after boot, either had no card index
// record (the index is built at boot), so its slot was empty until the next start. A float WAV written after boot
// stays empty, and its head is read once only.
#include <cstdlib>
#include <cstring>
#include <unistd.h>   // mkdtemp
#include <string>
#include <vector>

#include "check.h"
#include "core_port.h"   // host_fake_time
#include "engine.h"
#include "lib/pools.h"
#include "pool/pool.h"
#include "ui/extra.h"
#include "wav.h"

using namespace core;

static uint64_t g_us = 1000000;
static std::vector<std::string> g_log;
static void sink(const char* s, int n) { g_log.emplace_back(s, (size_t)n); }
static int logged(const char* what) {
  int n = 0;
  for (auto& l : g_log) n += l.find(what) != std::string::npos;
  return n;
}
static void pump(int n) {
  for (int i = 0; i < n; ++i) {
    idle_prepare();
    for (int k = 0; k < 4; ++k) idle_stream();
    g_us += 1000, host_fake_time(true, g_us);
  }
}
// the reported file's layout: RIFF, JUNK 28, fmt 16 (PCM), FLLR 4008, data at 4096
static void write_padded(const char* card_path, int frames, int ch, int bits, int fmt = 1) {
  std::vector<uint8_t> b = {'R', 'I', 'F', 'F'};
  const uint32_t len = (uint32_t)frames * ch * (bits / 8);
  put32(b, 4088 + len);
  b.insert(b.end(), {'W', 'A', 'V', 'E', 'J', 'U', 'N', 'K'});
  put32(b, 28);
  b.insert(b.end(), 28, 0);
  b.insert(b.end(), {'f', 'm', 't', ' '});
  put32(b, 16), put16(b, (uint16_t)fmt), put16(b, (uint16_t)ch), put32(b, 48000), put32(b, 48000u * ch * bits / 8);
  put16(b, (uint16_t)(ch * bits / 8)), put16(b, (uint16_t)bits);
  b.insert(b.end(), {'F', 'L', 'L', 'R'});
  put32(b, 4008);
  b.insert(b.end(), 4008, 0);
  b.insert(b.end(), {'d', 'a', 't', 'a'});
  put32(b, len);
  CHECK(b.size() == 4096);
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < ch; ++c) {
      int32_t s = (i * 7 + c * 1000) % 20000 - 10000;
      if (bits == 24) b.push_back(0);
      b.push_back((uint8_t)s), b.push_back((uint8_t)(s >> 8));
    }
  FILE* f = fopen(host_path(card_path).c_str(), "wb");
  CHECK(f && fwrite(b.data(), 1, b.size(), f) == b.size());
  fclose(f);
}
static void load(const char* path, int row) {
  int out = -1;
  CHECK(pools::set_file(pools::kSamples, pools::code(0, row), path, &out, pools::kConfirmed) == pools::kOk && out == pools::code(0, row));
  pump(4000);
}
// the slot as the page and the voice see it: a pool line with its file, the index's record, a waveform entry
static bool has_file(int slot, int ch, int bits) {
  int st = 0, pr = 0;
  card::FileRec r;
  return slot <= npool && pool[slot - 1].folder >= 0 && ui::wave_of_slot(slot, &st, &pr) != nullptr &&
         cards.file(pool[slot - 1].folder, pool[slot - 1].file, &r) && r.channels == ch && r.bits == bits && r.format == 1 &&
         r.data_offset == 4096 && r.rate == 48000 && r.data_len == 168235u * ch * (bits / 8);
}

int main() {
  char tmpl[] = "/tmp/core-stslot-XXXXXX";
  CHECK(mkdtemp(tmpl));
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  host_set_log_sink(sink);
  Fs fs;
  CHECK(fs.begin() && fs.mkdir("/Samples/S") && fs.mkdir("/.rytm/projects/SMP"));
  write_padded("/Samples/S/boot-st.wav", 168235, 2, 24);
  write_padded("/Samples/S/boot-mono.wav", 168235, 1, 24);
  FILE* f = fopen(host_path("/.rytm/project").c_str(), "wb");
  fputs("SMP", f);
  fclose(f);
  setenv("CORE_POOL_RAM_MB", "64", 1);
  setenv("CORE_SAMPLE_RAM_MB", "16", 1);
  CHECK(engine_begin() && card_ok && psram && engines);
  pump(3000);

  // the control: both files there at boot
  load("/Samples/S/boot-mono.wav", 1);
  load("/Samples/S/boot-st.wav", 2);
  CHECK(npool == 2 && has_file(1, 1, 24) && has_file(2, 2, 24));
  printf("stereo slot: a mono and a stereo WAV there at boot: both slots have their file\n");

  // written while the engine runs (an upload), then loaded: the stereo one, and a mono one
  write_padded("/Samples/S/late-st.wav", 168235, 2, 24);
  write_padded("/Samples/S/late-mono.wav", 168235, 1, 24);
  pump(6000);   // (the library takes them in)
  load("/Samples/S/late-st.wav", 3);
  CHECK(npool == 3 && has_file(3, 2, 24));   // was: folder -1, no waveform (EMPTY SLOT), no stream
  load("/Samples/S/late-mono.wav", 4);
  CHECK(npool == 4 && has_file(4, 1, 24));
  CHECK(has_file(1, 1, 24) && has_file(2, 2, 24));
  CHECK(logged("late-st.wav is new on the card: known now") == 1 && logged("late-mono.wav is new on the card: known now") == 1);
  printf("stereo slot: a stereo and a mono WAV written after boot: both slots have their file\n");

  // a float WAV written after boot: not played, its slot empty, its head read once
  write_padded("/Samples/S/late-float.wav", 168235, 2, 32, 3);
  pump(6000);
  int out = -1;
  int r = pools::set_file(pools::kSamples, pools::code(0, 5), "/Samples/S/late-float.wav", &out, pools::kConfirmed);
  pump(12000);
  if (r == pools::kOk) {
    CHECK(pool[4].folder < 0);
    CHECK(logged("late-float.wav is new on the card and not a WAV the engine plays") == 1);
  }
  CHECK(has_file(3, 2, 24) && has_file(4, 1, 24));
  printf("stereo slot: a float WAV written after boot stays an empty slot, read once (set_file: %s)\n", pools::result_text(r));

  CHECK(system((std::string("rm -rf '") + tmpl + "'").c_str()) == 0);
  printf("test_stereo_slot: PASS\n");
  return 0;
}
