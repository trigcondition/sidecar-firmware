// core/tests/test_lfo26.cpp - 0.5.0's LFO FINAL (the owner, 2026-11-12; notes rytm-param-mod.md): 26 LFOs on the Pi,
// two a track (T1..T12 and the FX track: A and B). The count and the names (console, JSON, file); A may target
// anything, B the Sidecar's targets only - never the Rytm (set, the console, the page's TGT list, a file's line); an old
// per-kit file's LFO i becomes track i's A with its target; the Rytm-screen page shows the selected track's pair (the
// Rytm's 49 1 2), FUNC + A steps the track (the FX pair with a 0026 that reports sound tracks only), and the FX track
// itself once a 0026 names it (49 1 2 12). 0.5.0 owner test (2026-11-13): an LFO on a Rytm param made the whole Rytm
// slow, so no LFO, A or B, targets the Rytm any more (RT1..RT12, RFX): refused everywhere, a file's line loads OFF.
#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp, access

#include "check.h"
#include "device/device.h"
#include "device/digitakt.h"
#include "timing.h"
#include "core.h"
#include "machines.h"
#include "mod/mod.h"
#include "store/store.h"
#include "ui/extra.h"
#include "ui/remote.h"

using namespace core;

static uint64_t g_us = 1000000;
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static std::string g_card;
static void loaded() {
  for (int i = 0; i < 100000 && project_loading(); ++i) idle_save();
  CHECK(!project_loading());
}
static std::string rd_file(const std::string& p) {
  std::string s;
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return s;
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
static void wr_file(const std::string& p, const std::string& text) {
  CHECK(system(("mkdir -p \"$(dirname '" + p + "')\"").c_str()) == 0);
  FILE* f = fopen(p.c_str(), "wb");
  CHECK(f);
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}
static void to_project(const char* name) {   // 0x10: the Rytm's project; its files into the store, then its LFOs
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, 0x10};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
  loaded();
}
static void kit(int k) {
  const uint8_t m[8] = {0xF0, 0x7D, 0x52, 0x54, 0x3B, 1, (uint8_t)k, 0xF7};
  engine_sysex(m, 8);
}
static void saved() {   // a second after the last change: idle_save writes it
  at(g_us + 1100000);
  for (int i = 0; i < 8; ++i) idle_save();
}
static bool cmd(const char* c, std::string* out = nullptr) {
  char o[4096];
  bool ok = lfo::command(c, o, sizeof o) && !strstr(o, "cannot") && !strstr(o, "lfo=N");
  if (out) *out = o;
  return ok;
}
static int target(const char* n) { return lfo::target_from_name(n); }

// ---- the console's listing: all 26 in the Pi's 1400 B buffer (cores.cpp); a smaller buffer is cut with "...", not silently
static void console_listing() {
  lfo::reset();
  for (int i = 0; i < lfo::kLfos; ++i) {
    char c[40];
    snprintf(c, sizeof c, "lfo=%d:tgt:%s", i + 1, lfo::slot_of(i) ? "v2" : "i1");
    CHECK(cmd(c));
    snprintf(c, sizeof c, "lfo=%d:dep:-64", i + 1);
    CHECK(cmd(c));
  }
  char big[1400];
  CHECK(lfo::command("lfo", big, sizeof big));
  printf("lfo26: the console listing of 26 LFOs: %d of 1400 bytes\n", (int)strlen(big));
  CHECK(strstr(big, "FXA I1") && strstr(big, ", FXB V2") && strstr(big, "T12B V2") && !strstr(big, "..."));
  char small[200];
  CHECK(lfo::command("lfo", small, sizeof small));
  CHECK(strlen(small) < sizeof small && strlen(small) > 100 && !strcmp(small + strlen(small) - 3, "..."));
  lfo::reset();
}

// ---- the count and the names
static void count_and_names() {
  lfo::reset();
  static_assert(lfo::kLfos == 26 && lfo::kPerTrack && lfo::kTracks == 13, "the Pi: 26 LFOs, two a track");
  char b[8];
  CHECK(!strcmp(lfo::lfo_name(0, b, sizeof b), "T1A") && !strcmp(lfo::lfo_name(1, b, sizeof b), "T1B"));
  CHECK(!strcmp(lfo::lfo_name(23, b, sizeof b), "T12B") && !strcmp(lfo::lfo_name(24, b, sizeof b), "FXA") &&
        !strcmp(lfo::lfo_name(25, b, sizeof b), "FXB"));
  for (int i = 0; i < lfo::kLfos; ++i) {
    CHECK(lfo::lfo_of(lfo::track_of(i), lfo::slot_of(i)) == i);
    CHECK(lfo::lfo_index(lfo::lfo_name(i, b, sizeof b)) == i);
  }
  CHECK(lfo::lfo_index("t12b") == 23 && lfo::lfo_index("fxa") == 24 && lfo::lfo_index("26") == 25);
  CHECK(lfo::lfo_index("27") < 0 && lfo::lfo_index("T13A") < 0 && lfo::lfo_index("T0A") < 0 && lfo::lfo_index("T3C") < 0);
  CHECK(cmd("lfo=26:dep:5") && lfo::get(25).depth == 5);
  std::string o;
  CHECK(cmd("lfo=FXB:dep:-7", &o) && lfo::get(25).depth == -7 && o.find("lfo: FXB OFF") == 0);
  CHECK(cmd("lfo=t3a:tgt:v2") && lfo::get(4).target == lfo::kTVoice + 1);
  CHECK(!cmd("lfo=27:dep:1", &o) && o.find("lfo=N") != std::string::npos && o.find("T1A..T12B FXA FXB") != std::string::npos);
  CHECK(!cmd("lfo=T13A:dep:1") && !cmd("lfo=FXC:dep:1"));
  CHECK(cmd("lfo", &o) && o.find("lfo: T1A OFF") == 0 && o.find("T3A V2") != std::string::npos);
  static char j[lfo::kJsonCap];
  int n = lfo::json(j, sizeof j);
  CHECK(n > 0 && n < (int)sizeof j && strstr(j, "\"lfo\":{\"n\":26,\"pt\":1,") && strstr(j, "\"full\":0"));
  int cards = 0;
  for (const char* p = j; (p = strstr(p, "{\"tgt\":")); ++p) ++cards;
  CHECK(cards == 26);
  printf("lfo26: 26 LFOs, T1A..T12B FXA FXB on the console, the JSON (%d B) and the file\n", n);
}

// ---- no LFO on the Rytm (0.5.0 owner test): A and B the Sidecar's targets only
static void a_and_b_targets() {
  lfo::reset();
  lfo::Settings s;
  lfo::defaults(&s);
  s.target = (uint8_t)target("RT1"), s.param = 0;
  CHECK(!lfo::set(0, s) && lfo::get(0).target == 0);                // T1A: refused
  CHECK(!lfo::set(1, s) && lfo::get(1).target == 0);                // T1B: refused
  s.target = (uint8_t)target("RFX");
  CHECK(!lfo::set(24, s) && !lfo::set(25, s) && lfo::get(24).target == 0 && lfo::get(25).target == 0);
  for (int i = 0; i < lfo::kLfos; ++i) {
    for (int t = 0; t < lfo::kTargets; ++t) {
      bool rytm = t >= lfo::kTRt && t <= lfo::kTRfx;
      CHECK(lfo::target_ok(i, t) == !rytm);
    }
    CHECK(lfo::target_max(i) == lfo::kTRt - 1);
  }
  // the Sidecar targets: voices, inserts, the master, the send FX, the sends, the OUT routes - A and B alike
  for (const char* t : {"V1", "FX2", "I3", "B2", "O4", "M1", "MFX", "S7", "X8"}) {
    char c[32];
    snprintf(c, sizeof c, "lfo=T5B:tgt:%s", t);
    CHECK(cmd(c) && lfo::get(9).target == target(t));
    snprintf(c, sizeof c, "lfo=T5A:tgt:%s", t);
    CHECK(cmd(c) && lfo::get(8).target == target(t));
  }
  std::string o;
  CHECK(!cmd("lfo=T5B:tgt:rt5", &o) && o.find("cannot") != std::string::npos && lfo::get(9).target == target("X8"));
  CHECK(!cmd("lfo=T5A:tgt:rt5", &o) && o.find("cannot") != std::string::npos && lfo::get(8).target == target("X8"));
  CHECK(!cmd("lfo=2:tgt:rfx") && !cmd("lfo=FXB:tgt:65") && !cmd("lfo=FXA:tgt:rfx") && lfo::get(25).target == 0 &&
        lfo::get(24).target == 0);
  // the TGT lists: A's the same as B's, no RT / RFX entry
  CHECK(lfo::target_count() == lfo::kTRt);
  CHECK(lfo::target_pos(lfo::kTRt) < 0 && lfo::target_pos(lfo::kTRfx) < 0);
  printf("lfo26: no LFO on the Rytm: A and B refuse RT / RFX (set, console, target lists)\n");
}

