// core/tests/test_rytm_store.cpp - the Rytm sample store and the slot map (core/mod/rytm_store.h) against a FAKE Rytm
// (core/tests/fake_rytm.h: the provisional `slot info` / `slot pull` wire, core/mod/rytm_slotwire.h): a full import; a cut of the
// link at every chunk; a changed slot; the same-length re-sample (the fingerprint differs); a sample two projects share, pulled
// once; a slot's bit set only while its sample is resident and pinned in the pool RAM; late starts stay 0; a sample over the
// pool's 87 s cut or not bit-equal mono never held; pulls only while the transport is stopped; the progress line.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "fake_rytm.h"
#include "fmt/fmt.h"
#include "lib/library.h"
#include "mod/mod.h"
#include "mod/rytm_store.h"
#include "mod/scmode.h"
#include "msamp/cardq.h"
#include "pool/pcache.h"
#include "seq/seq.h"
#include "bundle/rename.h"
#include "store/store.h"
#include "wg_util.h"

using namespace core;

static std::string g_card;
static uint64_t g_us = 50000000;
static FakeRytm* g_fake = nullptr;
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static void card_core_turn() {
  host_card_core(0);
  for (int k = 0; k < 16 && cardq::service(); ++k) {
  }
  lib::step();
  host_card_core(3);
}
// the control core's pass: the mod tick (the store's tick is in it), the idle saves, the card core's turn
static void pump(int n = 1) {
  for (int i = 0; i < n; ++i) {
    at(g_us + 1000);
    mod::tick(now_us());
    idle_save();
    card_core_turn();
    // the invariant of the whole file: a bit is set only while its sample is resident and pinned in the pool RAM
    uint32_t m[4];
    rstore::held_map(m);
    for (int s = 1; s <= 127; ++s)
      if (m[s >> 5] >> (s & 31) & 1) CHECK(rstore::trig(s) && rstore::held(s));
    CHECK(rstore::late_starts() == 0);
  }
}
static bool until(const std::function<bool()>& f, int max = 400000) {
  for (int i = 0; i < max; ++i) {
    if (f()) return true;
    pump();
  }
  return f();
}
static std::vector<int16_t> pcm(uint32_t frames, uint32_t seed) {   // noise: every window of it differs between seeds
  std::vector<int16_t> v(frames);
  uint32_t x = seed * 2654435761u + 12345u;
  for (uint32_t i = 0; i < frames; ++i) x = x * 1664525u + 1013904223u, v[i] = (int16_t)(x >> 16);
  return v;
}
static std::string path_of(const std::vector<int16_t>& v) {
  const slotwire::Fp f = slotwire::identity(v.data(), (uint32_t)v.size());
  char p[96];
  CHECK(rstore::sample_path(f, p, sizeof p) > 0);
  return p;
}
static std::vector<uint8_t> rd(const std::string& p) {
  std::vector<uint8_t> s;
  FILE* f = fopen((g_card + p).c_str(), "rb");
  if (!f) return s;
  uint8_t b[4096];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.insert(s.end(), b, b + n);
  fclose(f);
  return s;
}
static std::vector<uint8_t> wav_of(const std::vector<int16_t>& v) {   // what the store must have written: 16-bit mono, 48 kHz
  std::vector<uint8_t> b;
  auto u32 = [&](uint32_t x) { for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(x >> (8 * i))); };
  auto u16 = [&](uint16_t x) { b.push_back((uint8_t)x), b.push_back((uint8_t)(x >> 8)); };
  b.insert(b.end(), {'R', 'I', 'F', 'F'});
  u32(36 + (uint32_t)v.size() * 2);
  b.insert(b.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
  u32(16), u16(1), u16(1), u32(48000), u32(96000), u16(2), u16(16);
  b.insert(b.end(), {'d', 'a', 't', 'a'});
  u32((uint32_t)v.size() * 2);
  for (int16_t s : v) u16((uint16_t)s);
  return b;
}
static bool stored(const std::vector<int16_t>& v) { return rd(path_of(v)) == wav_of(v); }
static int files_in_rytm_folder() {   // what is under /Samples/Rytm (whole files and .part files)
  FILE* f = popen(("ls '" + g_card + "/Samples/Rytm' 2>/dev/null | wc -l").c_str(), "r");
  int n = -1;
  CHECK(f && fscanf(f, "%d", &n) == 1);
  pclose(f);
  return n;
}
static bool exists(const std::string& p) { return access((g_card + p).c_str(), F_OK) == 0; }
static void transport(int s) {   // 2D 01 01 <state> <frame>: the Rytm's transport report
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, seq::kTransport, (uint8_t)s, 0, 0, 0, 0, 0xF7};
  engine_sysex(m, (int)sizeof m);
}
static void to_project(const char* name) {
  uint8_t m[40] = {0xF0, 0x7D, 0x52, 0x54, 0x10};
  int k = 5;
  for (const char* c = name; *c; ++c) m[k++] = (uint8_t)*c;
  m[k++] = 0xF7;
  engine_sysex(m, k);
  for (int i = 0; i < 400 && strcmp(core::project, name); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(false);
    at(g_us + 20000), idle_save(), card_core_turn();
  }
  for (int i = 0; i < 100000 && project_loading(); ++i) idle_save(), card_core_turn();
  CHECK(!project_loading() && !strcmp(core::project, name));
}
static int held_count() {
  uint32_t m[4];
  rstore::held_map(m);
  int n = 0;
  for (int i = 0; i < 4; ++i) n += __builtin_popcount(m[i]);
  return n;
}
static int pins_of(const std::vector<int16_t>& v) {   // the readers holding the pool RAM block of this sample (-1: not resident)
  lib::Ref r;
  CHECK(lib::ref_for_path(path_of(v).c_str(), &r));
  int e = pcache::find(r, pcache::kWhole);
  pcache::Info in;
  return e >= 0 && pcache::get(e, &in) ? pcache::pins(in.blk) : -1;
}
static void fresh(FakeRytm* f) {   // a clean card folder and store, as at a first start of the project
  CHECK(system(("rm -rf '" + g_card + "/Samples/Rytm'; find '" + g_card + "/.rytm/projects' -name rytm-slots.txt -delete 2>/dev/null; true").c_str()) == 0);
  rstore::reset();
  g_fake = f;
  rstore::set_link(f);
}
static bool imported() {   // every slot of the fake that can be held is held, the progress full
  rstore::Progress p = rstore::progress();
  return p.total > 0 && p.done == p.total && p.held == p.total && !p.pulling;
}

