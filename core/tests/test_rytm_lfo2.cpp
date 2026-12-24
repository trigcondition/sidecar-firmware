// core/tests/test_rytm_lfo2.cpp - LFO 2, host side (core/mod/rytm_lfo2.h): the settings per kit in the kit's LFO file
// ("#LFO2" lines both ways; a file without them, an old project, loads with LFO 2 off; a line it cannot read is a
// comment, never a locked file), the 0D messages byte for byte (and as the Rytm's own parse takes them), the sending
// rules (nothing without caps3 bit 5; at a hello 00, the active kit, then the project's other kits with a track on; a kit
// change, a project change, an edit, the gate closing; one message a gap), op 07's answer old (8 bytes) and new (12),
// a stop the host did not see sent again, and a refusal counted. Also built as a release has the core
// (tests/norytmlfo/test_rytm_lfo2_release.cpp): LFO 2 is no trial and works there the same.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp, access

#include "bundle/prjslot.h"
#include "bundle/rename.h"
#include "check.h"
#include "core.h"
#include "host/core_port.h"
#include "lfo.h"
#include "mod/mod.h"
#include "mod/scmode.h"
#include "msamp/cardq.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_lfo2.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "platform.h"
#include "pool/pool.h"
#include "seq/seq.h"
#include "sidecar_features.h"
#include "ui/remote.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static std::vector<Msg> g_tx;
static uint64_t g_us = 1000000;
static std::string g_card, g_log;
static void sink(const char* l, int n) { g_log.append(l, n).append("\n"); }
static void out(const uint8_t* m, int n) { g_tx.emplace_back(m, m + n); }
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static void rx(std::vector<uint8_t> body) {
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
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
// 0x10: the Rytm's project; its files into the store, then its LFOs. yes: a rename asked is answered yes (the old
// project's files move to name), else no (a new project)
static void to_project(const char* name, bool yes = false) {
  prjslot::reset();   // (a hello's caps3 bit 0 said slot reports: this test's Rytm names its project, as a card without slots does)
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, 0x10};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
  for (int i = 0; i < 400 && strcmp(core::project, name); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(yes);
    at(g_us + 20000), idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
  for (int i = 0; i < 100000 && project_loading(); ++i) {
    idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
  CHECK(!project_loading() && !strcmp(core::project, name));
}
static void kit(int k) { rx({0x3B, 1, (uint8_t)k}); }
static void saved() {   // a second after the last change: idle_save writes it
  at(g_us + 1100000);
  for (int i = 0; i < 8; ++i) idle_save();
}
static void hello(int caps3) { rx({0x35, 1, 0, 40, 127, 63, 2, (uint8_t)caps3}); }
static bool cmd(const char* c, std::string* o = nullptr) {
  char b[512];
  bool ok = mod::command(c, b, sizeof b);
  if (o) *o = b;
  return ok;
}
// the 0D messages sent (whole, F0 .. F7)
static std::vector<Msg> sent() {
  std::vector<Msg> v;
  for (auto& m : g_tx)
    if (m.size() >= 9 && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == mod::kOpLfo2 && m.back() == 0xF7) v.push_back(m);
  return v;
}
static int sent_count() { return (int)sent().size(); }
static bool is_off(const Msg& m) { return m.size() == 9 && m[7] == 0; }
static bool is_kit(const Msg& m, int k) { return m.size() >= 12 && m[7] == 2 && m[8] == k; }
static bool is_one(const Msg& m, int k, int t) { return m.size() == 27 && m[7] == 1 && m[8] == k && m[9] == t; }
// a kit's 0D 02: the tracks it lists (0.6.1: all 13, so an off track's old words are reset on the Rytm), and the tracks it
// turns on (DST <= 41: the Rytm's mask)
static int kit_listed(const Msg& m) { return m[9] | m[10] << 7; }
static int kit_mask(const Msg& m) {
  int on = 0;
  for (int t = 0, i = 0; t < 13; ++t) {
    if (!(kit_listed(m) >> t & 1)) continue;
    if (m[11 + 16 * i + 6] <= 41) on |= 1 << t;
    ++i;
  }
  return on;
}
static void machine1(int t, int machine) { rx({0x33, 1, (uint8_t)t, 1, (uint8_t)machine, 0x7F}); }   // 33: track t's Rytm machine

// The Rytm's parse of 0D (rytm-mods 0026 lf2_cmd / lf2_words, as its design.md gives it): 0 taken, 1 malformed. A taken
// message's table into tab[kit] (the words) and the derived mask into mask[kit]
struct Rytm {
  uint16_t tab[128][13][8] = {};
  uint16_t mask[128] = {};
  bool on = false;
};
static bool words(const uint8_t* p, uint16_t* w) {
  for (int k = 0; k < 8; ++k) {
    if (p[2 * k] > 0x7F || p[2 * k + 1] > 0x7F) return false;
    w[k] = (uint16_t)(((uint32_t)p[2 * k] << 7 | p[2 * k + 1]) << 1);
  }
  return (w[0] >> 8) <= 23 && (w[1] >> 8) <= 6 && (w[2] >> 8) <= 4 && ((w[3] >> 8) <= 41 || (w[3] >> 8) == 127);
}
static int rytm_take(Rytm& r, const Msg& m) {
  const uint8_t* b = m.data() + 6;   // from the op
  const int n = (int)m.size() - 7;
  uint16_t w[8];
  if (n == 2 && b[1] == 0) {
    for (auto& x : r.mask) x = 0;
    r.on = false;
    return 0;
  }
  if (n == 20 && b[1] == 1 && b[2] <= 127 && b[3] <= 12) {
    if (!words(b + 4, w)) return 1;
    for (int k = 0; k < 8; ++k) r.tab[b[2]][b[3]][k] = w[k];
    r.mask[b[2]] = (uint16_t)((r.mask[b[2]] & ~(1u << b[3])) | ((w[3] >> 8) <= 41 ? 1u << b[3] : 0u));
    r.on = true;
    return 0;
  }
  if (n >= 5 && b[1] == 2 && b[2] <= 127 && b[3] <= 0x7F && b[4] <= 0x3F) {
    const uint32_t mk = (uint32_t)b[3] | (uint32_t)b[4] << 7;
    int k = 0;
    for (uint32_t t = mk; t; t >>= 1) k += t & 1;
    if (n != 5 + 16 * k) return 1;
    uint32_t nm = 0;
    for (int t = 0, i = 0; t < 13; ++t) {
      if (!(mk >> t & 1)) continue;
      if (!words(b + 5 + 16 * i++, w)) return 1;
      for (int j = 0; j < 8; ++j) r.tab[b[2]][t][j] = w[j];
      if ((w[3] >> 8) <= 41) nm |= 1u << t;
    }
    r.mask[b[2]] = (uint16_t)nm;
    r.on = true;
    return 0;
  }
  return 1;
}

static mod::Lf2Track track(int mul, int wav, int md, int dst, int spd, int fad, int sph, int dep) {
  mod::Lf2Track t;
  const int v[8] = {mul, wav, md, dst, spd, fad, sph, dep};
  for (int k = 0; k < 8; ++k) t.v[k] = (int16_t)v[k];
  return t;
}

// ---- the wire, byte for byte
static void encode() {
  CHECK(mod::lf2_word(mod::kL2Mul, 6) == 0x0600 && mod::lf2_word(mod::kL2Dst, 127) == 0x7F00);
  CHECK(mod::lf2_word(mod::kL2Spd, 0) == 0x4000 && mod::lf2_word(mod::kL2Spd, -64) == 0 && mod::lf2_word(mod::kL2Dep, 63) == 0x7F00);
  CHECK(mod::lf2_word(mod::kL2Fad, -16) == 0x3000 && mod::lf2_word(mod::kL2Sph, 100) == 0x6400);
  uint8_t b[mod::kLf2MsgMax];
  CHECK(mod::lf2_msg_off(b, sizeof b) == 9);
  CHECK(Msg(b, b + 9) == Msg({0xF0, 0x7D, 0x52, 0x54, 0x5A, 0x01, 0x0D, 0x00, 0xF7}));
  // one track: SIN x8 FREE on word 10, SPD 32, FAD 0, SPH 0, DEP 24 (the Rytm's tests' PITCH set)
  const mod::Lf2Track p = track(6, 1, 0, 10, 32, 0, 0, 24);
  int n = mod::lf2_msg_one(5, 3, p, b, sizeof b);
  CHECK(n == 27);
  CHECK(Msg(b, b + n) == Msg({0xF0, 0x7D, 0x52, 0x54, 0x5A, 0x01, 0x0D, 0x01, 5, 3, 6, 0, 1, 0, 0, 0, 10, 0, 96, 0, 64, 0, 0, 0,
                              88, 0, 0xF7}));
  Rytm r;
  CHECK(rytm_take(r, Msg(b, b + n)) == 0 && r.mask[5] == 1u << 3 && r.tab[5][3][3] == 10 << 8 && r.tab[5][3][4] == 0x6000 &&
        r.tab[5][3][7] == 0x5800);
  // a kit: the tracks on only, in order; the others off on the Rytm
  mod::Lf2Track tab[mod::kLf2Tracks];
  for (auto& t : tab) mod::lf2_defaults(&t);
  CHECK(!mod::lf2_on(0) && tab[0].v[mod::kL2Dst] == mod::kL2DstOff);
  tab[1] = track(23, 6, 4, 41, -64, 63, 127, -64);
  tab[12] = track(0, 0, 0, 9, 0, 0, 0, 1);
  tab[7] = track(1, 1, 1, 127, 10, 10, 10, 10);   // off, values kept here: sent at the defaults
  r.tab[127][3][7] = 0x1800, r.tab[127][3][0] = 0x0900;   // an off track's old words on the Rytm (an earlier table, project, edit)
  n = mod::lf2_msg_kit(127, tab, b, sizeof b);
  CHECK(n == mod::kLf2MsgMax);   // 0.6.1: every track listed
  CHECK(b[6] == 0x0D && b[7] == 2 && b[8] == 127 && b[9] == 0x7F && b[10] == 0x3F);
  CHECK(Msg(b + 11, b + 27) == Msg({4, 0, 0, 0, 0, 0, 127, 0, 112, 0, 64, 0, 0, 0, 64, 0}));   // T1 off: the defaults
  CHECK(Msg(b + 27, b + 43) == Msg({23, 0, 6, 0, 4, 0, 41, 0, 0, 0, 127, 0, 127, 0, 0, 0}));
  CHECK(Msg(b + 11 + 16 * 7, b + 27 + 16 * 7) == Msg({4, 0, 0, 0, 0, 0, 127, 0, 112, 0, 64, 0, 0, 0, 64, 0}));   // T8: its kept values not sent
  CHECK(rytm_take(r, Msg(b, b + n)) == 0 && r.mask[127] == (1u << 1 | 1u << 12) && r.tab[127][12][7] == 0x4100);
  mod::Lf2Track d0;
  mod::lf2_defaults(&d0);
  for (int k = 0; k < 8; ++k) CHECK(r.tab[127][3][k] == mod::lf2_word(k, d0.v[k]) && r.tab[127][7][k] == mod::lf2_word(k, d0.v[k]));   // stale words reset
  for (auto& t : tab) mod::lf2_defaults(&t);
  n = mod::lf2_msg_kit(9, tab, b, sizeof b);   // no track on: the kit cleared, every track at the defaults
  CHECK(n == mod::kLf2MsgMax && b[9] == 0x7F && b[10] == 0x3F && rytm_take(r, Msg(b, b + n)) == 0 && r.mask[9] == 0);
  // one track off: its defaults too (an edit of an off track never puts its kept words on the Rytm)
  n = mod::lf2_msg_one(4, 7, track(1, 1, 1, 127, 10, 10, 10, 10), b, sizeof b);
  CHECK(n == 27 && Msg(b + 10, b + 26) == Msg({4, 0, 0, 0, 0, 0, 127, 0, 112, 0, 64, 0, 0, 0, 64, 0}));
  for (auto& t : tab) t = track(23, 6, 4, 41, 63, 63, 127, 63);
  CHECK(mod::lf2_msg_kit(0, tab, b, sizeof b) == mod::kLf2MsgMax && b[9] == 0x7F && b[10] == 0x3F);
  CHECK(mod::lf2_msg_kit(0, tab, b, mod::kLf2MsgMax - 1) == 0 && mod::lf2_msg_one(0, 0, p, b, 26) == 0);
  // every value a track may hold goes out as the Rytm takes it; out of range is refused here, never sent
  for (int k = 0; k < 8; ++k)
    for (int v = -70; v < 140; ++v) {
      mod::Lf2Track t = track(0, 0, 0, 0, 0, 0, 0, 0);
      t.v[k] = (int16_t)v;
      if (!mod::lf2_valid(k, v)) continue;
      CHECK(mod::lf2_msg_one(0, 0, t, b, sizeof b) == 27);
      CHECK(rytm_take(r, Msg(b, b + 27)) == 0);
    }
  // a fresh track as the Rytm's page starts it: off (DST 127), SPD 48 (0x7000), MUL x16 (0x400), the rest 0
  mod::Lf2Track d;
  mod::lf2_defaults(&d);
  const uint16_t dw[8] = {0x0400, 0, 0, 0x7F00, 0x7000, 0x4000, 0, 0x4000};
  for (int k = 0; k < 8; ++k) CHECK(mod::lf2_word(k, d.v[k]) == dw[k]);
  CHECK(!strcmp(mod::lf2_mul_name(d.v[mod::kL2Mul]), "x16"));
  CHECK(!mod::lf2_valid(mod::kL2Mul, 24) && !mod::lf2_valid(mod::kL2Wav, 7) && !mod::lf2_valid(mod::kL2Mod, 5) &&
        !mod::lf2_valid(mod::kL2Dst, 42) && !mod::lf2_valid(mod::kL2Dst, 126) && mod::lf2_valid(mod::kL2Dst, 127) &&
        !mod::lf2_valid(mod::kL2Spd, 64) && !mod::lf2_valid(mod::kL2Dep, -65) && !mod::lf2_valid(mod::kL2Sph, 128));
  printf("rytm lfo2: 0D byte for byte, taken by the Rytm's parse\n");
}

// ---- op 07's answer: an old Rytm's 8 bytes, the new 12
static void status_decode() {
  mod::Lf2Status s;
  const uint8_t old8[8] = {3, 0, 0, 0, 0, 0, 0, 0};
  CHECK(!mod::lf2_decode_status(old8, 8, &s) && !mod::lf2_decode_status(old8, 7, &s));
  const uint8_t new12[12] = {3, 0, 0, 0, 0, 0, 0, 0, 1 | 4 | 8 | 16, 0x05, 0x20, 0};
  CHECK(mod::lf2_decode_status(new12, 12, &s) && s.flags == 29 && s.mask == (0x05 | 0x20 << 7) && s.why == 0);
  const uint8_t bad[12] = {3, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0, 0};
  CHECK(!mod::lf2_decode_status(bad, 12, &s));
  printf("rytm lfo2: 07's answer, 8 and 12 bytes\n");
}

// ---- the kit's file: "#LFO2" both ways; old files; a line it cannot read
static void file_round_trip() {
  to_project("L2F");
  kit(0);
  CHECK(lfo::kit() == 0 && mod::lf2_mask() == 0);
  const std::string f = g_card + "/.rytm/lfo/L2F/k001.txt";
  saved();
  CHECK(access(f.c_str(), F_OK) != 0);   // nothing written by a load
  CHECK(cmd("lf2=T3:dst:10") && cmd("lf2=T3:spd:-20") && cmd("lf2=T3:wav:sin") && cmd("lf2=FX:dst:9") && cmd("lf2=FX:dep:63") &&
        cmd("lf2=T12:sph:100"));
  CHECK(mod::lf2_mask() == (1u << 2 | 1u << 12) && mod::lf2_get(2).v[mod::kL2Wav] == 1 && mod::lf2_get(11).v[mod::kL2Sph] == 100);
  saved();
  std::string t = rd_file(f);
  CHECK(t.find("\n#LFO2 T3 4 1 0 10 -20 0 0 0\n") != std::string::npos);
  CHECK(t.find("\n#LFO2 FX 4 0 0 9 48 0 0 63\n") != std::string::npos);
  CHECK(t.find("\n#LFO2 T12 4 0 0 127 48 0 100 0\n") != std::string::npos);   // off, but not at the defaults: kept
  CHECK(t.find("#LFO2 T1 ") == std::string::npos && t.find("\n#LINK ") != std::string::npos);
  // the LFOs' own lines are as before (26), the file is not locked
  int lfo_lines = 0;
  for (size_t p = t.find("\nT"); p != std::string::npos; p = t.find("\nT", p + 1)) ++lfo_lines;
  for (size_t p = t.find("\nFX"); p != std::string::npos; p = t.find("\nFX", p + 1)) ++lfo_lines;
  CHECK(lfo_lines == 26);
  // back from the card: the same settings
  lfo::reset();
  mod::lf2_reset();
  project_fill_begin();
  loaded();
  kit(0);
  CHECK(mod::lf2_mask() == (1u << 2 | 1u << 12) && mod::lf2_get(2).v[mod::kL2Spd] == -20 && mod::lf2_get(12).v[mod::kL2Dep] == 63 &&
        mod::lf2_get(11).v[mod::kL2Sph] == 100 && mod::lf2_get(11).v[mod::kL2Dst] == 127);
  saved();
  CHECK(rd_file(f) == t);   // a load alone writes nothing
  // another kit of the project: its own (none: off everywhere); and back
  kit(1);
  CHECK(lfo::kit() == 1 && mod::lf2_mask() == 0);
  kit(0);
  CHECK(mod::lf2_mask() == (1u << 2 | 1u << 12));
  // an LFO 2 edit alone is an edit of the file: LFO 2 off on T3 again written
  CHECK(cmd("lf2=T3:off"));
  saved();
  t = rd_file(f);
  CHECK(t.find("\n#LFO2 T3 4 1 0 127 -20 0 0 0\n") != std::string::npos);
  // an old project (a file from before LFO 2): LFO 2 off on every track, the file kept as it is
  const std::string g = g_card + "/.rytm/lfo/L2O/k001.txt";
  const std::string legacy = "# Sidecar LFOs: NAME TARGET PARAM WAVE RATE SYNC RETRIG DEPTH BASE DESIGN\n"
                             "#LINK 0010000000000\nT3A FX1 1 0 64 0 0 20 64\n";
  wr_file(g, legacy);
  to_project("L2O");
  kit(0);
  CHECK(mod::lf2_mask() == 0 && lfo::link(2));
  for (int k = 0; k < mod::kLf2Tracks; ++k) {
    mod::Lf2Track d;
    mod::lf2_defaults(&d);
    CHECK(!memcmp(&d, &mod::lf2_get(k), sizeof d));
  }
  saved();
  CHECK(rd_file(g) == legacy);
  // a tolerant read: fields after the eight (a later build's) are ignored, said once a load (the save drops them); a
  // value out of range is clamped, a line it cannot read (a bad track, too few values, a value not a number) is skipped,
  // a DST no list of the track has is off with the rest kept - each said in the log; the file is never locked by them
  // (an edit writes it again)
  const std::string h = g_card + "/.rytm/lfo/L2C/k001.txt";
  wr_file(h, "#LFO2 T3 1 1 0 10 -20 0 0 0\n#LFO2 T4 99 0 0 10 0 0 0 0\n#LFO2 T5 1 0\n#LFO2 T14 1 0 0 10 0 0 0 0\n#LFO2s\n"
             "#LFO2 T6 1 0 0 42 0 0 0 0\n#LFO2 T7 1 0 0 10 0 0 0 0 x\n#LFO2 T8 1 0 0 1x 0 0 0 0\n"
             "#LFO2 T9 1 0 0 11 0 0 0 0 5 7\r\n#LFO2 T10 1 0 0 4 30 0 0 0\n#LFO2 T11 1 0 0 12 -99 0 200 0\nT1A V1 1 0 64 0 0 20 64\n");
  g_log.clear();
  to_project("L2C");
  kit(0);
  CHECK(mod::lf2_mask() == (1u << 2 | 1u << 3 | 1u << 6 | 1u << 8 | 1u << 10));
  CHECK(mod::lf2_get(2).v[mod::kL2Spd] == -20 && lfo::get(0).target == lfo::target_from_name("V1"));
  CHECK(mod::lf2_get(3).v[mod::kL2Mul] == 23);                                                       // clamped
  CHECK(mod::lf2_get(10).v[mod::kL2Spd] == -64 && mod::lf2_get(10).v[mod::kL2Sph] == 127);           // clamped
  CHECK(mod::lf2_get(5).v[mod::kL2Dst] == mod::kL2DstOff && mod::lf2_get(5).v[mod::kL2Spd] == 0);    // DST 42: off, the rest kept
  CHECK(mod::lf2_get(9).v[mod::kL2Dst] == mod::kL2DstOff && mod::lf2_get(9).v[mod::kL2Spd] == 30);   // DST 4 (LFO 1's own): off
  CHECK(!mod::lf2_on(4) && !mod::lf2_on(7) && mod::lf2_get(7).v[mod::kL2Spd] == 48);                 // skipped: the defaults
  CHECK(g_log.find("lf2: #LFO2 T4: MUL 99 clamped to 23") != std::string::npos);
  CHECK(g_log.find("lf2: #LFO2 T6: DST 42 is in no list of the track: off") != std::string::npos);
  CHECK(g_log.find("lf2: #LFO2 T10: DST 4 is in no list of the track: off") != std::string::npos);
  CHECK(g_log.find("lf2: a #LFO2 line skipped (T5") != std::string::npos);
  CHECK(g_log.find("lf2: a #LFO2 line skipped (T14") != std::string::npos);
  CHECK(g_log.find("lf2: a #LFO2 line skipped (T8") != std::string::npos);
  CHECK(g_log.find("lf2: #LFO2 T7: fields after the eight are not this build's: dropped when the kit is saved") != std::string::npos);
  CHECK(g_log.find("fields after") == g_log.rfind("fields after"));   // once a load (T9's not again)
  CHECK(g_log.find("T9") == std::string::npos && g_log.find("LFO2s") == std::string::npos);
  char lo[1400];
  CHECK(lfo::command("lfo=T1A:dep:9", lo, sizeof lo) && !strstr(lo, "cannot"));
  saved();
  t = rd_file(h);
  CHECK(t.find("\n#LFO2 T3 1 1 0 10 -20 0 0 0\n") != std::string::npos && t.find("\n#LFO2 T4 23 0 0 10 0 0 0 0\n") != std::string::npos &&
        t.find("\n#LFO2 T6 1 0 0 127 0 0 0 0\n") != std::string::npos && t.find("\n#LFO2 T7 1 0 0 10 0 0 0 0\n") != std::string::npos &&
        t.find("\n#LFO2 T9 1 0 0 11 0 0 0 0\n") != std::string::npos && t.find("T5 ") == std::string::npos &&
        t.find("\nT1A V1 ") != std::string::npos);
  g_log.clear();
  kit(1), kit(0);   // loaded again: the saved file has none left to say
  CHECK(g_log.find("fields after") == std::string::npos && mod::lf2_get(8).v[mod::kL2Dst] == 11);
  // the project's own file (from before the per-kit files) as a kit's default: its LFOs, but 0.6.1 never its #LFO2 lines
  // (default_file_not_taken below)
  wr_file(g_card + "/.rytm/lfo/L2P.txt", "#LFO2 T2 3 2 1 20 5 6 7 8\n");
  to_project("L2P");
  kit(4);
  CHECK(lfo::kit() == 4 && mod::lf2_mask() == 0 && mod::lf2_get(1).v[mod::kL2Dep] == 0);
  printf("rytm lfo2: #LFO2 in the kit's file both ways; old files off; a tolerant read (later fields, clamps, skips)\n");
}

// ---- what is sent, and when
static void no_bit_no_send() {
  to_project("L2N");
  kit(0);
  g_tx.clear();
  hello(1 | 8 | 16);   // the FX gate, no LFO 2
  run_ms(100);
  CHECK(!mod::lf2_capable());
  std::string o;
  CHECK(cmd("lf2=T1:dst:10", &o) && mod::lf2_on(0));   // kept (saved with the kit), not sent
  CHECK(o.find("no LFO 2") != std::string::npos);
  kit(1), kit(0);
  CHECK(cmd("lf2=send", &o) && o.find("no LFO 2") != std::string::npos);
  run_ms(2500);
  CHECK(sent_count() == 0);
  // no 07 polls either: an older mod
  int polls = 0;
  for (auto& m : g_tx) polls += m.size() == 8 && m[4] == mod::kHostCmd && m[6] == mod::kOpStatus;
  CHECK(polls == 0);
  hello(0);            // a hello without caps3 at all
  run_ms(100);
  CHECK(sent_count() == 0);
  printf("rytm lfo2: nothing sent to a Rytm without caps3 bit 5\n");
}

static void at_hello() {
  // a project of three kits with LFO 2: kit 1 (active, T1), kit 4 (T2, T13), kit 6 (all off: not sent); kit 10 has a file
  // without LFO 2 lines (not sent)
  const std::string d = g_card + "/.rytm/lfo/L2H/";
  wr_file(d + "k001.txt", "#LFO2 T1 6 1 0 10 32 0 0 24\n");
  wr_file(d + "k004.txt", "#LFO2 T2 7 1 1 10 20 -16 32 30\n#LFO2 FX 1 0 0 30 0 0 0 -5\n");
  wr_file(d + "k006.txt", "#LFO2 T2 7 1 1 127 20 -16 32 30\n");
  wr_file(d + "k010.txt", "T1A V1 1 0 64 0 0 20 64\n");
  to_project("L2H");
  kit(0);
  CHECK(mod::lf2_mask() == 1u);
  g_tx.clear();
  run_ms(50);
  CHECK(sent_count() == 0);   // no hello yet
  hello(1 | 8 | 16 | 32);
  CHECK(mod::lf2_capable());
  run_ms(400);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 3);
  CHECK(is_off(s[0]) && is_kit(s[1], 0) && kit_mask(s[1]) == 1 && is_kit(s[2], 3) && kit_mask(s[2]) == (1 << 1 | 1 << 12));
  Rytm r;
  for (auto& m : s) CHECK(rytm_take(r, m) == 0);
  CHECK(r.on && r.mask[0] == 1 && r.mask[3] == (1 << 1 | 1 << 12) && r.mask[5] == 0 && r.tab[3][12][3] == 30 << 8 &&
        r.tab[3][1][5] == mod::lf2_word(mod::kL2Fad, -16));
  run_ms(2000);
  CHECK(sent_count() == 3);   // and no more (the polls are 07s)
  CHECK(mod::lf2_stats().walked == 1);
  // a hello again (the Rytm restarted, or answered the Pi's re-hello): the same again
  g_tx.clear();
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  s = sent();
  CHECK(s.size() == 3 && is_off(s[0]) && is_kit(s[1], 0) && is_kit(s[2], 3));
  // the link lost: nothing until the next hello, then all of it
  g_tx.clear();
  mod::lf2_link_lost();
  CHECK(!mod::lf2_capable());
  CHECK(cmd("lf2=T1:dep:30"));
  run_ms(300);
  CHECK(sent_count() == 0);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  s = sent();
  CHECK(s.size() == 3 && is_off(s[0]) && is_kit(s[1], 0) && is_kit(s[2], 3));
  Rytm r2;
  for (auto& m : s) CHECK(rytm_take(r2, m) == 0);
  CHECK(r2.tab[0][0][7] == mod::lf2_word(mod::kL2Dep, 30));
  printf("rytm lfo2: a hello sends 00, the active kit, then the project's other kits with a track on\n");
}

static void kit_and_project() {
  // kit change: the new active kit's table (the walk sent it already: again, the same)
  g_tx.clear();
  kit(3);
  run_ms(100);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 3) && kit_mask(s[0]) == (1 << 1 | 1 << 12));
  // a kit without LFO 2: its (empty) table, the Rytm's kit cleared
  g_tx.clear();
  kit(7);
  run_ms(100);
  s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 7) && kit_mask(s[0]) == 0 && s[0].size() == (size_t)mod::kLf2MsgMax);
  // the same kit said again (a page open, a hello's 3B): nothing new
  g_tx.clear();
  kit(7);
  run_ms(100);
  CHECK(sent_count() == 0);
  // a project change: 00 (the old project's tables), the active kit, the new project's other kits
  const std::string d = g_card + "/.rytm/lfo/L2Q/";
  wr_file(d + "k002.txt", "#LFO2 T5 2 2 2 12 0 0 0 10\n");
  g_tx.clear();
  to_project("L2Q");
  kit(0);
  run_ms(400);
  s = sent();
  CHECK(s.size() == 3 && is_off(s[0]) && is_kit(s[1], 0) && kit_mask(s[1]) == 0 && is_kit(s[2], 1) && kit_mask(s[2]) == 1 << 4);
  printf("rytm lfo2: a kit change sends its table; a project change 00 and the new project's\n");
}

