// core/tests/test_seq_unnamed.cpp - a card no project was named on yet (/.rytm/project missing: a new card): what the
// sequencer is given before the Rytm's first project report is kept in RAM and is the first project's once it is named - the
// pattern shown and the ones left, saved or not - when that project has no sequences of its own; one that has some keeps
// them, and the edits are refused with a line on the screen.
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
#include "hooks.h"
#include "lfo.h"
#include "msamp/cardq.h"
#include "pool/pool.h"
#include "seq/seq.h"

using namespace core;

static std::string g_card;
static void sx(std::vector<uint8_t> m) {
  m.insert(m.begin(), {0xF0, 0x7D, 0x52, 0x54});
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static uint64_t g_t = 9000000000ull;
static void pass() {
  host_fake_time(true, g_t += 20000);
  seq::tick(now_ms());
  idle_save();
  if (cardq::worker()) {
    host_card_core(0);
    cardq::service();
    host_card_core(3);
  }
}
static void passes(int n) { for (int i = 0; i < n; ++i) pass(); }
static void settle() {
  for (int i = 0; i < 200000 && (prjslot::busy() || rename::busy() || project_loading()); ++i) pass();
  passes(300);
}
static void pattern(int p) { sx({0x2D, 1, seq::kPattern, (uint8_t)p, 0x7F}), passes(3); }
static void poly(int t) {
  char c[32], o[400];
  snprintf(c, sizeof c, "seq=track:%d:on", t);
  CHECK(seq::command(c, o, sizeof o));
}
static void hello(bool slots) { sx({0x35, 0x01, 0x00, 0x05, (uint8_t)(slots ? 7 : 3)}); }
static void name_it(bool slots, const char* n, int slot) {   // the Rytm's first report: 10 <name>, or 4B ACTIVE
  std::vector<uint8_t> m = slots ? std::vector<uint8_t>{0x4B, 1, 0, 0, (uint8_t)slot} : std::vector<uint8_t>{0x10};
  for (const char* c = n; *c; ++c) m.push_back((uint8_t)*c);
  hello(slots), sx(m);
}
static void bank(int op, int p) { sx({0x2D, 1, 0x0A, (uint8_t)op, (uint8_t)p, 0x7F, 1, 0, 0, 0, 0}); }   // the Rytm's BANK menu
static std::string files(bool slots) {   // the project's sequence files, all of them
  std::string s;
  FILE* p = popen(("cd '" + g_card + "/.rytm/seq/" + (slots ? "@005" : "FIRST") + "' && for f in $(ls); do echo \"$f $(cksum < $f)\"; done").c_str(), "r");
  char b[256];
  for (size_t n; p && (n = fread(b, 1, sizeof b, p)) > 0;) s.append(b, n);
  if (p) pclose(p);
  return s;
}
static bool has(int p, int t) { return pattern(p), seq::owns_track(t - 1); }
static int g_bad = 0;
static void want(bool ok, const char* how, const char* what) {
  if (!ok) ++g_bad, printf("  FAILED: %s: %s\n", how, what);
}

// one boot (a process each: a boot has nothing in RAM)
static void boot(const char* how, bool slots, int wait, bool other, void (*then)(const char*, bool)) {
  fflush(stdout);
  if (pid_t p = fork()) {
    int st = -1;
    CHECK(waitpid(p, &st, 0) == p && WIFEXITED(st));
    g_bad += WEXITSTATUS(st);
    return;
  }
  host_set_card(g_card.c_str());
  hooks.to_rytm = [](const uint8_t*, int) {};
  CHECK(engine_begin() && card_ok);
  cardq::reset(), prjslot::reset(), rename::reset();
  cardq::set_worker(true);
  host_fake_time(true, g_t);
  settle();
  if (wait >= 0) {
    CHECK(!project[0]);
    pattern(0), poly(9), passes(wait);
    if (other) pattern(1), poly(10), passes(wait), pattern(2), poly(11), passes(wait), pattern(0);
  }
  then(how, slots);
  fflush(stdout);
  _exit(g_bad ? 1 : 0);
}
static void fresh() { CHECK(system(("rm -rf '" + g_card + "' && mkdir -p '" + g_card + "/Samples'").c_str()) == 0); }

int main() {
  char tmpl[] = "/tmp/seq-unnamed-XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  for (int slots = 0; slots < 2; ++slots)
    for (int wait : {1, 200}) {   // named at once, or 4 s later (what was edited is saved by then)
      char how[80];
      snprintf(how, sizeof how, "%s, named %s the edits", slots ? "slot mode" : "name mode", wait > 1 ? "4 s after" : "right after");
      printf("%s\n", how);
      fresh();
      boot(how, slots, wait, true, [](const char* h, bool sl) {
        name_it(sl, "FIRST", 5), settle();
        CHECK(project[0]);
        want(seq::owns_track(8), h, "A01 still shows its poly track");
        want(has(1, 10), h, "A02's poly track");
        want(has(2, 11), h, "A03's poly track");
        want(has(0, 9), h, "A01's poly track after a visit to A02 and A03");
        settle();
      });
      boot(how, slots, -1, false, [](const char* h, bool sl) {
        name_it(sl, "FIRST", 5), settle();
        want(has(0, 9) && has(1, 10) && has(2, 11), h, "all three after a restart");
      });
      // the card's /.rytm/project gone (or another project first): a project with sequences keeps its own
      CHECK(remove((g_card + "/.rytm/project").c_str()) == 0);
      boot(how, slots, wait, false, [](const char* h, bool sl) {
        const std::string was = files(sl);
        CHECK(!was.empty());
        pattern(3), poly(12), pattern(0), poly(3), passes(100);
        bank(seq::kPCopy, 0), bank(seq::kPPaste, 1);
        for (int p = 6; p < 106; ++p) bank(seq::kPPaste, p);   // (waiting to be written when the name comes)
        name_it(sl, "FIRST", 5);
        for (int i = 0; i < 200000 && (prjslot::busy() || rename::busy() || project_loading() || !project[0]); ++i) pass();
        pass();
        const char* m = seq::view().msg;
        want(m && !strcmp(m, "PROJECT CHANGING: TRY AGAIN"), h, "a project with sequences: the screen says the edits were not kept");
        settle();
        want(files(sl) == was, h, "a project with sequences: its files as they were (a BANK paste and the clipboard waited)");
        want(has(0, 9) && !seq::owns_track(2), h, "a project with sequences: its A01 as it was");
        want(!has(3, 12), h, "a project with sequences: no pattern added");
      });
    }
  // the LFOs' (as the inserts', scenes', XY pad's, offload switches'): not taken along, said when the project is named
  fresh();
  boot("an LFO edited before the name", true, -1, false, [](const char* h, bool sl) {
    char o[400];
    CHECK(!project[0] && lfo::command("lfo=2:dep:21", o, sizeof o));
    passes(200), name_it(sl, "FIRST", 5);
    for (int i = 0; i < 200000 && (prjslot::busy() || project_loading() || !project[0]); ++i) pass();
    pass();
    const char* m = seq::view().msg;
    want(lfo::get(1).depth == 21 || (m && !strcmp(m, "PROJECT LOADING")), h, "the screen says it was not taken");
  });
  fresh();
  if (g_bad) return printf("test_seq_unnamed: %d FAILED\n", g_bad), 1;
  CHECK(system(("rm -rf '" + g_card + "'").c_str()) == 0);
  printf("test_seq_unnamed: PASS\n");
  return 0;
}
