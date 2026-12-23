// core/tests/test_bank_edit.cpp - the Rytm's BANK menu (BANK + trig + RECORD / STOP / PLAY: copy, paste, clear of the held
// trigs' patterns; the Rytm stays on its own pattern and sends no 2D 02): each 2D 0A is applied to the stored data of the
// pattern it names, the current pattern, its undo and its unsaved edits stay as they are. And the CLEAR of the Rytm
// firmwares up to 0.6.0, which name the CURRENT pattern for a BANK + PLAY of another one: ignored, not followed. The
// messages are the ones measured in rytm-emu on 0.6.0 (OS 1.74): FUNC + PLAY = op 4 (ok 0, kind 1) then op 3, again =
// op 4 (ok 1) alone; the BANK menu = op 1 / 2 / 3 alone, and no undo of it afterwards (op 4 says ok 0).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "bundle/bundle.h"
#include "bundle/prjslot.h"
#include "bundle/rename.h"
#include "core_port.h"
#include "engine.h"
#include "fmt/fmt.h"
#include "hooks.h"
#include "inst.h"
#include "machines.h"
#include "msamp/cardq.h"
#include "pool/pool.h"
#include "project_key.h"
#include "seq/seq.h"
#include "ui/remote.h"
#include "voices.h"

using namespace core;
using namespace core::ui;

static uint64_t g_us = 1000000;
static uint32_t g_ms = 10000;
struct Out {
  int64_t frame;   // seq::frames() when it went
  std::vector<uint8_t> m;
};
static std::vector<Out> g_out;
static void out(const uint8_t* m, int n) { g_out.push_back({(int64_t)seq::frames(), std::vector<uint8_t>(m, m + n)}); }
static std::vector<uint8_t> msg(uint8_t cmd, std::vector<uint8_t> body) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, cmd, 1};
  m.insert(m.end(), body.begin(), body.end());
  m.push_back(0xF7);
  return m;
}
static void from_rytm(std::vector<uint8_t> body, uint8_t cmd) {
  auto m = msg(cmd, body);
  engine_sysex(m.data(), (int)m.size());
}
static void report(int vb) {   // the voice's 03 (its machine), P1..P16 at 64
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, 0x03, (uint8_t)vb};
  for (int k = 0; k < 16; ++k) m.push_back(64), m.push_back(0);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static void tick() {
  g_ms += 60;
  g_us += 60000;
  host_fake_time(true, g_us);
  remote_tick(g_ms);
  seq::tick(now_ms());
}
static void loaded() {
  for (int i = 0; i < 200000 && project_loading(); ++i) idle_save();
  CHECK(!project_loading());
}
static void hello(int up20 = 2) {   // the Rytm's 35: its uptime (1/20 s), caps 1
  from_rytm({(uint8_t)(up20 >> 7 & 0x7F), (uint8_t)(up20 & 0x7F), 1}, 0x35);
}
constexpr int CH = 8;
static void snapshot(int ch_machine) {   // 33 for all 12 tracks: CH on ch_machine, the others Rytm machines
  std::vector<uint8_t> b = {0, 12};
  for (int t = 0; t < 12; ++t)
    b.push_back(t == CH ? 41 : 0), b.push_back(t == CH ? (uint8_t)(ch_machine | remote_track_voice(t)) : 0x7F);
  from_rytm(b, 0x33);
}

static std::string cmd(const char* c) {
  char b[900];
  CHECK(seq::command(c, b, sizeof b));
  return b;
}

