// core/tests/test_ufx_persist.cpp - the user effects' slots (UFX1..UFX4, Plugin API 3) are kept per project in
// /.rytm/fxslots/<project>.txt (core/user/um.cpp fx_save / fx_take). Checked, across a real restart (the program runs
// itself again on the same card: a fresh um state that reads the files):
//   - um=fx puts the effect in the project's file; after the restart it is in its slot again (READY), the same package;
//   - an emptied slot stays empty; two projects keep their own assignments;
//   - a package that is not installed: the slot MISSING, the file not rewritten by the load, and a later change of
//     another slot keeps that slot's line (the assignment comes back when the package is installed);
//   - a file that does not parse: the slots empty, the file never written over;
//   - a project with no file keeps what is loaded (as before) and writes nothing until a change.
// The packages are the probe effects in tests/api3_pkgs (arm64 Mac only, as test_api3).
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "core_port.h"
#include "engine.h"
#include "fmt/fmt.h"
#include "msamp/cardq.h"
#include "hooks.h"
#include "host_link.h"
#include "rmp_slots.h"
#include "um_host.h"
#include "user/um.h"

using namespace core;

#if defined(__aarch64__)
static std::vector<std::string> g_log;
static void sink(const char* s, int n) { g_log.emplace_back(s, (size_t)n); }
static void out(const uint8_t*, int) {}
static std::string slurp(const std::string& p) {
  std::string b;
  FILE* f = fopen(host_path(p.c_str()).c_str(), "rb");
  if (!f) return "<none>";
  char t[4096];
  size_t n;
  while ((n = fread(t, 1, sizeof t, f)) > 0) b.append(t, n);
  fclose(f);
  return b;
}
static void put(const std::string& p, const std::string& b) {
  FILE* f = fopen(host_path(p.c_str()).c_str(), "wb");
  CHECK(f);
  fwrite(b.data(), 1, b.size(), f);
  fclose(f);
}
static void idle_all() {
  int quiet = 0;
  for (int i = 0; i < 200000; ++i) {
    if (um::idle()) quiet = 0;
    else if (++quiet > 8) return;
  }
  CHECK(!"um::idle never settled");
}
// the same with a card core (cardq worker): its requests are served here, between the control core's passes
static void idle_srv() {
  int quiet = 0;
  for (int i = 0; i < 200000; ++i) {
    bool did = false;
    while (cardq::service()) did = true;
    fmt::post_step();
    if (um::idle() || cardq::pending() || fmt::post_busy()) did = true;
    if (did) quiet = 0;
    else if (++quiet > 8) return;
  }
  CHECK(!"um::idle (with a card core) never settled");
}
static std::string g_cout;
static void cmd(const std::string& c) {
  char o[200];
  CHECK(um::command(c.c_str(), o, sizeof o));
  g_cout = o;
  idle_all();
}
static void goto_project(const char* p) {
  std::vector<uint8_t> m = {0xf0, 0x7d, 0x52, 0x54, 0x10};
  for (const char* c = p; *c; ++c) m.push_back((uint8_t)*c);
  m.push_back(0xf7);
  engine_sysex(m.data(), (int)m.size());
  idle_all();
  CHECK(!strcmp(core::project, p));
}
static bool ufx(int u, rmp_slot_state st, const char* id) {   // UFX u+1
  um::SlotView v = um::slot_view(5 + u);
  if (v.state != st || strcmp(v.id, id)) fprintf(stderr, "UFX%d: state %d id '%s' (wanted %d '%s')\n", u + 1, (int)v.state, v.id, (int)st, id);
  return v.state == st && !strcmp(v.id, id);
}
static int logged(const std::string& s) {
  int n = 0;
  for (auto& l : g_log) n += l.find(s) != std::string::npos;
  return n;
}
static void boot() {
  host_set_log_sink(sink);
  hooks.to_rytm = ::out;
  CHECK(engine_begin());
  um::begin(host_um_exec());
  idle_all();
}