static void edits() {
  to_project("L2E");
  kit(2);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  g_tx.clear();
  // one edit: that track, at once
  CHECK(cmd("lf2=T4:dst:12"));
  run_ms(5);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 1 && is_one(s[0], 2, 3) && s[0][16] == 12);
  // a knob turned fast on one track: one message a gap, the last value the last
  g_tx.clear();
  for (int v = 0; v < 50; ++v) {
    char c[32];
    snprintf(c, sizeof c, "lf2=T4:spd:%d", v);
    CHECK(cmd(c));
    run_ms(2);
  }
  run_ms(60);
  s = sent();
  CHECK(s.size() >= 4 && s.size() <= 100 / mod::kLf2GapMs + 2);
  for (auto& m : s) CHECK(is_one(m, 2, 3));
  CHECK(s.back()[18] == 49 + 64);
  // two tracks in one gap: the kit
  g_tx.clear();
  run_ms(50);
  CHECK(cmd("lf2=T1:dst:9") && cmd("lf2=T2:dst:20"));
  run_ms(50);
  s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 2) && kit_mask(s[0]) == (1 << 0 | 1 << 1 | 1 << 3));
  // refused edits send nothing and change nothing
  g_tx.clear();
  std::string o;
  CHECK(cmd("lf2=T1:mul:24", &o) && o.find("cannot") != std::string::npos);
  CHECK(cmd("lf2=T13:dst:9", &o) && o.find("cannot") != std::string::npos);
  CHECK(cmd("lf2=T1:dst:42", &o) && o.find("cannot") != std::string::npos);
  CHECK(cmd("lf2=T1:foo:1", &o) && o.find("cannot") != std::string::npos);
  run_ms(50);
  CHECK(sent_count() == 0 && mod::lf2_get(0).v[mod::kL2Mul] == 4);
  // the state line and the console's words
  CHECK(cmd("lf2", &o) && o.find("lf2:") == 0 && o.find("T4") != std::string::npos);
  CHECK(cmd("lf2=T4", &o) && o.find("T4") != std::string::npos && o.find("SPD 49") != std::string::npos);
  CHECK(cmd("lf2=bogus", &o) && o.find("lf2 |") == 0);
  CHECK(!cmd("lf2x") && !cmd("lfo2"));
  // lf2=send: the active kit again
  g_tx.clear();
  CHECK(cmd("lf2=send"));
  run_ms(30);
  s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 2));
  printf("rytm lfo2: an edit sends its track at once, one message a gap, two tracks as the kit\n");
}

