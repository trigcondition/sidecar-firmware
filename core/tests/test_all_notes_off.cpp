// core/tests/test_all_notes_off.cpp - the Rytm's STOP STOP (MIDI CC 120 on any channel) and the console's "panic" (core/voices.h
// all_notes_off): every playing note gets its note off, whatever started it (a Rytm trig, the keyboards, the Sidecar sequencer, a
// Sidecar poly voice, the MIDI machine's DIN / USB notes), every running arp ends, and nothing starts again afterwards.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

#include "arp/arp.h"
#include "check.h"
#include "core.h"
#include "inst.h"
#include "keys.h"
#include "midim/midim.h"
#include "notes.h"
#include "poly.h"
#include "seq/seq.h"
#include "ui/extra.h"
#include "ui/remote.h"
#include "voices.h"
#include "wavetable/wavetable.h"

using namespace core;

struct Ev {
  int64_t h;
  int status, note;
};
static std::vector<Ev> g;
static std::vector<std::vector<uint8_t>> g_rytm;
static void out(const uint8_t* m, int n) {
  g_rytm.emplace_back(m, m + n);
  if (n >= 9 && m[4] == midim::kDinCmd) g.push_back({(int64_t)seq::frames(), m[6] | 0x80, m[7]});
}
static uint64_t g_us = 1000000;
static uint32_t g_ms = 0;
struct Clock {
  bool on = false;
  double period = 6000;
  int64_t t0 = 0, k = 0;
  int delay = 300, speed = 2;
};
static Clock c;
static std::vector<uint8_t> msg(uint8_t cmd, std::vector<uint8_t> body) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, cmd, 1};
  m.insert(m.end(), body.begin(), body.end());
  m.push_back(0xF7);
  return m;
}
static std::vector<uint8_t> blk4(int64_t frame) {
  uint32_t b = (uint32_t)(frame / 32) & ((1u << 28) - 1);
  return {(uint8_t)(b >> 21 & 0x7F), (uint8_t)(b >> 14 & 0x7F), (uint8_t)(b >> 7 & 0x7F), (uint8_t)(b & 0x7F)};
}
static void send(const std::vector<uint8_t>& m) { engine_sysex(m.data(), (int)m.size()); }
static std::vector<std::vector<uint8_t>> g_late;
static std::vector<int64_t> g_late_at;
static void run(int64_t frames) {
  int64_t end = (int64_t)seq::frames() + frames;
  while ((int64_t)seq::frames() < end) {
    int64_t h = (int64_t)seq::frames();
    while (c.on) {
      int64_t tf = c.t0 + (int64_t)llround(c.k * c.period);
      if (tf > h + 2) break;
      auto b = blk4(tf);
      b.insert(b.end(), {1, 0, (uint8_t)(c.k % 16), 16, (uint8_t)c.speed});
      g_late.push_back(msg(0x2C, b)), g_late_at.push_back(tf + c.delay);
      ++c.k;
    }
    for (size_t i = 0; i < g_late.size();)
      if (g_late_at[i] <= h) {
        send(g_late[i]);
        g_late.erase(g_late.begin() + (long)i), g_late_at.erase(g_late_at.begin() + (long)i);
      } else {
        ++i;
      }
    seq::pre_block();
    g_us += 250;
    host_fake_time(true, g_us);
    if (now_ms() != g_ms) g_ms = now_ms(), seq::tick(g_ms), poly::tick(g_ms);
  }
}
static void state(std::vector<uint8_t> b) { send(msg(0x2D, b)); }
static void tempo(double bpm) {
  int t = (int)(bpm * 120);
  state({seq::kTempo, (uint8_t)(t >> 14 & 0x7F), (uint8_t)(t >> 7 & 0x7F), (uint8_t)(t & 0x7F)});
}
static void transport(int s) {
  auto b = blk4((int64_t)seq::frames());
  std::vector<uint8_t> x = {seq::kTransport, (uint8_t)s};
  x.insert(x.end(), b.begin(), b.end());
  state(x);
}
static void play() {
  c.on = true, c.k = 0, c.t0 = (int64_t)seq::frames() + 480;
  c.t0 -= c.t0 % 32;
  transport(seq::kPlay);
  run(c.delay + 960);
}
static void halt() {
  c.on = false;
  g_late.clear(), g_late_at.clear();
  transport(seq::kStop);
}
static std::vector<int> words(int dst = 32) {
  std::vector<int> p(16, 0);
  p[0] = dst;
  return p;
}
static void rep(int cmd, int vi, int note, int vel, const std::vector<int>& p) {
  std::vector<uint8_t> m = {0xf0, 0x7d, 0x52, 0x54, (uint8_t)cmd, (uint8_t)vi};
  if (cmd == 0x44 || cmd == 0x04) m.push_back((uint8_t)note), m.push_back((uint8_t)vel);
  for (int k = 0; k < 16; ++k) m.push_back((uint8_t)p[k]), m.push_back(0);
  m.push_back(0), m.push_back(0);
  m.push_back(0xf7);
  send(m);
}
static void off(int vi) {
  const uint8_t m[7] = {0xF0, 0x7D, 0x52, 0x54, 0x11, (uint8_t)vi, 0xF7};
  engine_sysex(m, 7);
}
static void machine33(int t, int machine, int vb) {
  const uint8_t m[11] = {0xF0, 0x7D, 0x52, 0x54, 0x33, 1, (uint8_t)t, 1, (uint8_t)machine, (uint8_t)vb, 0xF7};
  engine_sysex(m, 11);
}
static arp::Cfg cfg(int mode, int speed = 3, int range = 0, int gate = 1, int swing = 0) {
  return {(uint8_t)mode, (uint8_t)speed, (uint8_t)range, (uint8_t)gate, (uint8_t)swing};
}
static void chord(int vi, std::vector<int> ns, int kc = poly::kKeysCh0) {
  for (int n : ns) CHECK(poly::key_on(vi, n, 100, kc));
}
static void unchord(int vi, std::vector<int> ns, int kc = poly::kKeysCh0) {
  for (int n : ns) poly::key_off(vi, n, kc);
}
static std::vector<int> ons() {
  std::vector<int> r;
  for (auto& e : g)
    if ((e.status & 0xF0) == 0x90) r.push_back(e.note);
  return r;
}
static void pairs_closed() {   // every on has its off
  int bal[128] = {0};
  for (auto& e : g) bal[e.note] += (e.status & 0xF0) == 0x90 ? 1 : -1;
  for (int b : bal) CHECK(b == 0);
}
static void same(const std::vector<int>& got, std::vector<int> want) {
  if (got != want) {
    for (int x : got) fprintf(stderr, "%d ", x);
    fprintf(stderr, "\n");
  }
  CHECK(got == want);
}