int main(int argc, char** argv) {
  if (argc == 3 && !strcmp(argv[1], "restart")) {   // ---- the second run: a restart on the same card
    host_set_card(argv[2]);
    boot();
    CHECK(!strcmp(core::project, "P1"));
    // the boot's project: both effects back, the same packages
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong") && ufx(1, RMP_SLOT_EMPTY, "") && ufx(2, RMP_SLOT_READY, "fx.api3_fx"));
    CHECK(ufx(3, RMP_SLOT_EMPTY, ""));
    CHECK(slurp("/.rytm/fxslots/P1.txt").find("\tfx.pingpong 1.0.0\n") != std::string::npos);
    goto_project("P2");   // emptied UFX1 stays empty, its own UFX2
    CHECK(ufx(0, RMP_SLOT_EMPTY, "") && ufx(1, RMP_SLOT_READY, "fx.api3_fx") && ufx(2, RMP_SLOT_EMPTY, ""));
    goto_project("P10");   // the inheriting project's own file (written after the wait), not P2's UFX
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong") && ufx(1, RMP_SLOT_EMPTY, "") && ufx(2, RMP_SLOT_READY, "fx.api3_fx"));
    goto_project("P2");
    std::string gone = slurp("/.rytm/fxslots/P3.txt"), bad = slurp("/.rytm/fxslots/P4.txt");
    goto_project("P3");   // a package that is not installed
    CHECK(ufx(0, RMP_SLOT_MISSING, "fx.gone") && ufx(1, RMP_SLOT_EMPTY, ""));
    CHECK(slurp("/.rytm/fxslots/P3.txt") == gone);   // the load wrote nothing
    cmd("um=fx:2:fx.api3_fx");   // another slot changes: the missing one's line is kept
    CHECK(ufx(0, RMP_SLOT_MISSING, "fx.gone") && ufx(1, RMP_SLOT_READY, "fx.api3_fx"));
    std::string g2 = slurp("/.rytm/fxslots/P3.txt");
    CHECK(g2 != gone && g2.find("\tfx.gone 1.0.0\n") != std::string::npos && g2.find("\tfx.api3_fx 1.0.0\n") != std::string::npos);
    goto_project("P4");   // a file that does not parse
    CHECK(ufx(0, RMP_SLOT_EMPTY, "") && ufx(1, RMP_SLOT_EMPTY, "") && ufx(2, RMP_SLOT_EMPTY, ""));
    CHECK(logged("fxslots/P4.txt") >= 1);
    cmd("um=fx:1:fx.pingpong");   // in memory only
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    CHECK(slurp("/.rytm/fxslots/P4.txt") == bad);
    CHECK(slurp("/.rytm/fxslots/P11.txt") == "<none>");
    goto_project("P1");
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong") && ufx(2, RMP_SLOT_READY, "fx.api3_fx"));
    printf("test_ufx_persist: PASS\n");
    return 0;
  }
  char tmpl[] = "/tmp/core-ufxp-XXXXXX";
  CHECK(mkdtemp(tmpl));
  host_set_card(tmpl);
  Fs fs;
  CHECK(fs.begin() && fs.mkdir("/Samples") && fs.mkdir("/Plugins") && fs.mkdir("/.rytm/fxslots"));
  for (const char* p : {"P1", "P2", "P3", "P4"}) CHECK(fs.mkdir((std::string("/.rytm/projects/") + p).c_str()));
  put("/.rytm/project", "P1");
  for (const char* n : {"ufx_pingpong", "api3_fx"}) {
    FILE* f = fopen((std::string("tests/api3_pkgs/") + n + ".a64.rmp").c_str(), "rb");
    CHECK(f);
    std::string b;
    char t[65536];
    size_t k;
    while ((k = fread(t, 1, sizeof t, f)) > 0) b.append(t, k);
    fclose(f);
    put(std::string("/Plugins/") + n + ".rmp", b);
  }
  boot();
  CHECK(!strcmp(core::project, "P1"));
  CHECK(slurp("/.rytm/fxslots/P1.txt") == "<none>");   // nothing written by a load
  cmd("um=fx:1:fx.pingpong");
  cmd("um=fx:3:fx.api3_fx");
  CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong") && ufx(2, RMP_SLOT_READY, "fx.api3_fx"));
  std::string p1 = slurp("/.rytm/fxslots/P1.txt");
  CHECK(p1 != "<none>" && p1.find("\tfx.pingpong 1.0.0\n") != std::string::npos && p1.find("\tfx.api3_fx 1.0.0\n") != std::string::npos);
  // P2: UFX1 set then emptied, UFX2 set
  goto_project("P2");
  cmd("um=fx:1:fx.pingpong");
  cmd("um=fx:1:-");
  cmd("um=fx:3:-");   // (P2 had no file: it started with P1's UFX3, which this change wrote into its file)
  cmd("um=fx:2:fx.api3_fx");
  CHECK(ufx(0, RMP_SLOT_EMPTY, "") && ufx(1, RMP_SLOT_READY, "fx.api3_fx") && ufx(2, RMP_SLOT_EMPTY, ""));
  put("/.rytm/fxslots/P3.txt", "0abc GONE\tfx.gone 1.0.0\n\n\n\n");
  put("/.rytm/fxslots/P4.txt", "0abc X\tbad id!! zzz\n");
  goto_project("P1");   // back in this run: the file's
  CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong") && ufx(1, RMP_SLOT_EMPTY, "") && ufx(2, RMP_SLOT_READY, "fx.api3_fx"));
  CHECK(slurp("/.rytm/fxslots/P1.txt") == p1);
  // ---- fix round 1 (review of fix/ufx-persist)
  {
    // M1: um=fx while the project's map is being read is held, and applies to the NEW project after its read
    for (const char* p : {"P5", "P6", "P7", "P8", "P9"}) CHECK(fs.mkdir((std::string("/.rytm/projects/") + p).c_str()));
    put("/.rytm/fxslots/P6.txt", "\n0abc API\tfx.api3_fx 1.0.0\n\n\n");   // P6 has UFX2 only
    std::string old = slurp("/.rytm/fxslots/P1.txt");
    cardq::reset();
    cardq::set_worker(true);
    snprintf(core::project, sizeof core::project, "P6");   // (pool.cpp's switch_to, the user machines' part: its hook)
    hooks.project_changed();
    um::idle();   // the read is under way (its first request posted, not served)
    char o[200];
    CHECK(um::command("um=fx:4:fx.api3_fx", o, sizeof o));
    CHECK(strstr(o, "after the project's map is read"));
    idle_srv();
    cardq::set_worker(false);
    CHECK(!strcmp(core::project, "P6"));
    CHECK(ufx(0, RMP_SLOT_EMPTY, "") && ufx(1, RMP_SLOT_READY, "fx.api3_fx") && ufx(2, RMP_SLOT_EMPTY, "") && ufx(3, RMP_SLOT_READY, "fx.api3_fx"));
    std::string p6 = slurp("/.rytm/fxslots/P6.txt");
    CHECK(p6 != "<none>" && p6.find("\tfx.api3_fx 1.0.0\n") != std::string::npos);
    CHECK(std::count(p6.begin(), p6.end(), '\n') == 4 && p6.find("\n\n\n\n") == std::string::npos);   // UFX2 and UFX4 both there
    CHECK(slurp("/.rytm/fxslots/P1.txt") == old);   // the old project's file untouched
    goto_project("P1");
    CHECK(slurp("/.rytm/fxslots/P1.txt") == old);
    CHECK(ufx(3, RMP_SLOT_EMPTY, ""));
    goto_project("P6");
    CHECK(ufx(3, RMP_SLOT_READY, "fx.api3_fx"));
  }
  {
    // M2: a file that is there but cannot be read is not a missing one: the slots empty, logged, never written over
    std::string body = "0abc PING\tfx.pingpong 1.0.0\n\n\n\n";
    put("/.rytm/fxslots/P9.txt", body);
    int l0 = logged("fxslots/P9.txt");
    host_fail_open("/.rytm/fxslots/P9.txt", true);
    goto_project("P9");   // (P6's UFX4 would be inherited if the file were taken for missing)
    CHECK(ufx(0, RMP_SLOT_EMPTY, "") && ufx(1, RMP_SLOT_EMPTY, "") && ufx(2, RMP_SLOT_EMPTY, "") && ufx(3, RMP_SLOT_EMPTY, ""));
    CHECK(logged("fxslots/P9.txt") > l0);
    cmd("um=fx:1:fx.pingpong");   // in memory only
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    host_fail_open("/.rytm/fxslots/P9.txt", false);
    CHECK(slurp("/.rytm/fxslots/P9.txt") == body);
  }
  {
    // R1: a file that opens but whose read fails is not a missing one either: slots empty, logged, never written over
    std::string body = "0abc PING\tfx.pingpong 1.0.0\n\n\n\n";
    put("/.rytm/fxslots/P8.txt", body);
    int l0 = logged("fxslots/P8.txt");
    host_fail_read("/.rytm/fxslots/P8.txt", 0, true);
    goto_project("P8");
    CHECK(ufx(0, RMP_SLOT_EMPTY, "") && ufx(1, RMP_SLOT_EMPTY, "") && ufx(2, RMP_SLOT_EMPTY, "") && ufx(3, RMP_SLOT_EMPTY, ""));
    CHECK(logged("fxslots/P8.txt") > l0);
    cmd("um=fx:1:fx.pingpong");   // in memory only
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    host_fail_read("/.rytm/fxslots/P8.txt", 0, false);
    CHECK(slurp("/.rytm/fxslots/P8.txt") == body);
  }
  {
    // L: a long foreign line and a file over 512 bytes survive a change byte for byte; over the hard cap: refused, logged
    std::string lines[12];
    lines[0] = std::string(150, 'x');   // (no tab: not an effect's line)
    lines[1] = "0abc API\tfx.api3_fx 1.0.0";
    for (int i = 4; i < 12; ++i) lines[i] = "foreign line " + std::to_string(i) + " " + std::string(90, 'a' + i);
    std::string whole;
    for (int i = 0; i < 12; ++i) whole += lines[i] + (i < 11 ? "\n" : "");   // (no newline at the end)
    CHECK(whole.size() > 512);
    put("/.rytm/fxslots/P7.txt", whole);
    goto_project("P7");
    CHECK(ufx(1, RMP_SLOT_READY, "fx.api3_fx"));
    cmd("um=fx:3:fx.pingpong");
    CHECK(ufx(2, RMP_SLOT_READY, "fx.pingpong"));
    std::string now = slurp("/.rytm/fxslots/P7.txt"), a, b;
    auto cut = [](const std::string& t, std::string* rest) {   // the text without its third line
      size_t p = 0;
      for (int i = 0; i < 2; ++i) p = t.find('\n', p) + 1;
      size_t e = t.find('\n', p);
      *rest = t.substr(0, p) + t.substr(e + 1);
      return t.substr(p, e - p);
    };
    std::string line3 = cut(now, &a);
    cut(whole, &b);
    CHECK(line3.find("\tfx.pingpong 1.0.0") != std::string::npos);
    CHECK(a == b);   // every other byte as it was
    std::string huge = "\n\n\n\n" + std::string(5000, 'y');
    put("/.rytm/fxslots/P8.txt", huge);
    int l0 = logged("fxslots/P8.txt");
    goto_project("P8");
    cmd("um=fx:1:fx.pingpong");
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));   // (in memory)
    CHECK(slurp("/.rytm/fxslots/P8.txt") == huge);
    CHECK(logged("fxslots/P8.txt") > l0);
  }
  {
    // I: a project with no file inherits the loaded UFX in memory; the file under its own key is written once the
    // project has stayed (as the machines' inheritance), not by browsing through
    for (const char* p : {"P10", "P11"}) CHECK(fs.mkdir((std::string("/.rytm/projects/") + p).c_str()));
    goto_project("P1");
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    goto_project("P11");   // browsing: P1 -> P11 -> P1 before the wait
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    goto_project("P1");
    usleep(1700 * 1000);
    idle_all();
    CHECK(slurp("/.rytm/fxslots/P11.txt") == "<none>");
    goto_project("P10");
    CHECK(ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    CHECK(slurp("/.rytm/fxslots/P10.txt") == "<none>");   // (not at once)
    usleep(1700 * 1000);
    idle_all();
    CHECK(slurp("/.rytm/fxslots/P10.txt").find("\tfx.pingpong 1.0.0\n") != std::string::npos);
  }
  {
    // J (fix round 1): a card that is not there while an existing file is read is not a missing file: no inherit save
    for (const char* p : {"P12", "P13"}) CHECK(fs.mkdir((std::string("/.rytm/projects/") + p).c_str()));
    std::string body = "0abc PING\tfx.pingpong 1.0.0\n\n\n\n";
    put("/.rytm/fxslots/P12.txt", body);
    goto_project("P1");
    card_ok = false;
    goto_project("P12");
    card_ok = true;
    usleep(1700 * 1000);
    idle_all();
    CHECK(slurp("/.rytm/fxslots/P12.txt") == body);
    // K: the wait counts from the end of the project's read, not from the project's change
    goto_project("P1");
    cardq::reset();
    cardq::set_worker(true);
    snprintf(core::project, sizeof core::project, "P13");
    hooks.project_changed();
    um::idle();
    usleep(1700 * 1000);   // (the read is slow)
    idle_srv();
    cardq::set_worker(false);
    CHECK(!strcmp(core::project, "P13") && ufx(0, RMP_SLOT_READY, "fx.pingpong"));
    CHECK(slurp("/.rytm/fxslots/P13.txt") == "<none>");
    usleep(1700 * 1000);
    idle_all();
    CHECK(slurp("/.rytm/fxslots/P13.txt").find("\tfx.pingpong 1.0.0\n") != std::string::npos);
  }
  goto_project("P1");
  CHECK(slurp("/.rytm/fxslots/P1.txt") == p1);
  put("/.rytm/project", "P1");
  std::string self = std::string("\"") + argv[0] + "\" restart \"" + tmpl + "\"";
  fflush(stdout);
  int rc = system(self.c_str());
  CHECK(rc == 0);
  return 0;
}
#else
int main() {
  printf("test_ufx_persist: RMPA images run on an AArch64 host only: skipped\n");
  return 0;
}
#endif