// ---- a file's line on the Rytm (A or B): it loads OFF, the file is not locked (the next save drops it)
static void b_line_on_the_rytm() {
  const std::string f = g_card + "/.rytm/lfo/BRT/k001.txt";
  const std::string text = "# Sidecar LFOs\nT1A RT1 30 0 64 0 0 20 64\nT1B RT2 30 0 64 0 0 20 64\nT2A V2 3 0 64 0 0 9 64\n";
  wr_file(f, text);
  to_project("BRT");
  kit(0);
  CHECK(lfo::kit() == 0 && lfo::get(2).target == lfo::kTVoice + 1);
  // (2026-12-11 boot order: the switch is off while the file loads after a reboot: the targets are KEPT, they just do not run)
  CHECK(lfo::get(0).target == target("RT1") && lfo::get(1).target == target("RT2"));   // the A and the B line load as written
  CHECK(!lfo::target_ok(5, target("RT1")));                                            // (a new Rytm target is still refused)
  CHECK(cmd("lfo=T3A:dep:4"));
  CHECK(cmd("lfo=T1A:dep:7") && lfo::get(0).depth == 7);   // a kept entry can still be edited, with the switch off
  saved();
  // not locked: the edit is saved, A and B stay in the file, the others kept
  const std::string now = rd_file(f);
  CHECK(now != text && now.find("T3A OFF 0 0 64 0 0 4 64") != std::string::npos);
  CHECK(now.find("T1B RT2") != std::string::npos && now.find("T1A RT1") != std::string::npos &&
        now.find("T2A V2 3 0 64 0 0 9 64") != std::string::npos);
  to_project("BRT");
  kit(0);
  CHECK(lfo::get(0).target == target("RT1") && lfo::get(1).target == target("RT2") && lfo::get(4).depth == 4);
  printf("lfo26: a file's A or B line on the Rytm is kept while the switch is off, the file is saved as usual\n");
}

// ---- an old per-kit file: LFO i -> track i's A, its target kept; written back in the new names
static void old_file_migrates() {
  const std::string f = g_card + "/.rytm/lfo/MIG/k001.txt";
  wr_file(f, "# Sidecar LFOs: N TARGET PARAM WAVE RATE SYNC RETRIG DEPTH BASE DESIGN\n"
             "1 V3 2 1 64 0 0 10 64\n"
             "2 FX1 1 4 7 1 2 -12 64\n"
             "5 I2 9 0 30 0 0 22 64\n"
             "8 RT8 30 0 100 0 1 -20 64\n");
  to_project("MIG");
  kit(0);
  CHECK(lfo::kit() == 0);
  CHECK(lfo::get(0).target == lfo::kTVoice + 2 && lfo::get(0).param == 2 && lfo::get(0).depth == 10);   // T1A
  CHECK(lfo::get(2).target == lfo::kTFx && lfo::get(2).wave == 4 && lfo::get(2).sync == 1 && lfo::get(2).retrig == 2 &&
        lfo::get(2).depth == -12);                                                                       // T2A
  CHECK(lfo::get(8).target == target("I2") && lfo::get(8).param == 9 && lfo::get(8).depth == 22);      // T5A
  CHECK(lfo::get(14).target == target("RT8") && lfo::get(14).depth == -20);   // T8A: a Rytm target is kept (the switch is off: it only does not run)
  for (int i = 0; i < lfo::kLfos; ++i)
    if (lfo::slot_of(i) == 1 || (i != 0 && i != 2 && i != 8 && i != 14)) CHECK(lfo::get(i).target == 0);   // the rest OFF
  lfo::Settings keep[lfo::kLfos];
  for (int i = 0; i < lfo::kLfos; ++i) keep[i] = lfo::get(i);
  // an edit writes the file in the new names (an older build reads none of its lines: it never writes over it)
  CHECK(cmd("lfo=FXB:tgt:mfx") && cmd("lfo=FXB:dep:3"));
  keep[25] = lfo::get(25);
  saved();
  std::string t = rd_file(f);
  CHECK(t.find("\nT1A V3 2 1 64 0 0 10 64 ") != std::string::npos && t.find("\nT2A FX1 1 4 7 1 2 -12 ") != std::string::npos);
  CHECK(t.find("\nT8A RT8 30 0 100 0 1 -20 ") != std::string::npos && t.find("\nFXB MFX 1 ") != std::string::npos);
  CHECK(t.find("\n1 ") == std::string::npos && t.find("\nT12B ") != std::string::npos);
  int lines = 0;
  for (char c : t) lines += c == '\n';
  CHECK(lines == 2 + 26);   // (0.6.0: the #LINK line)
  lfo::reset();
  project_fill_begin();   // again from the card: the same 26
  loaded();
  kit(0);
  for (int i = 0; i < lfo::kLfos; ++i) CHECK(!memcmp(&lfo::get(i), &keep[i], sizeof keep[i]));
  printf("lfo26: an old file's LFO i is track i's A (targets kept), saved back as T1A..FXB\n");
}

