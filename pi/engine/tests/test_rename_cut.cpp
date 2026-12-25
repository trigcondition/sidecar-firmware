// pi/engine/tests/test_rename_cut.cpp - the power cut inside a rename, on Circle's own FatFs over a FAT32 image (fat_card.h), after
// each SECTOR write. For everything the engine renames: a save, an import's commit, a project saved over another, the trash and
// back, the web update's commit and its web app, wifi.txt, an upload, a rename in the file browser. Each is run twice: with the
// removals as 0.6.0's - the number of cuts that lose data is printed, the audit's table in docs/STORAGE.md - and with the guarded
// ones (fat_twin.h), where every cut must leave the old or the new, also when the start itself is cut after each of its writes.
// Then cards that are damaged already: a start changes them as 0.6.0's does, sector by sector.
#include <functional>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bundle/bundle.h"
#include "bundle/prjslot.h"
#include "bundle/projects.h"
#include "bundle/rename.h"
#include "check.h"
#include "core_port.h"
#include "engine.h"
#include "fat_card.h"
#include "ff.h"
#include "fmt/fmt.h"
#include "fsweb.h"
#include "hooks.h"
#include "host_link.h"
#include "msamp/cardq.h"
#include "paircode.h"
#include "song/song.h"
#include "platform.h"
#include "update.h"
#include "wifi_conf.h"

using std::string;
typedef std::map<string, string> Tree;

struct Flow {
  const char* name;
  std::function<void()> card;         // the card before
  std::function<void()> run;          // the work, cut somewhere
  std::function<void()> start;        // the start's clean-up (and what a user does with a leftover)
  std::function<bool(const Tree&)> good;
  int loses;                          // 0.6.0's removals lose data at some cut (-1: not asked)
  int still = 0;                      // ... and the guarded ones too: this many (a removal that cannot know the other name)
};
static const string kFill(3000000, 'x');   // the next thing saved: takes whatever the FAT calls free
static uint64_t g_t = 1000000000ull;
static bool sound(const Flow& f, string* why) {
  fat::put("/Samples/next.wav", kFill);
  const Tree t = fat::tree();
  for (auto& x : t)
    if (x.second == "<unreadable>" || (x.first != "/Samples/next.wav" && x.second.find("xxxxxxxx") != string::npos)) *why += x.first + " damaged; ";
  if (!f.good(t)) {
    *why += "neither old nor new:";
    for (auto& x : t) *why += " " + x.first + "=" + x.second.substr(0, 9);
  }
  return why->empty();
}
static int g_again = 0;
static bool g_ok = true;
static bool g_twice = false;   // the start was cut too
static string g_only = getenv("ONLY") ? getenv("ONLY") : "";
static void go(const Flow& f, bool fat16 = false) {
  if (string(f.name).find(g_only) == string::npos) return;
  fat::guard(true);
  fat::format(40, fat16);
  f.card();
  CHECK(fat::boot());
  const auto base = fat::image();
  const uint64_t w = fat::writes();
  f.run();
  const int total = (int)(fat::writes() - w), d0 = fat::dropped();
  string why;
  CHECK(total > 0 && !d0 == !fat::dropped());
  if (!sound(f, &why)) fprintf(stderr, "%s, no cut: %s\n", f.name, why.c_str()), exit(1);
  int lost[2] = {0, 0}, two = 0, again = 0;
  string first;
  auto well = [&](string* o) {
    string c;
    bool left = false;
    o->clear();
    const bool ok = sound(f, o);
    fat::check(&c);   // (a name whose bytes the FAT calls free: whatever is saved next may take them)
    for (size_t e; (e = c.find('\n')) != string::npos; c.erase(0, e + 1)) {
      const string l = c.substr(0, e);
      // (a half removed "x.tmp", its short name on clusters that went with a later save: no file of anybody)
      if (l.find("calls free") != string::npos && l.find("~1TMP:") == string::npos) *o += l;
      else left = true;
    }
    if (left && ok && o->empty()) return 2;   // (nothing lost, but a second name stays)
    return ok && o->empty() ? 1 : 0;
  };
  for (int g = 0; g < 2; ++g)
    for (int k = 0; k <= total; ++k) {
      fat::guard(g), fat::load(base), fat::cut_after(k);
      f.run();
      fat::boot();
      const auto at = fat::image();
      const int d = fat::dropped();
      const uint64_t w0 = fat::writes();
      f.start();
      const int n = (int)(fat::writes() - w0);
      const bool had = fat::dropped() > d;
      const int r = well(&why);
      if (g) two += r == 2;
      if (!r) {
        if (!lost[g]++ && !g) first = why;
        if (g && !f.still) fprintf(stderr, "%s: cut after sector write %d of %d: %s\n", f.name, k, total, why.c_str()), exit(1);
        continue;
      }
      for (int j = 0; g && had && j < n; ++j) {   // the start cut too, after each of its writes: inside the guarded removal
        fat::load(at), fat::cut_after(j);
        f.start();
        fat::boot(), f.start(), ++again;
        g_twice = true;
        const int ok = well(&why);
        g_twice = false;
        if (!ok) fprintf(stderr, "%s: cut after sector write %d of %d, the start after %d of %d: %s\n", f.name, k, total, j, n, why.c_str()), exit(1);
      }
    }
  printf("| %s | %d | %d | %d | %d |\n", f.name, total + 1, lost[0], lost[1], two);
  if (lost[0]) fprintf(stderr, "  %s, 0.6.0: %s\n", f.name, first.substr(0, 300).c_str());
  if (f.loses >= 0 && f.loses != (lost[0] > 0)) fprintf(stderr, "%s: %d cuts lose data with 0.6.0's removals, expected %s: %s\n", f.name, lost[0], f.loses ? "some" : "none", first.c_str());
  CHECK(f.loses < 0 || f.loses == (lost[0] > 0));
  if (lost[1] != f.still) fprintf(stderr, "%s: %d cuts still lose data, expected %d\n", f.name, lost[1], f.still);
  CHECK(lost[1] == f.still);
  g_again += again;
}