// ---- the Rytm side simulated (test_polypat 7's): its ticks stamped with their block, arriving kDelay later; it ticks
// every track the last 2E names once that 2E has reached it. Its frame = the host's - g_roff.
struct Msg {
  int64_t at;
  std::vector<uint8_t> m;
};
static std::vector<Msg> g_wire;
static std::vector<uint8_t> blk4(int64_t frame) {
  uint32_t b = (uint32_t)(frame / 32) & ((1u << 28) - 1);
  return {(uint8_t)(b >> 21 & 0x7F), (uint8_t)(b >> 14 & 0x7F), (uint8_t)(b >> 7 & 0x7F), (uint8_t)(b & 0x7F)};
}
static int g_rytm_mask = 0;
static int64_t g_t0 = 0, g_next = 0, g_roff = 0;
static bool g_rytm_on = true;
static const double kPer = 6000;   // 120 BPM
static const int kDelay = 700;
struct Fired {
  int64_t h;
  int voice, note;
};
static std::vector<Fired> g_fired;
static void run_until(int64_t until) {
  while ((int64_t)seq::frames() < until) {
    int64_t h = (int64_t)seq::frames();
    for (auto& o : g_out)
      if (o.m.size() >= 10 && o.m[4] == 0x2E && o.frame + 48 <= h && o.frame + 48 > h - kBlock) {
        int m = o.m[6] | o.m[7] << 7;
        if (o.m.size() >= 12) m |= o.m[9] | o.m[10] << 7;
        g_rytm_mask = m;
      }
    for (;;) {
      int64_t tf = g_t0 + (int64_t)llround((double)g_next * kPer);
      if (!g_rytm_on || tf + g_roff > h + 2) break;
      std::vector<uint8_t> b = blk4(tf);
      std::vector<uint8_t> tr;
      for (int r = 0; r < 12; ++r)
        if (g_rytm_mask >> r & 1) tr.insert(tr.end(), {(uint8_t)r, (uint8_t)(g_next % 16), 16, 2});
      if (!tr.empty()) {
        b.push_back((uint8_t)(tr.size() / 4));
        b.insert(b.end(), tr.begin(), tr.end());
        g_wire.push_back({tf + g_roff + kDelay, msg(0x2C, b)});
      }
      ++g_next;
    }
    for (size_t i = 0; i < g_wire.size();) {
      if (g_wire[i].at <= h) {
        engine_sysex(g_wire[i].m.data(), (int)g_wire[i].m.size());
        g_wire.erase(g_wire.begin() + (long)i);
      } else {
        ++i;
      }
    }
    int64_t f[512], f2[512];
    uint8_t on[512], vo[512], no[512], on2[512], vo2[512], no2[512];
    int n = seq::pending(f, on, vo, no, 512);
    seq::pre_block();
    int n2 = seq::pending(f2, on2, vo2, no2, 512);
    for (int i = 0; i < n; ++i) {   // the ons that went
      if (!on[i]) continue;
      bool still = false;
      for (int j = 0; j < n2 && !still; ++j) still = on2[j] && f2[j] == f[i] && no2[j] == no[i];
      if (!still) g_fired.push_back({h, vo[i], no[i]});
    }
    g_us += 250;
    host_fake_time(true, g_us);
    seq::tick(now_ms());
  }
}
static void transport(int s) {   // the Rytm's 2D 01 now
  auto b = blk4((int64_t)seq::frames() - g_roff);
  b.insert(b.begin(), (uint8_t)s);
  b.insert(b.begin(), seq::kTransport);
  from_rytm(b, 0x2D);
}
// PLAY for 2 bars from the next 4800 frames: CH's notes (steps 1, 5, 9, 13: 60 64 68 72) each on its step, none late
// (the first step's tick comes with PLAY: that note may be missed, as before the restart - 7 or 8)
static void go(int p) {   // the Rytm on pattern p (stopped: a change without a switch), loaded
  from_rytm({seq::kPattern, (uint8_t)p, 0x7F}, 0x2D);
  while (seq::idle()) {}
  tick();
}
static void settle() {   // the debounced saves written (into the store and the card queue)
  for (int i = 0; i < 30; ++i) tick(), seq::idle();
  for (int i = 0; i < 1000 && fmt::post_busy(); ++i) fmt::post_step();
}
static const uint8_t kProj[] = {0xF0, 0x7D, 0x52, 0x54, 0x10, 'B', 'A', 'N', 'K', 0xF7};

static int g_bad = 0;
static void want(bool ok, const char* what) {
  printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
  g_bad += !ok;
}
// 2D 0A as the Rytm sends the pattern ops (track 7F, src 0)
static void edit(int op, int p, int ok = 1, int arg = 0) {
  from_rytm({0x0A, (uint8_t)op, (uint8_t)p, 0x7F, (uint8_t)ok, 0, (uint8_t)arg, 0, 0}, 0x2D);
}
enum { kClr = 1, kPst = 2 };   // op 4's kinds
static void func_play(int p) { edit(seq::kPUndo, p, 0, kClr), edit(seq::kPClear, p); }
static std::string g_card;
static const char* g_proj = "BANK";   // whose files bytes_of / saved read
static std::string file_of(int p) {
  char pk[64], b[40];
  project_key(g_proj, pk, sizeof pk);
  snprintf(b, sizeof b, "/p%03d.sqp", p);
  return g_card + "/.rytm/seq/" + pk + b;
}
static std::vector<uint8_t> bytes_of(int p) {
  std::vector<uint8_t> b(65536);
  FILE* f = fopen(file_of(p).c_str(), "rb");
  b.resize(f ? fread(b.data(), 1, b.size(), f) : 0);
  if (f) fclose(f);
  return b;
}
static int first_pitch(const seq::Pattern& p) {   // the pitch of CH's step 1 (-1: no note there)
  for (const seq::Track& t : p.t)
    if (t.rytm == CH && t.step[0].n) return t.step[0].note[0].pitch;
  return -1;
}
static int saved(int p) {   // the same of the pattern's file on the card (-1 also: no file, or an empty one)
  static seq::Pattern x;
  std::vector<uint8_t> b = bytes_of(p);
  return !b.empty() && seq::unpack(x, p, b.data(), (int)b.size()) ? first_pitch(x) : -1;
}
static int now_pitch() { return first_pitch(seq::edit_pattern()); }
static int now_pat() { return seq::pattern_now(); }
static void put_note(int pitch) {   // CH a poly track of the current pattern, one note on step 1
  cmd("seq=track:9:on");
  seq::Track* t = seq::edit_track(CH, true);
  CHECK(t);
  seq::clear_steps(*t, 0, seq::kMaxSteps);
  seq::add_note(t->step[0], {(uint8_t)pitch, 100, 48, 0, 0});
  seq::touched();
}
static void fill(int p, int pitch) { go(p), put_note(pitch), settle(); }
static int g_logged = 0;
static void sink(const char* s, int) { g_logged += strstr(s, "CLEAR PATTERN") && strstr(s, "ignored") ? 1 : 0; }

