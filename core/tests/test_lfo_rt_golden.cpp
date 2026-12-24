// core/tests/test_lfo_rt_golden.cpp - a golden trace of the LFO paths core/tests/test_mod_golden.cpp does not reach: LFOs on
// the Rytm's own params (RT1..RT12, RFX: the trial switch on, the Rytm playing) with the look-ahead (lfo::ahead_all, the
// records the sender puts out to a fake Rytm, core/tests/pm_fake.h), every retrig mode (FREE, TRIG from the Rytm's notes
// and the voices' 0x04, PLAY from a Start), synced and free rates, and a kit change that reads a kit's file and writes
// the edited one back. Recorded before the LFOs' FADE existed: with FADE 0 on every LFO (the default, and a file without
// the field) the trace stays bit for bit the same. Per pass it hashes (FNV-1a 64): every LFO's wave (lfo::out) and the
// layer entry's offset of its target (raw float bits), ahead_all's entries, the voices' params, every byte sent to the
// Rytm; every 50 passes the running hash is a checkpoint; at the end of a scenario the kit file's text.
// The file: "LFRG", u32 scenarios, per scenario u32 checkpoints, that many u64, then the file text's hash (u64).
// Modes: none = compare, --record = write, --dump = every pass's hashes on stdout. Host compiler only (no a64 file).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "mod/mod.h"
#include "mod/rytm_out.h"
#include "mod/rytm_owner.h"
#include "mod/rytm_perf.h"
#include "mod/target.h"
#include "pm_fake.h"
#include "seq/seq.h"

using namespace core;