// the gate (rytm_fxrep.h): the Rytm stops LFO 2 when its FX come back and waits for a table; the closing gate sends one
static std::vector<uint8_t> fx_state(int mode, int gate) {
  std::vector<uint8_t> b = {0x2D, 1, mod::kOpFx, 0, (uint8_t)mode, (uint8_t)gate};
  for (int i = 0; i < 12; ++i) b.push_back(0), b.push_back(0), b.push_back((uint8_t)i);
  return b;
}
// the Rytm as the FX switch sees it (rytm_fxrep.h): each command out answered, a mode as asked (1: the gate closed), an ask
// with the state now
static int g_fx_mode = 0, g_fx_gate = 0;
static void fx_follow(int ms) {
  for (int i = 0; i < ms; ++i) {
    run_ms(1);
    const int c = mod::fxr_outstanding();
    if (c == mod::kFxOn || c == mod::kFxOff) g_fx_mode = c, g_fx_gate = c == mod::kFxOn ? 1 : 0;
    if (c >= 0) rx(fx_state(g_fx_mode, g_fx_gate));
  }
}
static void gate_closes() {
  CHECK(scmode::set_default(0));   // (an explicit default off: 0.6.1's built-in default would turn FX OFFLOAD on, test_fx_default)
  to_project("L2G");
  kit(0);
  CHECK(cmd("lf2=T1:dst:9"));
  g_fx_mode = g_fx_gate = 0;
  hello(1 | 8 | 16 | 32);
  fx_follow(400);
  CHECK(!mod::fxr_rytm_fx_stopped());
  g_tx.clear();
  mod::fxr_set_wish(1);   // FX OFFLOAD on (the project's): the switch sends 1, the Rytm's FX stop, the gate closes
  fx_follow(300);
  CHECK(mod::fxr_rytm_fx_stopped());
  std::vector<Msg> s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 0) && kit_mask(s[0]) == 1);
  g_tx.clear();
  fx_follow(2000);        // closed all along: nothing more
  CHECK(sent_count() == 0);
  mod::fxr_set_wish(0);   // off: the Rytm's FX back (LFO 2 stops there, and waits for a table)
  fx_follow(300);
  CHECK(!mod::fxr_rytm_fx_stopped() && sent_count() == 0);
  mod::fxr_set_wish(1);   // on again: the table again
  fx_follow(300);
  CHECK(mod::fxr_rytm_fx_stopped());
  s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 0));
  mod::fxr_set_wish(0);
  fx_follow(300);
  printf("rytm lfo2: the gate closing sends the active kit's table\n");
}