static void cc120(int ch) {
  NoteAdapter na([](const uint8_t*, int) {});
  na.Channel((uint8_t)(0xB0 | ch), 120, 0);
}
static std::vector<std::vector<uint8_t>> g_fwd;   // the keyboards' notes for the Rytm
static void fwd(uint8_t st, uint8_t d1, uint8_t d2) { g_fwd.push_back({st, d1, d2}); }
static int fwd_offs() {
  int n = 0;
  for (auto& m : g_fwd) n += (m[0] & 0xF0) == 0x80 || ((m[0] & 0xF0) == 0x90 && m[2] == 0);
  return n;
}
static int fwd_ons() {
  int n = 0;
  for (auto& m : g_fwd) n += (m[0] & 0xF0) == 0x90 && m[2] != 0;
  return n;
}
static int ons_n() { return (int)ons().size(); }
static bool silent(int64_t frames) {   // no note on for frames
  size_t n = g.size();
  run(frames);
  for (size_t i = n; i < g.size(); ++i)
    if ((g[i].status & 0xF0) == 0x90) return false;
  return true;
}
static int failed = 0;
#define CASE(name, cond) do { bool ok_ = (cond); printf("%s: %s\n", ok_ ? "ok  " : "FAIL", name); if (!ok_) ++failed; } while (0)