// ---- the project's messages (core/tests/test_prjslot.cpp)
static void sx(std::vector<uint8_t> m) {
  m.insert(m.begin(), {0xF0, 0x7D, 0x52, 0x54});
  m.push_back(0xF7);
  core::engine_sysex(m.data(), (int)m.size());
}
static void active(int slot, const char* name) {
  std::vector<uint8_t> m = {0x4B, 0x01, 0x00, 0, (uint8_t)slot};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  sx(m);
}
static void event(int op, int a, int b) { sx({0x4B, 0x01, (uint8_t)op, 0, (uint8_t)a, 0, (uint8_t)b}); }
static void settle() {
  for (int i = 0; i < 4000 && (core::prjslot::busy() || core::project_loading()); ++i) core::host_fake_time(true, g_t += 20000), core::idle_save();
  for (int i = 0; i < 8; ++i) core::host_fake_time(true, g_t += 20000), core::idle_save();
}
static void session() {   // the engine's start with the Rytm on slot 1
  core::cardq::reset(), core::rename::reset(), core::prjslot::reset();
  core::projects::reset_for_tests();
  core::bundle::recover(), core::fmt::sweep_boot();
  core::projects::load(), core::prjslot::load();
  sx({0x35, 1, 0, 5, 7});
  active(1, "ONE");
  settle();
}
static const char* const kFiles[] = {"/.rytm/lfo/%s.txt", "/.rytm/lfo/%s/k001.txt", "/.rytm/ins/%s/k001.txt", "/.rytm/seq/%s/p000.sqp", "/.rytm/projects/%s/samples.pool.txt"};
static void project(const char* key, char c) {
  char p[96];
  int n = 0;
  for (const char* f : kFiles) snprintf(p, sizeof p, f, key), fat::put(p, string(700 + 40 * n++, c));
}
static int whole(const Tree& t, const string& at, char c, bool trash = false) {   // 1: all five of c under at, 0: none, -1: some
  int n = 0, i = 0;
  for (const char* f : kFiles) {
    char p[96];
    if (!trash) snprintf(p, sizeof p, f, at.c_str());
    else {   // "lfo!%/k001.txt"
      static const char* const in[] = {"lfo!%.txt", "lfo!%/k001.txt", "ins!%/k001.txt", "seq!%/p000.sqp", "projects!%/samples.pool.txt"};
      snprintf(p, sizeof p, "%s/%s", at.c_str(), in[i]);
    }
    auto x = t.find(p);
    n += x != t.end() && x->second == string(700 + 40 * i, c);
    ++i;
  }
  return n == 5 ? 1 : n ? -1 : 0;
}

// ---- the web's and the Pi's own files over FatFs
static string sd(const char* p) { return string("SD:") + p; }
static bool f_there(const char* p) { FILINFO fi; return f_stat(sd(p).c_str(), &fi) == FR_OK; }
struct Raw {   // the image's directory entries, by hand
  static uint32_t cluster(const string& p) {
    DIR d;
    FIL f;
    uint32_t c = 0;
    if (!f_opendir(&d, sd(p.c_str()).c_str())) c = d.obj.sclust, f_closedir(&d);
    else if (!f_open(&f, sd(p.c_str()).c_str(), FA_READ)) c = f.obj.sclust, f_close(&f);
    return c;
  }
};
static bool b_stat(const char* p, uint64_t* size, bool* dir) {
  FILINFO fi;
  if (f_stat(sd(p).c_str(), &fi) != FR_OK) return false;
  return *size = fi.fsize, *dir = (fi.fattrib & AM_DIR) != 0, true;
}
static int b_list(const char* p, fsweb::Entry* o, int max, bool* more) {
  DIR d;
  FILINFO fi;
  int n = 0;
  *more = false;
  if (f_opendir(&d, sd(p).c_str()) != FR_OK) return -1;
  while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
    if (n == max) { *more = true; break; }
    snprintf(o[n].name, sizeof o[n].name, "%s", fi.fname), o[n].size = fi.fsize, o[n++].dir = (fi.fattrib & AM_DIR) != 0;
  }
  f_closedir(&d);
  return n;
}
static bool b_read(const char* p, uint64_t off, void* b, uint32_t n, uint32_t* got) {
  FIL f;
  UINT k = 0;
  if (f_open(&f, sd(p).c_str(), FA_READ)) return false;
  const bool ok = !f_lseek(&f, off) && !f_read(&f, b, n, &k);
  f_close(&f);
  return *got = k, ok;
}
static bool b_write(const char* p, uint64_t off, const void* b, uint32_t n, bool create) {
  FIL f;
  UINT k = 0;
  if (f_open(&f, sd(p).c_str(), create ? FA_WRITE | FA_CREATE_ALWAYS : FA_WRITE)) return false;
  bool ok = !f_lseek(&f, off) && !f_write(&f, b, n, &k) && k == n;
  return (f_close(&f) == FR_OK) && ok;
}
static bool b_remove(const char* p) { return f_unlink(sd(p).c_str()) == FR_OK; }
static bool b_rename(const char* a, const char* b) { return f_rename(sd(a).c_str(), b) == FR_OK; }
static bool b_mkdir(const char* p) { return f_mkdir(sd(p).c_str()) == FR_OK; }
static bool b_space(uint64_t* f, uint64_t* t) { return *f = *t = 1ull << 30, true; }
static fsweb::Backend backend() {
  fsweb::Backend b = {};
  b.stat = b_stat, b.list = b_list, b.read = b_read, b.write_at = b_write, b.remove = b_remove, b.rename = b_rename, b.mkdir = b_mkdir, b.space = b_space, b.unname = fat::unname;
  return b;
}
static bool w_write(const char* p, const char* d, unsigned n) { return b_write(p, 0, d, n, true); }
static bool w_read(const char* p, char* o, unsigned n) {
  uint32_t k = 0;
  const bool ok = b_read(p, 0, o, n - 1, &k);
  return o[k] = 0, ok;
}
static const wificonf::Fs kWifiFs = {w_write, b_rename, b_remove, f_there, w_read, fat::unname};
static void by_hand(const string& p) {   // deleted in the file browser
  static const fsweb::Backend b = backend();
  fsweb::Result r;
  fsweb::remove(b, p.c_str(), &r);
}
static void rmtree(const string& p) {
  FILINFO fi;
  if (f_stat(sd(p.c_str()).c_str(), &fi)) return;
  if (fi.fattrib & AM_DIR) {
    fsweb::Entry e[32];
    bool more;
    const int n = b_list(p.c_str(), e, 32, &more);
    for (int i = 0; i < n; ++i) rmtree(p + "/" + e[i].name);
  }
  by_hand(p);
}