// 0.6.1: the rows on, shown (FX OFFLOAD on by default starts a kit's saved rows): the log lists them at a kit load and at
// each gate close, rate-limited (a flapping gate: the same listing once a kLf2RowsSameMs); /status "act"; the notice's line
static int count(const std::string& s, const std::string& w) {
  int n = 0;
  for (size_t i = s.find(w); i != std::string::npos; i = s.find(w, i + 1)) ++n;
  return n;
}
static void flap() {   // FX OFFLOAD off, then on: the gate opens and closes again
  mod::fxr_set_wish(0);
  fx_follow(300);
  mod::fxr_set_wish(1);
  fx_follow(300);
  for (int i = 0; i < 50 && !mod::fxr_rytm_fx_stopped(); ++i) fx_follow(100);
  CHECK(mod::fxr_rytm_fx_stopped());
  fx_follow(50);   // (the ticks after the close: its listing, or its repeat counted)
}
static void rows_shown() {
  CHECK(scmode::set_default(0));
  to_project("L2R");
  g_fx_mode = g_fx_gate = 0;
  g_log.clear();
  hello(1 | 8 | 16 | 32);
  machine1(0, 0);   // T1: BD HARD (VOL is word 37)
  fx_follow(400);
  CHECK(count(g_log, " no rows\n") == 1);   // the first listing after a hello: said once
  g_log.clear();
  kit(6);
  fx_follow(1500);   // (the project's own listing was just now: this one waits kLf2RowsGapMs)
  CHECK(g_log.find("no rows") == std::string::npos);   // still none: "no rows" only when it changes
  CHECK(cmd("lf2=T1:dst:37") && cmd("lf2=T1:wav:4") && cmd("lf2=T1:mod:1") && cmd("lf2=T1:dep:-64") && cmd("lf2=FX:dst:36"));
  char b[128];
  CHECK(mod::lf2_row_text(0, b, sizeof b) > 0 && std::string(b) == "T1 DST VOL WAV EXP MOD TRIG DEP -64 MUL x16 SPD 48 FAD 0 SPH 0");
  CHECK(mod::lf2_row_text(1, b, sizeof b) == 0 && b[0] == 0);
  CHECK(mod::lf2_row_text(12, b, sizeof b) > 0 && std::string(b).find("FX DST MIX ") == 0);
  char j[4096];
  CHECK(mod::lf2_json(j, sizeof j) > 0 && std::string(j).find("\"act\":[[0,\"VOL\"],[12,\"MIX\"]]}") != std::string::npos);
  CHECK(mod::lf2_on_line(b, sizeof b, 25) > 0 && std::string(b) == "LFO 2 ON: T1 FX");
  // the gate closes: one line a row
  const uint32_t logged = mod::lf2_stats().rows_logged;
  fx_follow(1000);   // (a gap after the load's listing)
  g_log.clear();
  mod::fxr_set_wish(1);
  fx_follow(300);
  CHECK(mod::fxr_rytm_fx_stopped());
  CHECK(g_log.find("lf2: kit 7 2 rows (running)\nlf2: kit 7 T1 DST VOL WAV EXP MOD TRIG DEP -64 MUL x16 SPD 48 FAD 0 SPH 0\n") != std::string::npos);
  CHECK(g_log.find("lf2: kit 7 FX DST MIX WAV TRI MOD FREE DEP 0 ") != std::string::npos);
  CHECK(g_log.find("no rows") == std::string::npos && mod::lf2_stats().rows_logged == logged + 1);
  // a gate that flaps: the same listing not again within kLf2RowsSameMs
  const uint32_t skipped = mod::lf2_stats().rows_skipped;
  g_log.clear();
  for (int i = 0; i < 5; ++i) flap();
  CHECK(count(g_log, "lf2: kit 7 T1 DST") == 0 && mod::lf2_stats().rows_skipped == skipped + 5);   // (each close a listing due after the gap; each a repeat)
  // a row changed: listed at the next close (within kLf2RowsSameMs)
  CHECK(cmd("lf2=T1:dep:-32"));
  flap();
  CHECK(count(g_log, "lf2: kit 7 T1 DST VOL WAV EXP MOD TRIG DEP -32") == 1);
  // the same listing again after kLf2RowsSameMs (the link quiet that long: a new hello, the gate closed again)
  at(g_us + mod::kLf2RowsSameMs * 1000ull);
  g_log.clear();
  hello(1 | 8 | 16 | 32);
  for (int i = 0; i < 30 && count(g_log, "lf2: kit 7 T1 DST") == 0; ++i) fx_follow(100);
  CHECK(mod::fxr_rytm_fx_stopped() && count(g_log, "lf2: kit 7 T1 DST") == 1);
  // a kit change lists the new kit's rows (here none), but one listing a kLf2RowsGapMs at most: it waits
  g_log.clear();
  kit(7);
  fx_follow(400);
  CHECK(g_log.find("no rows") == std::string::npos);
  fx_follow(1000);
  CHECK(count(g_log, "lf2: kit 8 no rows\n") == 1);
  g_log.clear();
  kit(8);   // another kit without rows: nothing changed, nothing said
  fx_follow(1500);
  CHECK(g_log.find("lf2: kit") == std::string::npos);
  // many tracks: the notice's line says how many
  for (int t = 1; t <= 9; ++t) {
    char c[32];
    snprintf(c, sizeof c, "lf2=T%d:dst:37", t);
    CHECK(cmd(c));
  }
  CHECK(mod::lf2_on_line(b, sizeof b, 25) > 0 && std::string(b) == "LFO 2 ON: 9 TRACKS");
  // every track on: /status still fits the Pi's buffer (kernel.cpp L2[1536]), "act" at its longest
  for (int t = 10; t <= 12; ++t) {
    char c[32];
    snprintf(c, sizeof c, "lf2=T%d:dst:37", t);
    CHECK(cmd(c));
  }
  CHECK(cmd("lf2=FX:dst:36") && cmd("lf2=FX:spd:-64") && cmd("lf2=FX:dep:-64") && cmd("lf2=T12:sph:127"));
  CHECK(mod::lf2_mask() == 0x1FFF);
  const int jn = mod::lf2_json(j, sizeof j);
  CHECK(jn > 0 && jn < 1536 && std::string(j).find("[11,\"VOL\"],[12,\"MIX\"]]}") != std::string::npos);
  CHECK(cmd("lf2=T10:off") && cmd("lf2=T11:off") && cmd("lf2=T12:off") && cmd("lf2=FX:off"));
  CHECK(cmd("lf2=T9:off") && cmd("lf2=T8:off") && cmd("lf2=T7:off") && cmd("lf2=T6:off"));
  CHECK(mod::lf2_on_line(b, sizeof b, 25) > 0 && std::string(b) == "LFO 2 ON: T1 T2 T3 T4 T5");
  for (int t = 1; t <= 5; ++t) {
    char c[32];
    snprintf(c, sizeof c, "lf2=T%d:off", t);
    CHECK(cmd(c));
  }
  CHECK(mod::lf2_on_line(b, sizeof b, 25) == 0 && b[0] == 0);
  mod::fxr_set_wish(0);
  fx_follow(300);
  printf("rytm lfo2: the rows on, in the log (rate-limited), /status and the notice's line\n");
}

// a machine's 33 after the kit's listing (the store busy, a 3B before the load): the rows listed again once the machines
// settle, with the new machine's word names (the signature holds each row's machine: not taken for a repeat)
static void rows_machine_late() {
  wr_file(g_card + "/.rytm/lfo/L2M/k003.txt", "#LFO2 T1 4 0 0 10 48 0 0 0\n");
  to_project("L2M");
  machine1(0, 0);   // T1: BD HARD (word 10 TUN)
  fx_follow(1500);
  g_log.clear();
  kit(2);
  fx_follow(400);
  CHECK(!mod::fxr_rytm_fx_stopped());
  CHECK(g_log.find("lf2: kit 3 1 row (saved, FX OFFLOAD off), loaded from its file\nlf2: kit 3 T1 DST TUN ") != std::string::npos);
  machine1(0, 6);   // the 33 late: CP CLASSIC (word 10 TON)
  fx_follow(1500);
  CHECK(count(g_log, "lf2: kit 3 T1 DST TON ") == 1);
  printf("rytm lfo2: a machine's 33 late: the rows listed again with its names\n");
}

// op 07's answer: polled; an old 8-byte answer leaves the state unknown; a stop the host did not see sends the table again
static std::vector<uint8_t> pm07(int flags, int mask, int why) {
  return {0x2D, 1, mod::kPmStatus, 3, 0, 0, 0, 0, 0, 0, 0, (uint8_t)flags, (uint8_t)(mask & 0x7F), (uint8_t)(mask >> 7 & 0x3F),
          (uint8_t)why};
}
static int polls() {
  int n = 0;
  for (auto& m : g_tx) n += m.size() == 8 && m[4] == mod::kHostCmd && m[5] == 1 && m[6] == mod::kOpStatus;
  return n;
}
static void status_poll() {
  to_project("L2S");
  kit(0);
  CHECK(cmd("lf2=T1:dst:9"));
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  g_tx.clear();
  run_ms(2100);
  CHECK(polls() == 2 && sent_count() == 0);
  std::string o;
  // the old answer: pm's 8 bytes only (a Rytm before LFO 2 answers so; here: unknown, nothing sent)
  rx({0x2D, 1, mod::kPmStatus, 3, 0, 0, 0, 0, 0, 0, 0});
  CHECK(cmd("lf2", &o) && o.find("state unknown") != std::string::npos);
  CHECK(cmd("rp", &o) && o.find("3 slots") != std::string::npos);   // pm's part read as ever
  // running on T1
  rx(pm07(1 | 4 | 8 | 16, 1, 0));
  CHECK(cmd("lf2", &o) && o.find("running T1") != std::string::npos);
  run_ms(50);
  CHECK(sent_count() == 0);
  // off on the Rytm, the gate closed, the kit has a track: a stop not seen here (a drop's fade): the table again
  g_tx.clear();
  run_ms(1000);   // (the answer to an ask after the last send)
  rx(pm07(1 | 8, 0, 0));
  run_ms(50);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 0));
  CHECK(mod::lf2_stats().heals == 1);
  // the same answer again before a new ask: no second send; the gate open: nothing (the Rytm waits for it)
  g_tx.clear();
  rx(pm07(1 | 8, 0, 0));
  rx(pm07(1, 0, 0));
  run_ms(50);
  CHECK(sent_count() == 0);
  // refused at boot (why 1): the state says so; no heal
  run_ms(1000);
  rx(pm07(2 | 8, 0, 1));
  run_ms(50);
  CHECK(sent_count() == 0 && cmd("lf2", &o) && o.find("refused") != std::string::npos);
  // a refusal of a 0D: counted, logged
  const uint32_t before = mod::lf2_stats().refused;
  g_log.clear();
  rx({0x2D, 1, mod::kHostAck, mod::kOpLfo2, 1});
  CHECK(mod::lf2_stats().refused == before + 1 && g_log.find("lf2: the Rytm refused") != std::string::npos);
  CHECK(mod::rp_stats().refused == 0);   // not pm's
  printf("rytm lfo2: 07 polled, 8 and 12 bytes read, an unseen stop sent again, a refusal counted\n");
}


// the walk paced under rp's cap (rytm_param.h kBytesPerS: one credit for every Rytm-bound sender): a walk message at most
// every kLf2WalkGapMs and only while the credit lasts; the active kit's and an edit's go at once (their bytes a debt)
static void walk_paced() {
  const std::string d = g_card + "/.rytm/lfo/L2W/";
  wr_file(d + "k001.txt", "#LFO2 T1 6 1 0 10 32 0 0 24\n");
  for (int k = 2; k <= 21; ++k) wr_file(d + "k" + (k < 10 ? "00" : "0") + std::to_string(k) + ".txt", "#LFO2 T1 6 1 0 10 32 0 0 24\n");
  to_project("L2W");
  kit(0);
  run_ms(300);
  const uint32_t walked0 = mod::lf2_stats().walked;
  g_tx.clear();
  hello(1 | 8 | 16 | 32);
  run_ms(500);
  std::vector<Msg> s = sent();
  CHECK(s.size() >= 3 && is_off(s[0]) && is_kit(s[1], 0));
  const int walk_500 = (int)s.size() - 2;
  CHECK(walk_500 >= 3 && walk_500 <= 500 / (int)mod::kLf2WalkGapMs + 1);
  // the credit spent elsewhere (rp's grid, a p-lock burst): the walk waits; an edit does not
  mod::rp_link_charge(1 << 20);
  CHECK(mod::rp_link_credit() < 0);
  const size_t n0 = sent().size();
  CHECK(cmd("lf2=T1:dep:5"));
  run_ms(40);
  s = sent();
  CHECK(s.size() == n0 + 1 && is_one(s.back(), 0, 0));
  CHECK(mod::rp_link_credit() < 0);   // (the edit's bytes charged too)
  run_ms(40);
  CHECK(sent().size() == n0 + 1);
  run_ms(3000);
  CHECK(mod::lf2_stats().walked - walked0 == 20);
  // the 0D bytes are charged to the shared credit: a full credit, a kit message, the credit lower by its bytes
  run_ms(300);
  const int before = mod::rp_link_credit();
  CHECK(cmd("lf2=T2:dst:9") && cmd("lf2=T3:dst:9"));
  run_ms(1);
  s = sent();
  CHECK(is_kit(s.back(), 0) && mod::rp_link_credit() <= before - (int)s.back().size() + 17);
  printf("rytm lfo2: the walk paced under rp's credit, edits at once\n");
}

