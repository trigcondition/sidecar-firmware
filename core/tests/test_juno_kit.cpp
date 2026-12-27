// core/tests/test_juno_kit.cpp - a JUNO sound's CUT RES ENV ATK DEC REL are the kit's own: the Sidecar writes a patch's six over them (15) only when a
// hand chose that patch (voices.cpp WHOSE PATCH IS IT). A 03 or 04 is no choice: it carries what the voice plays, another kit's PAT, a lock's,
// an LFO's. Up to 0.6.1 each of them wrote.
#include <cstdio>
#include <cstring>
#include <vector>

#include "check.h"
#include "engine.h"
#include "lfo.h"
#include "machines.h"
#include "platform.h"
#include "ui/extra.h"
#include "ui/remote.h"
#include "voices.h"

using namespace core;
typedef std::vector<uint8_t> Msg;
static std::vector<Msg> g_out;
static void out(const uint8_t* m, int n) { g_out.emplace_back(m, m + n); }
static uint64_t g_us = 1000000;
static uint32_t g_ms = 1000;
static void later(int ms) {
  for (int i = 0; i < ms; i += 10) host_fake_time(true, g_us += 10000), ui::remote_tick(g_ms += 10);
}
static void sx(Msg m) {
  m.insert(m.begin(), {0xF0, 0x7D, 0x52, 0x54}), m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static void report(int cmd, int pat, const uint8_t* six) {   // a 04 (note 60) or 03 of BD's voice, JUNO
  Msg m = {(uint8_t)cmd, kJuno};
  if (cmd == 0x04) m.push_back(60), m.push_back(100);
  m.push_back((uint8_t)pat), m.push_back(0);
  for (int k = 1; k < 16; ++k) m.push_back(k < 7 ? six[k - 1] : k == 7 ? 127 : 0), m.push_back(0);
  sx(m);
}
static void both(int pat, const uint8_t* six) { report(0x04, pat, six), report(0x03, pat, six); }
static void src(int pat, const uint8_t* six) {   // the SRC page's values of BD's sound: all 16 (six), or PAT alone (null)
  Msg m = {0x2A, 1, 0, 0, (uint8_t)(six ? 16 : 1), (uint8_t)pat, 0};
  for (int k = 1; six && k < 16; ++k) m.push_back(k < 7 ? six[k - 1] : 0), m.push_back(0);
  sx(m);
}
static void sliders(int pat, uint8_t* six) {
  static const int kSix[6] = {5, 6, 7, 11, 12, 14};   // (voices.cpp kJunoByte)
  for (int i = 0; i < 6; ++i) six[i] = juno::kPatches[pat].b[kSix[i]] & 0x7F;
}
static int writes(const uint8_t* six = nullptr) {   // the 15s since the last look; six: all of them these
  int n = 0;
  for (const Msg& m : g_out)
    if (m[1] == 0x7D && m[4] == 0x15) {
      CHECK(!six || !memcmp(m.data() + 6, six, 6));
      ++n;
    }
  g_out.clear();
  return n;
}
static bool plays(const uint8_t* six) {
  for (int i = 0; i < 6; ++i)
    if ((int)v[0].p[1 + i] != six[i]) return false;
  return true;
}
static void machine(int m, int flag) { sx({0x33, 1, 0, 1, (uint8_t)m, (uint8_t)flag}); }
static void list_open(bool on) {   // 2B: the Rytm's top view is the machine list (OS 1.74), or the SRC page
  const uint32_t vt = on ? 0x401E5EA4u : 0x401E0000u;
  sx({0x2B, 1, 1, 1, (uint8_t)(vt >> 28 & 15), (uint8_t)(vt >> 21 & 127), (uint8_t)(vt >> 14 & 127), (uint8_t)(vt >> 7 & 127), (uint8_t)(vt & 127), 0});
}

// The Rytm's SRC page: a 2A at each UI tick (50 ms) with the span of the words that changed. A 15 lands in the words at the next tick, or (late) at the
// next draw, which a detent makes: then the 2A of that detent carries P1 and the six of the detent before
struct Page {
  uint8_t w[8] = {}, said[8] = {}, six[6] = {};
  size_t seen = 0;
  bool pending = false;
  void take() {
    for (; seen < g_out.size(); ++seen)
      if (g_out[seen][4] == 0x15) memcpy(six, g_out[seen].data() + 6, 6), pending = true;
  }
  void land() {
    if (pending) memcpy(w + 1, six, 6), pending = false;
  }
  void tick() {
    int lo = 8, hi = -1;
    for (int k = 0; k < 8; ++k)
      if (w[k] != said[k]) lo = lo > 7 ? k : lo, hi = k;
    if (hi >= 0) {
      Msg m = {0x2A, 1, 0, (uint8_t)lo, (uint8_t)(hi - lo + 1)};
      for (int k = lo; k <= hi; ++k) m.push_back(w[k]), m.push_back(0), said[k] = w[k];
      sx(m);
    }
    take(), later(50);
  }
};
static void turned_fast() {   // 1..10 detents, 50..200 ms apart: the six in the kit are the last patch's
  const uint8_t own[6] = {11, 12, 13, 14, 15, 16};
  uint8_t want[6];
  int bad = 0;
  for (int gap = 1; gap <= 4; ++gap)
    for (int n = 1; n <= 10; ++n)
      for (int late = 0; late < 2; ++late) {
        g_out.clear();
        Page p;
        p.w[0] = 20, memcpy(p.w + 1, own, 6), p.w[7] = 127, memcpy(p.said, p.w, 8);
        both(20, own), src(20, own), later(50);
        for (int d = 0; d < n; ++d) {
          p.land(), ++p.w[0], p.tick();
          for (int g = 1; g < gap; ++g) {
            if (!late) p.land();
            p.tick();
          }
        }
        for (int g = 0; g < 6; ++g) p.land(), p.tick();
        sliders(p.w[0], want);
        if (memcmp(want, p.w + 1, 6)) ++bad;
      }
  printf("  PAT turned over several detents: %d of 80 end with another patch's knobs\n", bad);
  CHECK(bad == 0);
  g_out.clear();
}
static int g_kit = 0;
static void plaits_then_juno(const uint8_t* own) {   // the track plays PLAITS; then, stopped, another kit with JUNO (PAT 20) on it
  machine(44, kPlaits), sx({0x3B, 1, (uint8_t)(g_kit ^= 1)}), later(700);
  Msg m = {0x04, kPlaits, 60, 100};
  for (int k = 0; k < 16; ++k) m.push_back(64), m.push_back(0);
  sx(m), later(300);
  machine(41, kJuno), sx({0x3B, 1, (uint8_t)(g_kit ^= 1)}), src(20, own), later(700), g_out.clear();
}
static void pick(int from, int to) {   // the bank list: the cursor on another row, YES, the Rytm's "written"
  ui::src_bank_list(0, 0, kJuno, from, 1, 0), ui::src_bank_enc(0, to - from, false), ui::src_bank_list(0, 0, kJuno, from, 0, 1), sx({0x48, 1, 0, 0, 0});
}
static void before_the_first_hit() {   // chosen while the voice still plays another machine: the patch's six with its first JUNO hit
  const uint8_t own[6] = {21, 22, 23, 24, 25, 26}, own2[6] = {31, 32, 33, 34, 35, 36};
  uint8_t patch[6];
  plaits_then_juno(own), src(22, nullptr), src(23, nullptr), later(300);
  sx({0x33, 1, 0, 1, 41, kJuno}), sx({0x3B, 1, (uint8_t)g_kit});   // a page opened meanwhile: the same machines, the same kit
  sliders(23, patch), both(23, own), later(300);
  CHECK(writes(patch) == 1 && plays(patch));
  both(23, patch), later(300);
  CHECK(writes() == 0);
  plaits_then_juno(own), pick(20, 40), later(300);
  sliders(40, patch), both(40, own), later(300);
  CHECK(writes(patch) == 1 && plays(patch));
  plaits_then_juno(own), src(23, nullptr), later(300), both(50, own), later(300);   // the first hit has a PAT lock: at the next one without
  CHECK(writes() == 0);
  sliders(23, patch), both(23, own), later(300);
  CHECK(writes(patch) == 1);
  // forgotten: another kit, its 3B after its first hit (with the same PAT, too), another project
  for (int pat : {20, 23}) {
    plaits_then_juno(own), src(23, nullptr), later(300);
    both(pat, own2), later(50), sx({0x3B, 1, (uint8_t)(g_kit ^= 1)}), src(pat, own2), later(300), both(pat, own2), later(300);
    CHECK(writes() == 0 && plays(own2));
  }
  plaits_then_juno(own), src(23, nullptr), later(300), sx({0x10, 'N', 'E', 'W'}), later(300), both(23, own), later(300);
  CHECK(writes() == 0);
  // ... the kit loaded again (PAT back as it was), a JUNO sound loaded, a knob of the six turned, another machine chosen
  plaits_then_juno(own), src(23, nullptr), later(300), src(20, nullptr), both(20, own), later(300);
  CHECK(writes() == 0);
  plaits_then_juno(own), pick(20, 40), later(300), src(20, nullptr), both(20, own), later(300);
  CHECK(writes() == 0);
  plaits_then_juno(own), src(23, nullptr), later(300), sx({0x2A, 1, 0, 0, 7, 60, 0, 31, 0, 32, 0, 33, 0, 34, 0, 35, 0, 36, 0}), both(60, own2), later(300);
  CHECK(writes() == 0);
  uint8_t cut[6] = {99, 22, 23, 24, 25, 26};
  plaits_then_juno(own), src(23, nullptr), later(300), sx({0x2A, 1, 0, 1, 1, 99, 0}), both(23, cut), later(300);
  CHECK(writes() == 0 && plays(cut));
  machine(44, kPlaits), later(700), list_open(true), machine(41, kJuno), src(0, own), list_open(false), later(500);
  sx({0x2A, 1, 0, 1, 1, 99, 0}), later(2000), both(0, cut), later(300);
  CHECK(writes() == 0 && plays(cut));
  plaits_then_juno(own), src(23, nullptr), later(300), list_open(true), machine(44, kPlaits), list_open(false), later(500), machine(41, kJuno), src(23, own),
      both(23, own), later(500);
  CHECK(writes() == 0);
  // a shared voice: RS on JUNO, CP on PLAITS and heard last (or nothing heard yet): the Rytm takes a 15 for the track that hit last
  for (int heard = 0; heard < 2; ++heard) {
    voice_reports_forget();
    sx({0x33, 1, 2, 2, 41, kJuno, 44, kPlaits}), later(300);
    Msg cp = {0x04, kPlaits | 7, 60, 100}, page = {0x2A, 1, 2, 0, 16, 20, 0}, rs = {0x04, kJuno | 7, 60, 100, 23, 0};
    for (int k = 0; k < 16; ++k) cp.push_back(64), cp.push_back(0);
    for (int k = 1; k < 16; ++k)
      for (Msg* m : {&page, &rs}) m->push_back(k < 7 ? own[k - 1] : 0), m->push_back(0);
    if (heard) sx(cp);
    sx(page), later(300), writes(), sx({0x2A, 1, 2, 0, 1, 23, 0}), later(300);
    CHECK(writes() == 0);
    sliders(23, patch), sx(rs), later(300);
    CHECK(writes(patch) == 1);
  }
}

int main() {
  host_fake_time(true, g_us);
  hooks.to_rytm = out;
  engine_begin();
  machine(41, kJuno), sx({0x3B, 1, 0});
  const uint8_t k1[6] = {11, 12, 13, 14, 15, 16}, k2[6] = {21, 22, 23, 24, 25, 26};
  uint8_t patch[6];
  // ---- no hand: nothing is written
  both(3, k1);
  CHECK(writes() == 0 && plays(k1));   // the first reports after the start
  src(3, k1), later(200);
  CHECK(writes() == 0);                // the SRC page opened
  both(20, k2), later(200), sx({0x3B, 1, 1}), src(20, k2), report(0x03, 20, k2);
  CHECK(writes() == 0 && plays(k2));   // another kit, its 3B 200 ms after its first hit
  sx({0x3B, 1, 0}), src(3, nullptr), both(3, k1);
  CHECK(writes() == 0 && plays(k1));   // and back: the first PAT on the SRC page after a change is the kit's
  sx({0x3B, 1, 1}), src(20, k2), both(20, k2);
  for (int i = 0; i < 3; ++i) {        // a step that locks PAT, with 03s (the Rytm's LFO on any knob), then one that does not
    both(50, k2), later(200), report(0x03, 50, k2);
    CHECK(plays(k2));                  // (the locked patch with the sound's own knobs)
    both(20, k2), later(200);
  }
  sx({0x2A, 1, 0x40, 0, 1, 50, 0}), later(50);   // a held step's PAT on the SRC page
  CHECK(writes() == 0);
  sx({0x2A, 1, 0, 0, 3, 60, 0, 21, 0, 22, 0}), both(60, k2), later(200);   // a JUNO sound loaded: several values at once
  CHECK(writes() == 0);
  src(20, k2), both(20, k2), juno_relist(true);  // a project's own list read
  CHECK(writes() == 0);
  machine(44, kPlaits), later(50), machine(41, kJuno), src(20, k2), both(20, k2), later(500);   // JUNO by no hand: another kit's 33, an undo
  CHECK(writes() == 0 && plays(k2));
  {   // the Sidecar's LFO on PAT: the sound itself never changes
    const lfo::Settings was = lfo::get(0);
    lfo::Settings l = was;
    l.target = lfo::kTVoice, l.param = 0, l.depth = 40, l.rate = 20;
    CHECK(lfo::set(0, l));
    for (int i = 0; i < 20; ++i) {
      report(0x03, 20, k2);
      for (int u = 0; u < 50; ++u) host_fake_time(true, g_us += 1000), lfo::tick((uint32_t)g_us);
    }
    CHECK(writes() == 0 && juno_pat[0] == 20);
    lfo::set(0, was), report(0x03, 20, k2), writes();
  }
  // ---- by hand: the patch's six, once
  sliders(23, patch), src(23, nullptr), report(0x03, 23, k2);
  CHECK(writes(patch) == 1 && plays(patch));   // PAT turned: the SRC page's value first, then its 03
  report(0x03, 23, patch), src(23, patch);
  sliders(24, patch), report(0x03, 24, k1), src(24, nullptr);
  CHECK(writes(patch) == 1 && plays(patch));   // the 03 first
  report(0x03, 24, patch), sliders(20, patch), report(0x03, 20, k1), src(20, nullptr);
  CHECK(writes(patch) == 1 && plays(patch));   // back to a PAT heard before
  ui::src_bank_list(0, 0, kJuno, 20, 1, 0), ui::src_bank_enc(0, 20, false), ui::src_bank_list(0, 0, kJuno, 20, 0, 1);
  sliders(40, patch), sx({0x48, 1, 0, 0, 0});
  CHECK(writes(patch) == 1 && plays(patch));   // the bank list
  // JUNO chosen in the machine list: when the list is closed on it. Only looked at, or NO: nothing
  machine(44, kPlaits), later(400), list_open(true), machine(41, kJuno), src(0, k1), later(300);
  CHECK(writes() == 0);
  machine(44, kPlaits), src(0, k1), list_open(false), later(400);
  CHECK(writes() == 0);
  list_open(true), machine(41, kJuno), src(0, k1), list_open(false), both(0, k1), later(400);
  sliders(0, patch);
  CHECK(writes(patch) == 1 && plays(patch));
  both(0, patch), later(400);
  CHECK(writes() == 0);
  turned_fast();
  before_the_first_hit();
  printf("test_juno_kit: ok\n");
  return 0;
}