// ---- cards that a cut (and 0.6.0's start after it) damaged already: today's start leaves the same card as 0.6.0's, every sector
// ---- an import's journal that a start could not end, or that a refused line left in the session: what is saved meanwhile is never lost
static bool somewhere(const string& text) {
  for (auto& x : fat::tree())
    if (x.second == text) return true;
  return false;
}
static bool whole_import(const Tree& t, const string& n) {   // the import's files: in place, or kept too
  int k = 0;
  for (auto& x : t) k += x.second == n;
  return k == 3;
}
static void replay() {
  const string o(700, 'o'), n(900, 'n'), mine(800, 'm');
  static const char* const at[] = {"/.rytm/lfo/ONE/k001.txt", "/.rytm/lfo/ONE/k010.txt", "/.rytm/seq/ONE/p001.sqp", "/.rytm/ins/ONE/k001.txt"};   // R, R, D, M and R
  auto card = [&] {
    fat::format();
    for (const char* p : at) fat::put(p, o);
    for (int i = 0; i < 3; ++i) fat::put("/Bundles/.staging/1/f000" + std::to_string(i), n);
    fat::put("/Bundles/.staging/1/commit.txt", string("D ") + at[2] + "\nM /.rytm/ins/ONE /.rytm/trash/000001/ins!%\nR /Bundles/.staging/1/f0000 " + at[0] + "\nR /Bundles/.staging/1/f0001 " + at[1] +
                                                   "\nR /Bundles/.staging/1/f0002 " + at[3] + "\nEND\n");
  };
  fat::guard(true), card();
  const auto base = fat::image();
  // 1. edited before the start (the card refused a line in the session, the import says: restart)
  for (const char* p : at) fat::put(p, mine + p);
  const auto newer = fat::image();
  core::bundle::reset_for_tests(), core::bundle::recover(), fat::boot();
  int lost = 0;
  for (const char* p : at) lost += !somewhere(mine + p);
  printf("a file saved after an import's commit was refused, then a start: %d of 4 lost; said: %s\n", lost, core::bundle::status().msg);
  CHECK(strstr(core::bundle::status().msg, "/Bundles/kept-1") && strstr(core::bundle::status().msg, "project trash"));
  // 1a. nothing saved since: that start cut after each write, the next one ends it: every file of the import in its place
  fat::load(base);
  uint64_t w = fat::writes();
  core::bundle::recover();
  int writes = (int)(fat::writes() - w), away = 0;
  for (int k = 0; k <= writes; ++k) {
    fat::load(base), fat::cut_after(k), core::bundle::recover(), fat::boot(), core::bundle::recover(), fat::boot();
    away += fat::get(at[0]) != n || fat::get(at[1]) != n || fat::get(at[3]) != n || fat::get(at[2]) != "<none>";
  }
  printf("an import cut, then finished, the start cut after each of %d writes: %d times not all in place\n", writes, away);
  CHECK(away == 0);
  // 1b. ... and that start cut after each of its writes, the next one too, and with a read error at each place: each newer file whole, in
  // its place, in /Bundles/kept-N under its name, or in the trash (an M line); nothing on clusters the FAT calls free, or shared
  string why;
  auto kept = [&] {
    string c;
    const Tree t = fat::tree();
    why.clear();
    for (const char* p : at) {
      string f = string(p).substr(7);
      for (char& x : f) if (x == '/') x = '!';
      bool ok = t.count(p) && t.at(p) == mine + p;
      for (auto& x : t) ok = ok || (x.second == mine + p && ((x.first.find("/Bundles/kept-") == 0 && x.first.find(f) != string::npos) || x.first == "/.rytm/trash/000001/ins!%/k001.txt"));
      if (!ok) return why = string("not to be found: ") + p, false;
    }
    if (!fat::check(&c)) return why = c, false;
    if (t.count("/Bundles/.staging/1/commit.txt")) return why = "still open", false;
    return whole_import(t, n) || (why = "the import's files", false);
  };
  fat::load(newer), w = fat::writes();
  core::bundle::recover();
  writes = (int)(fat::writes() - w);
  int cuts = 0, bad = 0;
  for (int k = 0; k <= writes; ++k) {
    fat::load(newer), fat::cut_after(k), core::bundle::recover(), fat::boot();
    const auto im = fat::image();
    w = fat::writes(), core::bundle::recover();
    const int more = (int)(fat::writes() - w);
    ++cuts, bad += !kept();
    for (int j = 0; j < more; ++j) fat::load(im), fat::cut_after(j), core::bundle::recover(), fat::boot(), core::bundle::recover(), ++cuts, bad += !kept();
  }
  printf("that start cut after each write, and the one after it (%d cuts): %d times a newer file not whole or not to be found\n", cuts, bad);
  CHECK(bad == 0);
  // 1c. a card that takes no write at all at that start (full, or failing), three starts long: nothing moved, nothing lost; then it is finished
  fat::load(newer);
  for (int k = 0; k < 3; ++k) fat::cut_after(0), core::bundle::recover(), fat::boot();
  CHECK(fat::image() == newer);
  core::bundle::recover(), fat::boot();
  CHECK(kept());
  printf("a card that takes no write at three starts: nothing changed; then finished\n");
  // 1c'. ... with 140 files to put in place: a start gives up after a few refused writes (each can take the card driver seconds)
  {
    string text;
    fat::format();
    for (int i = 0; i < 140; ++i) {
      const string f = "/Bundles/.staging/1/f0" + std::to_string(100 + i), to = "/.rytm/seq/ONE/p" + std::to_string(100 + i) + ".sqp";
      fat::put(f, n), fat::put(i % 2 ? to : "/.rytm/seq/ONE/x", mine + to), text += "R " + f + " " + to + "\n";
    }
    fat::put("/Bundles/.staging/1/commit.txt", text + "END\n");
    const auto many = fat::image();
    const uint64_t r = fat::refused();
    core::bundle::reset_for_tests();
    fat::cut_after(0), core::bundle::recover();
    const int tries = (int)(fat::refused() - r);
    const string said = core::bundle::status().msg;
    fat::boot();
    printf("140 files on a card that takes no write: a start tries %d writes; said: %s\n", tries, said.c_str());
    CHECK(tries <= 20 && fat::image() == many && said.find("at this start") != string::npos);
    int most = 0;
    for (int k = 1; k < 900; k += 37) {   // (it stops taking writes somewhere in the middle)
      fat::load(many), fat::cut_after(k);
      const uint64_t r1 = fat::refused();
      core::bundle::recover();
      most = std::max(most, (int)(fat::refused() - r1)), fat::boot();
    }
    printf("... that stops taking writes after 1 to 900: %d refused writes at most\n", most);
    CHECK(most <= 20);
    fat::load(many), core::bundle::recover(), fat::boot();
    for (int i = 0; i < 140; ++i) {
      const string to = "/.rytm/seq/ONE/p" + std::to_string(100 + i) + ".sqp";
      CHECK(fat::get(to) == n && (i % 2 == 0 || fat::get("/Bundles/kept-1/was seq!ONE!p" + std::to_string(100 + i) + ".sqp") == mine + to));
    }
    // the way out when its folder can never be read: renamed in the file browser
    fat::load(many);
    static const fsweb::Backend b = backend();
    fsweb::Result res;
    fsweb::rename(b, "/Bundles/.staging", "/Bundles/old import", &res);
    CHECK(res.status == 200 && !f_there("/Bundles/.staging") && fat::get("/Bundles/old import/1/f0100") == n);
  }
  // 1d. write errors that pass: one, or some in a row (through all three passes), at each place; then a start
  for (int many : {1, 2, 5, 9, 14, 40}) {
    bad = 0;
    for (int k = 0; k <= writes; ++k) {
      core::bundle::reset_for_tests();
      fat::load(newer), fat::fail_write(k, many), core::bundle::recover(), fat::fail_write(-1), fat::boot();
      if (f_there("/Bundles/kept-1") && !strstr(core::bundle::status().msg, "/Bundles/kept-1")) ++bad, fprintf(stderr, "write errors %d from %d: kept-1 is there and nothing says so\n", many, k);
      core::bundle::recover(), fat::boot();
      if (!kept()) ++bad, fprintf(stderr, "write errors %d from %d: %s\n", many, k, why.c_str());
    }
    printf("%d write errors in a row from each of %d writes: %d times a newer file lost, or two names on one file\n", many, writes, bad);
    CHECK(bad == 0);
  }
  // 1e. a line refused for good (the trash entry's folder is a file): the old folder stays with the newer file, its new one is kept by name
  fat::load(newer), fat::put("/.rytm/trash/000001", "not a folder"), core::bundle::recover(), fat::boot();
  CHECK(fat::get(at[3]) == mine + at[3] && fat::get("/Bundles/kept-1/new ins!ONE!k001.txt") == n && fat::get(at[0]) == n && fat::check(&why));
  printf("a line refused for good: the rest is done, its file is in kept-1 as \"new ins!ONE!k001.txt\"\n");
  // 2. a start with a read error at each place, an edit, a start
  fat::load(base);
  uint64_t r = fat::reads();
  core::bundle::recover();
  const int reads = (int)(fat::reads() - r);
  int again = 0;
  for (int k = 0; k < reads; ++k) {
    fat::load(base), fat::fail_read(k), core::bundle::recover(), fat::fail_read(-1), fat::boot();
    for (const char* p : at) fat::put(p, mine + p);
    core::bundle::recover(), fat::boot();
    bool all = true;
    for (const char* p : at) all = all && somewhere(mine + p);
    again += !all;
  }
  for (int k = 0; k < reads; ++k) {   // (saved before the start with the read error)
    fat::load(newer), fat::fail_read(k), core::bundle::recover(), fat::fail_read(-1), fat::boot(), core::bundle::recover(), fat::boot();
    if (!kept()) {
      ++again;
      if (getenv("VERBOSE")) for (auto& x : fat::tree()) fprintf(stderr, "read %d: %s = %.3s (%zu)\n", k, x.first.c_str(), x.second.c_str(), x.second.size());
    }
  }
  printf("a start with a read error at each of %d reads, files saved before it or after it, a start: %d times one lost\n", reads, again);
  CHECK(lost == 0 && again == 0);
}

