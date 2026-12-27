// core/tests/test_store_boot.cpp - an edit made right after the boot, before the project's files are read (its store
// fills in the idle passes): the LFOs, the inserts, the morph scenes and the XY pad hold nothing of the project yet, so
// a save then would leave that one edit in the file and the project's settings gone. (A project without a file keeps
// the edit: test_store edit_during_boot_fill.) A project whose settings are all per kit has no file of its own beside
// them: an edit kept there would make one, and every kit without a file plays that.
#include <sys/stat.h>
#include <sys/wait.h>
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
#include "mod/scene.h"
#include "mod/scmode.h"
#include "mod/xypad.h"
#include "msamp/cardq.h"
#include "pool/pool.h"
#include "seq/seq.h"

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
static void name_project(const char* n) {
  std::vector<uint8_t> m = {0x10};
  for (const char* c = n; *c; ++c) m.push_back((uint8_t)*c);
  sx(m);
}
static uint64_t g_t = 9000000000ull;
static bool g_service = true;
static void pass() {
  host_fake_time(true, g_t += 20000);
  idle_save();
  if (cardq::worker() && g_service) {
    host_card_core(0);
    cardq::service();
    host_card_core(3);
  }
}
static void passes(int n) { for (int i = 0; i < n; ++i) pass(); }
static void settle() {
  for (int i = 0; i < 200000 && (prjslot::busy() || rename::busy() || project_loading()) && !prjslot::ask() && rename::state() != rename::kAsk; ++i) pass();
  passes(300);   // (6 s: every save settled)
}
static int g_bad = 0;
static void want(bool ok, const std::string& what, const char* store) {
  if (!ok) ++g_bad, printf("  FAILED: %s: %s\n", what.c_str(), store);
}
static void edit(int v) {   // one edit of each store with the value v
  char c[64], o[400];
  snprintf(c, sizeof c, "lfo=2:dep:%d", v);
  CHECK(lfo::command(c, o, sizeof o));
  snprintf(c, sizeof c, "ins=V1:send:3:%d", v);
  CHECK(ins::command(c, o, sizeof o));
  const mod::Tid t = mod::tid(mod::kV, 1, 2);
  CHECK(scene::lock(2, t, (uint16_t)(v * 128)));
  CHECK(xypad::set(0, 0, t, v));
  CHECK(scmode::set_excl(v));
}
static void edit_more() {   // another edit of the first four, which edit() leaves alone
  char o[400];
  CHECK(lfo::command("lfo=5:dep:33", o, sizeof o));
  CHECK(ins::command("ins=V2:send:1:44", o, sizeof o));
  const mod::Tid t = mod::tid(mod::kV, 3, 4);
  CHECK(scene::lock(5, t, 55 * 128));
  CHECK(xypad::set(1, 1, t, 66));
}
struct Store { const char* name; const char* dir; };
static const Store kStores[] = {{"the LFOs", "lfo"}, {"the inserts", "ins"}, {"the morph scenes", "scene"}, {"the XY pad", "xy"}, {"the offload switches", "mode"}};
using Five = std::string[5];
static void files(const std::string& key, Five& out) {
  for (int i = 0; i < 5; ++i) out[i] = slurp(std::string("/.rytm/") + kStores[i].dir + "/" + key  + ".txt");
}
static void same(const std::string& key, const Five& was, const std::string& what) {
  Five now;
  files(key, now);
  for (int i = 0; i < 5; ++i) want(now[i] == was[i], what, kStores[i].name);
}
static void differ(const Five& a, const Five& b) {
  for (int i = 0; i < 5; ++i) CHECK(!a[i].empty() && !b[i].empty() && a[i] != b[i]);
}
static void begin() {
  host_set_card(g_card.c_str());
  hooks.to_rytm = [](const uint8_t*, int) {};
  CHECK(engine_begin() && card_ok);
  cardq::reset(), prjslot::reset(), rename::reset();
  host_fake_time(true, g_t);
}

static void kit(int k) { lfo::kit_changed(k), ins::kit_changed(k), scene::kit_changed(k), xypad::kit_changed(k); }
static bool said(const char* m) {
  const char* n = seq::view().msg;
  return n && !strcmp(n, m);
}
static std::string of_kit(int i, const char* key, int k) {
  char n[16];
  snprintf(n, sizeof n, "/k%03d.txt", k + 1);
  return slurp(std::string("/.rytm/") + kStores[i].dir + "/" + key + n);
}
static void process(void (*f)()) {   // (a process each: a boot has nothing in RAM)
  fflush(stdout);
  if (pid_t p = fork()) {
    int st = -1;
    CHECK(waitpid(p, &st, 0) == p && WIFEXITED(st));
    g_bad += WEXITSTATUS(st);
    return;
  }
  g_bad = 0;
  f();
  fflush(stdout);
  _exit(g_bad ? 1 : 0);
}