// ---- the Rytm-screen page: the selected track's pair
static int g_masks_encs = -1;
static std::vector<uint8_t> g_mask;        // the last 37's payload after the version: 3 encoder bytes, then the keys'
static std::vector<int> g_claims;          // each 4A 7E's flags byte
static int g_closes = 0;
static std::string g_texts;
static void capture(const uint8_t* d, int len) {
  if (len > 13 && d[4] == 0x3D) g_texts += std::string((const char*)d + 12, (size_t)(len - 13)) + "|";
  if (len >= 10 && d[4] == 0x37) g_masks_encs = d[6] | d[7] << 7, g_mask.assign(d + 6, d + len - 1);
  if (len == 9 && d[4] == 0x4A && d[6] == 0x7E) g_claims.push_back(d[7]);
  if (len >= 8 && d[4] == 0x3A && d[len - 2] == 0) ++g_closes;   // 3A <page> 0: the host asks the page closed
}
static bool mask_key(int k) { return 3 + k / 7 < (int)g_mask.size() && (g_mask[3 + k / 7] >> (k % 7) & 1); }
static void rx(std::vector<uint8_t> body) {
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
static uint32_t g_ms = 0;
static void ticks() {
  for (int i = 0; i < 10; ++i) ui::remote_tick(g_ms += 10);
}
static void key(int code) { rx({0x31, 1, (uint8_t)(code >> 7), (uint8_t)(code & 0x7F), 1}), rx({0x31, 1, (uint8_t)(code >> 7), (uint8_t)(code & 0x7F), 0}), ticks(); }
static void enc(int e, int d, bool func = false) {   // 32 <enc> <64 + d> <FUNC held>
  rx({0x32, 1, (uint8_t)e, (uint8_t)(64 + d), (uint8_t)(func ? 1 : 0)});
  ticks();
}
static void select_track(int t) {   // 49 1 2 <track> <machine> <name 12 B>: the Rytm's selected track
  std::vector<uint8_t> b = {0x49, 1, 2, (uint8_t)t, (uint8_t)(t == 12 ? 0x7F : 0)};
  const char* nm = t == 12 ? "FX" : "BD HARD";
  for (int i = 0; i < 12; ++i) b.push_back((uint8_t)(i < (int)strlen(nm) ? nm[i] : 0));
  rx(b);
  ticks();
}
static bool shown(const char* s) { return g_texts.find(std::string("|") + s + "|") != std::string::npos; }
static void page_pair() {
  lfo::reset();
  hooks.to_rytm = capture;
  g_ms = now_ms();
  g_texts = "|";
  rx({0x30, 1, 1, 1, 0});   // UP + LFO (0026: 30 <open> <page 1> 0)
  ticks();
  CHECK(ui::remote_stats().page == 3 && g_masks_encs == 0xFF);
  // no track named yet: T1's pair; A walks A <-> B only
  CHECK(shown("SIDECAR LFO 1") && shown("T1 OFF"));
  g_texts = "|";
  key(0x41);   // RIGHT: LFO 2 (knob A is FADE, FUNC + H LINK since 0.6.0: page_link)
  CHECK(shown("SIDECAR LFO 2"));
  key(0x41);   // stays on 2
  for (int i = 0; i < 20; ++i) enc(1, 30);   // B's TGT: the list ends before RT1
  CHECK(lfo::get(1).target == lfo::kTRt - 1);
  key(0x40);
  for (int i = 0; i < 20; ++i) enc(1, 30);   // A's: the same end (no Rytm target, 0.5.0 owner test)
  CHECK(lfo::get(0).target == lfo::kTRt - 1);
  // the Rytm selects track 7: its pair, the same slot (A)
  g_texts = "|";
  select_track(6);
  CHECK(shown("T7 OFF"));
  key(0x41);   // RIGHT: B
  enc(3, 4);   // D: depth of T7 B
  CHECK(lfo::get(13).depth == 32 + 4 && lfo::get(12).depth == 32);
  g_texts = "|";
  enc(3, 1);
  CHECK(shown("LFO 2 DEPTH:+37"));
  key(0x40);   // LEFT: A
  // FUNC + A: the track the page shows (the FX pair with today's 0026, which never names track 12)
  g_texts = "|";
  for (int i = 0; i < 6; ++i) enc(0, 1, true);
  CHECK(shown("FX OFF"));
  enc(4, 1);   // E: FX A's wave
  CHECK(lfo::get(24).wave == 1);
  // the Rytm selects another track: the page follows it again
  g_texts = "|";
  select_track(2);
  CHECK(shown("T3 OFF"));
  // a 0026 that names the FX track (the proposed 49 1 2 12): the page shows FX's pair; a sound track again after
  g_texts = "|";
  select_track(12);
  CHECK(shown("FX OFF") && ui::remote_lfo_track(nullptr) == 12);
  uint32_t g0 = 0;
  CHECK(ui::remote_selected_track(&g0) == 2);   // (every other reader keeps the sound track)
  g_texts = "|";
  select_track(4);
  CHECK(shown("T5 OFF"));
  // the design view's title names the LFO
  g_texts = "|";
  key(0x44);
  CHECK(shown("T5 LFO 1 DESIGN"));
  key(0x45);
  printf("lfo26: the page shows the selected track's pair (A / B), FUNC + A the track, FX by 49 1 2 12\n");
}

// ---- 0.6.0: own track and LINK (docs/lfo.md). A track's two LFOs take the track's own targets only; the track's LINK
// gives them every target again. kTv: core/ui/remote.cpp kTrackVoice.
static const int kTv[12] = {0, 2, 7, 7, 1, 3, 5, 5, 4, 4, 6, 6};
static bool rytm_target(int t) { return t >= lfo::kTRt && t <= lfo::kTRfx; }
static void own_table() {
  lfo::reset_links(0);
  lfo::reset();
  for (int tr = 0; tr < 12; ++tr)
    for (int t = 0; t < lfo::kTargets; ++t) {
      const int v = kTv[tr];
      const bool want = t == lfo::kTVoice + v || t == lfo::kTIns + v || t == lfo::kTOut + v || t == lfo::kTIsnd + v || t == lfo::kTSnd + tr;
      CHECK(lfo::own(tr, t) == want);
    }
  for (int t = 0; t < lfo::kTargets; ++t) {   // the FX track: FX1 FX2, the buses' chains B1..B3, M1 M2, MFX
    const bool want = t == lfo::kTFx || t == lfo::kTFx + 1 || (t >= lfo::kTIns + 8 && t < lfo::kTOut) || t == lfo::kTMaster ||
                      t == lfo::kTMaster + 1 || t == lfo::kTMfx;
    CHECK(lfo::own(12, t) == want);
  }
  CHECK(!lfo::own(-1, 1) && !lfo::own(13, 1) && !lfo::own(0, -1) && !lfo::own(0, lfo::kTargets));
  // the default: LINK off on every track - OFF and the own set, nothing else, never the Rytm
  CHECK(lfo::link_bits() == 0);
  for (int i = 0; i < lfo::kLfos; ++i) {
    CHECK(!lfo::link(lfo::track_of(i)));
    for (int t = 0; t < lfo::kTargets; ++t) CHECK(lfo::target_ok(i, t) == (t == 0 || lfo::own(lfo::track_of(i), t)));
  }
  CHECK(cmd("lfo=T3A:tgt:v8") && lfo::get(4).target == target("V8"));          // RS: voice 8
  CHECK(cmd("lfo=T3B:tgt:s3") && lfo::get(5).target == target("S3"));
  CHECK(cmd("lfo=T4A:tgt:i8") && cmd("lfo=T4B:tgt:s4"));                       // CP shares RS's voice; its own send
  CHECK(!cmd("lfo=T3A:tgt:fx1") && !cmd("lfo=T3A:tgt:v1") && !cmd("lfo=T3B:tgt:s4") && !cmd("lfo=T3B:tgt:b1"));
  CHECK(lfo::get(4).target == target("V8") && lfo::get(5).target == target("S3"));
  CHECK(cmd("lfo=FXA:tgt:mfx") && cmd("lfo=FXB:tgt:b2") && !cmd("lfo=FXB:tgt:v1") && !cmd("lfo=FXA:tgt:s1"));
  lfo::Settings s = lfo::get(0);
  s.target = (uint8_t)target("FX1");
  CHECK(!lfo::set(0, s) && lfo::get(0).target == 0);                            // set() itself holds the rule
  s.target = 0;
  CHECK(lfo::set(0, s));                                                        // OFF: always
  // LINK on, one track: its two LFOs take every Sidecar target at once; the other tracks keep their own
  CHECK(lfo::set_link(2, true) && lfo::link(2) && lfo::link_bits() == 4u);
  for (int t = 0; t < lfo::kTargets; ++t) {
    CHECK(lfo::target_ok(4, t) == !rytm_target(t) && lfo::target_ok(5, t) == !rytm_target(t));
    CHECK(lfo::target_ok(6, t) == (t == 0 || lfo::own(3, t)));
  }
  CHECK(cmd("lfo=T3A:tgt:fx1") && cmd("lfo=T3B:tgt:v1") && !cmd("lfo=T3A:tgt:rt3") && !cmd("lfo=T4A:tgt:fx1"));
  lfo::reset();
  CHECK(lfo::link_bits() == 0);
  printf("lfo26: own sets of the 13 tracks; LINK off: OFF + own only; LINK on: every Sidecar target\n");
}

// ---- the TGT lists per LFO: the own list while LINK is off, the whole list while it is on
static void link_lists() {
  lfo::reset();
  const int want3[6] = {0, target("V8"), target("I8"), target("O8"), target("S3"), target("X8")};   // T3 (RS)
  for (int i = 4; i <= 5; ++i) {
    CHECK(lfo::target_count(i) == 6);
    for (int k = 0; k < 6; ++k) CHECK(lfo::target_at(i, k) == want3[k] && lfo::target_pos(i, want3[k]) == k);
    CHECK(lfo::target_at(i, 6) < 0 && lfo::target_at(i, -1) < 0);
    CHECK(lfo::target_pos(i, target("FX1")) < 0 && lfo::target_pos(i, target("V1")) < 0 && lfo::target_pos(i, target("RT3")) < 0);
  }
  lfo::Settings s;
  lfo::defaults(&s);
  for (int k = 1; k < 6; ++k) CHECK(lfo::target_step(4, &s, 1) && s.target == want3[k]);
  CHECK(!lfo::target_step(4, &s, 1) && s.target == want3[5]);                  // the end: X8
  CHECK(lfo::target_step(4, &s, -30) && s.target == 0 && !lfo::target_step(4, &s, -1));
  const int wantfx[9] = {0, target("FX1"), target("FX2"), target("B1"), target("B2"), target("B3"), target("M1"), target("M2"), target("MFX")};
  CHECK(lfo::target_count(24) == 9 && lfo::target_count(25) == 9);
  for (int k = 0; k < 9; ++k) CHECK(lfo::target_at(25, k) == wantfx[k] && lfo::target_pos(25, wantfx[k]) == k);
  // every sound track: OFF and five entries, all its own
  for (int tr = 0; tr < 12; ++tr) {
    CHECK(lfo::target_count(2 * tr) == 6);
    for (int k = 1; k < 6; ++k) CHECK(lfo::own(tr, lfo::target_at(2 * tr, k)));
  }
  // LINK on: the whole list, in the one list's order, at once
  CHECK(lfo::set_link(2, true));
  CHECK(lfo::target_count(4) == lfo::target_count() && lfo::target_count(5) == lfo::kTRt && lfo::target_count(6) == 6);
  for (int t = 0; t < lfo::kTRt; ++t) CHECK(lfo::target_pos(4, t) == lfo::target_pos(t) && lfo::target_at(4, lfo::target_pos(t)) == t);
  lfo::defaults(&s);
  CHECK(lfo::target_step(4, &s, 200) && s.target == lfo::kTRt - 1);
  CHECK(lfo::set_link(2, false) && lfo::target_count(4) == 6);
  lfo::reset();
  printf("lfo26: the TGT list of an LFO: 6 entries on a sound track, 9 on FX, all %d with LINK on\n", lfo::kTRt);
}

// ---- LINK off while an LFO of the track is on another track's target: refused, the LFO named; the console, the JSON
static void link_refusal() {
  lfo::reset();
  std::string o;
  CHECK(cmd("lfo=T3:link:1", &o) && lfo::link(2) && o.find("T3 LINK ON") != std::string::npos);
  CHECK(cmd("lfo=T3B:tgt:fx1") && cmd("lfo=T3A:tgt:v8"));
  char b[40];
  CHECK(lfo::link_holder(2) == 5 && !strcmp(lfo::link_holder_text(2, b, sizeof b), "LFO 2 ON FX1: LINK STAYS ON"));
  CHECK(!lfo::set_link(2, false) && lfo::link(2) && lfo::get(5).target == target("FX1"));
  CHECK(!cmd("lfo=T3:link:0", &o) && o.find("cannot") != std::string::npos && o.find("LFO 2 ON FX1: LINK STAYS ON") != std::string::npos);
  CHECK(lfo::link(2));
  CHECK(cmd("lfo=T3A:tgt:b1") && lfo::link_holder(2) == 4 && !strcmp(lfo::link_holder_text(2, b, sizeof b), "LFO 1 ON B1: LINK STAYS ON"));
  CHECK(cmd("lfo=T3A:off") && lfo::link_holder(2) == 5 && cmd("lfo=T3B:tgt:x8") && lfo::link_holder(2) < 0);
  CHECK(!lfo::link_holder_text(2, b, sizeof b)[0]);
  CHECK(cmd("lfo=T3:link:0", &o) && !lfo::link(2) && o.find("T3 LINK OFF") != std::string::npos);
  // the track by an LFO's name too; FX; what is not a track or a value
  CHECK(cmd("lfo=FX:link:1") && lfo::link(12) && cmd("lfo=t12b:link:1") && lfo::link(11) && cmd("lfo=FXA:link:0") && !lfo::link(12));
  CHECK(!cmd("lfo=T13:link:1") && !cmd("lfo=T3:link:") && !cmd("lfo=T3:link") && !cmd("lfo=T0:link:1"));
  // a bare number is an LFO's (3 = T2A), not a track: refused for LINK, so "lfo=3:link:1" never sets T2's (nor T3's)
  CHECK(!lfo::link(1) && !cmd("lfo=3:link:1", &o) && o.find("cannot") != std::string::npos && !lfo::link(1) && !lfo::link(2));
  CHECK(!cmd("lfo=26:link:1") && !lfo::link(12));
  CHECK(cmd("lfo=FX:link:1") && cmd("lfo=T3:link:1"));
  CHECK(lfo::link_bits() == (1u << 2 | 1u << 11 | 1u << 12));
  CHECK(cmd("lfo", &o) && o.find("link 0010000000011") != std::string::npos);
  CHECK(cmd("lfo=T3A:tgt:fx2"));
  static char j[lfo::kJsonCap];
  int n = lfo::json(j, sizeof j);
  CHECK(n > 0 && n < (int)sizeof j && strstr(j, "\"lnk\":\"0010000000011\""));
  const char* tm = strstr(j, "\"tm\":[\"");
  CHECK(tm);
  // tm: 13 hex masks (bit t: target id t). T1 (LINK off): OFF, V1, I1, O1, S1, X1. T3 (LINK on): ids 0..52
  uint64_t m[13] = {0};
  if (tm) {
    const char* p = tm + 6;
    for (int k = 0; k < 13; ++k) {
      CHECK(*p == '"');
      char* e;
      m[k] = strtoull(p + 1, &e, 16);
      CHECK(*e == '"' && (e[1] == (k < 12 ? ',' : ']')));
      p = e + 2;
    }
  }
  const uint64_t t1 = 1ull | 1ull << target("V1") | 1ull << target("I1") | 1ull << target("O1") | 1ull << target("S1") | 1ull << target("X1");
  CHECK(m[0] == t1 && m[2] == (1ull << lfo::kTRt) - 1 && m[12] == (1ull << lfo::kTRt) - 1);
  for (int tr = 0; tr < 13; ++tr)
    for (int t = 0; t < lfo::kTargets; ++t) CHECK((t < 64 ? m[tr] >> t & 1 : 0) == (lfo::target_ok(2 * tr, t) ? 1u : 0u));
  CHECK(strstr(j, "\"lh\":[\"\",\"\",\"LFO 1 ON FX2: LINK STAYS ON\",\"\""));
  lfo::reset();
  printf("lfo26: LINK off refused while an LFO is on another track's target (named); console link, JSON lnk / tm / lh\n");
}

// ---- the kit's file: the #LINK line both ways, a file without it (migration), the conflict, kit switch and reload
static int count_lines(const std::string& t) {
  int n = 0;
  for (char c : t) n += c == '\n';
  return n;
}
static void link_file() {
  // a new project: no file, LINK off everywhere; nothing written until an edit; then the line is in the file
  to_project("LNKN");
  kit(0);
  CHECK(lfo::kit() == 0 && lfo::link_bits() == 0);
  const std::string f = g_card + "/.rytm/lfo/LNKN/k001.txt";
  saved();
  CHECK(access(f.c_str(), F_OK) != 0);
  CHECK(cmd("lfo=T2:link:1"));                 // the LINK alone is an edit: saved a second later
  saved();
  std::string t = rd_file(f);
  CHECK(t.find("\n#LINK 0100000000000\n") != std::string::npos && count_lines(t) == 2 + 26);
  CHECK(cmd("lfo=T2A:tgt:fx1") && cmd("lfo=T1A:tgt:v1") && cmd("lfo=FX:link:1") && cmd("lfo=FXB:tgt:mfx"));
  saved();
  t = rd_file(f);
  CHECK(t.find("\n#LINK 0100000000001\n") != std::string::npos && t.find("\nT2A FX1 ") != std::string::npos);
  // round trip: the same bits and targets from the card (FX's LINK is on with no cross target: the line keeps it)
  lfo::reset();
  project_fill_begin();
  loaded();
  kit(0);
  CHECK(lfo::link_bits() == (1u << 1 | 1u << 12) && lfo::get(2).target == target("FX1") && lfo::get(0).target == target("V1") &&
        lfo::get(25).target == target("MFX"));
  saved();
  CHECK(rd_file(f) == t);                      // a load alone writes nothing
  // an older build saved the kit: the line is gone. Re-derived: LINK on exactly where a target is outside the own set
  std::string old = t;
  const size_t at0 = old.find("#LINK ");
  CHECK(at0 != std::string::npos);
  old.erase(at0, old.find('\n', at0) + 1 - at0);
  wr_file(f, old);
  lfo::reset();
  project_fill_begin();
  loaded();
  kit(0);
  CHECK(lfo::link_bits() == 1u << 1 && lfo::get(2).target == target("FX1") && lfo::get(25).target == target("MFX"));
  // a kit from before 0.6.0 (no line): T3A on FX1, T5B on its own voice (BT: V2), T9A on another track's send, FXA on a
  // voice, the rest OFF. LINK on T3, T9 and FX only; every target kept
  const std::string g = g_card + "/.rytm/lfo/LNKO/k001.txt";
  const std::string legacy = "# Sidecar LFOs: NAME TARGET PARAM WAVE RATE SYNC RETRIG DEPTH BASE DESIGN\n"
                             "T3A FX1 1 0 64 0 0 20 64\nT5B V2 3 0 64 0 0 9 64\nT9A S10 1 0 64 0 0 9 64\nFXA V4 2 0 64 0 0 -5 64\n";
  wr_file(g, legacy);
  to_project("LNKO");
  kit(0);
  CHECK(lfo::kit() == 0 && lfo::link_bits() == (1u << 2 | 1u << 8 | 1u << 12));
  CHECK(lfo::get(4).target == target("FX1") && lfo::get(9).target == target("V2") && lfo::get(16).target == target("S10") &&
        lfo::get(24).target == target("V4") && lfo::get(24).depth == -5);
  saved();
  CHECK(rd_file(g) == legacy);                 // not written by the load
  CHECK(lfo::target_count(4) == lfo::kTRt && lfo::target_count(8) == 6);   // T3 the whole list, T5 its own
  CHECK(cmd("lfo=T5A:dep:3"));
  saved();
  t = rd_file(g);
  CHECK(t.find("\n#LINK 0010000010001\n") != std::string::npos && t.find("\nT3A FX1 1 ") != std::string::npos);
  // a kit of the same project without its own file: LINK off everywhere (no project default file here); back: kit 1's
  kit(1);
  CHECK(lfo::kit() == 1 && lfo::link_bits() == 0 && lfo::get(4).target == 0);
  CHECK(!cmd("lfo=T3A:tgt:fx1"));
  kit(0);
  CHECK(lfo::kit() == 0 && lfo::link_bits() == (1u << 2 | 1u << 8 | 1u << 12) && lfo::get(4).target == target("FX1"));
  // the conflict (a hand edit, a merge): the line says off, an LFO of the track is on another track's target. The target
  // is kept and LINK is on; never a silent OFF, never a locked file
  const std::string h = g_card + "/.rytm/lfo/LNKC/k001.txt";
  wr_file(h, "# Sidecar LFOs\n#LINK 0000000100000\nT3A FX1 1 0 64 0 0 20 64\nT8B X1 1 0 64 0 0 9 64\n");
  to_project("LNKC");
  kit(0);
  CHECK(lfo::link_bits() == (1u << 2 | 1u << 7) && lfo::get(4).target == target("FX1") && lfo::get(15).target == target("X1"));
  CHECK(cmd("lfo=T1A:dep:9"));
  saved();
  t = rd_file(h);
  CHECK(t.find("\n#LINK 0010000100000\n") != std::string::npos && t.find("\nT3A FX1 1 ") != std::string::npos &&
        t.find("\nT1A OFF 0 0 64 0 0 9 ") != std::string::npos);
  // a line that is not thirteen 0 / 1 is a comment: the file is read as one without the line
  wr_file(h, "#LINK yes please\n#LINK 111\nT3A FX1 1 0 64 0 0 20 64\n");
  lfo::reset();
  project_fill_begin();
  loaded();
  kit(0);
  CHECK(lfo::link_bits() == 1u << 2 && lfo::get(4).target == target("FX1"));
  // the project's own file (from before the per-kit files) as a kit's default: the same rule
  wr_file(g_card + "/.rytm/lfo/LNKP.txt", "T4A I1 1 0 64 0 0 20 64\nT6A V4 3 0 64 0 0 9 64\n");   // CP on BD's chain; LT on its own voice
  to_project("LNKP");
  kit(5);
  CHECK(lfo::kit() == 5 && lfo::link_bits() == 1u << 3 && lfo::get(6).target == target("I1") && lfo::get(10).target == target("V4"));
  lfo::reset();
  printf("lfo26: #LINK in the kit's file both ways; a file without it: LINK on only where a target crosses; conflict kept\n");
}

// ---- the Rytm's LFO page (UP + LFO, today's 0026): FUNC + H is LINK (0.6.0: A became FADE), shown in the
// footer and working there; plain H stays TRIG, FUNC + H never changes TRIG; A is the LFO's FADE
static void page_link() {
  lfo::reset();
  hooks.to_rytm = capture;
  g_ms = now_ms();
  if (ui::remote_stats().page == 3) rx({0x30, 1, 1, 1, 0}), ticks();   // (left open by page_pair: UP + LFO again leaves)
  select_track(2);   // RS
  g_texts = "|";
  rx({0x30, 1, 1, 1, 0});   // UP + LFO
  ticks();
  CHECK(ui::remote_stats().page == 3 && g_masks_encs == 0xFF);
  CHECK(shown("SIDECAR LFO 1") && shown("FADE") && shown("0") && shown("TRIG") && shown("FREE") && shown("T3 OFF") && !shown("LINK"));
  // LINK off: TGT ends on the track's own last entry (X8), five steps from OFF
  g_texts = "|";
  for (int i = 0; i < 20; ++i) enc(1, 30);
  CHECK(lfo::get(4).target == target("X8"));
  CHECK(shown("FUNC+TRIG: OTHER TRACKS"));   // past the end of the short list: the footer says where the rest is
  for (int i = 0; i < 20; ++i) enc(1, -30);
  CHECK(lfo::get(4).target == 0);
  enc(1, 1);
  CHECK(lfo::get(4).target == target("V8"));
  // plain H: TRIG, LINK untouched (the footer says where LINK is)
  g_texts = "|";
  enc(7, 1);
  CHECK(lfo::get(4).retrig == lfo::kOnTrig && !lfo::link(2) && shown("TRIG") && shown("FUNC+TRIG: LINK OFF"));
  enc(7, -1);
  CHECK(lfo::get(4).retrig == lfo::kFree);
  // FUNC + H right: LINK on, at once - the picker now reaches the other tracks' targets; TRIG unchanged
  g_texts = "|";
  enc(7, 1, true);
  CHECK(lfo::link(2) && shown("LINK ON: ALL TARGETS") && lfo::get(4).retrig == lfo::kFree && lfo::get(5).retrig == lfo::kFree);
  enc(7, 3, true);
  CHECK(lfo::link(2) && lfo::get(4).retrig == lfo::kFree);
  enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1), enc(1, -1);
  CHECK(lfo::get(4).target == 0);
  enc(1, 1);
  CHECK(lfo::get(4).target >= lfo::kTVoice && lfo::get(4).target < lfo::kTVoice + 8);
  for (int i = 0; i < 20; ++i) enc(1, 30);
  CHECK(lfo::get(4).target == lfo::kTRt - 1);          // X8 by the whole list's end
  for (int i = 0; i < 20; ++i) enc(1, -30);
  for (int i = 0; i < 9; ++i) enc(1, 1);               // OFF, the 8 voices, FX1: another track's target
  CHECK(lfo::get(4).target == target("FX1"));
  // FUNC + H left: refused while LFO 1 is on FX1; the footer names it; the picker keeps the whole list
  g_texts = "|";
  enc(7, -1, true);
  CHECK(lfo::link(2) && shown("LFO 1 ON FX1: LINK STAYS") && lfo::get(4).target == target("FX1"));
  CHECK(lfo::target_count(4) == lfo::kTRt);
  // the B of the track (RIGHT) shows the same LINK; its list is the whole one too
  g_texts = "|";
  key(0x41);
  CHECK(shown("SIDECAR LFO 2") && lfo::link(2));   // (LINK is the track's: on for its LFO 2 too)
  for (int i = 0; i < 20; ++i) enc(1, 30);
  CHECK(lfo::get(5).target == lfo::kTRt - 1);
  for (int i = 0; i < 20; ++i) enc(1, -30);
  key(0x40);
  for (int i = 0; i < 20; ++i) enc(1, -30);            // LFO 1 OFF: LINK may go off
  g_texts = "|";
  enc(7, -1, true);
  CHECK(!lfo::link(2) && shown("LINK OFF: OWN TRACK ONLY") && lfo::get(4).retrig == lfo::kFree);
  for (int i = 0; i < 20; ++i) enc(1, 30);
  CHECK(lfo::get(4).target == target("X8"));           // the short list again
  // another track: its own LINK (off), FUNC + A still steps the track
  g_texts = "|";
  select_track(6);
  CHECK(shown("T7 OFF"));
  enc(7, 1, true);
  CHECK(lfo::link(6) && !lfo::link(2) && lfo::get(12).retrig == lfo::kFree);
  g_texts = "|";
  for (int i = 0; i < 6; ++i) enc(0, 1, true);
  CHECK(shown("FX OFF") && !lfo::link(12) && lfo::link(6));
  for (int i = 0; i < 20; ++i) enc(1, 30);
  CHECK(lfo::get(24).target == target("MFX"));
  rx({0x30, 1, 1, 1, 0});   // UP + LFO again: leaves
  ticks();
  lfo::reset();
  printf("lfo26: the page's FUNC + H is LINK (TRIG untouched), H is TRIG: on, the other tracks' targets in TGT at once; off refused\n");
}

