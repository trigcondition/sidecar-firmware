// core/tests/test_stereo_slot.cpp - a WAV put on the card while the engine runs is a slot with a file: the SAMPLER / DSP
// SAMPLE page has its waveform (not EMPTY SLOT) and the voice plays it. Reported for a 24-bit 48 kHz stereo WAV with
// JUNK and FLLR chunks before its data (data at 4096), dropped on the web page's Files card (to /Samples/Inbox, the
// folder made by that upload) and taken into the SAMPLES pool. The card index is built at boot, so the file had no
// record: its slot was empty until the next start, stereo or mono alike. Covered:
// - the same files there at boot (the control): both slots have their file;
// - the safety net: a stereo and a mono WAV that appear with no word from a writer, set into rows: learned on use;
// - a float WAV that appears: stays an empty slot, its head read once;
// - the upload: /Samples/Inbox made after boot, the file written and reported (lib::touched, as the web's upload
//   does), taken into the pool at once (pools::add_take, the web's pool=smp:take): the file is in the index before
//   any row uses it, the slot resolves, and a SAMPLER voice on it sounds.
// - also: two refused files and one gone are each read once; a boot-indexed file written again keeps one
//   entry; a learned file written again plays its new content (the line's file and the pool RAM's copy let go); a name
//   of 40 characters or more is refused with its own reason; a folder made after boot is in the Rytm's folder listing
//   and never taken for a preset folder; a full ring is said.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unistd.h>   // mkdtemp
#include <string>
#include <vector>