int main() {
  char tmpl[] = "/tmp/core_allnotesoff_XXXXXX";
  CHECK(mkdtemp(tmpl));
  std::string card = tmpl;
  CHECK(system(("mkdir -p '" + card + "/Samples' '" + card + "/.rytm'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = out;
  host_fake_time(true, g_us);
  CHECK(engine_begin() && card_ok);
  keys::reset();
  keys::set_forward(fwd);
  keys::source(0, true, "KEYS");
  std::vector<uint8_t> a33 = {0xF0, 0x7D, 0x52, 0x54, 0x33, 1, 0, 12};
  for (int t = 0; t < 12; ++t) a33.push_back(50), a33.push_back(0);   // every track on the MIDI machine, voice 0
  a33.push_back(0xF7);
  send(a33);
  tempo(120);
  rep(0x43, 0, -1, 0, words());
  CHECK(v[0].mi);
  seq::PolyCfg pc = {};

  // 1. the MIDI machine, no arp: a Rytm trig, a keyboard chord (Pi's keys) and a sequencer chord, all sounding
  rep(0x44, 0, 48, 90, words());
  chord(0, {60, 64});
  CHECK(inst::seq_on(0, 72, 100, pc));
  CASE("1 MIDI: notes sounding", midim::voice_notes(0) >= 3 && ons_n() >= 4);
  all_notes_off();
  CASE("1 MIDI: every note released", midim::voice_notes(0) == 0);
  pairs_closed();
  g.clear();

  // 2. the same, through CC 120 on a channel above 7 (a Rytm track channel): the notes end
  rep(0x44, 0, 50, 90, words());
  chord(0, {62});
  CASE("2 CC 120: notes sounding", midim::voice_notes(0) >= 2);
  cc120(9);
  CASE("2 CC 120: every note released", midim::voice_notes(0) == 0);
  pairs_closed();
  g.clear();

  // 3. an arp running over all three (the trig, the chord, the sequencer's notes): STOP STOP ends it, nothing starts again
  arp::set(0, cfg(arp::kUp));
  CHECK(arp::on(0));
  play();
  rep(0x44, 0, 48, 90, words());
  chord(0, {60, 64});
  CHECK(inst::seq_on(0, 72, 100, pc));
  run(6000 * 6);
  CASE("3 arp: running", arp::busy(0) && arp::held(0) >= 3 && ons_n() >= 6);
  cc120(11);
  CASE("3 arp: holds dropped, not busy", arp::held(0) == 0 && !arp::busy(0));
  CASE("3 arp: every note released", midim::voice_notes(0) == 0);
  CASE("3 arp: nothing restarts", silent(6000 * 16));
  pairs_closed();
  halt();
  run(6000);
  unchord(0, {60, 64});   // (the keys' ups: no notes, the holds are gone)
  inst::seq_off(0, -1);
  off(0);
  arp::set(0, cfg(arp::kOff));
  g.clear();

  // 4. a note of the Sidecar sequencer's own pattern (a poly track, a long LEN) on the MIDI machine
  {
    char b[160];
    CHECK(seq::command("seq=track:1:on", b, sizeof b));
    seq::Track* tr = seq::edit_track(0, true);
    CHECK(tr);
    seq::set_chord(tr->step[0], 60, 1, 0, 100, 12 * seq::kSub, 0);
    tr->step[0].flags |= 1;
    seq::touched();
    run(4800);
    g.clear();
    play();
    run(6000 * 3);
    CASE("4 sequencer: its note sounds", ons_n() >= 1 && midim::voice_notes(0) >= 1);
    all_notes_off();
    CASE("4 sequencer: released", midim::voice_notes(0) == 0);
    pairs_closed();
    halt();
    CHECK(seq::command("seq=track:1:off", b, sizeof b));
    run(960);
    if (seq::owns_track(0)) seq::edit_track(0, true)->step[0].n = 0;
    g.clear();
  }

  // 5. the keyboards: a key forwarded to the Rytm gets its note off there
  g_fwd.clear();
  keys::midi(0, 0x90, 60, 100);
  keys::midi(0, 0x90, 64, 100);
  CASE("5 keys: held, forwarded", keys::view().held == 2 && fwd_ons() == 2 && fwd_offs() == 0);
  cc120(9);
  CASE("5 keys: released, the Rytm told", keys::view().held == 0 && fwd_offs() == 2);

  // 6. a Sidecar poly voice (6-OP FM, voice 1): a keyboard note and a sequencer note are gone
  machine33(1, 49, 0x48 | 1);
  {
    std::vector<int> fm = {0, 64, 64, 127, 64, 64, 100, 127, 0, 0, 0, 0, 0, 0, 0, 0};
    rep(0x03, 0x48 | 1, -1, 0, fm);
  }
  CASE("6 FM: a poly voice", v[1].fm && poly::plays_poly(1));
  CHECK(poly::key_on(1, 60, 100, poly::kKeysCh0));
  CHECK(inst::seq_on(1, 67, 100, pc));
  CASE("6 FM: notes sounding", poly::voice_notes(1) >= 1);
  all_notes_off();
  CASE("6 FM: released", poly::voice_notes(1) == 0 && poly::held_notes(1) == 0 && !inst::seq_mono(1));

  // 7. the console's panic is the same
  g.clear();
  rep(0x44, 0, 50, 90, words());
  char o[64];
  CASE("7 panic: taken", panic_command("panic", o, sizeof o) && midim::voice_notes(0) == 0);
  pairs_closed();

  printf(failed ? "test_all_notes_off: %d FAILED\n" : "test_all_notes_off OK\n", failed);
  return failed ? 1 : 0;
}