// ---- the page's knob A is the LFO's FADE (0.6.0, lfo.h): -64..63 with 0 the detent, the value in the cell,
// the footer says in / out / off; FUNC + A still steps the track
static void page_fade() {
  lfo::reset();
  hooks.to_rytm = capture;
  g_ms = now_ms();
  if (ui::remote_stats().page == 3) rx({0x30, 1, 1, 1, 0}), ticks();
  select_track(2);
  rx({0x30, 1, 1, 1, 0});   // UP + LFO
  ticks();
  CHECK(ui::remote_stats().page == 3);
  g_texts = "|";
  for (int i = 0; i < 20 && lfo::get(4).fade < 5; ++i) enc(0, 1);   // (0 the detent: a few turns to leave it)
  CHECK(lfo::get(4).fade == 5 && lfo::get(5).fade == 0 && shown("+5") && !lfo::link(2));
  CHECK(shown("FADE OUT:5 USE TRIG/PLAY"));   // FREE (the default) never restarts a fade: the footer says so
  enc(7, 1);                                   // H: TRIG
  g_texts = "|";
  enc(0, -1), enc(0, 1);
  CHECK(lfo::get(4).retrig == lfo::kOnTrig && lfo::get(4).fade == 5 && shown("LFO 1 FADE OUT:5"));
  for (int i = 0; i < 30 && lfo::get(4).fade >= 0; ++i) enc(0, -1);   // through the detent at 0
  CHECK(lfo::get(4).fade == -1);
  g_texts = "|";
  enc(0, -1);
  char b[24];
  snprintf(b, sizeof b, "LFO 1 FADE IN:%d", -lfo::get(4).fade);
  CHECK(shown(b));
  g_texts = "|";
  while (lfo::get(4).fade < 0) enc(0, 1);
  CHECK(lfo::get(4).fade == 0 && shown("LFO 1 FADE:OFF"));
  for (int i = 0; i < 80; ++i) enc(0, 3);
  CHECK(lfo::get(4).fade == 63);
  CHECK(lfo::get(4).retrig == lfo::kOnTrig && lfo::get(4).depth == 32 && !lfo::link(2));   // nothing else moved
  enc(7, -1);   // FREE again: the widest hints fit (the screen's text check)
  g_texts = "|";
  enc(0, -1), enc(0, 1);
  CHECK(lfo::get(4).fade == 63 && shown("FADE OUT:63 USE TRIG/PLAY"));
  for (int i = 0; i < 80; ++i) enc(0, -3);
  CHECK(lfo::get(4).fade == -64 && shown("FADE IN:64 USE TRIG/PLAY"));
  for (int i = 0; i < 80; ++i) enc(0, 3);
  CHECK(lfo::get(4).fade == 63);
  // LFO 2 of the track: its own FADE
  key(0x41);
  for (int i = 0; i < 20 && lfo::get(5).fade >= 0; ++i) enc(0, -1);
  CHECK(lfo::get(5).fade == -1 && lfo::get(4).fade == 63);
  key(0x40);
  // FUNC + A: still the track
  g_texts = "|";
  enc(0, 1, true);
  CHECK(shown("T4 OFF") && lfo::get(6).fade == 0);
  rx({0x30, 1, 1, 1, 0});
  ticks();
  lfo::reset();
  printf("lfo26: the page's knob A is FADE (0 the detent, in / out / off in the footer); FUNC + A the track\n");
}