#include "check.h"
#include "core_port.h"   // host_fake_time
#include "engine.h"
#include "lib/library.h"
#include "lib/pools.h"
#include "machines.h"
#include "pool/pool.h"
#include "ui/extra.h"
#include "voices.h"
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
static void write_padded(const char* card_path, int frames, int ch, int bits, int fmt = 1, int amp = 10000) {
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
      int32_t s = ((i * 7 + c * 1000) % 20000 - 10000) * amp / 10000;
      if (bits == 8) { b.push_back((uint8_t)(s >> 8)); continue; }
      if (bits >= 24) b.push_back(0);
      if (bits == 32) b.push_back(0);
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
static bool has_file(int slot, int ch, int bits, uint32_t frames = 168235) {
  int st = 0, pr = 0;
  card::FileRec r;
  return slot <= npool && pool[slot - 1].folder >= 0 && ui::wave_of_slot(slot, &st, &pr) != nullptr &&
         cards.file(pool[slot - 1].folder, pool[slot - 1].file, &r) && r.channels == ch && r.bits == bits && r.format == 1 &&
         r.data_offset == 4096 && r.rate == 48000 && r.data_len == frames * ch * (bits / 8);
}

static std::vector<std::vector<uint8_t>> g_tx;
static void tx(const uint8_t* m, int n) { g_tx.emplace_back(m, m + n); }
static bool sent_name(const char* name) {   // a message to the Rytm that carries the name
  for (auto& m : g_tx)
    if (std::search(m.begin(), m.end(), name, name + strlen(name)) != m.end()) return true;
  return false;
}
// a SAMPLER voice (voice 0) on SMP = slot, trigged: the largest sample of its next `frames`
static int16_t ring[kBlock][kVoices];
static int play_peak(int slot, int frames) {
  const float P[16] = {0, 64, 64, 64, 0, 64, 64, 100, 64, 64, (float)slot, 0, 0, 120, 0, 100};
  auto send = [&](int cmd) {
    std::vector<uint8_t> m = {0xf0, 0x7d, 0x52, 0x54, (uint8_t)cmd, (uint8_t)(kDspSample | 0)};
    if (cmd == 0x04) m.push_back(60), m.push_back(100);
    for (float x : P) m.push_back((uint8_t)(int)x), m.push_back(0);
    m.push_back((uint8_t)(kSmplTag >> 7 & 0x7f)), m.push_back((uint8_t)(kSmplTag & 0x7f));
    m.push_back(0xf7);
    engine_sysex(m.data(), (int)m.size());
  };
  send(0x03);
  pump(200);
  send(0x04);
  pump(200);
  int peak = 0;
  uint64_t mach[kMachines] = {0};
  for (int b = 0; b < frames / kBlock; ++b) {
    idle_prepare(), idle_stream();
    render_voices(ring, kBlock, 0, 0, kVoices, mach);
    for (int i = 0; i < kBlock; ++i) peak = std::max(peak, std::abs((int)ring[i][0]));
  }
  return peak;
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
  CHECK(logged("late-st.wav is new on the card: in the index") == 1 && logged("late-mono.wav is new on the card: in the index") == 1);
  printf("stereo slot: a stereo and a mono WAV written after boot: both slots have their file\n");

  // a float WAV written after boot: not played, its slot empty, its head read once
  write_padded("/Samples/S/late-float.wav", 168235, 2, 32, 3);
  pump(6000);
  int out = -1;
  int r = pools::set_file(pools::kSamples, pools::code(0, 5), "/Samples/S/late-float.wav", &out, pools::kConfirmed);
  pump(12000);
  if (r == pools::kOk) {
    CHECK(pool[4].folder < 0);
    CHECK(logged("late-float.wav is not a WAV the engine plays") == 1);
  }
  CHECK(has_file(3, 2, 24) && has_file(4, 1, 24));
  printf("stereo slot: a float WAV written after boot stays an empty slot, read once (set_file: %s)\n", pools::result_text(r));

  // the upload: the Files card's drop writes /Samples/Inbox/<name> (the folder made when missing), reports it, and takes
  // it into the pool at once
  CHECK(fs.mkdir("/Samples/Inbox"));
  write_padded("/Samples/Inbox/drop.wav", 168235, 2, 24);
  lib::touched("/Samples/Inbox/drop.wav", nullptr, 0);
  pump(50);   // (a few idle passes: the head's read on the card core)
  int fo = -1, fi = -1;
  CHECK(find_path("Inbox/drop.wav", &fo, &fi));   // in the index before any row is on it
  CHECK(logged("/Samples/Inbox/drop.wav is new on the card: in the index") == 1);
  out = -1;
  CHECK(pools::add_take(pools::kSamples, "/Samples/Inbox/drop.wav", &out) == pools::kOk && out > 0);
  pump(4000);
  const int slot = pools::bank_of(out) * 127 + pools::row_of(out);
  CHECK(slot >= 1 && slot <= npool && has_file(slot, 2, 24) && pool[slot - 1].folder == fo);
  CHECK(logged("/Samples/Inbox/drop.wav is new on the card: in the index") == 1);   // (once: not read again on use)
  CHECK(play_peak(slot, 4800) > 500);
  CHECK(play_peak(2, 4800) > 500);     // (the control: the stereo file there at boot)
  printf("stereo slot: an upload to a new /Samples/Inbox, taken into the pool at once: in the index, the slot has its file, it sounds\n");

  // ---- files not to read twice, files written again, long names, the folder listing, a full ring
  // (1) files not to read twice: two rows the parse refuses and a row whose file is gone are each read once, however
  // many passes follow (one remembered path made the two refused ones take turns for ever, and a gone file was read
  // again every pass)
  {
    write_padded("/Samples/S/bad-float.wav", 2000, 2, 32, 3);
    write_padded("/Samples/S/bad-8bit.wav", 2000, 1, 8);
    write_padded("/Samples/S/gone.wav", 2000, 1, 16);
    pump(6000);
    const uint32_t r0 = pool_learn_reads();
    int o = -1;
    CHECK(pools::set_file(pools::kSamples, pools::code(1, 1), "/Samples/S/bad-float.wav", &o, pools::kConfirmed) == pools::kOk);
    CHECK(pools::set_file(pools::kSamples, pools::code(1, 2), "/Samples/S/bad-8bit.wav", &o, pools::kConfirmed) == pools::kOk);
    CHECK(pools::set_file(pools::kSamples, pools::code(1, 3), "/Samples/S/gone.wav", &o, pools::kConfirmed) == pools::kOk);
    CHECK(fs.remove("/Samples/S/gone.wav"));   // (before a pass: the library still has it, the card does not)
    pump(9000);   // (9 s)
    CHECK(logged("bad-float.wav is not a WAV the engine plays") == 1 && logged("bad-8bit.wav is not a WAV the engine plays") == 1);
    CHECK(logged("gone.wav is not on the card") == 1);
    CHECK(pool_learn_reads() - r0 == 3);
    CHECK(pool[127 + 0].folder < 0 && pool[127 + 1].folder < 0 && pool[127 + 2].folder < 0);
    // the gone one is looked for again every 10 s (it may come back with no word from a writer), the refused never;
    // its line in the log stays the one
    pump(25000);
    const uint32_t more = pool_learn_reads() - r0 - 3;
    CHECK(more >= 2 && more <= 3 && logged("gone.wav is not on the card") == 1);
    printf("stereo slot: two refused files read once; a gone one looked for every 10 s, said once\n");
    // ... and when it is back, with no report: found at the next look
    write_padded("/Samples/S/gone.wav", 2000, 1, 16);
    pump(11000);
    CHECK(pool[127 + 2].folder >= 0 && logged("gone.wav is new on the card: in the index") == 1);
    // a file renamed into place after its row was refused (the web's rename: lib::moved): resolved at once
    write_padded("/Samples/S/later.wav", 2000, 1, 16);
    pump(6000);
    CHECK(pools::set_file(pools::kSamples, pools::code(1, 5), "/Samples/S/later.wav", &o, pools::kConfirmed) == pools::kOk);
    CHECK(fs.rename("/Samples/S/later.wav", "/Samples/S/later.tmp"));   // (not there when its row is looked at)
    pump(500);
    CHECK(pool[127 + 4].folder < 0 && logged("later.wav is not on the card") == 1);
    CHECK(fs.rename("/Samples/S/later.tmp", "/Samples/S/later.wav"));
    lib::moved("/Samples/S/later.tmp", "/Samples/S/later.wav");
    pump(500);   // (well inside the 10 s of the slow look)
    CHECK(pool[127 + 4].folder >= 0 && logged("later.wav is new on the card: in the index") == 1);
    printf("stereo slot: a file back with no report is found at the next look; a file renamed into place at once\n");
  }
  // (2) a file of the boot's index written again under its name: its record replaced in place, the folder lists it once
  {
    int f1 = pool[0].folder, i1 = pool[0].file;
    const int n0 = cards.files_in(f1);
    write_padded("/Samples/S/boot-mono.wav", 5000, 2, 24);   // stereo now, shorter
    lib::touched("/Samples/S/boot-mono.wav", nullptr, 0);
    pump(400);
    CHECK(cards.files_in(f1) == n0);
    CHECK(pool[0].folder == f1 && pool[0].file == i1 && has_file(1, 2, 24, 5000));
    printf("stereo slot: a boot-indexed file written again: one entry, its new header\n");
  }
  // (2b) the card's names are case-blind: a record written again under another case is the same entry, found by either
  {
    int f1 = pool[1].folder, i1 = pool[1].file;   // boot-st.wav
    const int n0 = cards.files_in(f1);
    card::FileRec r;
    CHECK(cards.file(f1, i1, &r));
    snprintf(r.name, sizeof r.name, "BOOT-ST.WAV");
    CHECK(cards.add_file(f1, r) == i1 && cards.files_in(f1) == n0);
    int fa = -1, ia = -1, fb = -1, ib = -1;
    CHECK(find_path("S/boot-st.wav", &fa, &ia) && fa == f1 && ia == i1);
    CHECK(find_path("S/BOOT-ST.WAV", &fb, &ib) && fb == f1 && ib == i1);
    printf("stereo slot: a name written again in another case: one entry, found by either\n");
  }
  // (3) a learned file written again: the line on it lets go of its open file and old header
  {
    CHECK(pool_open[slot - 1] && pool_recs[slot - 1].channels == 2);   // (it played above)
    const int loud = play_peak(slot, 2400);
    write_padded("/Samples/Inbox/drop.wav", 6000, 1, 16, 1, 1000);   // (a tenth as loud: told apart by ear)
    lib::touched("/Samples/Inbox/drop.wav", nullptr, 0);
    pump(400);
    CHECK(has_file(slot, 1, 16, 6000));
    const int quiet = play_peak(slot, 2400);
    CHECK(loud > 1500 && quiet > 100 && quiet < loud / 4);   // (the new file's level: not the old copy from the pool RAM)
    CHECK(pool_open[slot - 1] && pool_recs[slot - 1].channels == 1 && pool_recs[slot - 1].bits == 16);
    printf("stereo slot: a learned file written again: the slot plays the new file\n");
  }
  // (4) a name of 40 characters or more: said as that, once (the card index keeps 39; a file there at boot is the same)
  {
    const char* lp = "/Samples/Inbox/a-very-long-sample-name-of-more-than-forty-characters.wav";
    write_padded(lp, 2000, 2, 24);
    lib::touched(lp, nullptr, 0);
    pump(400);
    int o = -1;
    pools::set_file(pools::kSamples, pools::code(1, 4), lp, &o, pools::kConfirmed);
    pump(6000);
    CHECK(logged("has a file or folder name of 40 characters or more") == 1 && logged("forty-characters.wav is not a WAV") == 0);
    printf("stereo slot: a 40-character name: refused with its own reason, once\n");
  }
  // (5, 6) a folder made after boot: in its parent's listing for the Rytm's browser, listed itself, never taken for a
  // preset folder; a number of that range that is no folder harms nothing
  {
    uint16_t sub[64];
    int ns = cards.subfolders(0, sub, 64);
    bool in = false;
    for (int i = 0; i < ns; ++i) in = in || sub[i] == fo;
    CHECK(fo >= card::Index::kAddedBase && in);
    CHECK(!preset_folder(fo) && !dx_folder(fo) && cards.is_folder(fo) && !cards.is_folder(card::Index::kAddedBase + 31));
    hooks.to_rytm = tx;
    g_tx.clear();
    send_listing(0);
    CHECK(sent_name("Inbox"));
    g_tx.clear();
    send_listing(fo);
    CHECK(sent_name("drop"));
    g_tx.clear();
    send_listing(card::Index::kAddedBase + 31);   // (no such folder: no answer, nothing read out of range)
    pool_add(card::Index::kAddedBase + 31, 0), pool_assign(1, card::Index::kAddedBase + 31, 0);
    CHECK(cards.folder(card::Index::kAddedBase + 31).name[0] == 0 && cards.folder(-5).name[0] == 0);
    hooks.to_rytm = nullptr;
    printf("stereo slot: the new folder is in the Rytm's folder listing and lists its file\n");
  }
  // (7) more files reported at once than the ring holds: said once, the rest learned on use
  {
    char p[64];
    for (int i = 0; i < 80; ++i) sniprintf(p, sizeof p, "/Samples/S/none-%02d.wav", i), pool_card_wrote(p);
    pump(2000);
    CHECK(logged("new files not taken into the index at once") == 1);
    printf("stereo slot: a full ring is said once\n");
  }

  CHECK(system((std::string("rm -rf '") + tmpl + "'").c_str()) == 0);
  printf("test_stereo_slot: PASS\n");
  return 0;
}