// 10 <name>: the Rytm's project
static void name_project(const char* n) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, 0x10};
  for (; *n; ++n) m.push_back((uint8_t)*n);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static void slot_active(int slot, const char* n) {   // 4B 01 00: the Rytm's ACTIVE
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, 0x4B, 0x01, 0x00, 0, (uint8_t)slot};
  for (; *n; ++n) m.push_back((uint8_t)*n);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static void passes(int n) {   // the control loop's
  for (int i = 0; i < n; ++i) {
    g_us += 2000;
    host_fake_time(true, g_us);
    seq::tick(now_ms());
    idle_save();
  }
}
// every op of the Rytm on pattern p, track CH, and the Pi's own edits: none may change the project loaded here
static void every_edit(int p) {
  for (int op : {seq::kPClear, seq::kPPaste, seq::kTClear, seq::kTPaste, seq::kGClear, seq::kGPaste, seq::kPReload, seq::kTReload}) {
    const int tr = op == seq::kPClear || op == seq::kPPaste || op == seq::kPReload ? 0x7F : CH;
    from_rytm({0x0A, (uint8_t)op, (uint8_t)p, (uint8_t)tr, 1, 0, 1, 0, 0}, 0x2D);
  }
  from_rytm({0x0A, seq::kRClear, (uint8_t)p, CH, 1, 1, 1, 0, 0}, 0x2D);
  func_play(p), edit(seq::kPUndo, p, 1, kClr);
}
static bool says(const char* t) { const char* m = seq::view().msg; return m && !strcmp(m, t); }
static void own_edit() {   // the touchscreen's, the console's
  seq::Track* t = seq::edit_track(CH, true);
  if (t) seq::add_note(t->step[0], {99, 100, 48, 0, 0}), seq::clear_steps(*t, 0, 1), seq::touched();
  cmd("seq=step:9:2:98");
}
// a start on a card keyed by slot, the Rytm on the same project (its name sent as 10 before its hello), then a USB replug:
// nothing refused
static int same_project(const char* card) {
  g_card = card;
  host_set_card(card);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = out;
  CHECK(!strcmp(project, "@005"));
  for (int i = 0; i < 20000 && project_loading(); ++i) passes(1);
  g_proj = "@005";
  uint32_t r0 = seq::stats().loading_refused;
  auto both = [&](int pitch) {
    passes(2);
    put_note(pitch), edit(seq::kPPaste, 30);
    passes(2);
    return now_pitch() == pitch && seq::stats().loading_refused == r0;
  };
  auto rytm_up = [&](int pitch, const char* name) {
    name_project(name);
    want(both(pitch), "its name, before the hello");
    engine_sysex((const uint8_t[]){0xF0, 0x7D, 0x52, 0x54, 0x35, 0x01, 0x00, 0x05, 7, 0xF7}, 10);
    want(both(pitch + 1), "its hello");
    name_project("FIVE"), slot_active(5, "FIVE");
    want(both(pitch + 2), "its ACTIVE");
    from_rytm({seq::kPattern, 0, 0x7F}, 0x2D);
    want(both(pitch + 3), "its pattern");
  };
  rytm_up(40, "FIVE 03"), rytm_up(50, "FIVE");   // (the first with a stale tail)
  settle();
  want(saved(0) == 53 && !strcmp(project, "@005"), "the last edit saved");
  return g_bad;
}
// the Pi restarted on that card: BANK + T + STOP with the copy made before
static int after_restart(const char* card) {
  g_card = card;
  host_set_card(card);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = out;
  engine_sysex(kProj, sizeof kProj);
  loaded();
  hello();
  go(0);
  edit(seq::kPPaste, 20);
  settle();
  return now_pat() == 0 && saved(20) == 62 ? 0 : 1;
}