static void damaged() {
  struct Card { const char* name; std::function<void()> make; };
  auto fill = [](const string& at, int n) { for (int i = 0; i < n; ++i) fat::put(at + "/f" + std::to_string(i), "f"); };
  auto both = [](const char* a, const char* b) {   // the cut that leaves a and b on one chain
    const auto base = fat::image();
    for (int k = 0; k < 12; ++k) {
      fat::load(base), fat::cut_after(k), b_rename(a, b), fat::boot();
      if (f_there(a) && f_there(b) && Raw::cluster(a) == Raw::cluster(b)) return;
    }
    fprintf(stderr, "no pair of %s and %s\n", a, b), exit(1);
  };
  auto lost = [both](const char* a, const char* b) { both(a, b), fat::guard(false), rmtree(a), fat::guard(true); };   // b on free clusters
  auto next_at = [](uint32_t c) { FATFS* fs; DWORD n; CHECK(f_getfree("SD:", &n, &fs) == FR_OK); fs->last_clst = c - 1; };
  string tone(32000, 0);   // (samples that read as two names of one file, then silence)
  for (int i : {1024, 1056}) tone.replace((size_t)i, 32, string(i == 1024 ? "K001    TXT" : "K002    TXT") + string(1, 32) + string(9, 0) + string(5, 0) + string("\x09\0", 2) + string("\x05\0\0\0", 4));
  const Card cards[] = {
      {"a lost folder's name on a new project's folder", [=] {
         project("@001", '1'), project("@005", '5'), fill("/.rytm/lfo", 14), fill("/.rytm/trash/000001", 14), fat::put("/.rytm/trash/000001/info.txt", "key=@005\nname=FIVE\n");
         const uint32_t c = Raw::cluster("/.rytm/lfo/@005");
         lost("/.rytm/lfo/@005", "/.rytm/trash/000001/lfo!%"), next_at(c);
         fat::put("/.rytm/seq/@050/p000.sqp", "THE NEW PROJECT"), fat::put("/.rytm/seq/@050/p001.sqp.tmp", "t"), fat::put("/.rytm/seq/@050/p001.sqp", "u");
       }},
      {"... on the second cluster of a growing folder", [=] {
         project("@001", '1'), project("@005", '5'), fill("/.rytm/lfo", 14), fill("/.rytm/trash/000001", 14), fill("/.rytm/seq/@001", 12);
         const uint32_t c = Raw::cluster("/.rytm/lfo/@005");
         lost("/.rytm/lfo/@005", "/.rytm/trash/000001/lfo!%"), next_at(c);
         for (int i = 1; i < 25; ++i) fat::put("/.rytm/seq/@001/p0" + std::to_string(10 + i) + ".sqp.tmp", "t"), fat::put("/.rytm/seq/@001/p0" + std::to_string(10 + i) + ".sqp", "u");
       }},
      {"a .prev of the same size on a new file's cluster, another date", [=] {
         fill("/.rytm/ins/@001", 5), fat::put("/.rytm/ins/@001/k001.txt", string(600, 'o')), fat::put("/.rytm/ins/@001/k001.txt.prev", string(600, 'p'));
         auto im = fat::image();   // (k001.txt.prev's entry: k001.txt's cluster, another date)
         uint8_t *a = nullptr, *b = nullptr;
         for (size_t i = 0; i + 32 <= im.size(); i += 32) {
           if (!memcmp(&im[i], "K001    TXT", 11)) a = &im[i];
           if (!memcmp(&im[i], "K001TX~1PRE", 11) || !memcmp(&im[i], "K001T~1 PRE", 11)) b = &im[i];
         }
         CHECK(a && b);
         memcpy(b + 20, a + 20, 2), memcpy(b + 26, a + 26, 2), b[24] ^= 0x21;
         fat::load(im);
       }},
      {"a folder's name on a file's data", [=] {
         project("@001", '1'), fat::put("/Samples/tone.wav", tone), b_mkdir("/.rytm/trash"), b_mkdir("/.rytm/trash/000001"), b_mkdir("/.rytm/trash/000001/lfo!%");
         auto im = fat::image();
         const uint32_t c = Raw::cluster("/Samples/tone.wav") + 2;
         int n = 0;
         for (size_t i = 0; i + 32 <= im.size(); i += 32)
           if (!memcmp(&im[i], "LFO!%      ", 11)) im[i + 26] = (uint8_t)c, im[i + 27] = (uint8_t)(c >> 8), im[i + 20] = (uint8_t)(c >> 16), ++n;
         CHECK(n == 1);
         fat::load(im);
       }},
      {"empty files, long names, a .tmp of its own", [=] {
         project("@001", '1');
         for (int i = 0; i < 9; ++i) fat::put("/.rytm/lfo/an empty one " + std::to_string(i) + ".txt", ""), fat::put("/.rytm/lfo/an empty one " + std::to_string(i) + ".txt.tmp", "");
         fat::put("/.rytm/lfo/@001/k001.txt.tmp", "half"), fat::put("/.rytm/ins/@001/k001.txt.prev", "old");
       }},
  };
  // a read error while a removal asks: never the plain removal of a name whose file has another one
  {
    fat::guard(true), fat::format();
    project("@001", '1'), project("@005", '5'), fill("/.rytm/lfo", 14), fill("/.rytm/trash/000001", 14);
    fat::put("/.rytm/prjslot.txt", "mode=slot\ntrash_next=2\n"), fat::put("/.rytm/trash/000001/info.txt", "# x\nkey=@005\nname=FIVE\n");
    both("/.rytm/lfo/@005", "/.rytm/trash/000001/lfo!%");
    const auto base = fat::image();
    uint64_t r = fat::reads();
    CHECK(fat::unname("/.rytm/trash/000001/lfo!%", "/.rytm/lfo/@005") == 1);
    const int asks = (int)(fat::reads() - r);
    int no = 0;
    for (int k = 0; k < asks; ++k) {
      fat::load(base), fat::fail_read(k);
      const int a = fat::unname("/.rytm/trash/000001/lfo!%", "/.rytm/lfo/@005");
      fat::fail_read(-1), no += a == 0;
    }
    printf("a read error at each of %d reads of a look: %d times taken for two files\n", asks, no);
    CHECK(no == 0);
    fat::load(base), session();
    r = fat::reads(), core::prjslot::request_empty(), settle();
    const int all = (int)(fat::reads() - r);
    int bad = 0;
    for (int k = 0; k < all; ++k) {
      fat::load(base), session(), fat::fail_read(k);
      core::prjslot::request_empty(), settle();
      fat::fail_read(-1), fat::boot();
      const bool hurt = whole(fat::tree(), "@005", '5') != 1;
      if (hurt && getenv("VERBOSE")) fprintf(stderr, "read %d\n", k);
      bad += hurt;
    }
    printf("... and at each of %d reads of the trash emptied: the project damaged %d times\n", all, bad);
    CHECK(bad == 0);
    fat::format(), fill("/Bundles/.staging/1", 14), fill("/.rytm/lfo", 14), fat::put("/Bundles/.staging/1/f0000", string(900, 'n'));
    fat::put("/Bundles/.staging/1/commit.txt", "R /Bundles/.staging/1/f0000 /.rytm/lfo/@007.txt\nEND\n");
    both("/Bundles/.staging/1/f0000", "/.rytm/lfo/@007.txt");
    const auto im = fat::image();
    r = fat::reads(), core::bundle::recover();
    const int rec = (int)(fat::reads() - r);
    bad = 0;
    for (int k = 0; k < rec; ++k) {
      fat::load(im), fat::fail_read(k), core::bundle::recover(), fat::fail_read(-1), fat::boot(), core::bundle::recover();
      bad += fat::get("/.rytm/lfo/@007.txt") != string(900, 'n');
    }
    printf("... and at each of %d reads of an import finished at the start: the file lost %d times\n", rec, bad);
    CHECK(bad == 0);
  }
  {   // a loop in a folder's chain: an answer, after a bounded number of reads
    fat::guard(true), fat::format();
    fill("/.rytm/loop", 40), fat::put("/.rytm/loop/a.txt", "a"), fat::put("/.rytm/loop/a.txt.tmp", "b");
    auto im = fat::image();
    FATFS* fs;
    DWORD fr;
    CHECK(f_getfree("SD:", &fr, &fs) == FR_OK);
    uint8_t* ft = &im[fs->fatbase * 512];
    const uint32_t a = Raw::cluster("/.rytm/loop");
    uint32_t b;
    memcpy(&b, ft + a * 4, 4);
    CHECK(b < fs->n_fatent);
    memcpy(ft + b * 4, &a, 4);
    fat::load(im);
    const uint64_t r = fat::reads();
    for (const char* n : {"/.rytm/loop/f1", "/.rytm/loop/a.txt.tmp", "/.rytm/loop/none"}) CHECK(fat::unname(n, "/.rytm/loop/f0") == 0 && fat::unname("/.rytm/loop/f0", n) == 0);
    CHECK(fat::unname("/.rytm/loop", "/.rytm") == 0 && fat::unname("/.rytm/loop/f1", "/.rytm/loop/f1") == 0 && fat::image() == im && fat::reads() - r < 200000);
    printf("a loop in a folder's chain: nothing changed, %d reads\n", (int)(fat::reads() - r));
  }
  // what 0.6.0's start left after a cut in SAVE TO: a folder under its project's name and in the trash. The trash emptied: the project stays
  for (int g = 0; g < 2; ++g) {
    fat::guard(true), fat::format();
    project("@001", '1'), project("@005", '5'), fill("/.rytm/lfo", 14), fill("/.rytm/trash/000001", 14);
    fat::put("/.rytm/prjslot.txt", "mode=slot\ntrash_next=2\n"), fat::put("/.rytm/trash/000001/info.txt", "# x\nkey=@005\nname=FIVE\n");
    both("/.rytm/lfo/@005", "/.rytm/trash/000001/lfo!%");
    fat::guard(g), session(), core::prjslot::request_empty(), settle(), fat::boot();
    printf("a folder in the trash and in the project, the trash emptied %s: the project is %s\n", g ? "now" : "by 0.6.0", whole(fat::tree(), "@005", '5') == 1 ? "whole" : "damaged");
    CHECK((whole(fat::tree(), "@005", '5') == 1) == (g == 1) && !fat::tree().count("/.rytm/trash/000001/f1"));
  }
  for (const Card& c : cards) {
    fat::guard(true), fat::format();
    fat::put("/.rytm/prjslot.txt", "mode=slot\ntrash_next=2\n");
    c.make(), fat::boot();
    const auto base = fat::image();
    std::vector<uint8_t> im[2];
    const uint64_t t = g_t;
    const int d = fat::dropped();
    session();   // (so that both begin with the same in memory)
    for (int g = 0; g < 2; ++g) {
      g_t = t, core::host_fake_time(true, g_t);
      fat::guard(g), fat::load(base), session(), fat::boot();
      im[g] = fat::image();
    }
    if (getenv("TWICE")) g_t = t, core::host_fake_time(true, g_t), fat::guard(false), fat::load(base), session(), fat::boot(), im[1] = fat::image();
    int differ = 0;
    for (size_t i = 0; i < im[0].size(); i += 512) if (memcmp(&im[0][i], &im[1][i], 512)) {
        ++differ;
        if (getenv("VERBOSE")) fprintf(stderr, "sector %zu: %.60s | %.60s\n", i / 512, (const char*)&im[0][i], (const char*)&im[1][i]);
      }
    printf("a start on a damaged card: %s: %s, %d sectors other than 0.6.0's\n", c.name, im[0] == base ? "nothing changed" : "cleaned up", differ);
    CHECK(differ == 0 && fat::dropped() == d);
  }
}

