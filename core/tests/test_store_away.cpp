// core/tests/test_store_away.cpp - an edit made while the Rytm is on another project than the one loaded here (that
// one's store still fills, or the PROJECT page's question waits: up to two minutes) never goes into the files of the
// project the Rytm has left, as the sequencer's (test_bank_edit 12..16): the LFOs, the inserts, the morph scenes, the
// XY pad and the offload switches. What was edited before the change is saved into the project it was made in. An edit
// after it is refused: a line on the screen, on every page, and the setting put back; taken again once the Rytm is back on
// the loaded project. And the boot: an edit made before the project's files are read never writes a file over them that has
// only that edit, and a dropped one is said.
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
#include "fx/amp.h"
#include "fx/insert.h"
#include "hooks.h"
#include "lfo.h"
#include "mod/scene.h"
#include "mod/scmode.h"
#include "mod/xypad.h"
#include "msamp/cardq.h"
#include "pool/pool.h"
#include "seq/seq.h"
#include "ui/extra.h"
#include "ui/remote.h"
#include "ui/widgets.h"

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
static void name_project(const char* n) {
  std::vector<uint8_t> m = {0x10};
  for (const char* c = n; *c; ++c) m.push_back((uint8_t)*c);
  sx(m);
}
static void kit(int k) { lfo::kit_changed(k), ins::kit_changed(k), scene::kit_changed(k), xypad::kit_changed(k); }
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
static void files(const std::string& key, Five& out, int k = -1) {
  char n[16] = "";
  if (k >= 0) snprintf(n, sizeof n, "/k%03d", k + 1);
  for (int i = 0; i < 5; ++i) out[i] = slurp(std::string("/.rytm/") + kStores[i].dir + "/" + key + (i < 4 ? n : "") + ".txt");
}
static void same(const std::string& key, const Five& was, const std::string& what, int k = -1) {
  Five now;
  files(key, now, k);
  for (int i = 0; i < 5; ++i) want(now[i] == was[i], what, kStores[i].name);
}
static std::string all(const std::string& key) {   // every file of the five stores under key, with its name
  std::string out;
  FILE* p = popen(("cd '" + g_card + "/.rytm' && for d in lfo ins scene xy mode; do find $d -path \"$d/" + key + "*\" -type f; done | sort | xargs grep -H ''").c_str(), "r");
  CHECK(p);
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, p)) > 0;) out.append(b, n);
  pclose(p);
  return out;
}
static bool said(const char* m) {
  const char* n = seq::view().msg;
  return n && !strcmp(n, m);
}
static std::string ram_now() {   // the five stores' settings in RAM, those edit() changes
  char b[200], o[400] = "";
  int sc = -1;
  for (int i = 0; i < scene::state().s[2].n; ++i) sc = scene::state().s[2].l[i].v;
  xypad::command("xy", o, sizeof o);
  snprintf(b, sizeof b, "lfo %d ins %d scene %d excl %d xy ", lfo::get(1).depth, ins::send_knob(0, 2), sc, scmode::excl());
  return std::string(b) + o;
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

int main() {
  char tmpl[] = "/tmp/store-away-XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);

  printf("1. the boot: an edit before the project's files are read\n");
  fflush(stdout);
  if (pid_t p = fork()) {   // (another process sets the card up: this one boots with nothing in RAM)
    int st = -1;
    CHECK(waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 0);
  } else {
    begin();
    name_project("ONE"), settle();
    edit(10), edit_more(), settle();
    fflush(stdout);
    _exit(0);
  }
  Five one, ten;
  files("ONE", one);
  for (int i = 0; i < 5; ++i) CHECK(!one[i].empty());
  begin();
  CHECK(!strcmp(project, "ONE") && project_loading());
  edit(20);
  for (int i = 0; i < 200000 && project_loading(); ++i) pass();
  want(said("PROJECT LOADING"), "an edit right after the boot: the screen says it was not taken", "");
  settle();
  same("ONE", one, "an edit right after the boot: the project's saved settings are still there");
  edit(20), settle();
  Five now;
  files("ONE", now), differ(one, now);   // (and edits are taken once it is loaded)
  edit(10), settle();
  same("ONE", one, "loaded: every setting of the project is in RAM");

  printf("2. a project change without a question\n");
  sx({0x35, 0x01, 0x00, 0x05, 7});
  CHECK(prjslot::mode() == prjslot::kSlot);
  auto go = [](int slot, const char* name) {
    const uint32_t was = seq::stats().loading_refused;
    active(slot, name), settle();   // (a load with nothing edited: no line on the screen)
    if (prjslot::ask()) prjslot::answer(false), settle();
    want(seq::stats().loading_refused == was, "a project change without an edit: nothing refused", name);
    char k[8];
    snprintf(k, sizeof k, "@%03d", slot);
    CHECK(!strcmp(project, k));
  };
  go(6, "SIX"), edit(60), settle();
  go(5, "FIVE"), edit(40), settle();
  Five five40, five, six;
  files("@005", five40);
  cardq::reset(), cardq::set_worker(true);
  for (int gap = 0; gap < 2; ++gap) {   // 1: the card core held up, a load of 3 s: longer than a save waits
    go(5, "FIVE"), edit(40), settle();
    edit(50);   // right before the change: FIVE's
    active(6, "SIX");
    for (int i = 0; i < 2000 && !project_loading(); ++i) pass();
    CHECK(project_loading() && !strcmp(project, "@006"));
    pass();
    edit(70), g_service = !gap, passes(gap ? 150 : 1), g_service = true;
    want(gap || said("PROJECT LOADING"), "edited during a load: the screen says so", "");
    settle();
    CHECK(!strcmp(project, "@006"));
    files("@005", five);
    for (int i = 0; i < 5; ++i) want(five[i] != five40[i], "edited right before the change: saved into its project", kStores[i].name);
    files("@006", six);
    go(5, "FIVE"), edit(50), settle();
    same("@005", five, gap ? "edited during a long load: the project left has the edits from before it only" : "edited during a load: the project left has the edits from before it only");
    go(6, "SIX"), edit(60), settle();
    same("@006", six, "edited during a load: the new project's files as they were");
  }

  printf("3. the PROJECT page's question (a slot whose name changed)\n");
  for (int how = 0; how < 3; ++how) {   // 0 YES, 1 the timeout, 2 the Rytm goes back
    go(5, "FIVE"), kit(3), edit(40), settle(), kit(7), edit(42), settle(), kit(3), settle();
    Five was, now3;
    files("@005", was, 3);
    edit(45);   // right before the change: FIVE's, kit 4's
    const char* names[] = {"OTHER A", "OTHER B", "OTHER C"};
    active(6, names[how]), kit(7);   // (the new project's kit, named in the same breath)
    for (int i = 0; i < 2000 && !prjslot::ask(); ++i) pass();
    CHECK(prjslot::ask() && !strcmp(project, "@005"));
    passes(200);
    files("@005", now3, 3);
    for (int i = 0; i < 4; ++i) want(now3[i] != was[i], "edited right before the question: saved, in the kit it was made in", kStores[i].name);
    const std::string left = all("@005");
    const std::string ram = ram_now();
    edit(70), pass();
    want(said("ANSWER THE PROJECT PAGE"), "edited while the question waits: the screen says so", "");
    int pages = 0;
    for (int i = 0; i < ui::extra_pages(); ++i) {   // ... on the page the edit is made on; the question keeps its own keys
      const char* t = ui::extra_page(i).title;
      if (strcmp(t, "LFO") && strcmp(t, "INSERT") && strcmp(t, "MORPH") && strcmp(t, "PROJECT")) continue;
      static ui::Canvas c;
      CHECK(ui::remote_render(6 + i, 0, nullptr, c));
      const bool line = !strcmp(c.txt[ui::kSlotFoot].s, "ANSWER THE PROJECT PAGE") && !c.txt[ui::kSlotFoot + 1].s[0] && !c.txt[ui::kSlotFoot + 2].s[0];
      want(line == !!strcmp(t, "PROJECT"), "the line on the page", t), ++pages;
    }
    CHECK(pages == 4);
    passes(200);
    want(ram_now() == ram, "edited while the question waits: put back", "");
    kit(3), edit(71), passes(200);
    want(all("@005") == left, "edited while the question waits: the loaded project's files as they were", "");
    if (how == 2) {
      active(5, "FIVE"), passes(200);
      want(!prjslot::ask(), "back on the loaded project: the question is gone", "");   // (the question about the other slot is dropped)
      CHECK(!strcmp(project, "@005"));
      want(all("@005") == left, "back on the loaded project: nothing of the refused edits", "");
      edit(72), passes(200);
      files("@005", was, 3);
      for (int i = 0; i < 4; ++i) want(was[i] != now3[i], "back on the loaded project: an edit is taken again", kStores[i].name);
      const std::string own = all("@005");
      settle();
      CHECK(!prjslot::ask() && !strcmp(project, "@005"));
      want(all("@005") == own, "... and still there with everything settled", "");
      continue;
    }
    if (how) g_t += (uint64_t)prjslot::kAskMs * 1000 + 1000000, passes(2);
    else prjslot::answer(true);
    settle();
    CHECK(!prjslot::ask() && !strcmp(project, "@006"));
    want(all("@005") == left, how ? "no answer: the project left as it was" : "answered: the project left as it was", "");
    kit(3), edit(61 + how), settle();
    Five a, b;
    files("@006", a, 3), edit(63), settle(), files("@006", b, 3);
    for (int i = 0; i < 4; ++i) want(!a[i].empty() && a[i] != b[i], "edits taken again, into the new project", kStores[i].name);
  }
  printf("4. an AMP in the inserts: its capture is looked up after each load, which is no edit\n");
  {
    auto amps = [](int n) { for (int i = 0; i < n; ++i) pass(), amp::step(); };
    CHECK(system(("mkdir -p '" + g_card + "/NAM' && echo x > '" + g_card + "/NAM/A.namb' && echo x > '" + g_card + "/NAM/B.namb'").c_str()) == 0);
    amp::rescan(), amps(20);
    CHECK(amp::find_model("B.namb") == 1);
    go(5, "FIVE"), kit(3);
    ins::set_type(0, 0, ins::kAmp), amp::want_file(0, 0, "B.namb");
    settle(), amps(300);
    CHECK(!strcmp(amp::slot_file(0, 0), "B.namb"));
    active(6, "OTHER D");
    for (int i = 0; i < 2000 && !prjslot::ask(); ++i) pass();
    CHECK(prjslot::ask() && !strcmp(project, "@005"));
    amps(20);
    const uint32_t n0 = seq::stats().loading_refused;
    kit(7), kit(3), amps(300);
    want(seq::stats().loading_refused == n0, "a kit change with an AMP: nothing refused", "");
    const uint32_t n1 = seq::stats().loading_refused;
    char o[400];
    CHECK(ins::command("ins=V1:send:3:99", o, sizeof o));
    amps(300);   // (6 s)
    want(seq::stats().loading_refused == n1 + 1, "one insert edit with an AMP: refused once", "");
    want(!strcmp(amp::slot_file(0, 0), "B.namb") && ins::send_knob(0, 2) != 99, "... and put back, the capture too", "");
    prjslot::answer(true), settle();
    // the log names a capture that is not in /NAM/, and only that one, an edit waiting to be saved or not
    static int s_missing;
    host_set_log_sink([](const char* l, int n) { s_missing += std::string(l, (size_t)n).find(" is not in /NAM") != std::string::npos; });
    for (int edited = 0; edited < 2; ++edited)
      for (int there = 0; there < 2; ++there) {
        settle(), amps(300);
        s_missing = 0;
        if (edited) CHECK(ins::command(there ? "ins=V1:send:3:21" : "ins=V1:send:3:22", o, sizeof o));
        CHECK(ins::settings_dirty(nullptr) == !!edited);
        amp::want_file(0, 0, there ? "B.namb" : "GONE.namb"), amp::step();
        want(s_missing == !there, std::string(there ? "a capture in /NAM/" : "a capture not in /NAM/") + (edited ? ", an edit waiting" : "") + ": the log", "");
      }
    host_set_log_sink(nullptr);
  }
  printf("5. the boot on the last project's slot, which has another project now\n");
  for (int how = 0; how < 3; ++how) {   // 0 NO, 1 YES, 2 NO with no edit made meanwhile
    const bool yes = how == 1;
    go(5, how == 1 ? "FIVE" : how ? "FIFTH B" : "FIFTH"), kit(3), edit(40), edit_more(), settle();
    if (prjslot::ask()) prjslot::answer(true), settle();
    CHECK(!strcmp(project, "@005"));
    const std::string left = all("@005"), ram = ram_now();
    const char* now_called = how == 1 ? "REPLACED B" : how ? "THIRD TIME" : "REPLACED A";
    prjslot::reset(), prjslot::load(), project_seen = false;   // (a boot, as far as the slots know: @005 from the card)
    active(5, now_called);
    want(prjslot::switching(), "its first report: the edits held at once", "");
    pass();
    if (how < 2) edit(70);
    for (int i = 0; i < 300; ++i) pass();
    want(prjslot::ask() == prjslot::kAskMismatch, "asked: keep or trash", "");
    want(all("@005") == left, "edited while the question waits: no file written", "");
    want(ram_now() == ram, "edited while the question waits: put back", "");
    if (!prjslot::ask()) continue;
    prjslot::answer(yes), settle();
    CHECK(!prjslot::ask() && !prjslot::switching() && !strcmp(project, "@005") && !strcmp(project_name, now_called));
    if (yes) want(all("@005") == left && ram_now() == ram, "YES: the files and the settings stay", "");
    else want(all("@005").empty() && ram_now() != ram, "NO: the files in the trash, the settings not in RAM either", "");
    edit(63), settle();
    Five a;
    files("@005", a, 3);
    for (int i = 0; i < 4; ++i) want(!a[i].empty(), "edits taken again", kStores[i].name);
    want((all("@005").find("44") != std::string::npos) || !yes, "YES: what was not edited is still there", "");
  }
  {   // the slot has no files, its new name has some from before slots: YES moves them there, and they are what plays
    go(9, "EMPTY");
    CHECK(all("@009").empty());
    const std::string none = ram_now();
    CHECK(system(("cd '" + g_card + "/.rytm' && for d in lfo ins scene xy; do cp -r $d/@005 \"$d/OLD ONE\"; done; cp mode/@005.txt 'mode/OLD ONE.txt'").c_str()) == 0);
    prjslot::reset(), prjslot::load(), project_seen = false;
    active(9, "OLD ONE");
    for (int i = 0; i < 300; ++i) pass();
    want(prjslot::ask() == prjslot::kAskLegacy, "files from before slots: asked", "");
    prjslot::answer(true), settle(), kit(3), settle();
    want(!strcmp(project, "@009") && !all("@009").empty() && ram_now() != none, "YES: moved, and read", "");
  }
  CHECK(!g_bad);
  printf("test_store_away: PASS\n");
  return 0;
}