namespace {

constexpr int kPasses = 8000, kEvery = 50;

constexpr uint64_t kFnv0 = 1469598103934665603ull, kFnvP = 1099511628211ull;
uint64_t fnv(uint64_t h, const void* d, size_t n) {
  const uint8_t* b = (const uint8_t*)d;
  for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * kFnvP;
  return h;
}

uint64_t g_us = 1000000;
pmfake::Rytm g_fake;
uint64_t g_rytm = kFnv0;   // the bytes sent to the Rytm since the last pass
std::string g_card;
void sysex(std::vector<uint8_t> body) {   // a Rytm -> host message F0 7D 52 54 body F7
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
void out(const uint8_t* m, int n) {
  // (not in the trace: the asks for the shared voices' tracks and the PERF macros, rytm_owner.h, rytm_perf.h, which this Rytm never answers;
  // newer than the recording)
  if (n == 9 && m[4] == mod::kHostCmd && (m[6] == mod::kOpOwner || m[6] == mod::kOpPerfTell)) return;
  g_rytm = fnv(g_rytm, m, (size_t)n);
  if (n >= 8 && m[4] == mod::kHostCmd && ((m[6] >= 4 && m[6] <= 7) || m[6] == 9 || m[6] == 10)) {
    g_fake.take(m, n);
    std::vector<std::vector<uint8_t>> a;
    a.swap(g_fake.answers);
    for (auto& x : a) sysex(x);
  }
}
void at(uint64_t us) { g_us = us, host_fake_time(true, g_us), g_fake.advance(us); }
void loaded() {
  for (int i = 0; i < 100000 && project_loading(); ++i) idle_save();
  CHECK(!project_loading());
}
void open_project(const char* name) {
  std::vector<uint8_t> m = {0x10};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  sysex(m);
  loaded();
}
void kit(int k) { sysex({0x3B, 1, (uint8_t)k}); }
void transport(int st) { sysex({0x2D, 1, seq::kTransport, (uint8_t)st, 0, 0, 0, 0}); }
void lfo_set(const char* name, const char* kv) {
  char c[96], o[300];
  snprintf(c, sizeof c, "lfo=%s:%s", name, kv);
  CHECK(lfo::command(c, o, sizeof o));
  if (strstr(o, "cannot")) fprintf(stderr, "rt golden: %s -> %s\n", c, o);
  CHECK(!strstr(o, "cannot"));
}
void lfo_all(const char* name, const char* tgt, int par, int wav, int rate, int sync, int trig, int dep) {
  char b[40];
  snprintf(b, sizeof b, "tgt:%s", tgt), lfo_set(name, b);
  snprintf(b, sizeof b, "sync:%d", sync), lfo_set(name, b);
  snprintf(b, sizeof b, "par:%d", par), lfo_set(name, b);
  snprintf(b, sizeof b, "wav:%d", wav), lfo_set(name, b);
  snprintf(b, sizeof b, "rate:%d", rate), lfo_set(name, b);
  snprintf(b, sizeof b, "trig:%d", trig), lfo_set(name, b);
  snprintf(b, sizeof b, "dep:%d", dep), lfo_set(name, b);
}
void voice_at(int cmd, int vi, int seed, int note = 60) {   // a PLAITS voice report (0x03 PARAMS, 0x04 TRIG)
  std::vector<uint8_t> m = {(uint8_t)cmd, (uint8_t)(kPlaits | vi)};
  if (cmd == 0x04) m.push_back((uint8_t)note), m.push_back(100);
  for (int k = 0; k < 16; ++k) m.push_back((uint8_t)((seed * 7 + k * 13 + vi * 5) % 120)), m.push_back((uint8_t)((seed + k) % 4 * 32));
  sysex(m);
}
std::string rd_file(const std::string& p) {
  std::string s;
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return s;
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
void wr_file(const std::string& p, const char* text) {
  CHECK(system(("mkdir -p \"$(dirname '" + p + "')\"").c_str()) == 0);
  FILE* f = fopen(p.c_str(), "wb");
  CHECK(f);
  fwrite(text, 1, strlen(text), f);
  fclose(f);
}
// a MIDI clock: a tick every tick_us while on
struct Clk {
  bool on = false;
  uint64_t tick_us = 20833, next = 0;
  void start(uint64_t us) { on = true, tick_us = us, next = g_us; }
  void pass() {
    while (on && g_us >= next) lfo::clock(0xF8, 0), next += tick_us;
  }
} g_clk;

void begin_scenario() {
  lfo::reset();
  mod::reset();
  g_clk = Clk();
  g_fake = pmfake::Rytm();
  g_fake.kit = 4, g_fake.us = g_us, g_fake.last_op_us = g_us;
  std::vector<uint8_t> m = {0x33, 1, 0, 12};
  for (int t = 0; t < 12; ++t) m.push_back(0), m.push_back(0x7F);   // BD HARD everywhere, no Sidecar machine
  sysex(m);
  sysex({0x35, 1, 0, 40, 127});   // hello, every caps bit
  kit(4);
  for (int vi = 0; vi < kVoices; ++vi) voice_at(0x03, vi, vi);
  at(g_us + 1000), mod::tick(now_us());
}

// the scenarios: set up at pass -1, then actions before the tick of pass i
void script(int s, int i) {
  char o[200];
  switch (s) {
    case 0:   // LFOs on the Rytm's params, playing: every shape, FREE / TRIG / PLAY, free and synced, the look-ahead on
      if (i < 0) {
        CHECK(lfo::command("lfo=rytm:on", o, sizeof o));
        transport(seq::kPlay);
        lfo::clock(0xFA, 0);
        g_clk.start(20833);
        lfo_all("T1A", "RT1", 23, lfo::kSine, 100, 0, lfo::kFree, 40);
        lfo_all("T2A", "RT2", 5, lfo::kTri, 90, 0, lfo::kOnTrig, -35);
        lfo_all("T3A", "RT3", 23, lfo::kSquare, 4, 1, lfo::kOnTrig, 30);
        lfo_all("T4B", "RT4", 10, lfo::kSampleHold, 95, 0, lfo::kOnTrig, 25);
        lfo_all("FXA", "RFX", 3, lfo::kRandom, 100, 0, lfo::kOnPlay, 20);
        lfo_all("T5A", "RT5", 12, lfo::kDesign, 60, 0, lfo::kFree, 45);
        lfo_set("T5A", "pre:steps");
        lfo_all("T6B", "RT6", 23, lfo::kSawUp, 8, 1, lfo::kOnPlay, -50);
      }
      if (i > 0 && i % 350 == 0) lfo::midi_in((uint8_t)(0x90 | (i / 350 % 6)), 60, 100);   // T1..T6's notes
      if (i > 0 && i % 900 == 0) lfo::midi_in(0x91, 60, 100), lfo::midi_in(0x93, 62, 100);
      if (i == 3000) lfo::clock(0xFA, 0);   // a Start: PLAY retrigs
      if (i == 4200) lfo_set("T2A", "dep:20"), lfo_set("T1A", "rate:110");
      if (i == 5000) g_clk.tick_us = 25773;
      if (i == 6000) transport(seq::kStop);
      if (i == 6600) transport(seq::kPlay), lfo::clock(0xFA, 0);
      if (i == 7999) {
        CHECK(lfo::command("lfo=rytm:off", o, sizeof o));
        transport(seq::kStop);
      }
      break;
    case 1:   // Sidecar targets: TRIG from the voices' 0x04 and the notes, PLAY, FREE; a kit change through the files
      if (i < 0) {
        kit(2);
        lfo_all("T1A", "V1", 2, lfo::kSine, 100, 0, lfo::kOnTrig, 40);
        lfo_all("T1B", "V1", 6, lfo::kSawDown, 70, 1, lfo::kOnPlay, -30);
        lfo_all("T2A", "FX1", 1, lfo::kTri, 90, 0, lfo::kOnTrig, 30);
        lfo_all("T3A", "I3", 2, lfo::kSquare, 60, 0, lfo::kFree, 25);
        lfo_all("T4A", "O4", 1, lfo::kRandom, 105, 0, lfo::kOnTrig, -20);
        lfo::clock(0xFA, 0);
        g_clk.start(20833);
      }
      if (i > 0 && i % 300 == 0) voice_at(0x04, 0, i / 300, 48 + i / 300 % 12);
      if (i > 0 && i % 700 == 0) voice_at(0x04, 3, i / 700);
      if (i > 0 && i % 450 == 0) lfo::midi_in((uint8_t)(0x90 | (i / 450 % 12)), 60, 100);
      if (i == 2000) kit(3);   // its own file
      if (i == 2600) lfo_set("T2B", "tgt:V2"), lfo_set("T2B", "dep:33");
      if (i == 3500) kit(2);   // back: kit 3's edit saved at the change
      if (i == 4000) lfo::clock(0xFA, 0);
      if (i == 5500) kit(3);
      break;
  }
}

constexpr int kScenarios = 2;

struct Golden {
  std::vector<std::vector<uint64_t>> cp;
  std::vector<uint64_t> file;
  bool write(const std::string& path) const {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fwrite("LFRG", 1, 4, f);
    uint32_t n = (uint32_t)cp.size();
    fwrite(&n, 4, 1, f);
    for (size_t s = 0; s < cp.size(); ++s) {
      uint32_t k = (uint32_t)cp[s].size();
      fwrite(&k, 4, 1, f);
      fwrite(cp[s].data(), 8, k, f);
      fwrite(&file[s], 8, 1, f);
    }
    return fclose(f) == 0;
  }
  bool read(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char m[4];
    uint32_t n = 0;
    bool ok = fread(m, 1, 4, f) == 4 && !memcmp(m, "LFRG", 4) && fread(&n, 4, 1, f) == 1 && n <= 64;
    for (uint32_t s = 0; ok && s < n; ++s) {
      uint32_t k = 0;
      ok = fread(&k, 4, 1, f) == 1 && k <= 100000;
      std::vector<uint64_t> c(k);
      uint64_t fh = 0;
      ok = ok && fread(c.data(), 8, k, f) == k && fread(&fh, 8, 1, f) == 1;
      cp.push_back(c), file.push_back(fh);
    }
    fclose(f);
    return ok;
  }
};

void run(int scenario, std::vector<uint64_t>* checkpoints, bool dump) {
  begin_scenario();
  script(scenario, -1);
  uint64_t h = kFnv0;
  for (int i = 0; i < kPasses; ++i) {
    g_rytm = kFnv0;
    script(scenario, i);
    g_clk.pass();
    at(g_us + 250);
    mod::tick(now_us());
    uint64_t g[4] = {kFnv0, kFnv0, kFnv0, g_rytm};
    for (int l = 0; l < lfo::kLfos; ++l) {
      float w = lfo::out(l), off = 0;
      const lfo::Settings& s = lfo::get(l);
      const mod::Entry* e = s.target ? mod::find(lfo::tid_of(s.target, s.param)) : nullptr;
      if (e) off = e->off;
      g[0] = fnv(fnv(g[0], &w, sizeof w), &off, sizeof off);
    }
    lfo::Ahead a[lfo::kLfos];
    const int n = lfo::ahead_all(now_us(), 5333u, a);
    g[1] = fnv(g[1], &n, sizeof n);
    for (int k = 0; k < n; ++k) {
      uint8_t held = a[k].held ? 1 : 0;
      g[1] = fnv(fnv(fnv(g[1], &a[k].t, sizeof a[k].t), &a[k].dv, sizeof a[k].dv), &held, 1);
    }
    for (int vi = 0; vi < kVoices; ++vi) g[2] = fnv(g[2], v[vi].p, sizeof v[vi].p);
    h = fnv(h, g, sizeof g);
    if (dump)
      printf("%d %4d %016llx %016llx %016llx %016llx\n", scenario, i, (unsigned long long)g[0], (unsigned long long)g[1],
             (unsigned long long)g[2], (unsigned long long)g[3]);
    if (i % kEvery == kEvery - 1) checkpoints->push_back(h);
  }
}

std::string golden_path(const char* file, const char* name) {
  std::string f = file;
  return f.substr(0, f.rfind('/')) + "/golden/mod/" + name;
}

}  // namespace

int main(int argc, char** argv) {
#if SIDECAR_LFO_RYTM
  lfo::reset_links(0x1FFF);   // every track's LINK on: any track's LFO on any target (core/lfo.h)
  const char* mode = argc > 1 ? argv[1] : "";
  const bool dump = !strcmp(mode, "--dump");
  char tmpl[] = "/tmp/core_lfortg_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  // scenario 1's kit 4 (index 3): a file of its own
  wr_file(g_card + "/.rytm/lfo/RTG/k004.txt",
          "# Sidecar LFOs\nT1A V3 5 1 90 0 1 33 64 0\nT2A FX2 2 3 4 1 0 -21 64 0\nT5B O5 0 0 100 0 1 44 64 0\n");
  host_set_card(tmpl);
  hooks.to_rytm = out;
  at(g_us);
  CHECK(engine_begin());
  open_project("RTG");   // (before any hello: a hello with every caps bit turns the project slots on, rui1052)
  Golden g;
  for (int s = 0; s < kScenarios; ++s) {
    std::vector<uint64_t> cp;
    run(s, &cp, dump);
    // the kit file as saved (scenario 1: kit 4's; 0: the project's default, never written)
    at(g_us + 1100000);
    for (int k = 0; k < 8; ++k) idle_save();
    const std::string t = rd_file(g_card + "/.rytm/lfo/RTG/k004.txt") + rd_file(g_card + "/.rytm/lfo/RTG/k003.txt");
    g.cp.push_back(cp), g.file.push_back(fnv(kFnv0, t.data(), t.size()));
    if (!dump) printf("rt golden: scenario %d: %zu checkpoints, file text %zu bytes\n", s, cp.size(), t.size());
  }
  if (dump) return 0;
  const std::string path = golden_path(__FILE__, "lfo_rt_trace.bin");
  if (!strcmp(mode, "--record")) {
    CHECK(g.write(path));
    printf("test_lfo_rt_golden: recorded %s\n", path.c_str());
    return 0;
  }
  Golden want;
  if (!want.read(path)) fprintf(stderr, "rt golden: cannot read %s\n", path.c_str());
  CHECK(want.cp.size() == (size_t)kScenarios);
  for (int s = 0; s < kScenarios; ++s) {
    for (size_t k = 0; k < want.cp[s].size() || k < g.cp[s].size(); ++k)
      if (k >= want.cp[s].size() || k >= g.cp[s].size() || want.cp[s][k] != g.cp[s][k]) {
        fprintf(stderr, "rt golden: scenario %d, checkpoint %zu differs (passes %zu..%zu); run --dump here and on the base and diff\n",
                s, k, k * kEvery, k * kEvery + kEvery - 1);
        CHECK(false);
      }
    if (want.file[s] != g.file[s]) fprintf(stderr, "rt golden: scenario %d: the kit file's text differs\n", s);
    CHECK(want.file[s] == g.file[s]);
  }
  puts("test_lfo_rt_golden: ok");
#else
  (void)argc, (void)argv;
  puts("test_lfo_rt_golden: the Rytm targets are not in this build");
#endif
  return 0;
}