// rp's credit spent all the time (a grid, a long p-lock burst): the walk still sends a kit every kLf2WalkStarveMs (its own
// share), never more often, and at its usual pace again once the credit is back
static void walk_starved() {
  const std::string d = g_card + "/.rytm/lfo/L2S/";
  for (int k = 1; k <= 12; ++k) wr_file(d + "k" + (k < 10 ? "00" : "0") + std::to_string(k) + ".txt", "#LFO2 T1 6 1 0 10 32 0 0 24\n");
  to_project("L2S");
  kit(0);
  run_ms(300);
  const uint32_t walked0 = mod::lf2_stats().walked;
  auto starve_ms = [](int ms) {   // rp's credit kept below 0 at every tick
    for (int i = 0; i < ms * 4; ++i) {
      if (mod::rp_link_credit() >= -64) mod::rp_link_charge(4096);
      at(g_us + 250), mod::tick(now_us());
    }
  };
  starve_ms(1);
  g_tx.clear();
  hello(1 | 8 | 16 | 32);
  starve_ms(900);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 2 && is_off(s[0]) && is_kit(s[1], 0));   // the 00 and the active kit at once; the walk waits
  CHECK(mod::lf2_stats().walked == walked0);
  starve_ms(4200);   // about one a second
  const int w = (int)(mod::lf2_stats().walked - walked0);
  CHECK(w >= 4 && w <= 5);
  CHECK(mod::rp_link_credit() < 0);
  // the credit back: the rest at the walk's pace
  run_ms(3000);
  CHECK(mod::lf2_stats().walked - walked0 == 11);
  printf("rytm lfo2: the walk starved by rp's credit still sends one kit a second\n");
}

// the starvation wait counts from when the walk starts waiting for credit, not from the last tick that got past the
// earlier returns: edits going out for seconds do not let the next kit go at once
static void walk_starved_after_edits() {
  const std::string d = g_card + "/.rytm/lfo/L2E/";
  for (int k = 1; k <= 12; ++k) wr_file(d + "k" + (k < 10 ? "00" : "0") + std::to_string(k) + ".txt", "#LFO2 T1 6 1 0 10 32 0 0 24\n");
  to_project("L2E");
  kit(0);
  run_ms(300);
  auto starve_ms = [](int ms, bool edit) {   // rp's credit kept below 0 at every tick
    for (int i = 0; i < ms * 4; ++i) {
      if (mod::rp_link_credit() >= -64) mod::rp_link_charge(4096);
      if (edit && i % 4 == 0) CHECK(cmd((i / 4) & 1 ? "lf2=T1:dst:9" : "lf2=T1:dst:10"));
      at(g_us + 250), mod::tick(now_us());
    }
  };
  starve_ms(1, false);
  hello(1 | 8 | 16 | 32);
  starve_ms(3000, true);   // an edit at every tick: the walk's code is never reached
  const uint32_t walked0 = mod::lf2_stats().walked;
  int ms = 0;
  for (; ms < 2000 && mod::lf2_stats().walked == walked0; ++ms) starve_ms(1, false);
  CHECK(mod::lf2_stats().walked > walked0);
  CHECK(ms >= 900 && ms <= 1100);
  printf("rytm lfo2: the walk's starvation wait starts when it waits, not before the edits (%d ms)\n", ms);
}

// 07 asked only while a track of some kit of the project has LFO 2 on, and once after a send (to confirm)
static void poll_when_on() {
  to_project("L2Z");
  kit(0);
  hello(1 | 8 | 16 | 32);
  run_ms(1500);
  g_tx.clear();
  run_ms(3000);
  CHECK(polls() == 0 && sent_count() == 0);
  CHECK(cmd("lf2=T1:dst:9"));
  run_ms(2100);
  CHECK(polls() >= 2);
  CHECK(cmd("lf2=T1:off"));
  g_tx.clear();
  run_ms(1100);
  CHECK(polls() == 1);   // the confirm after the send
  g_tx.clear();
  run_ms(3000);
  CHECK(polls() == 0);
  // another kit of the project has a track on (the walk found it): asked, though the active kit has none
  wr_file(g_card + "/.rytm/lfo/L2Y/k003.txt", "#LFO2 T2 6 1 0 10 32 0 0 24\n");
  to_project("L2Y");
  kit(0);
  run_ms(2000);
  g_tx.clear();
  run_ms(2100);
  CHECK(polls() >= 2 && mod::lf2_mask() == 0);
  printf("rytm lfo2: 07 asked only while LFO 2 is on somewhere, and to confirm a send\n");
}

// a rename (the project's files moved to the new name, lfo::rekey) is the same project: no 00, the settings kept
static void rename_keeps() {
  to_project("L2R");
  kit(0);
  CHECK(cmd("lf2=T1:dst:9"));
  saved();
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  g_tx.clear();
  to_project("L2R2", true);
  run_ms(200);
  kit(1);
  run_ms(200);
  kit(0);
  run_ms(200);
  std::vector<Msg> s = sent();
  for (auto& m : s) CHECK(!is_off(m));
  CHECK(!s.empty() && is_kit(s.back(), 0) && kit_mask(s.back()) == 1 && mod::lf2_on(0));
  printf("rytm lfo2: a rename keeps the settings and sends no 00\n");
}

// the DST table (rytm_lfo2.h Lf2DstTable, core/mod/lfo2_dst.json): the console, the load, the check before 0D follow it
static const mod::Lf2DstWord kTFx[] = {{9, "AAA"}};
static const mod::Lf2DstWord kTUnk[] = {{17, "ZZZ"}};
static const mod::Lf2DstWord kT7[] = {{20, "BBB"}, {21, "CCC"}};
static const mod::Lf2DstList kTLists[] = {{mod::kLf2DstFx, 1, kTFx}, {mod::kLf2DstUnknown, 1, kTUnk}, {7, 2, kT7}};
static const mod::Lf2DstTable kTTable = {kTLists, 3, false};
static void dst_table() {
  // the built-in table: the stock LFO page's DST list per machine (measured, OS 1.74): words outside it refused
  CHECK(!mod::lf2_dst_table().provisional);
  to_project("L2D");
  kit(0);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  for (int w : {0, 1, 2, 3, 4, 5, 6, 7, 8}) CHECK(!mod::lf2_dst_ok(0, w) && !mod::lf2_dst_any(0, w) && !mod::lf2_dst_any(12, w));
  for (int w : {18, 26, 29, 38, 39, 40, 41}) CHECK(!mod::lf2_dst_ok(12, w));
  CHECK(!mod::lf2_dst_any(0, 32) && !mod::lf2_dst_any(11, 32));   // FTYP: no machine's stock LFO offers it
  CHECK(mod::lf2_dst_ok(12, 9) && mod::lf2_dst_ok(12, 37) && mod::lf2_dst_ok(0, 9) && mod::lf2_dst_ok(0, 41) && mod::lf2_dst_ok(0, 127));
  machine1(0, 9);   // CH CLASSIC: words 13..16 empty
  CHECK(mod::lf2_dst_ok(0, 12) && !mod::lf2_dst_ok(0, 13) && mod::lf2_dst_any(0, 13) && !strcmp(mod::lf2_dst_name(0, 12), "COL"));
  machine1(0, 7);   // BT CLASSIC: no 12, no 16
  CHECK(mod::lf2_dst_ok(0, 11) && !mod::lf2_dst_ok(0, 12) && mod::lf2_dst_ok(0, 13) && !mod::lf2_dst_ok(0, 16) && mod::lf2_dst_ok(0, 17));
  machine1(0, 16);  // 9..11, then 16
  CHECK(!mod::lf2_dst_ok(0, 12) && !mod::lf2_dst_ok(0, 15) && mod::lf2_dst_ok(0, 16));
  machine1(0, 27);  // DISABLE: none of 9..16
  CHECK(!mod::lf2_dst_ok(0, 9) && mod::lf2_dst_ok(0, 17) && mod::lf2_dst_ok(0, 41));
  machine1(0, 34);  // in no track's machine list: the unknown list
  CHECK(mod::lf2_dst_list(0) && mod::lf2_dst_list(0)->machine == mod::kLf2DstUnknown);
  machine1(0, 9);
  std::string o;
  CHECK(cmd("lf2=T1:dst:13", &o) && o.find("cannot") != std::string::npos && o.find("COL") != std::string::npos);
  CHECK(cmd("lf2=T1:dst:4", &o) && o.find("cannot") != std::string::npos && !mod::lf2_on(0));
  CHECK(cmd("lf2=FX:dst:38", &o) && o.find("cannot") != std::string::npos && !mod::lf2_on(12));
  CHECK(cmd("lf2=T1:dst:12", &o) && o.find("DST 12 COL") != std::string::npos);
  // a test table swapped in: everything follows it
  mod::lf2_dst_table_set(&kTTable);
  machine1(0, 7), machine1(1, 3);   // T1 machine 7 (its list), T2 machine 3 (none in the table: the unknown list)
  run_ms(100);
  g_tx.clear();
  CHECK(cmd("lf2=T1:dst:20", &o) && o.find("DST 20 BBB") != std::string::npos);
  CHECK(cmd("lf2=T1:dst:17", &o) && o.find("cannot") != std::string::npos && o.find("BBB") != std::string::npos);
  CHECK(cmd("lf2=T2:dst:17", &o) && o.find("DST 17 ZZZ") != std::string::npos);
  CHECK(cmd("lf2=T2:dst:20", &o) && o.find("cannot") != std::string::npos);
  CHECK(cmd("lf2=FX:dst:10", &o) && o.find("cannot") != std::string::npos);
  CHECK(cmd("lf2=FX:dst:9", &o) && o.find("DST 9 AAA") != std::string::npos);
  CHECK(mod::lf2_dst_any(0, 17) && mod::lf2_dst_any(0, 21) && !mod::lf2_dst_any(0, 9) && !mod::lf2_dst_any(12, 17));
  run_ms(100);
  Rytm r;
  for (auto& m : sent()) CHECK(rytm_take(r, m) == 0);
  CHECK(r.mask[0] == (1u << 0 | 1u << 1 | 1u << 12) && r.tab[0][0][3] == 20 << 8 && r.tab[0][1][3] == 17 << 8 && r.tab[0][12][3] == 9 << 8);
  // T1's machine changes to one without its DST: the kit again, T1 not sent (logged, counted), its setting kept
  run_ms(1100);   // (the refusal's log: at most once a second; T1's DST 12 was refused when the table changed)
  const uint32_t refused0 = mod::lf2_stats().dst_refused;
  g_log.clear(), g_tx.clear();
  machine1(0, 3);
  run_ms(100);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 0) && kit_mask(s[0]) == (1 << 1 | 1 << 12));
  CHECK(mod::lf2_stats().dst_refused > refused0 && g_log.find("lf2: T1 DST 20 is not in the track's list: not sent") != std::string::npos);
  CHECK(mod::lf2_get(0).v[mod::kL2Dst] == 20 && mod::lf2_on(0));
  machine1(0, 7);   // back: sent again
  run_ms(100);
  s = sent();
  CHECK(s.size() == 2 && is_kit(s[1], 0) && kit_mask(s[1]) == (1 << 0 | 1 << 1 | 1 << 12));
  // a file with a DST no list of the track has: that track off (the rest of its line kept), the other lines loaded
  wr_file(g_card + "/.rytm/lfo/L2T/k001.txt", "#LFO2 T1 1 0 0 30 10 0 0 0\n#LFO2 T2 1 0 0 17 0 0 0 5\n#LFO2 FX 1 0 0 9 0 0 0 0\n");
  g_log.clear();
  to_project("L2T");
  kit(0);
  CHECK(mod::lf2_mask() == (1u << 1 | 1u << 12) && mod::lf2_get(0).v[mod::kL2Spd] == 10 && mod::lf2_get(1).v[mod::kL2Dep] == 5);
  CHECK(g_log.find("lf2: #LFO2 T1: DST 30 is in no list of the track: off") != std::string::npos);
  mod::lf2_dst_table_set(nullptr);
  CHECK(!mod::lf2_dst_table().provisional && mod::lf2_dst_ok(1, 9));
  printf("rytm lfo2: the DST table drives the console, the load and the check before 0D\n");
}