int main() {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  core::host_fake_time(true, g_t);
  core::host_set_log_sink([](const char* l, int n) { if (getenv("VERBOSE")) fprintf(stderr, "core: %.*s\n", n, l); });
  core::hooks.to_rytm = [](const uint8_t*, int) {};
  fat::format(), fat::attach();
  fat::put("/Samples/a.wav", "a");
  CHECK(core::engine_begin());
  settle();
  printf("| what | cuts tried | lose data in 0.6.0 | now | a second name stays |\n|---|---|---|---|---|\n");

  // ---- a save (core/fmt/atomic.cpp: kits, patterns, lists, settings, prjslot.txt, projects.txt)
  const string kit = "/.rytm/lfo/@050/k040.txt";
  for (int big = 0; big < 2; ++big) {
    const string o(big ? 9000 : 600, 'O'), n(big ? 9500 : 700, 'N');
    go({big ? "a save, 9 KB (a pattern, a list)" : "a save, 600 bytes (a kit, a setting)",
        [&] {
          for (int k = 1; k <= 40; ++k) {
            char p[64];
            snprintf(p, sizeof p, "/.rytm/lfo/@050/k%03d.txt", k);
            fat::put(p, string(300 + k, 'k'));
          }
          fat::put(kit, o);
        },
        [&] { core::fmt::write_atomic(kit.c_str(), n.data(), (uint32_t)n.size()); }, [] { core::fmt::sweep_boot(); },
        [&](const Tree& t) { return t.count(kit) && (t.at(kit) == o || t.at(kit) == n); }, true});
  }
  go({"a save on a small card (FAT16)",
      [&] {
        for (int i = 0; i < 11; ++i) fat::put("/.rytm/lfo/@050/s" + std::to_string(i), "s");
        fat::put(kit, string(600, 'O'));
      },
      [&] { core::fmt::write_atomic(kit.c_str(), string(700, 'N').data(), 700); }, [] { core::fmt::sweep_boot(); },
      [&](const Tree& t) { return t.count(kit) && (t.at(kit) == string(600, 'O') || t.at(kit) == string(700, 'N')); }, true}, true);
  // ---- an import's commit (core/bundle/bundle.cpp run_op): the start runs the lines, so it is the work here
  {
    const string a(2000, 'A'), b(2600, 'B');
    go({"an import's commit (a file replaced, the old one to the trash)",
        [&] {
          fat::put("/.rytm/lfo/@007.txt", a), fat::put("/.rytm/ins/@007/k001.txt", a);
          fat::put("/Bundles/.staging/1/f0000", b), fat::put("/Bundles/.staging/1/f0001", b);
          fat::put("/Bundles/.staging/1/commit.txt", "M /.rytm/lfo/@007.txt /.rytm/trash/000001/lfo!%.txt\nM /.rytm/ins/@007 /.rytm/trash/000001/ins!%\n"
                                                    "R /Bundles/.staging/1/f0000 /.rytm/lfo/@007.txt\nR /Bundles/.staging/1/f0001 /.rytm/ins/@007/k001.txt\nEND\n");
        },
        [] { core::bundle::recover(); }, [] { core::bundle::recover(), core::fmt::sweep_boot(); },
        [&](const Tree& t) {
          auto is = [&](const char* p, const string& s) { return t.count(p) && t.at(p) == s; };
          return is("/.rytm/lfo/@007.txt", b) && is("/.rytm/ins/@007/k001.txt", b) && is("/.rytm/trash/000001/lfo!%.txt", a) && is("/.rytm/trash/000001/ins!%/k001.txt", a);
        },
        true});
  }
  // ---- a project saved over another (its trash, its copy), taken back from the trash (core/bundle/prjslot.cpp, folders too)
  auto two = [] { project("@001", '1'), project("@005", '5'), fat::put("/.rytm/prjslot.txt", "mode=slot\ntrash_next=1\n"); };
  go({"SAVE TO over a project (its folders to the trash, the copy into place)", two,
      [] { session(), event(1, 1, 5), settle(); }, [] { session(); },
      [](const Tree& t) {
        const int o = whole(t, "@005", '5'), n = whole(t, "@005", '1'), tr = whole(t, "/.rytm/trash/000001", '5', true);
        return whole(t, "@001", '1') == 1 && ((o == 1 && n == 0) || (tr == 1 && (n == 1 || (g_twice && n == 0 && o <= 0))));   // (n 0: the start was cut too, before it began the copy anew; all in the trash)
      },
      true});
  go({"a project cleared, taken back from the trash, the trash emptied later", two,
      [] { session(), event(3, 0, 5), settle(), core::prjslot::request_restore(1, "", false), settle(); },
      [] {
        session();
        if (whole(fat::tree(), "@005", '5') == 1) core::prjslot::request_empty(), settle();
      },
      [](const Tree& t) {
        return whole(t, "@001", '1') == 1 && (whole(t, "@005", '5') == 1 || whole(t, "/.rytm/trash/000001", '5', true) == 1);
      },
      true});
  // ---- a restore whose names stand at every place of the entry's folder ("projects!%" is a long name: half away it is PROJEC~1),
  // the entry removed after it, or kept for what else is in it and emptied later
  for (int n = 0; n < 32; ++n) {
    if (!getenv("ALL") && n != 0 && n != 7 && n != 8 && n != 24) continue;   // (8: the long name in two sectors)
    static char nm[80];
    snprintf(nm, sizeof nm, "a restore, %d others in the entry%s", n % 16, n < 16 ? " that stay, the trash emptied" : " once");
    go({nm, [=] {
          project("@001", '1');
          const string e = "/.rytm/trash/000001/";
          fat::put(e + "info.txt", "# x\nkey=@005\nname=FIVE\n");
          for (int i = 0; i < n % 16; ++i) fat::put(e + "F" + std::to_string(i), "f");
          static const char* const in[] = {"lfo!%.txt", "lfo!%/k001.txt", "ins!%/k001.txt", "seq!%/p000.sqp", "projects!%/samples.pool.txt"};
          for (int i = 0; i < 5; ++i) fat::put(e + in[i], string(700 + 40 * i, '5'));
          for (int i = 0; n >= 16 && i < n % 16; ++i) b_remove((e + "F" + std::to_string(i)).c_str());
          for (int i = 0; i < 3; ++i) fat::put("/.rytm/projects/s" + std::to_string(i), "s");
          fat::put("/.rytm/prjslot.txt", "mode=slot\ntrash_next=2\n");
        },
        [] { session(), core::prjslot::request_restore(1, "", false), settle(); },
        [] {
          session();
          if (whole(fat::tree(), "@005", '5') == 1) core::prjslot::request_empty(), settle();
        },
        [](const Tree& t) { return whole(t, "@001", '1') == 1 && (whole(t, "@005", '5') == 1 || whole(t, "/.rytm/trash/000001", '5', true) == 1); }, -1});
  }
  // ---- a take recovered from its journal (core/song/song.cpp), without the boot sweep before it
  for (int n = 0; n < 16; ++n) {
    if (!getenv("ALL") && (n < 6 || n > 9) && n != 0) continue;
    static char nm[80];
    static string want, journal;
    const string at = "/.rytm/songs/@001/take-070.json";
    snprintf(nm, sizeof nm, "a song take recovered, %d others in the folder", n);
    auto visit = [] {
      core::cardq::reset(), core::song::reset();
      for (int i = 0; i < 400; ++i) {
        snprintf(core::project, sizeof core::project, "%s", i < 8 ? "@009" : "@001");
        core::host_fake_time(true, g_t += 20000), core::song::tick(core::now_ms()), core::song::idle();
      }
    };
    go({nm, [=] {
          core::song::Take x;
          core::song::Buf b;
          core::song::JsonGen g;
          x.clear(), strcpy(x.project, "@001"), strcpy(x.name, "take-070");
          g.begin(&x, true);
          while (g.next(b)) {}
          journal.assign((const char*)b.p, (size_t)b.n), journal += "{\"end\":100}\n";
          x.free(), b.free();
          for (int i = 0; i < n; ++i) fat::put("/.rytm/songs/@001/F" + std::to_string(i), "f");
          fat::put(at + "l", journal), want.clear();
        },
        visit, visit,
        [=](const Tree& t) {
          if (want.empty() && t.count(at)) want = t.at(at);
          return t.count(at) ? t.at(at) == want : t.count(at + "l") && t.at(at + "l") == journal;
        },
        -1});
  }
  // ---- the web update made permanent (update.cpp): the kernel, the one before it, the state
  {
    static const fsweb::Backend b = backend();
    static upd::Env e = {};
    e.b = &b, e.board = 4, e.version = "2", e.commit = "bb", e.enabled = true, e.uptime_s = 1000;
    const string k1(40000, '1'), k2(41000, '2'), k0(39000, '0');
    static char nm[96];
    for (int n = 3; n < 19; n += 5)
    go({(snprintf(nm, sizeof nm, "the web update's commit (the kernel files at the root, after %d others)", n), nm),
        [&, n] {
          for (int i = 0; i < n; ++i) fat::put("/F" + std::to_string(i), "dtb");
          fat::put("/engine.img", k1), fat::put("/engine.img.prev", k0), fat::put("/engine-try.img", k2);
          fat::put("/.rytm/update/state.txt", "state=trying\nkind=update\ntv=2\ntc=bb\nfv=1\nfc=aa\nweb=0\nws=0\nmsg=\n");
        },
        [&] { e.trial = true, upd::boot(e), upd::commit(e); },
        [&] {
          // (the firmware starts the kernel that has the name; none: the documented window of web-update.md)
          e.trial = false;
          const bool old = fat::get("/engine.img") == k1;
          e.version = old ? "1" : "2", e.commit = old ? "aa" : "bb";
          upd::boot(e);
          e.version = "2", e.commit = "bb";
          g_ok = !f_there("/engine.img") || !f_there("/engine.img.prev") || Raw::cluster("/engine.img") != Raw::cluster("/engine.img.prev");   // (a .prev that is the kernel: whoever deletes it takes the kernel)
        },
        [&](const Tree& t) {
          auto at = [&](const char* p) { return t.count(p) ? t.at(p) : string(); };
          if (!g_ok) return false;
          if (at("/engine.img") == k1) return true;
          if (at("/engine.img") == k2) return at("/engine.img.prev") == k1;
          return at("/engine.img").empty() && at("/engine.img.prev") == k1;   // (the window: the card needs a computer, nothing is lost)
        },
        -1});
  }
  // ---- its web app: www-next.new in place, the one before kept; and back (www-next and www-next.prev change places)
  for (int back = 0; back < 2; ++back) {
    static const fsweb::Backend b = backend();
    static upd::Env e = {};
    e.b = &b, e.board = 4, e.version = "2", e.commit = "bb", e.enabled = true, e.uptime_s = 1000, e.trial = false;
    static const string a1(3000, 'a'), a2(3500, 'b'), a0(2500, 'c');
    auto app = [](const char* at, const string& x) { fat::put(string("/.rytm/") + at + "/index.html", x), fat::put(string("/.rytm/") + at + "/assets/app.js", x); };
    go({back ? "the web app before it back" : "the update's web app in place",
        [=] {
          for (int i = 0; i < 13; ++i) fat::put("/.rytm/s" + std::to_string(i), "s");
          app("www-next", a1), app("www-next.prev", back ? a2 : a0);
          if (!back) app("www-next.new", a2);
          fat::put("/engine.img", "k"), fat::put("/.rytm/update/state.txt", string("state=committing\nkind=") + (back ? "previous" : "update") + "\ntv=2\ntc=bb\nfv=1\nfc=aa\nweb=1\nws=" + (back ? "0" : "1") + "\nmsg=\n");
        },
        [] { upd::boot(e); }, [] { upd::boot(e); },
        [](const Tree& t) {
          auto is = [&](const char* at, const string& x) {
            const string p = string("/.rytm/") + at;
            return t.count(p + "/index.html") && t.at(p + "/index.html") == x && t.count(p + "/assets/app.js") && t.at(p + "/assets/app.js") == x;
          };
          return is("www-next", a2) && is("www-next.prev", a1);
        },
        true});
  }
  // ---- wifi.txt, pair.txt: .part, .prev
  {
    const string w = "/.rytm/wifi.txt", o(900, 'w');
    go({"wifi.txt",
        [&] {
          fat::put(w, "on=1\nssid=OLD\n");
          for (int i = 0; i < 10; ++i) fat::put("/.rytm/s" + std::to_string(i), "s");   // (so that the names stand across two sectors)
        },
        [&] {
          wificonf::Conf c;
          wificonf::defaults(&c);
          wificonf::save(kWifiFs, w.c_str(), &c, true);
        },
        [&] {
          // (the user sets it again, twice, other files saved between)
          wificonf::Conf c;
          wificonf::defaults(&c);
          wificonf::recover(kWifiFs, w.c_str()), g_ok = f_there(w.c_str());
          for (int i = 0; i < 2; ++i) {
            g_ok = wificonf::save(kWifiFs, w.c_str(), &c, true) && g_ok;
            FATFS* fs;
            DWORD n;
            if (f_getfree("SD:", &n, &fs) == FR_OK) fs->last_clst = 2;   // (the free clusters from the first one, as when the card has been gone round)
            b_mkdir("/Samples"), b_write(i ? "/Samples/m.wav" : "/Samples/n.wav", 0, string(100000, 'y').data(), 100000, true);
          }
        },
        [&](const Tree& t) { return (g_ok || !t.count("/Samples/m.wav")) && t.count(w) && t.at(w).size() > 5; }, -1});
  }
  // ---- an upload in the file browser over a file, the .part left by a cut deleted by the user; a folder renamed there
  {
    static const fsweb::Backend b = backend();
    const string p = "/Samples/long name of a kick drum.wav", o(5000, 'o'), n(3000, 'n');
    go({"an upload over a file, its leftover .part deleted by hand",
        [&] {
          for (int i = 0; i < 9; ++i) fat::put("/Samples/s" + std::to_string(i), "s");
          fat::put(p, o);
        },
        [&] {
          uint32_t crc = fsweb::crc32(0, (const uint8_t*)n.data(), (uint32_t)n.size());
          fsweb::Result r;
          fsweb::put(b, p.c_str(), 0, n.size(), crc, (const uint8_t*)n.data(), (uint32_t)n.size(), &r);
        },
        [&] {
          if (!f_there(p.c_str())) return;
          for (auto& x : fat::tree("/Samples"))   // (half removed it has only its short name left: LONGNA~1.PAR)
            if (x.first.size() > 5 && (x.first.substr(x.first.size() - 5) == ".part" || x.first.substr(x.first.size() - 4) == ".PAR")) by_hand(x.first);
        },
        [&](const Tree& t) {   // (between the old one's removal and the rename only the .part is there: whole)
          return t.count(p) ? t.at(p) == o || t.at(p) == n : t.count(p + ".part") && t.at(p + ".part") == n;
        },
        true, 1});   // (1: only the short name LONGNA~1.PAR is left of the .part, what it is part of cannot be told)
    const string s(4000, 's');
    go({"a folder renamed, its second name deleted by hand",
        [&] {
          fat::put("/Samples/A folder of samples/one.wav", s), fat::put("/Samples/A folder of samples/two.wav", s), fat::put("/Samples/pad.wav", "p");
          for (int i = 0; i < 9; ++i) fat::put("/Samples/another long name " + std::to_string(i) + ".wav", "s");
          b_mkdir("/Bundles");
        },
        [] { b_rename("/Samples/A folder of samples", "/Bundles/The new name"); },
        [] {
          if (f_there("/Bundles/The new name") && f_there("/Samples/A folder of samples")) rmtree("/Samples/A folder of samples");
        },
        [&](const Tree& t) {
          for (const char* d : {"/Samples/A folder of samples", "/Bundles/The new name"})
            if (t.count(string(d) + "/one.wav") && t.at(string(d) + "/one.wav") == s && t.count(string(d) + "/two.wav") && t.at(string(d) + "/two.wav") == s) return true;
          return false;
        },
        true, 2});   // (nothing knows which two names a user's rename had)
  }
  replay();
  damaged();
  printf("test_rename_cut OK (%d second names taken away, %d starts cut)\n", fat::dropped(), g_again);
  return 0;
}