// ---- 0.6.0: SIDECAR LFO 1 / 2 as pages 2 and 3 of the Rytm's LFO key (rytm-mods 0026 "lp"): the claim (4A 7E, flags bit
// 1), the 30's page bytes 0x30 + t / 0x40 + t, the page "paged" (the Rytm picks the LFO and the track), its mask
static void page_paged() {
  lfo::reset();
  ui::remote_reset();
  hooks.to_rytm = capture;
  g_ms = now_ms();
  g_claims.clear();
  rx({0x35, 1, 0, 1, 127, 63});   // the hello: caps, caps2 (bit 0: the host's 4A 7E is read)
  ticks();
  CHECK(!g_claims.empty() && g_claims.back() == 3);   // UP + LEFT / RIGHT (1) and the LFO pages (2)
  g_texts = "|";
  rx({0x30, 1, 0x32, 1, 0});      // the LFO key's page 2 on T3: SIDECAR LFO 1
  ticks();
  CHECK(ui::remote_stats().page == 3 && shown("SIDECAR LFO 1") && shown("T3 OFF") && shown("YES: DESIGN  LFO: NEXT"));
  // the mask: all eight encoders; of the keys only YES - the page keys, LEFT / RIGHT, UP / DOWN, NO, PAGE are the Rytm's
  CHECK(g_masks_encs == 0xFF && mask_key(0x44));
  for (int k : {0x40, 0x41, 0x42, 0x43, 0x45, 0x84, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x10}) CHECK(!mask_key(k));
  for (int k = 0; k < 16; ++k) CHECK(!mask_key(k));
  g_closes = 0;
  rx({0x30, 1, 0x32, 1, 0});      // the same 30 again: never leaves (UP + LFO's page 1 does)
  ticks();
  CHECK(ui::remote_stats().page == 3 && ui::remote_open() && g_closes == 0);
  enc(3, 4);                       // D: T3's LFO 1
  CHECK(lfo::get(4).depth == 36 && lfo::get(5).depth == 32);
  g_texts = "|";
  rx({0x30, 1, 0x42, 1, 0});      // the LFO key again: SIDECAR LFO 2, the same page re-aimed
  ticks();
  CHECK(ui::remote_stats().page == 3 && shown("SIDECAR LFO 2"));
  enc(3, -2);
  CHECK(lfo::get(5).depth == 30 && lfo::get(4).depth == 36);
  // paged: LEFT / RIGHT and FUNC + A are not the page's (should one arrive before the mask), knob A is FADE, FUNC + H LINK
  key(0x40);
  enc(0, 3, true);
  enc(4, 1);
  CHECK(lfo::get(5).wave == 1 && lfo::get(4).wave == 0 && !lfo::link(2) && lfo::get(5).fade == 0);
  for (int i = 0; i < 20 && lfo::get(5).fade == 0; ++i) enc(0, 1);   // (0 the detent)
  CHECK(!lfo::link(2) && lfo::get(5).fade == 1 && lfo::get(4).fade == 0);
  enc(7, 1, true);
  CHECK(lfo::link(2) && lfo::get(5).retrig == lfo::kFree);
  enc(7, 1);
  CHECK(lfo::get(5).retrig == lfo::kOnTrig && lfo::link(2));
  CHECK(lfo::set_link(2, false));
  // the Rytm's selected-track report alone does not move a paged page (the Rytm re-aims it with the 30)
  select_track(6);
  enc(4, 1);
  CHECK(lfo::get(5).wave == 2 && lfo::get(13).wave == 0);
  g_texts = "|";
  rx({0x30, 1, 0x46, 1, 0});      // re-aimed: T7's LFO 2
  ticks();
  CHECK(shown("T7 OFF"));
  enc(4, 1);
  CHECK(lfo::get(13).wave == 1);
  g_texts = "|";
  rx({0x30, 1, 0x3C, 1, 0});      // the FX track's LFO 1
  ticks();
  CHECK(shown("SIDECAR LFO 1") && shown("FX OFF"));
  for (int i = 0; i < 20; ++i) enc(1, 30);
  CHECK(lfo::get(24).target == target("MFX"));
  // the design view: T1..T16, YES and NO caught; the LFO key's next 30 shows the other LFO's main view
  key(0x44);
  CHECK(mask_key(0x44) && mask_key(0x45) && mask_key(0) && mask_key(15) && !mask_key(0x35) && !mask_key(0x40) && g_masks_encs == 0x0F);
  g_texts = "|";
  rx({0x30, 1, 0x4C, 1, 0});
  ticks();
  CHECK(shown("SIDECAR LFO 2") && g_masks_encs == 0xFF && !mask_key(0x45) && !mask_key(0));
  // an older mod's UP + LFO (30 page 1): the page as before - LEFT / RIGHT pick the LFO, the same 30 again leaves
  rx({0x30, 1, 0, 0, 0});          // (the page closed first)
  ticks();
  g_texts = "|";
  select_track(2);
  rx({0x30, 1, 1, 1, 0});
  ticks();
  CHECK(ui::remote_stats().page == 3 && shown("T3 OFF") && shown("YES: DESIGN  NO: BACK") && mask_key(0x40) && mask_key(0x45));
  g_texts = "|";
  key(0x40);                       // LEFT: the track's LFO 1 (the page kept the slot it showed last: 2)
  CHECK(shown("SIDECAR LFO 1"));
  g_closes = 0;
  rx({0x30, 1, 1, 1, 0});
  ticks();
  CHECK(g_closes == 1);            // (out: the host asks the page closed, as NO does)
  // the claim with FILL's keys off: the LFO pages stay claimed (4A 7E 2); going down: nothing (4A 7E 0)
  g_claims.clear();
  ui::remote_fill_keys(false);
  CHECK(!g_claims.empty() && g_claims.back() == 2);
  ui::remote_fill_keys(true);
  CHECK(g_claims.back() == 3);
  ui::remote_going_down();
  ticks();
  CHECK(g_claims.back() == 0);
  g_claims.clear();
  for (int i = 0; i < 30; ++i) ticks();   // 3 s: no claim again
  CHECK(g_claims.empty());
  ui::remote_fill_keys(true);
  ui::remote_reset();
  lfo::reset();
  printf("lfo26: the LFO key's pages: claim 4A 7E 3, 30 0x30 + t / 0x40 + t, paged (no LEFT / RIGHT, YES only in the mask)\n");
}