// a kit change whose 33s (the new kit's machines) come before its 3B, or whose load waits for the store: the old kit's
// table is never sent checked against the new kit's machines (no refusal, no old kit); the new kit's once it is loaded
static void machine_before_kit() {
  const std::string d = g_card + "/.rytm/lfo/L2M/";
  wr_file(d + "k001.txt", "#LFO2 T1 1 0 0 20 10 0 0 0\n");   // machine 7's word
  wr_file(d + "k002.txt", "#LFO2 T1 1 0 0 17 10 0 0 0\n");   // the unknown list's (machine 3)
  mod::lf2_dst_table_set(&kTTable);
  to_project("L2M");
  machine1(0, 7);
  kit(0);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  CHECK(mod::lf2_on(0) && mod::lf2_get(0).v[mod::kL2Dst] == 20);
  uint32_t refused0 = mod::lf2_stats().dst_refused;
  g_tx.clear(), g_log.clear();
  machine1(0, 3);   // the new kit's machine first
  run_ms(5);
  kit(1);
  run_ms(200);
  std::vector<Msg> s = sent();
  CHECK(!s.empty());
  for (auto& m : s) CHECK(is_kit(m, 1) && kit_mask(m) == 1);
  CHECK(mod::lf2_stats().dst_refused == refused0 && g_log.find("not in the track's list") == std::string::npos);
  // the 3B while the store fills (its load waits): nothing until the kit is loaded, then that kit's
  g_tx.clear(), g_log.clear();
  project_fill_begin();
  machine1(0, 7);
  kit(0);
  run_ms(200);
  CHECK(sent_count() == 0 && mod::lf2_stats().dst_refused == refused0);
  loaded();
  run_ms(100);
  s = sent();
  CHECK(!s.empty() && is_kit(s.back(), 0) && kit_mask(s.back()) == 1 && lfo::kit() == 0);
  for (auto& m : s) CHECK(!is_kit(m, 1));
  CHECK(mod::lf2_stats().dst_refused == refused0);
  mod::lf2_dst_table_set(nullptr);
  printf("rytm lfo2: a kit's machines before its 3B or its load: the old kit never sent against them\n");
}

// a machine scrolled under a track with LFO 2 on: the kit goes once, after the last change has settled
static void machine_settle() {
  wr_file(g_card + "/.rytm/lfo/L2N/k001.txt", "#LFO2 T1 1 0 0 20 10 0 0 0\n");
  mod::lf2_dst_table_set(&kTTable);
  to_project("L2N");
  machine1(0, 7);
  kit(0);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  g_tx.clear();
  for (int i = 0; i < 10; ++i) {   // 7, 3, 7 ... a change every 20 ms (under the 50 ms settle), ending on 7
    machine1(0, i & 1 ? 7 : 3);
    run_ms(20);
  }
  CHECK(sent_count() == 0);
  run_ms(100);
  CHECK(sent_count() == 1 && is_kit(sent().back(), 0));
  // changes that never settle: the kit at most kLf2MachSettleCapMs after the first, not only after the last
  g_tx.clear();
  for (int i = 0; i < 60; ++i) {   // 1200 ms of a change every 20 ms
    machine1(0, i & 1 ? 7 : 3);
    run_ms(20);
  }
  CHECK(sent_count() == 1 && is_kit(sent().back(), 0));
  run_ms(100);
  CHECK(sent_count() == 2);
  mod::lf2_dst_table_set(nullptr);
  printf("rytm lfo2: a scrolled machine sends the kit once, after it settles (or a second after the first change)\n");
}