int main(int argc, char** argv) {
  if (argc == 3 && !strcmp(argv[1], "restart")) return after_restart(argv[2]);
  if (argc == 3 && !strcmp(argv[1], "same")) return same_project(argv[2]);
  char tmpl[] = "/tmp/core_bankedit_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = out;
  hello();
  from_rytm({seq::kTransport, 0, 0, 0, 0, 0}, 0x2D);
  from_rytm({seq::kPattern, 0, 0x7F}, 0x2D);
  engine_sysex(kProj, sizeof kProj);
  loaded();
  snapshot(kJuno);
  report(kJuno | remote_track_voice(CH));
  tick();
  for (int p = 0; p < 4; ++p) fill(p, 60 + p);   // A01 C4, A02 C#4, A03 D4, A04 D#4
  go(0);
  CHECK(now_pitch() == 60 && saved(0) == 60 && saved(1) == 61 && saved(2) == 62 && saved(3) == 63);

  printf("1. a Rytm up to 0.6.0: BANK + T2 + PLAY on A01 says CLEAR A01, without FUNC + PLAY's undo check\n");
  {
    host_set_log_sink(sink);
    edit(seq::kPClear, 0);
    want(now_pitch() == 60, "A01's poly track kept");
    want(g_logged == 1, "said in the log");
    edit(seq::kPUndo, 0, 1, kClr), edit(seq::kPClear, 0);      // a check that undid is no clear's
    want(now_pitch() == 60, "kept after a check that undid");
    edit(seq::kPUndo, 0, 0, kPst), edit(seq::kPClear, 0);      // a paste's
    want(now_pitch() == 60, "kept after a paste's check");
    edit(seq::kPUndo, 0, 0, kClr), edit(seq::kPCopy, 0), edit(seq::kPClear, 0);   // not the message before it
    want(now_pitch() == 60, "kept when the check is not the message before it");
    edit(seq::kPUndo, 0, 0, kClr), tick(), g_us += 2000000, tick(), edit(seq::kPClear, 0);
    want(now_pitch() == 60, "kept when the check is seconds old");
    edit(seq::kPUndo, 1, 0, kClr), edit(seq::kPClear, 0);      // another pattern's
    want(now_pitch() == 60, "kept after another pattern's check");
    edit(seq::kPUndo, 0, 0, kClr), hello(), edit(seq::kPClear, 0);
    want(now_pitch() == 60, "kept when the link came up anew since the check");
    from_rytm({seq::kPattern, 0, 0x7F}, 0x2D);
    host_set_log_sink(nullptr);
    settle();
    want(saved(0) == 60, "A01's file kept");
    func_play(0);
    want(now_pitch() == -1, "FUNC + PLAY clears");
    edit(seq::kPUndo, 0, 1, kClr);
    want(now_pitch() == 60, "FUNC + PLAY again: undone");
    func_play(0);
    want(now_pitch() == -1, "FUNC + PLAY a third time clears again");
    edit(seq::kPUndo, 0, 1, kClr);
    settle();
  }
  printf("2. a Rytm that names the cleared pattern (op 3 with arg 1)\n");
  {
    edit(seq::kPClear, 1, 1, 1);
    want(now_pat() == 0 && now_pitch() == 60, "BANK + T2 + PLAY on A01: still on A01, A01 as it was");
    settle();
    want(saved(1) == -1 && saved(0) == 60, "A02's file cleared, A01's kept");
    go(1);
    want(now_pitch() == -1, "A02 comes up empty");
    fill(1, 61), go(0);
    edit(seq::kPClear, 0, 1, 1);
    want(now_pat() == 0 && now_pitch() == -1, "BANK + T1 + PLAY on A01 itself clears it");
    fill(0, 60);
    edit(seq::kPClear, 1, 0, 1);
    settle();
    want(now_pat() == 0 && saved(1) == 61, "a clear the Rytm refused (ok 0): nothing");
  }
  printf("3. BANK copy of A03 and pastes on nine patterns, an unsaved edit and an undo on A01 kept\n");
  {
    go(0);
    func_play(0);                       // A01's undo: C4 ...
    put_note(72);                       // ... and an unsaved edit
    uint32_t ed = seq::stats().edits;
    edit(seq::kPCopy, 2);
    want(now_pat() == 0 && now_pitch() == 72, "the copy leaves A01 current");
    for (int p = 4; p < 13; ++p) edit(seq::kPPaste, p);
    want(now_pat() == 0 && now_pitch() == 72, "the pastes leave A01 current");
    want(seq::unsaved() && seq::stats().edits == ed && saved(0) == 60, "A01's edit still unsaved, no edit counted");
    edit(seq::kPUndo, 0, 1, kClr);
    want(now_pat() == 0 && now_pitch() == 60, "A01's undo still A01's");
    settle();
    int n = 0;
    for (int p = 4; p < 13; ++p) n += saved(p) == 62;
    want(n == 9, "all nine targets hold A03's track");
    want(saved(0) == 60 && saved(1) == 61 && saved(2) == 62 && saved(3) == 63, "A01..A04 as they were");
    go(12);
    want(now_pitch() == 62 && seq::owns_track(CH), "A13 comes up with it, a poly track");
  }
  printf("4. the named pattern left a moment ago, its edit not saved yet\n");
  {
    go(1), put_note(80);
    from_rytm({seq::kPattern, 0, 0x7F}, 0x2D);
    seq::idle();                        // A01 installed, A02 waits for its save
    want(now_pat() == 0 && saved(1) == 61, "(A02's edit is not on the card)");
    edit(seq::kPCopy, 1);               // copied with that edit
    edit(seq::kPClear, 1, 1, 1);        // and cleared
    edit(seq::kPPaste, 3);
    settle();
    want(now_pat() == 0 && saved(3) == 80, "the copy has the unsaved edit");
    want(saved(1) == -1, "the clear is what is saved");
    fill(1, 61), fill(3, 63), go(0);
  }
  printf("5. playing A01, A02 queued and prefetched: a paste on it, then the switch\n");
  {
    g_roff = (int64_t)seq::frames();
    g_t0 = 4800, g_next = 0;
    run_until(g_t0 + g_roff - 100);
    transport(seq::kPlay);
    run_until(g_t0 + g_roff + (int64_t)(kPer * 3.5));
    from_rytm({seq::kPattern, 0, 1}, 0x2D);
    while (seq::idle()) {}
    uint32_t pre = seq::stats().prefetched;
    edit(seq::kPCopy, 2), edit(seq::kPPaste, 1);
    want(now_pat() == 0 && seq::queued_now() == 1 && seq::transport_now() == seq::kPlay, "A01 plays on, A02 still queued");
    g_fired.clear();
    run_until(g_t0 + g_roff + (int64_t)(kPer * 16));
    auto b = blk4(g_t0 + (int64_t)(kPer * 16));
    b.insert(b.begin(), {seq::kSwitch, 0, 1});
    from_rytm(b, 0x2D);
    g_fired.clear();
    run_until(g_t0 + g_roff + (int64_t)(kPer * 18));
    bool got = false, old = false;
    for (const Fired& f : g_fired) got |= f.note == 62, old |= f.note == 61;
    want(now_pat() == 1 && seq::stats().prefetched == pre + 1 && now_pitch() == 62, "the prefetched A02 is the pasted one");
    want(got && !old, "and plays it");
    transport(seq::kStop);
    g_rytm_on = false;
    run_until((int64_t)seq::frames() + 4800);
    fill(1, 61), go(0);
  }
  printf("6. while the project loads\n");
  {
    edit(seq::kPCopy, 0);               // the clipboard: A01
    project_fill_begin();
    uint32_t r0 = seq::stats().loading_refused;
    edit(seq::kPPaste, 1), edit(seq::kPClear, 3, 1, 1);
    want(now_pat() == 0 && now_pitch() == 60 && seq::stats().loading_refused == r0 + 2, "a paste and a clear refused");
    edit(seq::kPCopy, 2);
    want(now_pat() == 0, "a copy leaves A01 current");
    loaded();
    settle();
    want(now_pat() == 0 && now_pitch() == 60 && saved(1) == 61 && saved(3) == 63, "nothing changed by the load's end");
    edit(seq::kPPaste, 4);
    settle();
    want(saved(4) == 62, "the copy taken once it was loaded");
  }
  printf("7. a pattern whose file is damaged\n");
  {
    edit(seq::kPCopy, 2);
    FILE* f = fopen(file_of(9).c_str(), "wb");
    CHECK(f);
    fputs("SQP1 not a pattern, damaged", f);
    fclose(f);
    project_fill_begin();
    loaded();
    auto was = bytes_of(9);
    edit(seq::kPPaste, 9), edit(seq::kPClear, 9, 1, 1), edit(seq::kPCopy, 9);
    settle();
    want(now_pat() == 0 && bytes_of(9) == was, "its file is not written over");
    edit(seq::kPPaste, 4);
    settle();
    want(saved(4) == 62, "a copy of it leaves the clipboard");
  }
  printf("8. undo: an edit of another pattern has none (the Rytm has none), and ends the older one of that pattern\n");
  {
    fill(0, 60);
    func_play(0);                       // A01's undo: C4
    fill(0, 65), go(1);
    edit(seq::kPClear, 0, 1, 1);
    go(0);
    edit(seq::kPUndo, 0, 1, kClr);
    want(now_pitch() == -1, "A01's undo from before the BANK clear puts nothing back");
    fill(0, 60);
  }
  printf("9. FUNC + PLAY in the step before a switch: the Rytm is on A02 already, 2D 02 / 03 come after\n");
  {
    func_play(1);
    want(now_pat() == 0 && now_pitch() == 60, "A01 plays its last step");
    go(1);
    want(now_pitch() == -1, "A02 cleared");
    edit(seq::kPUndo, 1, 1, kClr);
    want(now_pitch() == 61, "FUNC + PLAY again on A02: undone");
    from_rytm({seq::kPattern, 0, 0x7F}, 0x2D);
    edit(seq::kPCopy, 0), edit(seq::kPPaste, 0);   // the pattern just said, not installed yet: the current one
    want(now_pat() == 0 && now_pitch() == 60, "an edit of the pattern 2D 02 just named makes it current");
  }
  printf("10. the clipboard on the card; a paste after a restart\n");
  {
    edit(seq::kPCopy, 2);
    settle();
    std::string c = std::string("'") + argv[0] + "' restart '" + g_card + "' > /dev/null 2>&1";
    want(system(c.c_str()) == 0, "BANK copy of A03, the Pi restarted, BANK paste on B05");
  }
  printf("11. a burst of 24 pastes: one target a pass, packed once\n");
  {
    for (int p = 30; p < 54; ++p) edit(seq::kPPaste, p);
    edit(seq::kPCopy, 3);                              // a newer copy: the pastes before it keep theirs
    edit(seq::kPPaste, 40), edit(seq::kPClear, 41, 1, 1);   // a target again: the newer edit
    uint32_t n0 = seq::stats().saves, most = 0;
    int n = 0;
    while (seq::unsaved() && n < 200) {
      uint32_t a = seq::stats().saves;
      seq::idle(), ++n;
      if (seq::stats().saves - a > most) most = seq::stats().saves - a;
    }
    want(most == 1 && seq::stats().saves == n0 + 24, "24 saves, never two in a pass");
    settle();
    int ok = 0;
    for (int p = 30; p < 54; ++p) ok += saved(p) == (p == 40 ? 63 : p == 41 ? -1 : 62);
    want(ok == 24, "each target its own newest edit, the clipboard of its time");
    edit(seq::kPPaste, 60);
    edit(seq::kPCopy, 60);                             // read back before it is written
    edit(seq::kPPaste, 61);
    settle();
    want(saved(61) == 63, "a copy of a waiting target has its paste");
    edit(seq::kPPaste, 62), go(62);
    want(now_pitch() == 63, "a waiting target gone to shows it");
    put_note(77);
    go(0), settle();
    want(saved(62) == 77, "and its later edit is the one saved");
    edit(seq::kPPaste, 64);
    from_rytm({seq::kPattern, 0, 64}, 0x2D);
    seq::idle();                                       // (the prefetch goes first)
    go(64);
    want(now_pitch() == 63, "a waiting target prefetched and gone to shows it");
    go(0), settle();
    edit(seq::kPPaste, 65);
    idle_flush(true);                                  // the power-off
    for (int i = 0; i < 200 && !idle_settled(); ++i) idle_save();
    idle_flush(false);
    want(saved(65) == 63, "a power-off writes what waits");
  }
  printf("12. the queued pattern edited after its first steps were planned\n");
  {
    fill(1, 61), go(0);
    edit(seq::kPCopy, 2);
    g_rytm_on = true;
    g_t0 = (int64_t)seq::frames() - g_roff + 4800, g_next = 0;   // (the Rytm's clock runs on)
    run_until(g_t0 + g_roff - 100);
    transport(seq::kPlay);
    from_rytm({seq::kScale, 0x7F, 16, 0, 2, 0, 16, 0}, 0x2D);
    run_until(g_t0 + g_roff + (int64_t)(kPer * 3.5));
    from_rytm({seq::kPattern, 0, 1}, 0x2D);
    while (seq::idle()) {}
    auto planned = [](int note) {
      int64_t f[512];
      uint8_t on[512], vo[512], no[512];
      int n = seq::pending(f, on, vo, no, 512), k = 0;
      for (int i = 0; i < n; ++i) k += on[i] && no[i] == note;
      return k;
    };
    while (!planned(61) && (int64_t)seq::frames() < g_t0 + g_roff + (int64_t)(kPer * 17)) run_until((int64_t)seq::frames() + 16);
    want(planned(61) == 1, "(A02's step 1 is planned from the prediction)");
    g_fired.clear();
    uint32_t ok0 = seq::stats().predict_ok;
    edit(seq::kPPaste, 1);
    run_until((int64_t)seq::frames() + 16);
    want(planned(61) == 0 && planned(62) == 1, "the paste replaces the planned note");
    run_until(g_t0 + g_roff + (int64_t)(kPer * 16) + kDelay);
    auto b = blk4(g_t0 + (int64_t)(kPer * 16));
    b.insert(b.begin(), {seq::kSwitch, 0, 1});
    from_rytm(b, 0x2D);
    run_until(g_t0 + g_roff + (int64_t)(kPer * 18));
    int n62 = 0, n61 = 0;
    for (const Fired& f : g_fired) n62 += f.note == 62, n61 += f.note == 61;
    want(n62 == 1 && n61 == 0 && seq::stats().predict_ok == ok0 + 1, "it sounds once, at the predicted switch");
    transport(seq::kStop);
    g_rytm_on = false;
    run_until((int64_t)seq::frames() + 4800);
    fill(1, 61), go(0);
  }
  printf("12b. a bundle export of the project with pastes waiting\n");
  {
    bundle::Env env = {};
    env.rules = [](bundle::IoRule* r) { *r = {65536, 65536, 0, ""}; };
    env.current = [](char* o, int cap) { snprintf(o, cap, "%s", project); };
    bundle::set_env(env);
    go(0), edit(seq::kPCopy, 3), settle();
    edit(seq::kPPaste, 70), edit(seq::kPPaste, 71);
    CHECK(bundle::start_export("BANK", bundle::kToCard, bundle::ExportOpts()));
    for (int i = 0; i < 200; ++i) bundle::step();
    want(bundle::status().phase == bundle::kFlush && saved(71) == -1, "it waits for them");
    for (int i = 0; i < 100000 && bundle::busy() && bundle::status().phase != bundle::kDone; ++i) passes(1), bundle::step();
    want(bundle::status().phase == bundle::kDone && saved(71) == 63, "then goes on");
    std::string z = "/Bundles/";
    std::string c = "unzip -l '" + g_card + z + bundle::bundle_name() + "' | grep -q p071.sqp";
    want(system(c.c_str()) == 0, "the bundle has them");
    bundle::finish();
  }
  auto kept = [] {   // BANK's files, whatever came
    g_proj = "BANK";
    return saved(0) == 60 && saved(1) == 61 && saved(2) == 62 && saved(3) == 63;
  };
  printf("13. another project loads: edits on the Rytm are that project's\n");
  {
    settle();
    CHECK(kept());
    name_project("NEXT");
    CHECK(rename::state() == rename::kAsk);
    rename::answer(false);
    CHECK(project_loading());
    seq::tick(now_ms());
    uint32_t r0 = seq::stats().loading_refused;
    every_edit(0), every_edit(1);
    want(says("PROJECT LOADING"), "said: loading");
    own_edit();
    want(now_pitch() == 60 && seq::stats().loading_refused > r0, "refused, A01 of the old project as it was");
    edit(seq::kPCopy, 0);
    loaded(), tick();
    want(!strcmp(project, "NEXT") && now_pitch() == -1, "(NEXT loaded, empty)");
    settle();
    want(kept(), "the old project's files as they were");
    edit(seq::kPPaste, 3), settle();
    g_proj = "NEXT";
    want(saved(3) == -1, "a copy during the load is the new project's A01 (empty), not the old one's");
    put_note(90), settle();
    want(saved(0) == 90, "edits are taken again once it is loaded");
  }
  printf("14. the PROJECT page asks about a rename\n");
  for (int how = 0; how < 4; ++how) {   // 0 NO, 1 no answer (kAskMs), 2 the Rytm back on the old project, 3 YES
    g_proj = "BANK";
    name_project("BANK"), loaded(), tick(), go(0), settle();
    CHECK(kept() && now_pitch() == 60);
    edit(seq::kPCopy, 2);
    edit(seq::kPPaste, 10);               // waiting when the question comes: BANK's
    char to[8] = "ASK0";
    to[3] = (char)('0' + how);
    name_project(to);
    CHECK(rename::state() == rename::kAsk && !strcmp(project, "BANK"));
    seq::tick(now_ms());
    uint32_t r0 = seq::stats().loading_refused;
    every_edit(0), every_edit(1);
    from_rytm({seq::kPattern, 1, 0x7F}, 0x2D);
    passes(3);
    every_edit(1), own_edit();
    want(says("ANSWER THE PROJECT PAGE"), "said: the question");
    want(now_pat() == 1 && now_pitch() == 61 && seq::stats().loading_refused > r0, "refused, A02 as it was");
    passes(1000);
    want(kept() && saved(10) == 62, "the files as they were, the paste before the question written");
    if (how == 0) rename::answer(false);
    if (how == 1) g_us += (uint64_t)rename::kAskMs * 1000 + 1000000, passes(2);
    if (how == 2) name_project("BANK");
    if (how == 3) rename::answer(true);
    passes(5), loaded(), passes(5);
    CHECK(rename::state() == rename::kIdle && !strcmp(project, how == 2 ? "BANK" : to));
    g_proj = project;
    go(5), put_note(70 + how), settle();
    want(saved(5) == 70 + how, how == 0 ? "NO: edits taken again" : how == 1 ? "no answer: edits taken again" :
         how == 2 ? "back on the old project: edits taken again" : "YES: edits taken again");
    if (how == 3) want(saved(0) == 60 && saved(1) == 61 && saved(10) == 62, "YES: the moved files whole");
  }
  printf("15. pastes while the files of a rename move\n");
  {
    name_project("ASK0"), loaded(), tick();
    go(0), put_note(60), settle();
    edit(seq::kPCopy, 0), settle();
    cardq::reset(), cardq::set_worker(true);
    name_project("MOVED");
    passes(2), edit(seq::kPPaste, 9);
    want(rename::state() != rename::kAsk && says("PROJECT CHANGING: TRY AGAIN"), "said before it asks: no question to answer yet");
    for (int i = 0; i < 2000 && rename::state() != rename::kAsk; ++i) passes(1), fmt::post_step(), cardq::service();
    CHECK(rename::state() == rename::kAsk);
    rename::answer(true);
    for (int i = 0; i < 5000 && !rename::moving(); ++i) passes(1), cardq::service();
    CHECK(rename::moving());
    g_proj = "ASK0";
    edit(seq::kPPaste, 7), put_note(71);
    want(now_pitch() == 71, "an edit then is taken: the same project, it waits for the move's end");
    want(!fmt::pending(file_of(7).c_str() + g_card.size()), "nothing written under the old name");
    for (int i = 0; i < 20000 && (rename::busy() || project_loading() || fmt::post_busy()); ++i) passes(1), cardq::service();
    cardq::set_worker(false);
    settle();
    struct stat sb;
    want(!strcmp(project, "MOVED") && stat((g_card + "/.rytm/seq/ASK0").c_str(), &sb) != 0, "no file left under the old name");
    edit(seq::kPPaste, 8), settle();
    g_proj = "MOVED";
    want(saved(8) == 60, "a paste after it lands under the new one");
    want(saved(7) == 60 && saved(0) == 71, "and the edits made while they moved");
  }
  printf("16. project slots: a question, its answer and its timeout; a copy (SAVE AS) running\n");
  {
    engine_sysex((const uint8_t[]){0xF0, 0x7D, 0x52, 0x54, 0x35, 0x01, 0x00, 0x05, 7, 0xF7}, 10);
    CHECK(prjslot::mode() == prjslot::kSlot);
    auto settled = [] {
      for (int i = 0; i < 20000 && (prjslot::busy() || project_loading()) && !prjslot::ask(); ++i) passes(1);
      passes(600);
      settle();
    };
    slot_active(5, "FIVE"), settled();
    if (prjslot::ask()) prjslot::answer(false), settled();
    CHECK(!strcmp(project, "@005"));
    fill(0, 60), fill(1, 61);
    slot_active(6, "SIX"), settled();
    if (prjslot::ask()) prjslot::answer(false), settled();
    CHECK(!strcmp(project, "@006"));
    fill(0, 66);
    for (int how = 0; how < 2; ++how) {
      slot_active(5, "FIVE"), settled();
      CHECK(!strcmp(project, "@005") && !prjslot::ask());
      go(0);
      slot_active(6, how ? "OTHER" : "ELSE");
      for (int i = 0; i < 2000 && !prjslot::ask(); ++i) passes(1);
      CHECK(prjslot::ask() && !strcmp(project, "@005"));
      passes(2);
      every_edit(0), every_edit(1), own_edit();
      passes(1000);
      g_proj = "@005";
      want(now_pitch() == 60 && saved(0) == 60 && saved(1) == 61, "a slot's question: refused, slot 5's files as they were");
      if (how) g_us += (uint64_t)prjslot::kAskMs * 1000 + 1000000, passes(2);
      else prjslot::answer(true);
      settled();
      CHECK(!strcmp(project, "@006") && !prjslot::ask());
      g_proj = "@006";
      go(3), put_note(80 + how), settle();
      want(saved(3) == 80 + how, how ? "no answer: edits taken again" : "answered: edits taken again");
    }
    // SAVE AS slot 7 from 5: the Rytm is on 7, its copy not made yet - what is edited meanwhile is the copy's
    slot_active(5, "FIVE"), settled();
    go(0), edit(seq::kPCopy, 1);
    engine_sysex((const uint8_t[]){0xF0, 0x7D, 0x52, 0x54, 0x4B, 0x01, 0x01, 0, 5, 0, 7, 0, 0xF7}, 13);
    slot_active(7, "SEVEN");
    CHECK(!strcmp(project, "@005") && prjslot::busy() && !prjslot::switching());
    put_note(88), edit(seq::kPPaste, 2);
    seq::idle(), want(seq::unsaved(), "SAVE AS: what is edited while its copy is not made waits");
    settled();
    CHECK(!strcmp(project, "@007"));
    g_proj = "@007";
    want(saved(0) == 88 && saved(1) == 61 && saved(2) == 61, "SAVE AS: the edits made while it copies are in the copy");
    g_proj = "@005";
    want(saved(0) == 60 && saved(1) == 61 && saved(2) == -1, "and not in the project it was made from");
    // the same with a card core, a paste at every pass until the switch: none is left waiting when the load begins (it
    // would read the new project's file and write it under the old key), the old project's files stay byte for byte
    slot_active(5, "FIVE"), settled();
    go(0), edit(seq::kPCopy, 1), settle();
    std::vector<uint8_t> was[40];
    for (int p = 0; p < 40; ++p) was[p] = bytes_of(p);
    cardq::reset(), cardq::set_worker(true);
    engine_sysex((const uint8_t[]){0xF0, 0x7D, 0x52, 0x54, 0x4B, 0x01, 0x01, 0, 5, 0, 8, 0, 0xF7}, 13);
    slot_active(8, "EIGHT");
    int n = 0, late = 0;
    bool left = false;
    while (!project_loading() && n < 20000) {
      edit(seq::kPPaste, 10 + n % 30), ++n;
      if (prjslot::moving()) ++late;
      passes(1);
      if (n % 3 == 0) cardq::service();
    }
    left = seq::unsaved();
    CHECK(project_loading() && !strcmp(project, "@008") && late > 0);
    for (int i = 0; i < 20000 && (project_loading() || fmt::post_busy() || prjslot::busy()); ++i) passes(1), cardq::service();
    cardq::set_worker(false);
    settled();
    bool same = true;
    for (int p = 0; p < 40; ++p) same &= bytes_of(p) == was[p];
    want(!left && same, "SAVE AS with a paste a pass: none waits at the load, the old project's files untouched");
    g_proj = "@008";
    int got = 0;
    for (int p = 10; p < 40; ++p) got += saved(p) == 61;
    want(got == 30, "the copy has them");
    slot_active(5, "FIVE"), settled();
  }
  printf("17. a start and a replug on the same project\n");
  {
    std::string c = std::string("'") + argv[0] + "' same '" + g_card + "' 2>/dev/null";
    fflush(stdout);
    want(system(c.c_str()) == 0, "nothing refused");
  }
  printf("test_bank_edit: %s\n", g_bad ? "FAILED" : "OK");
  return g_bad ? 1 : 0;
}
