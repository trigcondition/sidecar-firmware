// core/tests/test_arp_stop.cpp - a JUNO track (a Rytm track on a Sidecar machine) with the arp on: what STOP, a second STOP and a
// mute must end, and what the Rytm's STOP STOP (MIDI CC 120) and the console's panic do to a running arp (the arp that hung after STOP).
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

static int failed = 0;
#define CASE(name, cond) do { bool ok_ = (cond); printf("%s: %s\n", ok_ ? "ok  " : "FAIL", name); if (!ok_) ++failed; } while (0)

// notes the arp started in the next `frames` (stats().notes), the JUNO voice 0's own count too
static uint32_t arp_notes_in(int64_t frames) {
  uint32_t n0 = arp::stats().notes;
  run(frames);
  return arp::stats().notes - n0;
}
static void juno_trig(int note) {   // a Rytm trig on voice 0, JUNO (voice byte 0x08)
  rep(0x04, 0x08, note, 100, words(0x08));
}
static void juno_off() { off(0); }
static bool sounding(int vi) { return inst::seq_mono(vi) || inst::voice_notes(vi) > 0; }   // a note of the voice's own machine or an instance

int main() {
  char tmpl[] = "/tmp/core_arpstop_XXXXXX";
  CHECK(mkdtemp(tmpl));
  std::string card = tmpl;
  CHECK(system(("mkdir -p '" + card + "/Samples' '" + card + "/.rytm'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = out;
  host_fake_time(true, g_us);
  CHECK(engine_begin() && card_ok);
  std::vector<uint8_t> a33 = {0xF0, 0x7D, 0x52, 0x54, 0x33, 1, 0, 12};
  for (int t = 0; t < 12; ++t) a33.push_back(41), a33.push_back(t == 0 ? 0x08 : 0x7F);   // track 0: JUNO on voice 0
  a33.push_back(0xF7);
  send(a33);
  tempo(120);
  arp::set(0, cfg(arp::kUp));
  rep(0x03, 0x08, -1, 0, words(0x08));   // the voice's report: JUNO
  CHECK(arp::on(0));

  // 0. control: a trig, the Rytm's 0x11, STOP: nothing left (this is what works)
  play();
  juno_trig(60);
  run(6000 * 4);
  CASE("control: arp steps while the trig is held", arp::busy(0) && arp::held(0) == 1);
  halt();
  CASE("control: STOP drops the trig's hold", arp::held(0) == 0);
  run(12000);
  CASE("control: arp quiet after STOP", arp_notes_in(6000 * 8) == 0 && !arp::busy(0));
  g.clear();

  // 1. the trig report reaches the Pi AFTER the STOP (the Rytm's trig report trails its step; a long LEN keeps the gate state
  //    around): STOP already ran, the transport is STOP, nothing will drop this hold; its 0x11 never comes (the Rytm is stopped)
  juno_trig(60);
  run(6000 * 2);
  CASE("H1 late trig after STOP: arp is holding", arp::held(0) == 1);
  halt();   // a second STOP: the transport did not change, so nothing runs
  run(6000 * 2);
  CASE("H1 STOP twice: hold is gone", arp::held(0) == 0);
  CASE("H1 STOP twice: arp makes no more notes", arp_notes_in(6000 * 16) == 0);
  CASE("H1 STOP twice: arp not busy", !arp::busy(0));
  juno_off();
  arp::end(0);   // cleanup so the next case starts clean
  run(6000);

  // 2. MUTE of the track while the arp holds the Rytm's trig: the sequencer's release(r) only ends its own notes
  play();
  juno_trig(60);
  run(6000 * 4);
  CASE("H2 mute: arp is holding", arp::held(0) == 1);
  state({seq::kMutes, 1, 0});   // track 1 muted
  run(6000 * 2);
  CASE("H2 mute: arp makes no more notes", arp_notes_in(6000 * 16) == 0);
  state({seq::kMutes, 0, 0});
  halt();
  juno_off();
  arp::end(0);

  // 3. the track's machine goes to a stock one (33 again, track 0 not ours) while the arp holds: it must end
  play();
  juno_trig(60);
  run(6000 * 4);
  CASE("H3 machine change: arp is holding", arp::held(0) == 1);
  {
    std::vector<uint8_t> b33 = {0xF0, 0x7D, 0x52, 0x54, 0x33, 1, 0, 12};
    for (int t = 0; t < 12; ++t) b33.push_back(t == 0 ? 0 : 41), b33.push_back(t == 0 ? 0x7F : 0x7F);   // track 0: stock
    b33.push_back(0xF7);
    send(b33);
  }
  run(6000 * 2);
  CASE("H3 machine change: arp ends", arp::held(0) == 0 && arp_notes_in(6000 * 16) == 0);
  halt();


  send(a33);   // track 0 a JUNO again
  rep(0x03, 0x08, -1, 0, words(0x08));
  CHECK(arp::on(0));

  // 4. the sequencer's trig report that trails its step lands just after the STOP: nothing plays it, nothing holds it (its 0x11 never comes)
  play();
  juno_trig(60);
  run(6000 * 2);
  halt();
  run(48 * 20);   // 20 ms
  juno_trig(62);
  run(48 * 20);
  CASE("H1b trig report just after STOP: not held", arp::held(0) == 0 && !arp::busy(0));
  CASE("H1b trig report just after STOP: arp quiet", arp_notes_in(6000 * 8) == 0);

  // 4b. the edge of the grace (150 ms): inside it a trailing report is not held, outside it a pad is
  play();
  halt();
  run(48 * 140);
  juno_trig(60);
  CASE("H1c trig 140 ms after STOP: not held", arp::held(0) == 0);
  run(48 * 400);
  halt();   // (a repeated STOP report does not arm the grace: nothing to wait for)
  juno_trig(60);
  CASE("H1c pad after a repeated STOP report: held", arp::held(0) == 1);
  juno_off(), arp::end(0);
  play();
  halt();
  run(48 * 160);
  juno_trig(60);
  CASE("H1c trig 160 ms after STOP: held", arp::held(0) == 1);
  juno_off(), arp::end(0);
  // a pad 100 ms after a real STOP is swallowed (documented: STOP and a pad within the grace)
  play();
  halt();
  run(48 * 100);
  juno_trig(60);
  CASE("H1c pad 100 ms after STOP: swallowed (documented)", arp::held(0) == 0);
  run(48 * 100);

  // 4c. the first trig of a PLAY can come before its transport report, just after a STOP: it must sound
  play();
  halt();
  run(48 * 50);
  juno_trig(66);
  CASE("H1d trig before the PLAY report: swallowed so far", arp::held(0) == 0);
  transport(seq::kPlay);
  CASE("H1d the PLAY report brings it back: held", arp::held(0) == 1);
  CASE("H1d ... and the arp plays it", arp_notes_in(6000 * 6) > 0);
  halt();
  juno_off(), arp::end(0);
  run(48 * 400);

  // 4d. the sequencer's reset (a project load's: STOP with the transport still PLAY) is no late-report case: a pad right after it sounds
  play();
  seq::init();
  CHECK(seq::transport_now() == seq::kStop);
  send(a33);
  rep(0x03, 0x08, -1, 0, words(0x08));
  CHECK(arp::on(0));
  juno_trig(60);
  CASE("H1e pad right after the sequencer's reset: held", arp::held(0) == 1);
  halt();
  juno_off(), arp::end(0);

  // 4e. a pad held while stopped is dropped by a STOP report said again (a resync's): documented
  run(48 * 400);
  juno_trig(64);
  run(6000 * 2);
  CASE("H1f held pad: stepping", arp::held(0) == 1 && arp::busy(0));
  halt();
  CASE("H1f repeated STOP report drops the held pad's arp", arp::held(0) == 0);
  juno_off(), arp::end(0);

  // 4f. two tracks on voice 0: a mute (or solo) of one keeps the hold, the second ends it
  {
    std::vector<uint8_t> t2 = {0xF0, 0x7D, 0x52, 0x54, 0x33, 1, 0, 12};
    for (int t = 0; t < 12; ++t) t2.push_back(41), t2.push_back(t < 2 ? 0x08 : 0x7F);
    t2.push_back(0xF7);
    send(t2);
    rep(0x03, 0x08, -1, 0, words(0x08));
    CHECK(arp::on(0));
    play();
    juno_trig(60);
    run(6000 * 3);
    CASE("H2b shared voice: held", arp::held(0) == 1);
    state({seq::kMutes, 2, 0});   // track 1
    CASE("H2b one of two tracks muted: the hold stays", arp::held(0) == 1);
    state({seq::kMutes, 3, 0});   // tracks 0 and 1
    CASE("H2b both muted: the hold goes", arp::held(0) == 0);
    state({seq::kMutes, 0, 0});
    juno_trig(60);
    run(6000 * 3);
    CASE("H2c shared voice: held again", arp::held(0) == 1);
    state({seq::kSolo, 1, 0});   // track 0 soloed: track 1 and the rest silenced
    CASE("H2c solo one of two: the hold stays", arp::held(0) == 1);
    state({seq::kSolo, 32, 0});  // track 5 soloed: both silenced
    CASE("H2c solo another track: the hold goes", arp::held(0) == 0);
    state({seq::kSolo, 0, 0});
    halt();
    juno_off(), arp::end(0);
    send(a33);
    rep(0x03, 0x08, -1, 0, words(0x08));
    CHECK(arp::on(0));
  }

  // 5. a pad of the Rytm played while stopped (later than that) runs on, free, until its own 0x11
  run(48 * 400);
  juno_trig(64);
  run(6000 * 4);
  CASE("H5 pad while stopped: held and stepping", arp::held(0) == 1 && arp::busy(0) && arp_notes_in(6000 * 8) > 0);
  juno_off();   // the pad's release: pad_trigger's trig_off path
  CASE("H5 pad while stopped: its 0x11 ends the hold", arp::held(0) == 0);
  run(6000 * 2);
  CASE("H5 pad while stopped: arp quiet after", arp_notes_in(6000 * 8) == 0);

  // 6. a key (or a Sidecar pad) held when STOP comes runs on, STOP said again does not end it
  play();
  CHECK(arp::live_on(0, 64, 100, poly::kKeysCh0, 64));
  juno_trig(60);
  run(6000 * 4);
  CASE("H6 key + trig: two holds", arp::held(0) == 2);
  halt();
  CASE("H6 STOP: the trig's hold goes, the key's stays", arp::held(0) == 1);
  run(48 * 400);
  halt();
  CASE("H6 STOP again: the key's stays", arp::held(0) == 1 && arp::busy(0) && arp_notes_in(6000 * 8) > 0);
  arp::live_off(0, poly::kKeysCh0, 64);
  run(6000 * 2);
  CASE("H6 key up: the arp ends", arp::held(0) == 0);
  arp::end(0);

  // 7. the Rytm's STOP STOP (CC 120, All Sound Off, on its track channels 1..13): every running arp ends, whatever the channel
  {
    NoteAdapter na([](const uint8_t*, int) {});
    for (int ch : {9, 0, 12}) {
      play();
      juno_trig(60);
      CHECK(arp::live_on(0, 67, 100, poly::kKeysCh0, 67));
      run(6000 * 4);
      for (int k = 0; k < 400 && !sounding(0); ++k) run(96);   // until a note sounds
      CASE("H7 CC 120: arp is running", arp::held(0) == 2 && arp::busy(0) && sounding(0));
      na.Channel((uint8_t)(0xB0 | ch), 120, 0);
      CASE("H7 CC 120: every hold dropped, arp not busy", arp::held(0) == 0 && !arp::busy(0));
      CASE("H7 CC 120: the voice's notes released", !sounding(0));
      CASE("H7 CC 120: no more notes", arp_notes_in(6000 * 16) == 0);
      halt();
      run(6000);
    }
    // the stopped hold (a late trig after the grace) too
    run(48 * 400);
    juno_trig(60);
    run(6000 * 4);
    CASE("H7 stopped hold: held", arp::held(0) == 1 && arp::busy(0));
    na.Channel(0xB0 | 3, 120, 0);
    CASE("H7 stopped hold: CC 120 ends it", arp::held(0) == 0 && !arp::busy(0) && arp_notes_in(6000 * 16) == 0);
    // CC 123 (All Notes Off) is the voice's own on the stock adapter: it is not a panic
    juno_trig(60);
    run(6000 * 2);
    na.Channel(0xB0 | 9, 123, 0);
    CASE("H7 CC 123 on another channel: not a panic", arp::held(0) == 1);
    arp::end(0);
  }

  // 8. the console's "panic": the same
  halt();
  run(48 * 400);
  juno_trig(60);
  run(6000 * 4);
  CASE("H8 panic: arp is running", arp::held(0) == 1 && arp::busy(0));
  {
    char o[64] = {0};
    CASE("H8 panic: taken", panic_command("panic", o, sizeof o) && strstr(o, "all notes off"));
    CASE("H8 panic: not another command", !panic_command("panic2", o, sizeof o) && !panic_command("pan", o, sizeof o));
  }
  CASE("H8 panic: holds dropped, arp not busy, voice released", arp::held(0) == 0 && !arp::busy(0) && !sounding(0));
  CASE("H8 panic: no more notes", arp_notes_in(6000 * 16) == 0);

  printf(failed ? "test_arp_stop: %d FAILED\n" : "test_arp_stop OK\n", failed);
  return failed ? 1 : 0;
}
