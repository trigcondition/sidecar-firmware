// core/tests/test_prjslot_hold.cpp - a project switch held for the PROJECT page's question (core/bundle/prjslot.h,
// prjslot::busy()): the Sidecar stays on the old project's key until the answer (or kAskMs), so core/user/um.cpp must not
// apply the new project's slot prints (0x25) or trig tags to the old project's map, nor save them under the old key.
// A print that arrives during the hold is the new project's: applied to its map once the switch is done.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "bundle/prjslot.h"
#include "bundle/projects.h"
#include "check.h"
#include "core_port.h"
#include "engine.h"
#include "hooks.h"
#include "msamp/cardq.h"
#include "um_host.h"
#include "user/um.h"

using namespace core;

static std::string g_card;
static std::vector<std::string> g_log;
static void sink(const char* s, int n) { g_log.emplace_back(s, (size_t)n); }
static int logged(const std::string& s) {
  int n = 0;
  for (auto& l : g_log) n += l.find(s) != std::string::npos;
  return n;
}
static std::string slurp(const std::string& p) {
  FILE* f = fopen((g_card + p).c_str(), "rb");
  if (!f) return "<missing>";
  std::string s;
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
static void put(const std::string& p, const std::string& s) {
  CHECK(system(("mkdir -p \"$(dirname '" + g_card + p + "')\"").c_str()) == 0);
  FILE* f = fopen((g_card + p).c_str(), "wb");
  fwrite(s.data(), 1, s.size(), f);
  fclose(f);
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
static uint64_t g_t = 9000000000ull;
static void pass() {
  host_fake_time(true, g_t += 20000);
  idle_save();
  um::idle();
}
static void settle() {
  for (int i = 0; i < 200000 && (prjslot::busy() || project_loading()) && !prjslot::ask(); ++i) pass();
  for (int i = 0; i < 400; ++i) pass();
}
static void prints() {   // 0x25: U1 (slot 1) has 3 sounds with the fingerprint 0x0123
  sx({0x25, 0x01, 0x05, 0x00, 0x01, 0x01, 0x02, 0x23, 0x03});
}

int main() {
  char tmpl[] = "/tmp/prjslot-hold-XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_set_log_sink(sink);
  hooks.to_rytm = [](const uint8_t*, int) {};
  CHECK(engine_begin() && card_ok);
  cardq::reset();
  prjslot::reset();
  host_fake_time(true, g_t);
  um::begin(host_um_exec());
  sx({0x35, 0x01, 0x00, 0x05, 7});
  CHECK(prjslot::mode() == prjslot::kSlot);
  // the held switch from slot `old_slot` to `new_slot` (another name: asked), the answer: 0 YES (keep), 1 NO (trash),
  // 2 the timeout (keeps); the Rytm's print during the hold is the new project's: applied to its map after the switch
  auto run = [&](int old_slot, int new_slot, int how) {
    char ko[8], kn[8], want[16];
    snprintf(ko, sizeof ko, "@%03d", old_slot), snprintf(kn, sizeof kn, "@%03d", new_slot), snprintf(want, sizeof want, "for %s", kn);
    put(std::string("/.rytm/lfo/") + ko + ".txt", "lfo old");
    put(std::string("/.rytm/lfo/") + kn + ".txt", "lfo new");
    active(new_slot, "FORTY");
    settle();
    active(old_slot, "SC-TEST");
    settle();
    CHECK(!strcmp(project, ko) && !prjslot::ask());
    prints();   // the project's own: applied
    settle();
    CHECK(logged((std::string("for ") + ko).c_str()) == 1);
    std::string pre = std::string("/.rytm/slots/") + ko;
    std::string map_old = slurp(pre + ".txt"), notes_old = slurp(pre + ".notes.txt");
    int n_before = logged("slot prints");
    active(new_slot, "OTHER NAME");   // held for the question
    for (int i = 0; i < 100 && !prjslot::ask(); ++i) pass();
    CHECK(prjslot::ask() == prjslot::kAskMismatch && !strcmp(project, ko));
    sx({0x25, 0x01, 0x06, 0x00, 0x01, 0x01, 0x02, 0x24, 0x05});   // the new project's print, during the hold
    for (int i = 0; i < 2000; ++i) pass();
    CHECK(prjslot::ask() == prjslot::kAskMismatch && !strcmp(project, ko));
    CHECK(logged("slot prints") == n_before);   // (not applied to the old project's map)
    CHECK(slurp(pre + ".txt") == map_old && slurp(pre + ".notes.txt") == notes_old);
    if (how == 2) g_t += (uint64_t)prjslot::kAskMs * 1000 + 1000000;
    else prjslot::answer(how == 0);
    settle();
    CHECK(!strcmp(project, kn) && !prjslot::ask());
    CHECK(logged("slot prints") == n_before + 1 && logged(want) == 1);   // (the print kept, for the new project)
    CHECK(slurp(pre + ".txt") == map_old && slurp(pre + ".notes.txt") == notes_old);
  };
  run(50, 49, 0);
  run(60, 59, 1);
  run(70, 69, 2);
  printf("test_prjslot_hold: PASS\n");
  return 0;
}