// ---- another page from the Rytm while SIDECAR LFO 1 / 2 shows (30 2 = UP + FX, 30 1 = TRK + LFO): the LFO page is no
// longer paged (the Rytm has put its LFO view back on its own page under the new one: rytm-mods 0026 lp_other); TRK + LFO
// shows the host's own LFO page as an older mod's UP + LFO does (LEFT / RIGHT, NO: BACK), and again closes it
static void page_other() {
  lfo::reset();
  ui::remote_reset();
  hooks.to_rytm = capture;
  g_ms = now_ms();
  rx({0x35, 1, 0, 1, 127, 63});
  ticks();
  rx({0x30, 1, 0x32, 1, 0});      // SIDECAR LFO 1 on T3
  ticks();
  CHECK(ui::remote_stats().page == 3 && ui::lfo_page_paged() == 1);
  g_texts = "|";
  rx({0x30, 1, 2, 1, 0});         // UP + FX: another page over it
  ticks();
  CHECK(ui::remote_open() && ui::lfo_page_paged() == 0 && !shown("SIDECAR LFO"));
  rx({0x30, 1, 0x42, 1, 0});      // the LFO key again on the Rytm (its own LFO page, then SIDECAR LFO 2): paged again
  ticks();
  CHECK(ui::remote_stats().page == 3 && ui::lfo_page_paged() == 1);
  g_texts = "|";
  rx({0x30, 1, 1, 1, 0});         // TRK + LFO: the host's own LFO page (page 1), unpaged
  ticks();
  CHECK(ui::remote_open() && ui::lfo_page_paged() == 0 && shown("YES: DESIGN  NO: BACK") && mask_key(0x40) && mask_key(0x45));
  g_closes = 0;
  rx({0x30, 1, 1, 1, 0});         // TRK + LFO again: out (the page asked closed)
  ticks();
  CHECK(g_closes == 1 && ui::lfo_page_paged() == 0);
  ui::remote_reset();
  lfo::reset();
  printf("lfo26: another page from the Rytm over SIDECAR LFO 1 / 2: the LFO page unpaged; TRK + LFO's page as before\n");
}