// the Rytm's own LFO 2 page (rytm-mods 0026: 2D 01 17 <kit> <t> {<hi> <lo>} x 8, the body of 0D 01): an edit there is
// the host's state - kept per kit and track, saved with the kit, shown, sent at the next hello - and never sent back
// as a 0D; a report for a kit not active (the Rytm switched first) goes into that kit's file; a malformed one changes
// nothing
static std::vector<uint8_t> report(int k, int t, const mod::Lf2Track& s) {
  std::vector<uint8_t> m = {0x2D, 1, 0x17, (uint8_t)k, (uint8_t)t};
  for (int i = 0; i < 8; ++i) {
    const uint16_t v = (uint16_t)(mod::lf2_word(i, s.v[i]) >> 1);
    m.push_back((uint8_t)(v >> 7 & 0x7F)), m.push_back((uint8_t)(v & 0x7F));
  }
  return m;
}
static bool same(const mod::Lf2Track& a, const mod::Lf2Track& b) { return !memcmp(&a, &b, sizeof a); }
static void rytm_report() {
  const std::string d = g_card + "/.rytm/lfo/L2R/";
  wr_file(d + "k006.txt", "#LINK 0000000000000\n#LFO2 T1 4 0 0 9 48 0 0 0\nT1A V1 1 0 64 0 0 20 64\n");
  to_project("L2R");
  kit(2);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  g_tx.clear(), g_log.clear();
  const uint32_t msgs0 = mod::lf2_stats().msgs, reps0 = mod::lf2_stats().reports;
  // the active kit's T4 edited on the Rytm: the Pi's now, nothing sent back
  const mod::Lf2Track p = track(6, 1, 0, 10, 32, -16, 0, 24);
  rx(report(2, 3, p));
  run_ms(300);
  CHECK(sent_count() == 0 && mod::lf2_stats().msgs == msgs0 && mod::lf2_stats().reports == reps0 + 1);
  CHECK(mod::lf2_on(3) && same(mod::lf2_get(3), p) && mod::lf2_mask() == 1u << 3);
  saved();
  CHECK(rd_file(d + "k003.txt").find("\n#LFO2 T4 6 1 0 10 32 -16 0 24\n") != std::string::npos);
  // the Rytm's bytes as its lf2p_tick builds them: the track off is DST 127, the other words kept
  rx({0x2D, 1, 0x17, 2, 3, 6, 0, 1, 0, 0, 0, 127, 0, 96, 0, 48, 0, 0, 0, 88, 0});
  run_ms(100);
  CHECK(sent_count() == 0 && !mod::lf2_on(3) && mod::lf2_get(3).v[mod::kL2Spd] == 32 && mod::lf2_get(3).v[mod::kL2Dep] == 24);
  saved();
  CHECK(rd_file(d + "k003.txt").find("\n#LFO2 T4 6 1 0 127 32 -16 0 24\n") != std::string::npos);
  // a host edit of the same track not yet sent, then the Rytm's: the Rytm's is the newer, one 0D of it (report_race)
  CHECK(cmd("lf2=T4:spd:5"));
  rx(report(2, 3, p));
  run_ms(100);
  CHECK(sent_count() == 1 && is_one(sent()[0], 2, 3) && same(mod::lf2_get(3), p));
  // what a hello sends is the reported state
  run_ms(300);
  g_tx.clear();
  rx(report(2, 0, track(4, 0, 0, 9, 48, 0, 0, 5)));
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  std::vector<Msg> s = sent();
  CHECK(s.size() >= 2 && is_off(s[0]) && is_kit(s[1], 2) && kit_mask(s[1]) == (1 << 0 | 1 << 3));
  Rytm r;
  for (auto& m : s) CHECK(rytm_take(r, m) == 0);
  CHECK(r.tab[2][0][7] == mod::lf2_word(mod::kL2Dep, 5) && r.tab[2][3][4] == mod::lf2_word(mod::kL2Spd, 32));
  // malformed: nothing taken, nothing sent
  mod::Lf2Track before[mod::kLf2Tracks];
  for (int t = 0; t < mod::kLf2Tracks; ++t) before[t] = mod::lf2_get(t);
  const uint32_t bad0 = mod::lf2_stats().reports_bad, reps1 = mod::lf2_stats().reports;
  g_tx.clear();
  std::vector<std::vector<uint8_t>> bad = {
      report(2, 13, p),                                                   // no track 13
      {0x2D, 1, 0x17, 2, 3, 6, 0, 1, 0, 0, 0, 10, 0, 96, 0, 48, 0, 0, 0, 88},   // a byte short
      {0x2D, 1, 0x17, 2},                                                 // no track, no words
      report(2, 3, track(24, 1, 0, 10, 32, -16, 0, 24)),                  // MUL 24
      report(2, 3, track(6, 7, 0, 10, 32, -16, 0, 24)),                   // WAV 7
      report(2, 3, track(6, 1, 5, 10, 32, -16, 0, 24)),                   // MOD 5
      report(2, 3, track(6, 1, 0, 42, 32, -16, 0, 24)),                   // DST 42
      report(2, 3, track(6, 1, 0, 100, 32, -16, 0, 24)),                  // DST 100
  };
  bad.push_back(report(2, 3, p)), bad.back().push_back(0);                // a byte too many
  for (auto& m : bad) rx(m);
  // a byte with its top bit (a broken frame): the sysex parse may drop it before here; never taken
  std::vector<uint8_t> hb = report(2, 3, track(1, 1, 1, 9, 1, 1, 1, 1));
  hb[6] = 0x81;
  rx(hb);
  run_ms(100);
  CHECK(sent_count() == 0 && mod::lf2_stats().reports == reps1 && mod::lf2_stats().reports_bad >= bad0 + (uint32_t)bad.size());
  for (int t = 0; t < mod::kLf2Tracks; ++t) CHECK(same(mod::lf2_get(t), before[t]));
  CHECK(g_log.find("lf2: a 2D 01 17 report ignored") != std::string::npos);
  // a report for another kit (the Rytm switched first): into that kit's file, the file's other lines kept
  g_tx.clear(), g_log.clear();
  const mod::Lf2Track q = track(2, 3, 1, 20, -5, 0, 64, -7);
  rx(report(5, 1, q));
  rx(report(7, 12, track(4, 0, 0, 9, 10, 0, 0, 0)));   // kit 8: no file of its own, none of the project's either
  run_ms(100);
  CHECK(sent_count() == 0 && same(mod::lf2_get(1), before[1]));
  saved();
  for (int i = 0; i < 200; ++i) {
    idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
  const std::string f6 = rd_file(d + "k006.txt");
  CHECK(f6.find("#LFO2 T1 4 0 0 9 48 0 0 0\n") != std::string::npos && f6.find("\n#LFO2 T2 2 3 1 20 -5 0 64 -7\n") != std::string::npos &&
        f6.find("\nT1A V1 1 0 64 0 0 20 64\n") != std::string::npos && f6.find("#LINK 0000000000000\n") != std::string::npos);
  CHECK(rd_file(d + "k008.txt").find("#LFO2 FX 4 0 0 9 10 0 0 0\n") != std::string::npos);
  kit(5);
  CHECK(lfo::kit() == 5 && mod::lf2_mask() == (1u << 0 | 1u << 1) && same(mod::lf2_get(1), q) && lfo::get(0).target == lfo::target_from_name("V1"));
  kit(7);
  CHECK(mod::lf2_mask() == 1u << 12 && mod::lf2_get(12).v[mod::kL2Spd] == 10);
  // the same kit's T2 again, now off: its line rewritten in place, not added
  kit(2);
  rx(report(5, 1, track(2, 3, 1, 127, -5, 0, 64, -7)));
  kit(5);
  CHECK(mod::lf2_mask() == 1u << 0 && mod::lf2_get(1).v[mod::kL2Sph] == 64);
  saved();
  for (int i = 0; i < 200; ++i) {
    idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
  const std::string f6b = rd_file(d + "k006.txt");
  CHECK(f6b.find("#LFO2 T2 ") == f6b.rfind("#LFO2 T2 ") && f6b.find("#LFO2 T2 2 3 1 127 -5 0 64 -7\n") != std::string::npos);
  // another kit's report while the store fills (a kit loading): not kept, and the log names the load too
  g_log.clear();
  project_fill_begin();
  rx(report(6, 1, q));
  CHECK(g_log.find("lf2: the Rytm's kit 7 T2 edit not kept") != std::string::npos && g_log.find("loading") != std::string::npos);
  loaded();
  printf("rytm lfo2: the Rytm's page edits (2D 01 17) kept as the host's, never sent back; malformed ignored\n");
}

// a report that crossed a 0D of its track (the Rytm applies the 0D after its report went out) or dropped a host edit not
// yet sent: the report adopted and one 0D of it, so both sides hold the report; the dropped edit logged
static void report_race() {
  to_project("L2X");
  kit(2);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  const mod::Lf2Track p = track(6, 1, 0, 10, 32, -16, 0, 24);
  auto check_one_of_p = [&]() {
    std::vector<Msg> s = sent();
    CHECK(s.size() == 1 && is_one(s[0], 2, 3));
    Rytm r;
    CHECK(rytm_take(r, s[0]) == 0);
    for (int k = 0; k < mod::kLf2Params; ++k) CHECK(r.tab[2][3][k] == mod::lf2_word(k, p.v[k]));
    CHECK(same(mod::lf2_get(3), p));
  };
  // the host's edit of T4 went out; the Rytm's report of older values arrives before its ack
  g_tx.clear();
  CHECK(cmd("lf2=T4:spd:5"));
  run_ms(30);
  CHECK(sent_count() == 1);
  g_tx.clear(), g_log.clear();
  rx(report(2, 3, p));
  run_ms(100);
  check_one_of_p();
  // a host edit not yet sent, then the Rytm's: the Rytm's kept, one 0D of it, the dropped edit logged
  run_ms(400);
  g_tx.clear(), g_log.clear();
  CHECK(cmd("lf2=T4:spd:7"));
  rx(report(2, 3, p));
  run_ms(100);
  check_one_of_p();
  CHECK(g_log.find("lf2: a host edit of T4 not yet sent dropped") != std::string::npos);
  // a 0D of another track only: no 0D for this one
  run_ms(400);
  CHECK(cmd("lf2=T1:dst:9"));
  run_ms(30);
  g_tx.clear();
  rx(report(2, 3, p));
  run_ms(100);
  CHECK(sent_count() == 0);
  // no 0D in the window: none either
  run_ms(400);
  g_tx.clear();
  rx(report(2, 3, track(6, 1, 0, 10, 30, -16, 0, 24)));
  run_ms(100);
  CHECK(sent_count() == 0 && mod::lf2_get(3).v[mod::kL2Spd] == 30);
  // two reports crossing a 0D, the second before the first's resend: one 0D of the second, no host edit was dropped
  run_ms(400);
  CHECK(cmd("lf2=T4:spd:5"));
  run_ms(30);
  g_tx.clear(), g_log.clear();
  rx(report(2, 3, track(6, 1, 0, 10, 30, -16, 0, 24)));
  rx(report(2, 3, p));
  run_ms(100);
  check_one_of_p();
  CHECK(g_log.find("host edit") == std::string::npos);
  // the resend of a report whose DST is not in the host's list of the machine: the Rytm's DST, as the path without a
  // race leaves it (not sent as off)
  mod::lf2_dst_table_set(&kTTable);
  machine1(3, 7);   // T4: machine 7's list (20, 21)
  run_ms(400);
  CHECK(cmd("lf2=T4:dst:20"));
  run_ms(30);
  g_tx.clear(), g_log.clear();
  rx(report(2, 3, track(6, 1, 0, 17, 32, -16, 0, 24)));   // 17: the unknown list's, not machine 7's
  run_ms(100);
  std::vector<Msg> s = sent();
  CHECK(s.size() == 1 && is_one(s[0], 2, 3) && mod::lf2_get(3).v[mod::kL2Dst] == 17);
  Rytm r;
  CHECK(rytm_take(r, s[0]) == 0 && r.tab[2][3][3] == 17 << 8);
  // a reported DST in no list of the track: the log says a load turns it off
  run_ms(400);
  g_log.clear();
  rx(report(2, 0, track(6, 1, 0, 30, 32, -16, 0, 24)));
  CHECK(g_log.find("lf2: the Rytm's T1 DST 30 is in no list of the track here: shown here, but every full send and the next load make it off") != std::string::npos);
  mod::lf2_dst_table_set(nullptr);
  printf("rytm lfo2: a report racing a 0D of its track or an unsent edit: adopted and sent once\n");
}

// the console's words for a kit not yet named
static void kit_unknown() {
  mod::lf2_reset();
  hello(1 | 8 | 16 | 32);
  std::string o;
  CHECK(cmd("lf2", &o) && o.find("kit unknown") != std::string::npos);
  CHECK(cmd("lf2=send", &o) && o.find("not named its kit") != std::string::npos && o.find("sent again") == std::string::npos);
  // 0.6.1: no edit while the kit is unknown (it would go into the project's default file, which no kit takes LFO 2 from)
  CHECK(cmd("lf2=T1:dst:9", &o) && o.find("not named its kit") != std::string::npos && !mod::lf2_on(0));
  printf("rytm lfo2: a kit not yet named, said so\n");
}

static void json() {
  to_project("L2J");
  kit(5);
  CHECK(cmd("lf2=T2:dst:17") && cmd("lf2=T2:dep:-3"));
  hello(1 | 8 | 16 | 32);
  run_ms(100);
  char b[4096];
  int n = mod::lf2_json(b, sizeof b);
  CHECK(n > 0 && n < (int)sizeof b && b[n] == 0);
  std::string j = b;
  CHECK(j.find("\"lf2\":{\"cap\":1,\"kit\":6,") == 0);
  CHECK(j.find("[4,0,0,17,48,0,0,-3]") != std::string::npos && j.find("\"syn\"") == std::string::npos);
  CHECK(j.find("\"lk\":0,") != std::string::npos && j.find("\"mach\":[7,3,-1,") != std::string::npos);   // (dst_table's 33s)
  machine1(1, 9);
  mod::lf2_json(b, sizeof b);
  CHECK(std::string(b).find("\"mach\":[7,9,-1,") != std::string::npos);
  CHECK(n < 1536);   // the Pi's /status buffer for it (kernel.cpp)
  mod::lf2_link_lost();
  mod::lf2_json(b, sizeof b);
  CHECK(std::string(b).find("\"cap\":0") != std::string::npos);
  CHECK(mod::lf2_json(b, 20) == 0);   // no room: nothing (the caller leaves it out)
  // a kit file with a line this build does not read is kept as it is (1042): "lk" says so (the card: not saved)
  wr_file(g_card + "/.rytm/lfo/L2K/k001.txt", "#LFO2 T1 1 0 0 9 48 0 0 0\nT1A NOSUCH 1 0 64 0 0 20 64 9 9 9 9 9\n");
  to_project("L2K");
  kit(0);
  mod::lf2_json(b, sizeof b);
  CHECK(std::string(b).find("\"lk\":1,") != std::string::npos && mod::lf2_on(0));
  printf("rytm lfo2: the JSON\n");
}


// ===================================================================== 0.6.1: the phantom rows (notes: lf2-phantom-rows)
static void kitop(int op, int k1, int src1) {   // 4C: SAVE KIT (1) to k1 from src1, RELOAD (2), RESTORE (3); kits 1-based
  rx({0x4C, 1, (uint8_t)op, (uint8_t)(k1 >> 7), (uint8_t)(k1 & 0x7F), (uint8_t)(src1 >> 7), (uint8_t)(src1 & 0x7F)});
}
static void drain() {
  for (int i = 0; i < 50; ++i) {
    at(g_us + 20000), idle_save(), host_card_core(0);
    while (cardq::service()) {
    }
    host_card_core(3);
  }
}
// a kit message on the wire that turns a track on (a row), its kit in *k
static bool any_row_sent(int* k) {
  for (auto& m : sent()) {
    if ((m.size() >= 12 && m[7] == 2 && kit_mask(m)) || (m.size() == 27 && m[7] == 1 && m[16] <= 41)) {
      *k = m[8];
      return true;
    }
  }
  return false;
}

// the project's default LFO file (/.rytm/lfo/<key>.txt) is no source of LFO 2: a kit without a file of its own loads it
// for its LFOs, never its "#LFO2" lines (they played on every such kit before: the walk sent the FX row for 127 kits).
// Said once a project in the log and on the FX OFFLOAD notice's line; the kit's own file is the only source
static void default_file_not_taken() {
  wr_file(g_card + "/.rytm/lfo/PH2.txt", "# Sidecar LFOs\n#LFO2 FX 4 0 0 37 48 0 0 -40\nT1A V1 1 0 64 0 0 20 64\n");
  wr_file(g_card + "/.rytm/lfo/PH2/k001.txt", "# Sidecar LFOs\n#LINK 0000000000000\n");
  wr_file(g_card + "/.rytm/lfo/PH2/k002.txt", "# Sidecar LFOs\n#LFO2 T2 4 0 0 10 48 0 0 20\n");
  g_log.clear();
  to_project("PH2");
  kit(6);   // k007: no file of its own
  g_tx.clear();
  hello(1 | 8 | 16 | 32);
  run_ms(20000);
  std::vector<Msg> s = sent();
  int walked = 0;
  for (auto& m : s)
    if (m.size() >= 12 && m[7] == 2 && kit_mask(m)) {
      ++walked;
      CHECK(m[8] == 1 && kit_mask(m) == 1 << 1);   // kit 2's own row only
    }
  CHECK(walked == 1);
  CHECK(!mod::lf2_on(12) && mod::lf2_mask() == 0 && lfo::get(0).target == lfo::target_from_name("V1"));   // (its LFOs are still the default's)
  CHECK(count(g_log, "lf2: the project's default LFO file has LFO 2 rows (FX): not taken") == 1);
  char b[32];
  CHECK(mod::lf2_default_note(b, sizeof b, 25) > 0 && std::string(b) == "DEFAULT LFO 2 ROWS: OFF");
  g_tx.clear();
  kit(7);   // k008: none of its own either: not said again
  run_ms(200);
  s = sent();
  CHECK(s.size() == 1 && is_kit(s[0], 7) && kit_mask(s[0]) == 0 && !mod::lf2_on(12));
  CHECK(count(g_log, "lf2: the project's default LFO file has LFO 2 rows") == 1);
  kit(0);   // k001: its own file, no line
  run_ms(200);
  CHECK(!mod::lf2_on(12));
  kit(1);   // k002: its own row
  run_ms(200);
  CHECK(mod::lf2_on(1) && !mod::lf2_on(12));
  // a kit without its own file gets one (an LFO edit saved): the default's LFOs, not its #LFO2 lines
  kit(6);
  run_ms(200);
  char lo[1400];
  CHECK(lfo::command("lfo=T1A:dep:9", lo, sizeof lo) && !strstr(lo, "cannot"));
  saved();
  drain();
  std::string k7 = rd_file(g_card + "/.rytm/lfo/PH2/k007.txt");
  CHECK(k7.find("T1A V1 ") != std::string::npos && k7.find("#LFO2") == std::string::npos);
  // an edit on the Rytm's page of a kit not in memory and without its own file (the report after the Rytm switched):
  // its file made from the default's text without the default's #LFO2 lines
  rx(report(9, 0, track(4, 0, 0, 10, 48, 0, 0, 5)));
  drain();
  std::string k10 = rd_file(g_card + "/.rytm/lfo/PH2/k010.txt");
  CHECK(k10.find("#LFO2 T1 4 0 0 10 48 0 0 5\n") != std::string::npos && k10.find("#LFO2 FX") == std::string::npos &&
        k10.find("T1A V1 ") != std::string::npos);
  // SAVE KIT of a kit without its own file (its record says so) onto a kit with one: that one gets the default's text,
  // without its #LFO2 lines
  kit(8);   // k009: none of its own
  run_ms(200);
  kitop(1, 1, 9);
  drain();
  std::string k1 = rd_file(g_card + "/.rytm/lfo/PH2/k001.txt");
  CHECK(k1.find("T1A V1 ") != std::string::npos && k1.find("#LFO2") == std::string::npos);
  // a page edit of a kit not in memory, a knob turned (the Rytm switched first): one line a second, the latest kept
  g_log.clear();
  for (int v = 0; v < 30; ++v) rx(report(10, 2, track(4, 0, 0, 10, 48, 0, 0, v))), run_ms(10);
  run_ms(1100);
  CHECK(count(g_log, "lf2: kit 11 T3 now DST 10 ") == 2 && count(g_log, "DEP 29 MUL x16 SPD 48 FAD 0 SPH 0 (Rytm page, 29 edits)\n") == 1);
  // the default file loses its rows: the notice's line goes too
  wr_file(g_card + "/.rytm/lfo/PH2.txt", "# Sidecar LFOs\nT1A V1 1 0 64 0 0 20 64\n");
  lfo::reset();
  project_fill_begin();
  loaded();
  kit(6);
  run_ms(200);
  CHECK(mod::lf2_default_note(b, sizeof b, 25) == 0);
  // the kit unknown: the project's file is read as the settings' own, its #LFO2 lines still not taken
  wr_file(g_card + "/.rytm/lfo/PH6.txt", "# Sidecar LFOs\n#LFO2 T4 4 0 0 10 48 0 0 9\n");
  lfo::reset();
  mod::lf2_reset();
  g_log.clear();
  to_project("PH6");
  CHECK(lfo::kit() < 0 && mod::lf2_mask() == 0 && count(g_log, "default LFO file has LFO 2 rows (T4)") == 1);
  // a new project: the default's rows said again (once a project); no default rows: no line on the notice
  wr_file(g_card + "/.rytm/lfo/PH5.txt", "# Sidecar LFOs\n");
  to_project("PH5");
  kit(3);
  run_ms(200);
  CHECK(mod::lf2_default_note(b, sizeof b, 25) == 0 && b[0] == 0);
  printf("rytm lfo2: the project's default file is no source of LFO 2 (the walk, a load, a save, a report, SAVE KIT); said once\n");
}

// every row change in the log with its source: the console, the web, the Rytm's page; a knob turned is one line a
// kLf2ChgGapMs a track (the latest, with the count); a repeat that changes nothing is no line
static void rows_logged() {
  to_project("PHL");
  kit(2);
  hello(1 | 8 | 16 | 32);
  machine1(0, 0);   // T1: BD HARD (word 37 VOL)
  run_ms(400);
  g_log.clear();
  CHECK(cmd("lf2=T1:dst:37"));
  CHECK(count(g_log, "lf2: kit 3 T1 now DST 37 VOL WAV TRI MOD FREE DEP 0 MUL x16 SPD 48 FAD 0 SPH 0 (console)\n") == 1);
  mod::lf2_cmd_source(mod::kL2SrcWeb);
  CHECK(cmd("lf2=FX:dst:37") && cmd("lf2=FX:dep:-40"));   // the web's two commands in one gap: one line, then the latest
  mod::lf2_cmd_source(mod::kL2SrcConsole);
  CHECK(count(g_log, "lf2: kit 3 FX now DST 37 CVOL WAV TRI MOD FREE DEP 0 ") == 1);
  run_ms(1100);
  CHECK(count(g_log, "lf2: kit 3 FX now DST 37 CVOL WAV TRI MOD FREE DEP -40 MUL x16 SPD 48 FAD 0 SPH 0 (web)\n") == 1);
  // a knob turned fast on the console: the first at once, the rest in one line a second
  g_log.clear();
  for (int v = 0; v < 50; ++v) {
    char c[32];
    snprintf(c, sizeof c, "lf2=T1:spd:%d", v);
    CHECK(cmd(c));
    run_ms(10);
  }
  run_ms(1100);
  CHECK(count(g_log, "lf2: kit 3 T1 now") == 2);
  CHECK(count(g_log, "SPD 49 FAD 0 SPH 0 (console, 49 edits)\n") == 1);
  // the Rytm's page: its edit, once; the same report again changes nothing: no line
  g_log.clear();
  rx(report(2, 12, track(4, 0, 0, 37, 48, 0, 0, 20)));
  rx(report(2, 12, track(4, 0, 0, 37, 48, 0, 0, 20)));
  run_ms(1100);
  CHECK(count(g_log, "lf2: kit 3 FX now DST 37 CVOL WAV TRI MOD FREE DEP 20 MUL x16 SPD 48 FAD 0 SPH 0 (Rytm page)\n") == 1);
  CHECK(count(g_log, "lf2: kit 3 FX now") == 1);
  // a source change while a line waits: the waiting one first
  g_log.clear();
  rx(report(2, 12, track(4, 0, 0, 36, 48, 0, 0, 20)));   // logged at once (a second since the last FX line)
  rx(report(2, 12, track(4, 0, 0, 35, 48, 0, 0, 20)));   // waits
  CHECK(cmd("lf2=FX:off"));                               // another source: the page's line first, then the console's
  run_ms(1100);
  const size_t a = g_log.find("FX now DST 35 "), z = g_log.find("lf2: kit 3 FX now off (console)");
  CHECK(a != std::string::npos && z != std::string::npos && a < z);
  // a page edit of a kit not in memory (the Rytm switched first): logged at once
  g_log.clear();
  rx(report(5, 1, track(4, 0, 0, 10, 48, 0, 0, 7)));
  drain();
  CHECK(count(g_log, "lf2: kit 6 T2 now DST 10 ") == 1 && count(g_log, "(Rytm page)") == 1);
  CHECK(mod::lf2_stats().chg_logged >= 8);
  printf("rytm lfo2: each row change in the log with its source (console, web, Rytm page), a knob turn one line a second\n");
}

// RELOAD KIT brings back a row cleared but not saved (stock reload semantics: kept) and SAVE KIT to another slot copies
// its rows (intended): both logged with their source, one line a row. Many at once (a RELOAD ALL): kLf2ChgBurst lines a
// kLf2ChgGapMs, the rest counted in one line
static void reload_and_save_logged() {
  const std::string d = g_card + "/.rytm/lfo/PH3/";
  wr_file(d + "k007.txt", "# Sidecar LFOs\n#LFO2 FX 4 0 0 37 48 0 0 -40\n");
  to_project("PH3");
  kit(6);
  hello(1 | 8 | 16 | 32);
  run_ms(400);
  kitop(1, 7, 7);   // SAVE KIT 7 (with the row)
  drain();
  CHECK(cmd("lf2=FX:off"));   // cleared, not saved
  saved(), drain();
  CHECK(rd_file(d + "k007.txt").find("#LFO2 FX 4 0 0 37") == std::string::npos);
  g_log.clear();
  kitop(2, 7, 7);   // RELOAD KIT 7 (NO + KIT): the saved copy, the row back
  drain();
  run_ms(300);
  CHECK(rd_file(d + "k007.txt").find("#LFO2 FX 4 0 0 37") != std::string::npos && mod::lf2_on(12));
  CHECK(count(g_log, "lf2: kit 7 FX now DST 37 CVOL WAV TRI MOD FREE DEP -40 MUL x16 SPD 48 FAD 0 SPH 0 (RELOAD KIT)\n") == 1);
  // RESTORE (the kept-aside copy: the row off again)
  g_log.clear();
  kitop(3, 7, 7);
  drain();
  CHECK(!mod::lf2_on(12) && count(g_log, "lf2: kit 7 FX now off (RESTORE KIT)\n") == 1);
  kitop(3, 7, 7);   // and back
  drain();
  CHECK(mod::lf2_on(12));
  // SAVE KIT 7 -> 9: the row copied, logged
  g_log.clear();
  kitop(1, 9, 7);
  drain();
  CHECK(rd_file(d + "k009.txt").find("#LFO2 FX 4 0 0 37") != std::string::npos);
  CHECK(count(g_log, "lf2: kit 9 FX now DST 37 CVOL ") == 1 && count(g_log, "(SAVE KIT from kit 7)\n") == 1);
  // a SAVE KIT onto a kit whose rows are the same: no line
  g_log.clear();
  kitop(1, 9, 7);
  drain();
  CHECK(count(g_log, "lf2: kit 9 ") == 0);
  // many at once: SAVE KIT 7 onto 12 kits in one pass
  g_log.clear();
  for (int k = 20; k < 32; ++k) kitop(1, k, 7);
  for (int i = 0; i < 40; ++i) idle_save(), host_card_core(0), host_card_core(3);   // (no time passes: one window)
  CHECK(count(g_log, "(SAVE KIT from kit 7)\n") == mod::kLf2ChgBurst);
  run_ms(1100);
  CHECK(count(g_log, "lf2: 4 more row changes not logged") == 1);
  printf("rytm lfo2: RELOAD / RESTORE / SAVE KIT's row changes logged with their source, many at once rate-limited\n");
}

int main() {
  char tmpl[] = "/tmp/core_rytmlfo2_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_set_log_sink(sink);
  at(g_us);
  CHECK(engine_begin());
  hooks.to_rytm = ::out;
  loaded();
  encode();
  status_decode();
  file_round_trip();
  no_bit_no_send();
  at_hello();
  kit_and_project();
  edits();
  gate_closes();
  rows_shown();
  rows_machine_late();
  status_poll();
  walk_paced();
  walk_starved();
  walk_starved_after_edits();
  poll_when_on();
  rename_keeps();
  dst_table();
  machine_before_kit();
  machine_settle();
  json();
  rytm_report();
  report_race();
  kit_unknown();
  default_file_not_taken();
  rows_logged();
  reload_and_save_logged();
  printf("test_rytm_lfo2 (SIDECAR_LFO_RYTM %d): PASS\n", SIDECAR_LFO_RYTM);
  return 0;
}