int main() {
  char tmpl[] = "/tmp/store-boot-XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);

  process([] {
    begin();
    name_project("ONE"), settle();
    edit(10), edit_more(), settle();
  });
  process([] {
  Five one;
  files("ONE", one);
  for (int i = 0; i < 5; ++i) CHECK(!one[i].empty());
  begin();
  CHECK(!strcmp(project, "ONE") && project_loading());
  edit(20);
  settle();
  same("ONE", one, "an edit right after the boot: the project's saved settings are still there");
  edit(20), settle();
  Five now;
  files("ONE", now), differ(one, now);   // (and edits are taken once it is loaded)
  edit(10), settle();
  same("ONE", one, "loaded: every setting of the project is in RAM");
  });

  // ---- the settings all per kit (every project saved since the kits have their own files)
  process([] {
    begin();
    name_project("KITS"), settle();
    if (rename::state() == rename::kAsk) rename::answer(false), settle();
    kit(3), edit(10), edit_more(), settle();
    for (int i = 0; i < 4; ++i) CHECK(!of_kit(i, "KITS", 3).empty() && slurp(std::string("/.rytm/") + kStores[i].dir + "/KITS.txt").empty());
  });
  for (int named = 0; named < 2; ++named) {
    static int g_named;
    g_named = named;
    process([] {   // no kit reported yet, or a kit without a file of its own (the Rytm's first reports, during the load)
      std::string was[4];
      for (int i = 0; i < 4; ++i) was[i] = of_kit(i, "KITS", 3);
      begin();
      CHECK(!strcmp(project, "KITS") && project_loading());
      if (g_named) kit(9);
      edit(20);
      for (int i = 0; i < 200000 && project_loading(); ++i) pass();
      want(said("PROJECT LOADING"), "per kit: the screen says the edit was not taken", "");
      settle();
      for (int i = 0; i < 4; ++i) {
        want(slurp(std::string("/.rytm/") + kStores[i].dir + "/KITS.txt").empty(), "per kit: no file for the kits without one", kStores[i].name);
        want(of_kit(i, "KITS", 3) == was[i], "per kit: the kit's own as it was", kStores[i].name);
      }
      kit(12), passes(10);
      want(lfo::get(1).depth != 20 && ins::send_knob(0, 2) != 20 && !scene::state().s[2].n, "per kit: a kit never edited plays none of it", "");
    });
  }
  // ---- the offload switches alone (they have no edit to keep: the project's own are loaded)
  process([] {
    begin();
    CHECK(!strcmp(project, "KITS") && project_loading());
    const std::string was = slurp("/.rytm/mode/KITS.txt");
    CHECK(scmode::set_excl(20));
    bool line = false;   // (a second after the switch, or at the end of the load)
    for (int i = 0; i < 200000 && project_loading(); ++i) pass(), line = line || said("PROJECT LOADING");
    want(line, "an offload switch right after the boot: the screen says it was not taken", "");
    settle();
    want(slurp("/.rytm/mode/KITS.txt") == was && scmode::excl() == 10, "an offload switch right after the boot: the project's own", "");
  });

  // ---- a project without any file: an edit from before the load is the named kit's, never at once the project's default (every kit without a file
  // would play it). No kit named yet: it plays and waits for one, further edits with it. No Rytm: the default after a while, or at a power-off
  static const char* const kBare[] = {"BARE", "BARE2", "BARE3", "BARE4"};   // the kit named before the load ends, 10 s after it, never, never and a power-off
  static int g_how;
  for (g_how = 0; g_how < 4; ++g_how) {
    process([] {
      begin();
      name_project(kBare[g_how]), settle();
      if (rename::state() == rename::kAsk) rename::answer(false), settle();
    });
    process([] {
      const char* key = kBare[g_how];
      const auto def = [&](int i) { return slurp(std::string("/.rytm/") + kStores[i].dir + "/" + key + ".txt"); };
      const auto plays = [](int v) { return lfo::get(1).depth == v && ins::send_knob(0, 2) == v && scene::state().s[2].n && xypad::cfg().s[0][0].depth == v; };
      begin();
      CHECK(!strcmp(project, key) && project_loading());
      edit(20);
      if (!g_how) kit(9);
      for (int i = 0; i < 200000 && project_loading(); ++i) pass();
      settle();
      want(plays(20), "no file: an early edit plays on", "");
      if (g_how == 1) {
        for (int i = 0; i < 4; ++i) want(def(i).empty(), "no kit yet: an early edit waits", kStores[i].name);
        edit(21), passes(200), kit(9), settle();
        want(plays(21), "the kit comes: the edit is its own", "");
      }
      if (g_how == 2) passes(2000);   // (40 s)
      if (g_how == 3) idle_flush(true), passes(30), idle_flush(false);
      for (int i = 0; i < 4; ++i) {
        want(def(i).empty() == (g_how < 2), g_how < 2 ? "no file: an early edit is not the project's default" : "no Rytm: an early edit is the project's default", kStores[i].name);
        want(of_kit(i, key, 9).empty() == (g_how > 1), "no file: an early edit is the named kit's", kStores[i].name);
      }
      if (g_how > 1) return;
      kit(12), passes(10);
      want(!plays(20) && !plays(21) && !scene::state().s[2].n && !xypad::cfg().s[0][0].t, "no file: another kit has none of it", "");
    });
  }
  CHECK(!g_bad);
  printf("test_store_boot: PASS\n");
  return 0;
}
