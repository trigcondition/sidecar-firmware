// core/tests/test_store_moves.cpp - what is edited right before or while a project's files move (a SAVE AS, a new
// project's first save, a rename) is in the project it was made in, whichever store holds it: the LFOs, the inserts,
// the morph scenes, the XY pad and the offload switches (each saves a second after its last edit, under the key it
// holds in RAM). Slot mode (core/bundle/prjslot.h) and name mode (core/bundle/rename.h).
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "bundle/prjslot.h"
#include "bundle/rename.h"
#include "check.h"
#include "engine.h"
#include "fmt/fmt.h"
#include "fx/insert.h"
#include "hooks.h"
#include "lfo.h"
#include "lib/pools.h"
#include "mod/scene.h"
#include "mod/scmode.h"
#include "mod/xypad.h"
#include "msamp/cardq.h"
#include "pool/pool.h"
#include "um_host.h"
#include "user/um.h"
#include "voices.h"

using namespace core;

static std::string g_card;
static std::string slurp(const std::string& p) {
  FILE* f = fopen((g_card + p).c_str(), "rb");
  if (!f) return "";
  std::string s;
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
static void sx(std::vector<uint8_t> m) {
  m.insert(m.begin(), {0xF0, 0x7D, 0x52, 0x54});
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static void active(int slot, const char* name) {
  std::vector<uint8_t> m = {0x4B, 0x01, 0x00, (uint8_t)(slot >> 7), (uint8_t)(slot & 0x7F)};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  sx(m);
}
static void save_to(int a, int b) { sx({0x4B, 0x01, 0x01, (uint8_t)(a >> 7), (uint8_t)(a & 0x7F), (uint8_t)(b >> 7), (uint8_t)(b & 0x7F)}); }
static void name_project(const char* n) {
  std::vector<uint8_t> m = {0x10};
  for (const char* c = n; *c; ++c) m.push_back((uint8_t)*c);
  sx(m);
}
static uint64_t g_t = 9000000000ull;
static void pass() {
  host_fake_time(true, g_t += 20000);
  idle_save();
  pools::step();
  project_lists_step();
  um::idle();
  if (cardq::worker()) {
    host_card_core(0);
    cardq::service();
    host_card_core(3);
  }
}
static void settle() {
  for (int i = 0; i < 200000 && (prjslot::busy() || rename::busy() || project_loading()) && !prjslot::ask() && rename::state() != rename::kAsk; ++i) pass();
  for (int i = 0; i < 300; ++i) pass();   // (6 s: every save settled)
}
static int g_bad = 0;
static void want(bool ok, const char* what, const char* store) {
  if (!ok) ++g_bad, printf("  FAILED: %s: %s\n", what, store);
}

// one edit of each store with the value v (1..100), and what its file holds
// (first 2: only the last three, so no LFO / insert save holds the move up for them)
static void edit(int v, int first = 0) {
  char c[64], o[400];
  snprintf(c, sizeof c, "lfo=2:dep:%d", v);
  if (!first) CHECK(lfo::command(c, o, sizeof o));
  snprintf(c, sizeof c, "ins=V1:send:3:%d", v);
  if (!first) CHECK(ins::command(c, o, sizeof o));
  const mod::Tid t = mod::tid(mod::kV, 1, 2);
  CHECK(scene::lock(2, t, (uint16_t)(v * 128)));
  CHECK(xypad::set(0, 0, t, v));
  CHECK(scmode::set_excl(v));
}
struct Store { const char* name; const char* dir; };
static const Store kStores[] = {{"the LFOs", "lfo"}, {"the inserts", "ins"}, {"the morph scenes", "scene"}, {"the XY pad", "xy"}, {"the offload switches", "mode"}};
// the lists: a SAMPLES row (row A010 the input n), a JUNO slot named JP<n>, the user slot U2's package x.p<n>
static void edit_lists(int n) {
  char c[64], o[400];
  const int r = pools::set_special(pools::kSamples, pools::code(0, 10 + n), pools::kInput, n % pools::kInputs, pools::kForced);
  if (r != pools::kOk) printf("  pools: %s\n", pools::result_text(r));
  CHECK(r == pools::kOk);
  uint8_t b[18] = {};
  snprintf(c, sizeof c, "JP%d", n);
  junolib.set_row(0, b, c);
  snprintf(c, sizeof c, "um=put:2:x.p%d:1.0.0", n);
  CHECK(um::command(c, o, sizeof o));
}
static void lists_in(const char* key, int n, const char* what) {
  char c[32];
  const std::string k = key;
  snprintf(c, sizeof c, "A%03d input", 10 + n);
  want(slurp("/.rytm/projects/" + k + "/samples.pool.txt").find(c) != std::string::npos, what, "the SAMPLES pool");
  snprintf(c, sizeof c, "JP%d", n);
  want(slurp("/.rytm/juno/" + k + ".txt").find(c) != std::string::npos, what, "the JUNO list");
  snprintf(c, sizeof c, "x.p%d", n);
  want(slurp("/.rytm/slots/" + k + ".txt").find(c) != std::string::npos, what, "the user slots");
}
static void no_lists(const char* key, const char* what) {
  const std::string k = key;
  want(slurp("/.rytm/projects/" + k + "/samples.pool.txt").empty(), what, "the SAMPLES pool");
  want(slurp("/.rytm/juno/" + k + ".txt").empty(), what, "the JUNO list");
  want(slurp("/.rytm/slots/" + k + ".txt").empty(), what, "the user slots");
}
static std::string file(const Store& s, const char* key) { return slurp(std::string("/.rytm/") + s.dir + "/" + key + ".txt"); }
// the five files edit(v) makes, as a project with nothing else has them
static std::string g_ref[5][101];
static void learn(const char* key, int v) {
  for (int i = 0; i < 5; ++i) {
    g_ref[i][v] = file(kStores[i], key);
    CHECK(!g_ref[i][v].empty());
  }
}
static void has(const char* key, int v, const char* what, int first = 0) {
  for (int i = first; i < 5; ++i) want(file(kStores[i], key) == g_ref[i][v], what, kStores[i].name);
}
static void none(const char* key, const char* what) {
  for (int i = 0; i < 5; ++i) want(file(kStores[i], key).empty(), what, kStores[i].name);
}

int main() {
  char tmpl[] = "/tmp/store-moves-XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = [](const uint8_t*, int) {};
  CHECK(engine_begin() && card_ok);
  cardq::reset(), prjslot::reset(), rename::reset();
  host_fake_time(true, g_t);
  um::begin(host_um_exec());

  printf("1. name mode: a rename answered YES, edits while the question waits (the settings' refused, the lists' taken) and while the files move\n");
  name_project("ONE"), settle();
  CHECK(!strcmp(project, "ONE"));
  for (int v : {10, 20, 30, 40}) edit(v), settle(), learn("ONE", v);
  for (int late = 0; late < 9; ++late) {   // 0 before the answer, else that many looks and moves into it
    char from[16], to[16], in[120], out[120];
    snprintf(from, sizeof from, late ? "NAME %d" : "ONE", late), snprintf(to, sizeof to, "NAME %d", late + 1);
    snprintf(in, sizeof in, late ? "edited %d passes into the move: in the renamed project" : "edited before the answer: the settings refused, the lists in the renamed project", (late - 1) * 4);
    snprintf(out, sizeof out, late ? "edited %d passes into the move: nothing under the old name" : "edited before the answer: nothing under the old name", (late - 1) * 4);
    edit(10), edit_lists(1 + 2 * late), settle();
    lists_in(from, 1 + 2 * late, "set up");
    cardq::reset(), cardq::set_worker(true);
    name_project(to);
    for (int i = 0; i < 2000 && rename::state() != rename::kAsk; ++i) pass();
    CHECK(rename::state() == rename::kAsk);
    if (!late) edit(20), edit_lists(2);
    rename::answer(true);
    if (late) {
      for (int i = 0; i < 2000 && !rename::moving(); ++i) pass();
      for (int i = 0; i < (late - 1) * 4; ++i) pass();
      CHECK(rename::moving());
      edit(20), edit_lists(2 + 2 * late);
    }
    settle();
    cardq::set_worker(false);
    CHECK(!strcmp(project, to));
    lists_in(to, 2 + 2 * late, in), no_lists(from, out);
    has(to, late ? 20 : 10, in), none(from, out);
    if (!late) want(lfo::get(1).depth == 10, in, "the LFOs, in RAM");
  }

  printf("2. slot mode: a SAVE AS, and a new project's first save\n");
  sx({0x35, 0x01, 0x00, 0x05, 7});
  CHECK(prjslot::mode() == prjslot::kSlot);
  // when: 0 right before the Rytm's SAVE, 1 while the files are copied / moved
  int row = 20;
  for (int fresh = 0; fresh < 2; ++fresh)
    for (int when = 0; when < 8; ++when) {
      const int src = fresh ? 0 : 5, dst = 30 + fresh * 10 + when;
      char ks[8], kd[8], in[120], at[120];
      snprintf(ks, sizeof ks, "@%03d", src), snprintf(kd, sizeof kd, "@%03d", dst);
      active(20, "ELSEWHERE"), settle();
      if (prjslot::ask()) prjslot::answer(false), settle();
      active(src, fresh ? "NEW PROJECT" : "FIVE"), settle();
      if (prjslot::ask()) prjslot::answer(false), settle();
      CHECK(!strcmp(project, ks));
      edit(30), edit_lists(++row), settle();
      has(ks, 30, "set up"), lists_in(ks, row, "set up");
      cardq::reset(), cardq::set_worker(true);
      if (!when) edit(40, 2), edit_lists(++row);
      save_to(src, dst);
      active(dst, "SAVED");
      if (when) {
        for (int i = 0; i < 20000 && !prjslot::moving(); ++i) pass();
        for (int i = 0; i < (when - 1) * (fresh ? 1 : 3) && prjslot::moving(); ++i) pass();
        CHECK(prjslot::moving());
        edit(40), edit_lists(++row);
      }
      settle();
      cardq::set_worker(false);
      CHECK(!strcmp(project, kd) && !prjslot::ask());
      snprintf(in, sizeof in, "%s, edited %s %d: in the new slot", fresh ? "a first save" : "SAVE AS", when ? "while it runs" : "right before", when);
      has(kd, 40, in, when ? 0 : 2), lists_in(kd, row, in);
      snprintf(at, sizeof at, "%s, edited %s %d: the slot it came from", fresh ? "a first save" : "SAVE AS", when ? "while it runs" : "right before", when);
      if (fresh) none(ks, at), no_lists(ks, at);
      else if (when) has(ks, 30, at);
      else has(ks, 40, at, 2), lists_in(ks, row, at);
    }

  CHECK(!g_bad);
  printf("test_store_moves: PASS\n");
  return 0;
}