// ---- a stored target outside its LFO's list while LINK is off (a box switched in after the load: the track's own voice
// is the box's now): TGT still turns - from OFF - rather than standing still with "FUNC+TRIG: OTHER TRACKS"
static void link_foreign() {
  lfo::reset();
  CHECK(!lfo::link(2) && cmd("lfo=T3A:tgt:v8") && lfo::get(4).target == target("V8"));   // the Rytm: RS plays voice 8
  device::g_link.box = &device::kDigitakt;                                             // a box in use: T3 plays its voice 3
  CHECK(lfo::target_pos(4, target("V8")) < 0 && lfo::own(2, target("V3")));
  lfo::Settings s = lfo::get(4);
  CHECK(lfo::target_step(4, &s, 1) && s.target == target("V3"));      // the list's first own entry
  s = lfo::get(4);
  CHECK(lfo::target_step(4, &s, -1) && s.target == 0);                 // down: OFF
  s = lfo::get(4);
  CHECK(lfo::target_step(4, &s, 30) && s.target == lfo::target_at(4, lfo::target_count(4) - 1));
  device::g_link.box = nullptr;
  lfo::reset();
  printf("lfo26: a target outside the list (a box switched in): TGT turns from OFF\n");
}

// ---- the trial switch with the own-track rule: RT1..RT12 are tracks 1..12's own, RFX the FX track's; LINK opens them
// all. Switched off, a kept Rytm target stays, and one on another track's Rytm param holds that track's LINK on
static uint64_t tm_bits(const char* j, int tr, uint32_t* top) {   // track tr's "tm" mask: ids 0..63, and 64.. in *top
  *top = 0;
  const char* p = strstr(j, "\"tm\":[\"");
  CHECK(p);
  if (!p) return 0;
  p += 6;
  for (int k = 0; k < tr; ++k) p = strchr(p + 1, '"') + 2;
  const char* e = strchr(p + 1, '"');
  const int len = (int)(e - p - 1);
  char lo[17] = {0}, hi[9] = {0};
  const int nl = len > 16 ? 16 : len;
  memcpy(lo, e - nl, nl);
  if (len > 16) memcpy(hi, p + 1, len - 16);
  *top = (uint32_t)strtoul(hi, nullptr, 16);
  return strtoull(lo, nullptr, 16);
}
static void rytm_own_track() {
  lfo::reset_links(0);
  lfo::reset();
  char o[160];
  CHECK(lfo::command("lfo=rytm:on", o, sizeof o) && lfo::rytm_trial());
  for (int tr = 0; tr < 13; ++tr)
    for (int t = lfo::kTRt; t <= lfo::kTRfx; ++t) {
      const bool mine = tr == 12 ? t == lfo::kTRfx : t == lfo::kTRt + tr;
      CHECK(lfo::target_ok(2 * tr, t) == mine && lfo::target_ok(2 * tr + 1, t) == mine);
      CHECK(!lfo::own(tr, t));   // (own() stays the Sidecar's own set)
    }
  CHECK(cmd("lfo=T3A:tgt:rt3") && !cmd("lfo=T3B:tgt:rt4") && cmd("lfo=FXB:tgt:rfx") && !cmd("lfo=FXA:tgt:rt1"));
  CHECK(lfo::link_holder(2) < 0 && lfo::link_holder(12) < 0 && lfo::link_bits() == 0);   // its own: no hold
  // the TGT list, LINK off: OFF, the own set, then the track's Rytm entry
  CHECK(lfo::target_count(4) == 7 && lfo::target_at(4, 6) == target("RT3") && lfo::target_pos(4, target("RT3")) == 6);
  CHECK(lfo::target_count(24) == 10 && lfo::target_at(25, 9) == target("RFX"));
  // LINK on: every target, the Rytm's too; another track's Rytm param holds the LINK
  CHECK(cmd("lfo=T3:link:1") && lfo::target_count(5) == lfo::kTargets && cmd("lfo=T3B:tgt:rt12"));
  char b[40];
  CHECK(lfo::link_holder(2) == 5 && lfo::link_holder_text(2, b, sizeof b)[0] && !cmd("lfo=T3:link:0") && lfo::link(2));
  // /status: "rt":1, and the masks reach past id 63 (RT12 64, RFX 65): T3 (LINK on) all 66 ids, T12 its RT12, FX its RFX
  static char j[lfo::kJsonCap];
  int n = lfo::json(j, sizeof j);
  CHECK(n > 0 && n < (int)sizeof j && strstr(j, "\"rt\":1,"));
  uint32_t top = 0;
  CHECK(tm_bits(j, 2, &top) == ~0ull && top == 3u);
  CHECK((tm_bits(j, 11, &top) >> lfo::kTRt & 0x7FF) == 0 && top == 1u);
  CHECK((tm_bits(j, 12, &top) >> lfo::kTRt) == 0 && top == 2u);
  CHECK((tm_bits(j, 0, &top) >> lfo::kTRt) == 1u && top == 0);
  // every LINK on with the switch on: the largest masks still fit the buffer
  for (int tr = 0; tr < 13; ++tr) CHECK(lfo::set_link(tr, true));
  n = lfo::json(j, sizeof j);
  CHECK(n > 0 && n < (int)sizeof j && tm_bits(j, 12, &top) == ~0ull && top == 3u);
  for (int tr = 0; tr < 13; ++tr) CHECK(tr == 2 || lfo::set_link(tr, false));
  // switched off: the kept ones stay (silent), nothing new; T3B's RT12 still holds T3's LINK
  CHECK(lfo::command("lfo=rytm:off", o, sizeof o) && !lfo::rytm_trial());
  CHECK(lfo::get(4).target == target("RT3") && lfo::get(5).target == target("RT12") && lfo::get(25).target == target("RFX"));
  CHECK(lfo::target_ok(4, target("RT3")) && !lfo::target_ok(4, target("RT4")) && !lfo::target_ok(24, target("RFX")));
  CHECK(lfo::link_holder(2) == 5 && !cmd("lfo=T3:link:0"));
  CHECK(cmd("lfo=T3B:off") && cmd("lfo=T3:link:0") && !lfo::link(2) && lfo::target_ok(4, target("RT3")));
  lfo::reset();
  printf("lfo26: trial switch on: RTk track k's own, RFX the FX track's, LINK opens all; tm past id 63; off: kept, holds LINK\n");
}

// ---- the owner's test (2026-11-13): LFO A on BD playing SAMPLER (machine 43: page 1 SMP STRT END PLAY / TUNE FINE LOOP
// LEV on P9..P16, P1..P8 unused) listed empty "P1 -".."P8 -" rows, then (the Rytm part) P1..P8 again. The PAR list now
// holds the params the machine names, each once (A's and B's: one list)
static void sampler_par_list() {
  lfo::reset();
  rx({0x33, 1, 0, 1, (uint8_t)kRytmSampler, (uint8_t)kDspSample});   // BD on SAMPLER: DSP SAMPLE's flag, machine 43
  const int v = ui::remote_track_voice(0);
  CHECK(ui::remote_voice_machine(v) == kSmplMachine);
  {   // (one list for A and B since the owner's test)
    lfo::Settings s;
    lfo::defaults(&s);
    CHECK(lfo::target_step(&s, 1) && s.target == lfo::kTVoice + v && !strcmp(lfo::target_label(s.target), "BD"));
    char nm[8];
    CHECK(strcmp(lfo::param_name(s.target, s.param, nm, sizeof nm), "-"));   // TGT lands on a named param
    for (int k = 0; k < 20; ++k) lfo::param_step(&s, -1);
    CHECK(lfo::param_index(s) == 0);
    const int n = lfo::param_count(s);
    std::vector<std::string> names;
    for (int k = 0; k < n; ++k) {
      CHECK(s.target == lfo::kTVoice + v && lfo::param_index(s) == k);
      lfo::param_name(s.target, s.param, nm, sizeof nm);
      CHECK(nm[0] && strcmp(nm, "-"));                         // no empty / generic row
      for (const std::string& x : names) CHECK(x != nm);       // no row twice
      names.push_back(nm);
      lfo::param_step(&s, 1);
    }
    std::string all;
    for (const std::string& x : names) all += x + " ";
    printf("lfo26: SAMPLER's PAR list: %s\n", all.c_str());
    CHECK(n == 8);
  }
  // a stored unnamed param (an older file's) stays the entry it is until PAR leaves it
  lfo::Settings u;
  lfo::defaults(&u);
  u.target = (uint8_t)(lfo::kTVoice + v), u.param = 2;   // P3: unused on SAMPLER
  CHECK(lfo::param_count(u) == 9 && lfo::param_index(u) == 0);
  lfo::param_step(&u, 1);
  CHECK(u.param == 8 && lfo::param_count(u) == 8 && lfo::param_index(u) == 0);   // P9 TUNE, the first named
  // fix round 1 (review M1): the web / console `tgt` lands where the page's TGT does - SAMPLER's first named, not P2
  {
    lfo::reset();
    char c[32], nm[8];
    snprintf(c, sizeof c, "lfo=T1A:tgt:V%d", v + 1);
    CHECK(cmd(c) && lfo::get(0).target == lfo::kTVoice + v);
    lfo::param_name(lfo::get(0).target, lfo::get(0).param, nm, sizeof nm);
    printf("lfo26: tgt:V%d on SAMPLER lands on P%d %s\n", v + 1, lfo::get(0).param + 1, nm);
    CHECK(!strcmp(nm, "TUNE") && lfo::get(0).param == 8);
    lfo::Settings s;
    lfo::defaults(&s);
    CHECK(lfo::target_step(&s, 1) && s.target == lfo::get(0).target && s.param == lfo::get(0).param);   // = the page's
    lfo::reset();
  }
  rx({0x33, 1, 0, 1, 0, 0x7F});   // (BD back on a Rytm machine)
  printf("lfo26: a SAMPLER voice's PAR list: its 8 named params, no empty row, none twice\n");
}