int main() {
  char tmpl[] = "/tmp/core_rstore_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  cardq::set_worker(true);
  mod::reset();
  lib::begin(true);
  for (int i = 0; i < 200000 && (i < 50 || lib::busy() || lib::stats().state != lib::kReady); ++i) lib::step();
  pcache::begin(16u << 20);   // 16 MB of pool RAM
  scmode::set_default(scmode::kSamples);   // every project without a file has SAMPLE OFFLOAD on
  to_project("MA");
  CHECK(scmode::bits() & scmode::kSamples);

  // ---- a Rytm that is not there, and a switch that is off: nothing runs, not one byte
  {
    FakeRytm f;
    f.set(1, pcm(3000, 1));
    CHECK(!rstore::progress().active && rstore::line(nullptr, 0) == 0);   // (no link yet)
    rstore::set_link(&f);
    scmode::set(0);
    pump(3000);
    CHECK(f.requests == 0 && rstore::requests_sent() == 0 && !rstore::progress().active && held_count() == 0);
    scmode::set(scmode::kSamples);
    rstore::set_link(nullptr);
    rstore::reset();
  }

  // ---- 1. the full import: info, pulls, the WAVs stored once, the library knows them, the pool RAM holds and pins them
  FakeRytm A;
  std::vector<int16_t> a1 = pcm(3000, 11), a2 = pcm(700, 12), a64 = pcm(100000, 13), a127 = pcm(256, 14);   // 256: exactly one chunk
  A.set(1, a1), A.set(2, a2), A.set(64, a64), A.set(127, a127);
  A.set(9, a2);   // the same sample in a second slot: pulled and stored once
  fresh(&A);
  rstore::project_changed();
  CHECK(until([] { return imported(); }));
  {
    rstore::Progress p = rstore::progress();
    CHECK(p.total == 5 && p.done == 5 && p.held == 5 && p.toolong == 0 && p.active && !p.paused && p.pct == 100);
    char l[64];
    CHECK(rstore::line(l, sizeof l) > 0 && !strcmp(l, "RYTM SAMPLES 5 / 5"));
    for (int s : {1, 2, 9, 64, 127}) CHECK(rstore::held(s));
    for (int s : {3, 8, 10, 63, 126}) CHECK(!rstore::held(s));
    CHECK(held_count() == 5);
    CHECK(stored(a1) && stored(a2) && stored(a64) && stored(a127));
    CHECK(rstore::pulled_samples() == 4);   // slot 2 and slot 9 are one sample
    CHECK(A.pull_frames[2] + A.pull_frames[9] == 700);
    CHECK(A.writes == 0 && A.nacks == 0);
    CHECK(rstore::pulled_chunks() == (3000 + 255) / 256 + (700 + 255) / 256 + (100000 + 255) / 256 + 1);
    // the library knows each file by its sha256 (the store hashed it as it came, the library's own hash agrees)
    for (const std::vector<int16_t>* v : {&a1, &a2, &a64, &a127}) {
      std::vector<uint8_t> w = wav_of(*v);
      uint8_t sha[32];
      lib::sha256(w.data(), w.size(), sha);
      char fp[160];
      CHECK(until([&] { return lib::find_file(sha, w.size(), fp, sizeof fp); }, 20000) && !strcmp(fp, path_of(*v).c_str()));
    }
    // the resident samples are the Rytm's, bit for bit, and pinned
    for (const std::vector<int16_t>* v : {&a1, &a2, &a64, &a127}) CHECK(pins_of(*v) >= 1);
    lib::Ref r;
    CHECK(lib::ref_for_path(path_of(a64).c_str(), &r));
    pcache::Info in;
    CHECK(pcache::get(pcache::find(r, pcache::kWhole), &in) && in.frames == a64.size() && in.ch == 1 && !in.cut &&
          !memcmp(in.pcm, a64.data(), a64.size() * 2));
    // a trig of a held slot is the Pi's; of any other slot the Rytm's
    CHECK(rstore::trig(64) && !rstore::trig(65));
    CHECK(rstore::late_starts() == 0);
    // /status "scmode" carries the progress for the web card
    char js[600];
    CHECK(scmode::json(js, sizeof js) > 0 && strstr(js, "\"rsamples\":{\"active\":true,\"done\":5,\"total\":5,\"held\":5,\"toolong\":0,\"failed\":0,\"pct\":100,\"pulling\":false,\"paused\":false"));
    // the map file of the project is written (a derived cache: S slot frames crc sha)
    CHECK(until([] { return exists("/.rytm/projects/MA/rytm-slots.txt"); }, 20000));
    const std::vector<uint8_t> mv = rd("/.rytm/projects/MA/rytm-slots.txt");
    const std::string m(mv.begin(), mv.end());
    CHECK(m.rfind("#sidecar rytmmap 1\n", 0) == 0 && m.find("\nS 64 ") != std::string::npos && m.find("\nS 9 ") != std::string::npos);
  }

  // ---- 2. the link cut at every chunk: the pull starts again at the link's return, a half pull is never a file, never held
  {
    for (int k = 1; k <= 5; ++k) {   // 5 chunks: the cut after each of 1..5 (that reply is lost with the link)
      const std::vector<int16_t> c1 = pcm(1100, (uint32_t)(20 + k));   // (a sample of its own each round: the library of an earlier round knows its file)
      FakeRytm F;
      F.set(5, c1);
      F.cut_after_chunks = k;
      fresh(&F);
      rstore::project_changed();
      CHECK(until([&] { return !F.up; }, 20000));   // the cut came
      pump(3000);   // the link stays down for a while: nothing sent, nothing held, no file (whole or part) of this sample
      CHECK(!rstore::held(5) && !exists(path_of(c1)) && F.pulls == (uint32_t)k);
      rstore::Progress p = rstore::progress();
      CHECK(p.done == 0 && p.held == 0);
      F.restore();
      rstore::link_event(true);   // the Rytm's hello
      CHECK(until([] { return imported(); }));
      CHECK(rstore::held(5) && stored(c1) && rstore::pulled_samples() == 1);   // after the reset: 1 sample, whole
      CHECK(F.pulls == (uint32_t)(k + 5));   // the cut pull's k chunks, then the whole sample again from the first chunk
      CHECK(!exists(path_of(c1) + ".part"));
    }
  }

  // ---- 3. a changed slot (with the Rytm's event): the bit goes at once, the new sample comes, the old pin is let go
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(2000, 31), y = pcm(2500, 32);
    F.set(7, x);
    F.set(8, a2);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    CHECK(rstore::held(7) && pins_of(x) == 1);
    F.change(7, y);   // LOAD TO PROJ: the Rytm tells the Pi
    pump(8);   // the event is read
    CHECK(!rstore::held(7) && !rstore::trig(7) && rstore::held(8));
    CHECK(until([] { return imported(); }));
    CHECK(rstore::held(7) && stored(y) && pins_of(y) == 1 && pins_of(x) == 0);   // the old file stays in the library, unpinned
    CHECK(stored(x) && rstore::late_starts() == 0);
  }

  // ---- 4. the same length, other content (a re-sample on the Rytm), no event: the next info shows a new fingerprint
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(4000, 41), y = pcm(4000, 42);
    CHECK(x.size() == y.size() && slotwire::identity(x.data(), 4000) != slotwire::identity(y.data(), 4000));
    F.set(20, x);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    CHECK(rstore::held(20) && stored(x));
    F.change(20, y, false);   // no event
    rstore::link_event(true);   // a hello (or a project load): the Pi asks again
    CHECK(until([] { return !rstore::held(20); }, 200));   // dropped as soon as the info says so
    CHECK(!rstore::trig(20));                               // (never the old sample for the new slot)
    CHECK(until([] { return imported(); }));
    CHECK(rstore::held(20) && stored(y) && stored(x) && pins_of(x) == 0 && pins_of(y) == 1);
    CHECK(F.pull_frames[20] == 8000);   // x once, y once
  }

  // ---- 5. a sample two projects share is pulled once; back in the first project nothing is pulled
  {
    FakeRytm F;
    std::vector<int16_t> s1 = pcm(5000, 51), s2 = pcm(3000, 52), s3 = pcm(1500, 53);
    F.set(1, s1), F.set(2, s2);
    fresh(&F);
    to_project("MB");
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    CHECK(rstore::pulled_samples() == 2 && held_count() == 2);
    // project MC: the Rytm has s1 in another slot and a new s3: only s3 is pulled
    F.slot[1].clear(), F.slot[2].clear();
    F.set(30, s1), F.set(31, s3);
    to_project("MC");
    CHECK(until([] { return imported(); }));
    CHECK(rstore::pulled_samples() == 3 && F.pull_frames[30] == 0 && F.pull_frames[31] == 1500);
    CHECK(rstore::held(30) && rstore::held(31) && !rstore::held(1) && held_count() == 2);
    CHECK(until([] { return exists("/.rytm/projects/MC/rytm-slots.txt"); }, 20000));
    // and back to MB: the Rytm shows MB's samples again: nothing is pulled
    F.slot[30].clear(), F.slot[31].clear();
    F.set(1, s1), F.set(2, s2);
    const uint32_t pulls = F.pulls;
    to_project("MB");
    CHECK(until([] { return imported(); }));
    CHECK(F.pulls == pulls && rstore::held(1) && rstore::held(2) && held_count() == 2);
    CHECK(rstore::pulled_samples() == 3);
    to_project("MA");
  }

  // ---- 6. held only when in the pool RAM: more samples than the RAM holds (no RAM gate): stored all, held what fits, pinned
  {
    FakeRytm F;
    std::vector<std::vector<int16_t>> big;
    for (int i = 0; i < 9; ++i) big.push_back(pcm(150000, 60 + i)), F.set(40 + i, big.back());   // 300 KB each
    // 
    fresh(&F);
    // someone else's memory (a machine's private block, counted in the budget, never evicted) leaves room for 6 of the 9 samples
    void* hog = nullptr;
    pcache::Stats st = pcache::stats();
    const int hogb = pcache::alloc_private(st.budget - 1950000, &hog);
    CHECK(hogb >= 0);
    lib::Ref hr = {};
    hr.has_sha = true;
    memset(hr.sha, 0x5a, 32);
    rstore::project_changed();
    CHECK(until([] { rstore::Progress p = rstore::progress(); return p.total == 9 && p.done == 9 && !p.pulling; }));
    pump(2000);
    rstore::Progress p = rstore::progress();
    CHECK(p.done == 9 && p.held >= 4 && p.held < 9 && p.held == held_count());   // room for about 6 of the 9 (the block holes decide)
    for (int i = 0; i < 9; ++i) CHECK(stored(big[(size_t)i]));   // all stored
    for (int i = 0; i < 9; ++i) CHECK(rstore::held(40 + i) == (pins_of(big[(size_t)i]) >= 1));   // held <=> resident and pinned
    // pressure from outside (a load asking for more) never takes a pinned sample: late starts stay 0
    for (int i = 0; i < 4; ++i) {
      hr.sha[2] = (uint8_t)(i + 10);
      int16_t* d2 = nullptr;
      int have2 = -1;
      int e = pcache::fill_begin(hr, 200000, 200000, 48000, &d2, &have2);
      if (e >= 0) memset(d2, 0, 400000), pcache::fill_end(e, 200000, true);
      pump(50);
    }
    CHECK(rstore::late_starts() == 0);
    for (int s = 40; s < 49; ++s)
      if (rstore::held(s)) CHECK(rstore::trig(s));
    CHECK(rstore::late_starts() == 0);
    // positive control: a pin let go behind the store's back and the sample evicted: the trig counts a late start and clears the bit
    int victim = -1;
    for (int s = 40; s < 49 && victim < 0; ++s)
      if (rstore::held(s)) victim = s;
    CHECK(victim >= 0);
    lib::Ref vr;
    CHECK(lib::ref_for_path(path_of(big[(size_t)(victim - 40)]).c_str(), &vr));
    pcache::Info vi;
    CHECK(pcache::get(pcache::find(vr, pcache::kWhole), &vi));
    pcache::unpin(vi.blk);   // (the test's doing, not the store's)
    pcache::forget(vr);
    CHECK(!rstore::trig(victim) && rstore::late_starts() == 1 && !rstore::held(victim));
    rstore::reset();
    CHECK(rstore::late_starts() == 0);
    pcache::release(hogb);
    to_project("MA");
    rstore::set_link(nullptr);
  }

  // ---- 7. a slot over the pool's 87 s cut is never pulled nor held; a file of the wrong shape under the name is never held
  {
    FakeRytm F;
    F.set(3, pcm(2048, 71));
    F.set(4, std::vector<int16_t>((size_t)rstore::kMaxFrames + 1, 7));   // one frame over the 87 s cut
    F.set(5, std::vector<int16_t>((size_t)rstore::kMaxFrames, 9));       // exactly at it: held whole
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { rstore::Progress p = rstore::progress(); return p.total == 2 && p.done == 2 && p.held == 2 && !p.pulling; }, 2000000));
    CHECK(rstore::progress().toolong == 1 && F.pull_frames[4] == 0 && !rstore::held(4) && rstore::held(5) && rstore::held(3));
    lib::Ref r;
    CHECK(lib::ref_for_path(path_of(std::vector<int16_t>((size_t)rstore::kMaxFrames, 9)).c_str(), &r));
    pcache::Info in;
    CHECK(pcache::get(pcache::find(r, pcache::kWhole), &in) && in.whole && !in.cut && in.frames == rstore::kMaxFrames);
    char l[64];
    rstore::line(l, sizeof l);
    CHECK(!strcmp(l, "RYTM SAMPLES 2 / 2"));
    rstore::reset();
    to_project("MA");
    CHECK(system(("rm -f '" + g_card + "/Samples/Rytm/'*").c_str()) == 0);
    // a STEREO file of the same byte size (half the frames) at the sample's name: found by the library, refused by the pool RAM check; the mono file is pulled
    FakeRytm G;
    std::vector<int16_t> m1 = pcm(6000, 81), m2 = pcm(6000, 82);
    G.set(11, m1), G.set(12, m2);
    // a MONO file of the right size but other content (a re-sample under an old name): the check on the resident RAM refuses it
    std::vector<uint8_t> w2 = wav_of(pcm(6000, 83));
    fresh(&G);   // (clears the folder: the two files are put there after)
    CHECK(system(("mkdir -p '" + g_card + "/Samples/Rytm'").c_str()) == 0);
    wg::write_file(g_card + path_of(m1), wg::wav_bytes(3000, 2, 16, 48000, 1, "", [](int i, int c) { return 0.3 * std::sin(0.01 * i + c); }));
    wg::write_file(g_card + path_of(m2), w2);
    for (int i = 0; i < 20000; ++i) lib::step();   // the library learns the two files
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    CHECK(stored(m1) && stored(m2) && rstore::held(11) && rstore::held(12));   // replaced by the Rytm's own bytes
    lib::Ref r2;
    CHECK(lib::ref_for_path(path_of(m2).c_str(), &r2));
    CHECK(pcache::get(pcache::find(r2, pcache::kWhole), &in) && in.ch == 1 && !memcmp(in.pcm, m2.data(), m2.size() * 2));
    CHECK(rstore::late_starts() == 0);
    rstore::reset();
  }

  // ---- 8. only while the transport is stopped: the Pi's own state, and a NACK of the Rytm; the pull goes on where it was
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(30000, 91);   // 118 chunks
    F.set(15, x);
    fresh(&F);
    transport(1);   // PLAY: the Pi knows
    rstore::project_changed();
    pump(3000);
    CHECK(F.requests == 0 && rstore::requests_sent() == 0);   // not one byte to the Rytm while it plays
    rstore::Progress p = rstore::progress();
    CHECK(p.active && p.paused && !strcmp(p.why, "PLAYING") && p.done == 0);
    char l[64];
    CHECK(rstore::line(l, sizeof l) > 0 && !strcmp(l, "RYTM SAMPLES 0 / 0"));
    transport(0);   // STOP
    CHECK(until([] { return rstore::pulled_chunks() >= 20; }, 200000));
    CHECK(rstore::progress().pulling && !rstore::progress().paused);
    char b[32];
    CHECK(rstore::bar(b, sizeof b) > 0 && b[0] == '[');
    // the Pi does not know: the Rytm plays (its own transport): the next request is NACKed, the store pauses and keeps its bytes
    F.playing = true;
    CHECK(until([] { return rstore::progress().paused; }, 20000));
    CHECK(!strcmp(rstore::progress().why, "PLAYING") && F.nacks >= 1);
    const uint32_t chunks = rstore::pulled_chunks();
    pump(3000);
    CHECK(rstore::pulled_chunks() == chunks && !rstore::held(15));
    F.playing = false;
    CHECK(until([] { return imported(); }));
    CHECK(stored(x) && F.pull_frames[15] == 30000);   // no chunk twice: it went on where it was
    CHECK(rstore::pulled_chunks() == 118);
    rstore::reset();
  }

  // ======== the fix round (review s2-sample-store-review.md; decision 2026-12-06 night: identity = full CRC + length + fingerprint)
  // ---- every failure is bounded: a wrong full CRC, a wrong fingerprint CRC, damaged chunks, a pull the Rytm refuses: at most
  //      kMaxFails (3) tries with a growing wait, then the slot is shown as failed, never held, never an endless loop
  {
    const uint32_t chunks = (3000 + 255) / 256;
    struct Case { const char* name; void (*set)(FakeRytm&); };
    const Case cases[] = {
        {"full CRC lies", [](FakeRytm& f) { f.lie_full = 0x1234; }},
        {"fingerprint CRC lies", [](FakeRytm& f) { f.lie_crc = 0x4321; }},
        {"chunks damaged", [](FakeRytm& f) { f.corrupt = true; }},
        {"pull refused", [](FakeRytm& f) { f.refuse_pull = true; }},
    };
    for (const Case& c : cases) {
      FakeRytm F;
      std::vector<int16_t> x = pcm(3000, 111);
      F.set(12, x);
      c.set(F);
      fresh(&F);
      rstore::project_changed();
      pump(60000);   // 60 s of ticks: waits of 5 s and 10 s fit in it
      rstore::Progress p = rstore::progress();
      if (p.failed != 1) fprintf(stderr, "case %s: failed %d, pulls %u\n", c.name, p.failed, F.pulls);
      CHECK(p.failed == 1 && p.held == 0 && !rstore::held(12) && p.done == 0 && p.total == 1);
      CHECK(F.pulls <= 3 * chunks * 4 + 8 && F.requests < 2000);   // a handful of tries, not thousands of requests
      CHECK(F.nacks < 40);
      if (c.name[0] == 'c') CHECK(F.pulls <= 15);   // damaged chunks: 4 asks a try (the CRC of each chunk is checked), 3 tries
      // not the bytes the Rytm named (or a pull it refuses): not one file, whole or part, is left on the card
      if (c.name[0] != 'f' || c.name[1] != 'i') CHECK(files_in_rytm_folder() == 0 && rstore::pulled_samples() == 0);
      const uint32_t before = F.requests;
      pump(30000);
      CHECK(F.requests == before || F.requests < before + 40);   // stays failed: nothing more of any size
      char l[64];
      rstore::line(l, sizeof l);
      CHECK(!strcmp(l, "RYTM SAMPLES 0 / 1"));
      char j[300];
      CHECK(rstore::json(j, sizeof j) > 0 && strstr(j, "\"failed\":1"));
    }
  }

  // ---- the full CRC not ready on the Rytm (it computes it sliced): the slot is not looked up, pulled or held until it is
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(2000, 121);
    F.set(13, x);
    F.full_not_ready = 2;
    fresh(&F);
    rstore::project_changed();
    pump(500);
    CHECK(F.pulls == 0 && !rstore::held(13) && rstore::progress().done == 0);
    CHECK(until([] { return imported(); }));
    CHECK(stored(x) && rstore::held(13) && F.infos >= 3);
  }

  // ---- identity: the same length and the same fingerprint but another byte between the windows are two samples
  {
    std::vector<int16_t> x = pcm(100000, 131), y = x;
    y[5500] ^= 1;   // byte 11000: in none of the windows (the first 4 KB, the last 4 KB, 64 windows 3 KB apart)
    CHECK(slotwire::fingerprint(x.data(), 100000) == slotwire::fingerprint(y.data(), 100000));
    CHECK(slotwire::identity(x.data(), 100000) != slotwire::identity(y.data(), 100000) && path_of(x) != path_of(y));
    FakeRytm F;
    F.set(5, x), F.set(6, y);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    CHECK(rstore::pulled_samples() == 2 && stored(x) && stored(y));
    lib::Ref rx, ry;
    CHECK(lib::ref_for_path(path_of(x).c_str(), &rx) && lib::ref_for_path(path_of(y).c_str(), &ry));
    pcache::Info in;
    CHECK(pcache::get(pcache::find(ry, pcache::kWhole), &in) && !memcmp(in.pcm, y.data(), y.size() * 2));
    CHECK(pcache::get(pcache::find(rx, pcache::kWhole), &in) && !memcmp(in.pcm, x.data(), x.size() * 2));
    // a stored file with the name of x2 but y2's bytes (same length and fingerprint, new to the pool RAM): the check of every byte refuses it
    std::vector<int16_t> x2 = pcm(100000, 171), y2 = x2;
    y2[5500] ^= 1;
    FakeRytm G;
    G.set(5, x2);
    fresh(&G);
    CHECK(system(("mkdir -p '" + g_card + "/Samples/Rytm'").c_str()) == 0);
    wg::write_file(g_card + path_of(x2), wav_of(y2));
    lib::touched(path_of(x2).c_str(), nullptr, 0);
    for (int i = 0; i < 20000; ++i) lib::step();   // the library hashes it
    lib::Ref known;
    CHECK(lib::ref_for_path(path_of(x2).c_str(), &known) && known.has_sha && known.size == wav_of(y2).size());
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    CHECK(stored(x2) && rstore::pulled_samples() == 1 && rstore::progress().failed == 0);   // replaced by the Rytm's own bytes
    lib::Ref r2;
    CHECK(lib::ref_for_path(path_of(x2).c_str(), &r2));
    CHECK(pcache::get(pcache::find(r2, pcache::kWhole), &in) && !memcmp(in.pcm, x2.data(), x2.size() * 2));
  }

  // ---- a lost reply is asked again (the same request, up to 3 times); only a hello restarts a pull
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(1100, 141);   // 5 chunks
    F.set(14, x);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([&] { return F.pulls >= 2; }, 50000));
    const uint32_t infos = F.infos;
    F.drop_replies = 1;   // the reply of the third chunk is lost, the link stays up
    CHECK(until([] { return imported(); }, 100000));
    CHECK(stored(x) && rstore::pulled_chunks() == 5 && F.pulls == 6 && F.infos == infos && rstore::pulled_samples() == 1);
    FakeRytm G;   // a lost `slot info` reply too
    G.set(14, pcm(1100, 142));   // (another sample: the library remembers the first, its file deleted by fresh())
    G.drop_replies = 1;
    fresh(&G);
    rstore::project_changed();
    CHECK(until([] { return imported(); }, 100000));
    CHECK(G.pulls == 5);
  }

  // ---- every reply twice: the copy of a chunk is dropped, nothing waits for a timeout, nothing counts as damaged
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(5000, 181);   // 20 chunks
    F.set(16, x);
    F.dup_all = true;
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return imported(); }, 3000));   // (a timeout is 2000 ticks)
    CHECK(stored(x) && rstore::pulled_chunks() == 20 && rstore::progress().failed == 0 && F.pulls == 20);   // (no request sent twice)
  }

  // ---- a slot that changes in the middle of its pull: the pull stops, the new sample is pulled from its start
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(30000, 151), y = pcm(20000, 152);   // 118 chunks, then 79
    F.set(30, x);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return rstore::pulled_chunks() >= 10; }, 50000));
    F.change(30, y);   // the event
    const uint32_t n0 = rstore::pulled_chunks();
    CHECK(until([] { return imported(); }, 200000));
    CHECK(stored(y) && !exists(path_of(x)) && rstore::pulled_samples() == 1 && rstore::progress().failed == 0);
    CHECK(rstore::pulled_chunks() <= n0 + 4 + 79 && F.pulls <= n0 + 8 + 79);   // no chunk of x after the change but the ones already out
  }

  // ---- the card work of a pull (70000 frames: five 32 KB pieces) when the link drops, the project changes, the switch goes off
  {
    FakeRytm F;
    std::vector<int16_t> x = pcm(70000, 161), y = pcm(70000, 162);
    F.set(40, x);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return rstore::writing(); }, 400000));
    F.cut(), rstore::link_event(false);   // the link drops while a piece is on its way to the card
    F.change(40, y, false);               // the slot is re-sampled while it is down
    pump(200);
    F.restore();
    rstore::link_event(true);
    CHECK(until([] { return imported(); }, 400000));
    CHECK(stored(y) && !exists(path_of(x)) && rstore::late_starts() == 0);   // the new file whole, with its header; x is no file
    {
      std::vector<uint8_t> w = wav_of(y);
      uint8_t sha[32];
      lib::sha256(w.data(), w.size(), sha);
      char fp[160];
      CHECK(until([&] { return lib::find_file(sha, w.size(), fp, sizeof fp); }, 20000) && !strcmp(fp, path_of(y).c_str()));
    }
    // the project changes in the middle of a piece
    FakeRytm G;
    G.set(40, x);
    fresh(&G);
    rstore::project_changed();
    CHECK(until([] { return rstore::writing(); }, 400000));
    to_project("MB");
    CHECK(until([] { return imported(); }, 400000));
    CHECK(stored(x) && rstore::late_starts() == 0);
    to_project("MA");
    // the switch goes off in the middle of a piece
    FakeRytm H;
    const std::vector<int16_t> z = pcm(70000, 163);
    H.set(40, z);
    fresh(&H);
    rstore::project_changed();
    CHECK(until([] { return rstore::writing(); }, 400000));
    scmode::set(0);
    pump(300);
    CHECK(!rstore::progress().active && held_count() == 0);
    scmode::set(scmode::kSamples);
    rstore::project_changed();
    CHECK(until([] { return imported(); }, 400000));
    CHECK(stored(z) && rstore::late_starts() == 0);
    rstore::reset();
  }

  // ======== fix round 2 (notes/reports/s2-sample-store-rereview.md)
  // ---- a Rytm that answers `slot info` but never a pull, or keeps saying busy: counted against that sample (waits, then failed),
  //      the later slots still get their turn
  for (int busy = 0; busy < 2; ++busy) {
    FakeRytm F;
    std::vector<int16_t> x = pcm(3000, 191 + 2 * (uint32_t)busy), y = pcm(1500, 192 + 2 * (uint32_t)busy);
    F.set(20, x), F.set(21, y);
    (busy ? F.busy_pull : F.silent_pull) = true;
    F.bad_slot = 20;
    fresh(&F);
    rstore::project_changed();
    pump(busy ? 90000 : 70000);
    rstore::Progress p = rstore::progress();
    CHECK(p.failed == 1 && rstore::held(21) && !rstore::held(20) && stored(y) && F.requests < 400);   // (3 tries of 4 silences or of 50 "busy")
    const uint32_t before = F.requests;
    pump(30000);
    CHECK(F.requests < before + 120 && rstore::progress().failed == 1);   // and it stays failed
  }

  // ---- a failed sample stays failed across hellos and change events of the same sample (the count is cleared only by a new identity)
  {
    FakeRytm F;
    F.set(12, pcm(3000, 111));
    F.lie_full = 0x1234;
    fresh(&F);
    rstore::project_changed();
    pump(60000);
    CHECK(rstore::progress().failed == 1);
    const uint32_t p0 = F.pulls;
    for (int k = 0; k < 4; ++k) {
      F.cut(), rstore::link_event(false), pump(50), F.restore(), rstore::link_event(true), pump(30000);
      uint8_t ev[8];
      F.out.emplace_back(ev, ev + slotwire::enc_changed(ev, 12));
      pump(30000);
    }
    CHECK(rstore::progress().failed == 1 && F.pulls == p0);   // not one more pull
  }

  // ---- a held slot whose info (asked again after silence, without a change event) says "full CRC not ready": bit and pin go at once
  {
    FakeRytm F;
    std::vector<int16_t> a = pcm(2000, 201), b = pcm(2100, 202);
    F.set(5, a), F.set(6, pcm(30000, 203));
    fresh(&F);
    rstore::project_changed();
    CHECK(until([&] { return rstore::held(5) && F.pulls >= 30; }, 400000));
    CHECK(rstore::held(5) && rstore::progress().pulling);
    F.drop_replies = 100000;   // the Rytm goes quiet in the middle of the pull of slot 6 ...
    pump(9000);                // ... four silences: everything is asked again, no change event
    F.slot[5] = b;
    F.full_not_ready = 1;
    F.drop_replies = 0;
    CHECK(until([] { return !rstore::held(5); }, 6000));
    CHECK(pins_of(a) == 0 && rstore::late_starts() == 0);
  }

  // ---- a hello clears every bit at once (the Rytm's state is gone with its link); holding again needs no pull
  {
    FakeRytm F;
    std::vector<int16_t> a = pcm(2000, 211);
    F.set(5, a);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    const uint32_t pulls = F.pulls;
    rstore::link_event(true);
    CHECK(!rstore::held(5) && held_count() == 0 && pins_of(a) == 0);
    CHECK(until([] { return imported(); }));
    CHECK(F.pulls == pulls && rstore::held(5));
  }

  // ---- a late reply is never taken for a newer request (the id): an old `slot info` reply for slot 5 arrives while a new request is out
  {
    FakeRytm F;
    std::vector<int16_t> a = pcm(2000, 221), b = pcm(2400, 222);
    F.set(5, a);
    fresh(&F);
    rstore::project_changed();
    CHECK(until([] { return imported(); }));
    F.slot[5] = b;   // re-sampled, no event
    rstore::link_event(true);
    pump(2);
    CHECK(rstore::request_id() != 0);
    slotwire::Fp stale[slotwire::kInfoMax] = {};
    bool ready[slotwire::kInfoMax] = {};
    stale[4] = slotwire::identity(a.data(), (uint32_t)a.size());   // slot 5 as it was
    for (int i = 0; i < slotwire::kInfoMax; ++i) ready[i] = true;
    uint8_t m[slotwire::kMsgMax];
    const int n = slotwire::enc_info_rep(m, rstore::request_id() % 127 + 1, 1, slotwire::kInfoMax, stale, ready);   // (another request's id)
    F.out.emplace_front(m, m + n);
    CHECK(until([] { return imported(); }));
    CHECK(stored(b) && pins_of(b) >= 1 && pins_of(a) == 0);   // slot 5 holds b, not the old reply's a
  }

  // ---- the wire's header: the 7-bit packing and the fingerprint (the Rytm side's reader will use these bytes)
  {
    uint8_t raw[512], pk[700], back[512];
    for (int i = 0; i < 512; ++i) raw[i] = (uint8_t)(i * 37 + 5);
    int n = slotwire::pack7(raw, 512, pk);
    CHECK(n == slotwire::packed_size(512));
    for (int i = 0; i < n; ++i) CHECK(pk[i] < 0x80);
    CHECK(slotwire::unpack7(pk, n, back, 512) == 512 && !memcmp(raw, back, 512));
    CHECK(slotwire::unpack7(pk, n - 1, back, 512) != 512);   // cut mid-group
    std::vector<int16_t> v = pcm(10000, 5), w = v;
    CHECK(slotwire::fingerprint(v.data(), 10000) == slotwire::fingerprint(w.data(), 10000));
    w[10] ^= 1;   // the first 4 KB are in it; a byte in none of the windows is not (a limit of the design: the Rytm's own entry compare catches it)
    CHECK(slotwire::fingerprint(v.data(), 10000) != slotwire::fingerprint(w.data(), 10000));
    CHECK(slotwire::fingerprint(v.data(), 0).frames == 0 && slotwire::fingerprint(v.data(), 1).frames == 1);
  }
  printf("rstore: import, cuts, changes, re-sample, sharing, RAM, 87 s, transport, 0 late starts\n");
  return 0;
}