// ---- the cost: every LFO on a target at 20 Hz, the control loop's mod::tick (once a millisecond: the waves, the layer's
// sums and writes, the voices' parameter calls) timed on this Mac; 8 LFOs (0.4.x's count) against 26
static void cost(int n, double* mean, double* worst, double* waves_mean) {
  lfo::reset();
  static const char* const kTgt[26] = {"V1", "I1", "V2", "I2", "V3", "I3", "V4", "I4", "V5", "I5", "V6", "I6", "V7", "I7",
                                       "V8", "I8", "O1", "S9", "O2", "S10", "O3", "S11", "O4", "S12", "FX1", "MFX"};
  for (int i = 0; i < n; ++i) {
    lfo::Settings s;
    lfo::defaults(&s);
    s.target = (uint8_t)target(kTgt[i]), s.param = 2, s.wave = (uint8_t)(i % 7), s.rate = 127, s.depth = 40;
    CHECK(lfo::set(i, s));
  }
  std::vector<double> d;
  double wsum = 0;
  int wn = 0;
  for (int k = 0; k < 6000; ++k) {
    at(g_us + 250);
    auto t0 = std::chrono::steady_clock::now();
    mod::tick((uint32_t)now_us());
    double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    if (k % 4 == 0 && k > 400) d.push_back(us);   // the passes that ran the millisecond's work
    if (k % 40 == 0) {   // the LFOs' own share: their waves alone
      auto w0 = std::chrono::steady_clock::now();
      lfo::waves((uint32_t)now_us(), 1000);
      wsum += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - w0).count(), ++wn;
    }
  }
  std::sort(d.begin(), d.end());
  double sum = 0;
  for (double x : d) sum += x;
  *mean = sum / (double)d.size(), *worst = d[d.size() * 999 / 1000], *waves_mean = wsum / wn;
  lfo::reset();
}
static void cpu_cost() {
  double m8, w8, v8, m26, w26, v26;
  cost(8, &m8, &w8, &v8);
  cost(26, &m26, &w26, &v26);
  printf("lfo26: CPU on this Mac, mod::tick a millisecond: 8 LFOs mean %.2f us (p99.9 %.2f, waves %.2f), 26 LFOs mean %.2f us "
         "(p99.9 %.2f, waves %.2f): %.3f %% / %.3f %% of a core\n", m8, w8, v8, m26, w26, v26, m8 / 10.0, m26 / 10.0);
  CHECK(timing_ok(m26 < 200));   // (a loose guard on a loaded Mac: the number is the report's)
}

// the trial switch (owner 2026-12-11): lfo=rytm:on lets an LFO take a Rytm target; off turns them off again
static void rytm_trial_switch() {
  lfo::reset();
  char o[160];
  CHECK(lfo::command("lfo=rytm", o, sizeof o) && strstr(o, "rytm targets off"));
  CHECK(!cmd("lfo=T1A:tgt:RT1") && lfo::get(0).target == 0);
  CHECK(lfo::command("lfo=rytm:on", o, sizeof o) && strstr(o, "rytm targets ON"));
  CHECK(lfo::target_ok(0, target("RT1")) && lfo::target_ok(24, target("RFX")));
  CHECK(lfo::target_max(0) == lfo::kTargets - 1 && lfo::target_count() == lfo::kTargets);
  CHECK(lfo::target_pos(target("RT3")) == target("RT3"));
  CHECK(cmd("lfo=T1A:tgt:RT1") && lfo::get(0).target == target("RT1"));
  CHECK(cmd("lfo=FXA:tgt:RFX") && lfo::get(24).target == target("RFX"));
  CHECK(lfo::command("lfo=rytm", o, sizeof o) && strstr(o, "2 LFO(s)"));
  CHECK(lfo::command("lfo=rytm:off", o, sizeof o) && strstr(o, "rytm targets off") && strstr(o, " 2 LFO(s)"));   // (kept)
  CHECK(lfo::get(0).target == target("RT1") && lfo::get(24).target == target("RFX") && !lfo::target_ok(1, target("RT1")));   // (kept, silent)
  {   // the encoder steps off a kept target while off
    lfo::Settings st = lfo::get(0);
    CHECK(lfo::target_pos(st.target) == -1 && lfo::target_step(&st, 1) && st.target == lfo::kTRt - 1);
  }
  CHECK(cmd("lfo=T1A:tgt:off") && cmd("lfo=FXA:tgt:off"));
  CHECK(lfo::target_max(0) == lfo::kTRt - 1 && lfo::target_pos(target("RT3")) == -1);
  lfo::reset();
}

// the trial switch survives a restart (owner 2026-12-11): its state is a settings line the Pi keeps with the other options
// (display.txt); a restart is a load of that text into a fresh engine
static void rytm_trial_persists() {
  lfo::reset();
  char o[160], line[64];
  CHECK(!lfo::rytm_trial());
  CHECK(lfo::rytm_trial_text(line, sizeof line) == 0 && line[0] == 0);   // off: the default, no line written
  (void)lfo::rytm_trial_changed();   // (the earlier case's changes)
  CHECK(!lfo::rytm_trial_changed());
  CHECK(lfo::command("lfo=rytm:on", o, sizeof o) && lfo::rytm_trial());
  CHECK(lfo::rytm_trial_changed() && !lfo::rytm_trial_changed());   // the Pi saves once per change
  CHECK(lfo::rytm_trial_text(line, sizeof line) > 0 && !strcmp(line, "lforytm=on\n"));
  const std::string saved_text = std::string("screensaver=5\n") + line;
  CHECK(lfo::command("lfo=rytm:off", o, sizeof o) && !lfo::rytm_trial() && lfo::rytm_trial_changed());
  lfo::rytm_trial_from_text("brightness=50\n");   // (a restart with no line: off)
  CHECK(!lfo::rytm_trial());
  lfo::rytm_trial_from_text(saved_text.c_str());   // (a restart: the line says on)
  CHECK(lfo::rytm_trial() && lfo::target_ok(0, target("RT1")) && !lfo::rytm_trial_changed());   // (loading is no change)
  lfo::rytm_trial_from_text("lforytm=off\n");
  CHECK(!lfo::rytm_trial());
  lfo::rytm_trial_from_text("xlforytm=on\n");   // (a key that only ends so is not ours)
  CHECK(!lfo::rytm_trial());
  printf("lfo26: the trial switch is a settings line and survives a restart\n");
}

int main() {
  char tmpl[] = "/tmp/core_lfo26_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  host_set_card(tmpl);
  at(g_us);
  engine_begin();
  loaded();
  lfo::reset_links(0x1FFF);   // the cases from before 0.6.0: every track's LINK on (what their kits migrate to)
  count_and_names();
  console_listing();
  a_and_b_targets();
  rytm_trial_switch();
  rytm_trial_persists();
  b_line_on_the_rytm();
  old_file_migrates();
  page_pair();
  sampler_par_list();
  lfo::reset_links(0);        // 0.6.0: own track by default
  own_table();
  link_lists();
  link_refusal();
  link_file();
  page_link();
  page_fade();
  page_paged();
  page_other();
  link_foreign();
  rytm_own_track();
  lfo::reset_links(0x1FFF);
  cpu_cost();
  printf("test_lfo26: PASS\n");
  return 0;
}
