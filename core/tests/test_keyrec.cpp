// core/tests/test_keyrec.cpp - a keyboard on the Sidecar (core/keys.h) into the sequencer's steps (core/seq/seq.h), the ways the
// manual gives: a held trig + keys, and RECORD + PLAY; on a poly track of each kind of machine (a note pool of its own, the
// instances, a mono one), by the selected track and by channel. How the Sidecar knows the selected track: seq mode (2D 08), the
// Rytm's selection report (49 02), or learned from the Rytm's trig for a forwarded note. The Rytm here plays no note it is sent
// (its MIDI settings may keep them out) unless a case says so. Each case is printed; all of them run.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

#include "check.h"
#include "core_port.h"
#include "device/a4.h"
#include "device/device.h"
#include "engine.h"
#include "hooks.h"
#include "inst.h"
#include "keys.h"
#include "machines.h"
#include "poly.h"
#include "seq/seq.h"
#include "ui/remote.h"
#include "voices.h"

using namespace core;

static uint64_t g_us = 1000000;
static int g_bad = 0;
static void want(bool ok, const char* mach, const char* what) {
  printf("  %s  %-9s %s\n", ok ? "ok  " : "FAIL", mach, what);
  g_bad += !ok;
}
static void out(const uint8_t*, int) {}
static void from_rytm(uint8_t cmd, std::vector<uint8_t> body) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, cmd, 1};
  m.insert(m.end(), body.begin(), body.end());
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static void report(int cmd, int vb, int note = 0, int vel = 0) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, (uint8_t)cmd, (uint8_t)vb};
  if (cmd == 0x04) m.push_back((uint8_t)note), m.push_back((uint8_t)vel);
  const int p[8] = {0, 64, 64, 64, 64, 64, 64, 100};
  for (int k = 0; k < 16; ++k) m.push_back((uint8_t)(k < 8 ? p[k] : 0)), m.push_back(0);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
static std::vector<uint8_t> blk4(int64_t frame) {
  uint32_t b = (uint32_t)(frame / 32) & ((1u << 28) - 1);
  return {(uint8_t)(b >> 21 & 0x7F), (uint8_t)(b >> 14 & 0x7F), (uint8_t)(b >> 7 & 0x7F), (uint8_t)(b & 0x7F)};
}

constexpr int kTrk = 0, kOther = 5;   // BD the poly track; LT an analog one
static int g_vi, g_vb;                // BD's voice, its machine's voice byte
static bool g_answers;                // the Rytm plays the notes sent to its auto channel: its trig for each comes back
struct Sent { uint8_t s, d1, d2; };
static std::vector<Sent> g_fwd;
static void fwd(uint8_t s, uint8_t d1, uint8_t d2) { g_fwd.push_back({s, d1, d2}); }
static void answer() {
  std::vector<Sent> f;
  f.swap(g_fwd);
  for (Sent& x : f)
    if (g_answers && x.s == 0x9D && x.d2) report(0x04, g_vb, x.d1, x.d2);
}

constexpr double kPer = 6000;   // 120 BPM's 16th
static int64_t t0 = 0, next_k = 0;
static bool playing = false;
static void block() {
  while (playing && t0 + next_k * (int64_t)kPer <= (int64_t)seq::frames()) {
    auto b = blk4(t0 + next_k * (int64_t)kPer);
    for (uint8_t x : {1, kTrk, (int)(next_k % 16), 16, 2}) b.push_back(x);
    from_rytm(0x2C, b);
    ++next_k;
  }
  seq::pre_block();
  g_us += 250;
  host_fake_time(true, g_us);
}
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) {
    block();
    if (i % 20 == 0) seq::tick(now_ms()), poly::tick(now_ms());
  }
}
static void transport(bool on) {
  playing = false;
  t0 = (int64_t)seq::frames() / 32 * 32 + 3200, next_k = 0;
  auto b = blk4(t0);
  b.insert(b.begin(), {1, (uint8_t)on});
  from_rytm(0x2D, b);
  playing = on;
}
static void rec(bool on) { from_rytm(0x2D, {6, (uint8_t)on, 0}); }
static void select_track(int t) {
  std::vector<uint8_t> b = {2, (uint8_t)t, 0};
  b.resize(3 + 12, 0);
  from_rytm(0x49, b);
}
static void seqmode(int t) {   // -1 off
  from_rytm(0x2D, {8, (uint8_t)(t >= 0), (uint8_t)(t >= 0 ? t : 0x7F)});
  run_ms(300);
}
static void key(int st, int note, int vel) { keys::midi(0, (uint8_t)st, (uint8_t)note, (uint8_t)vel), answer(); }
static seq::Track* trk() { return seq::edit_track(kTrk, true); }
static int find(int pitch, int* len = nullptr) {   // the step holding pitch, -1 none
  for (int i = 0; i < 16; ++i)
    for (int k = 0; k < trk()->step[i].n; ++k)
      if (trk()->step[i].note[k].pitch == pitch) {
        if (len) *len = trk()->step[i].note[k].len;
        return i;
      }
  return -1;
}
static int notes() {
  int n = 0;
  for (int i = 0; i < 16; ++i) n += trk()->step[i].n;
  return n;
}
static void fresh() {
  keys::all_off();
  keys::reset();
  keys::set_forward(fwd);
  keys::source(0, true, "KEYS");
  seq::clear_steps(*trk(), 0, seq::kMaxSteps);
  g_fwd.clear(), g_answers = false;
  run_ms(200);
}
static int sounding() { return inst::stat(g_vi).sounding + poly::held_notes(g_vi); }
static int16_t ring[kBlock * 400][kVoices];
static bool ended() {   // the voice's notes let go: 4 s of sound later none is left (a held one stays)
  uint64_t mach[kMachines] = {0};
  for (int b = 0; b < 16000; ++b) render_voices(ring, kBlock * 400, (b % 400) * kBlock, 0, kVoices, mach);
  return sounding() == 0;
}
// 60 played 100 ms, then 64 for 250 ms: one after the other
static void phrase(int ch) {
  key(0x90 | ch, 60, 100), run_ms(100), key(0x80 | ch, 60, 0);
  run_ms(300);
  key(0x90 | ch, 64, 90), run_ms(250), key(0x90 | ch, 64, 0);   // (a note-on of velocity 0)
  run_ms(100);
}
static bool phrase_there(int n = 2) {
  int l0 = 0, l1 = 0;
  int a = find(60, &l0), b = find(64, &l1);
  // 125 ms a step of 96: 100 ms = 77, 250 ms = 192
  bool ok = notes() == n && a >= 0 && b >= 0 && a != b && std::abs(l0 - 77) <= 6 && std::abs(l1 - 192) <= 6;
  if (!ok) printf("        %d notes, 60 on %d len %d, 64 on %d len %d\n", notes(), a, l0, b, l1);
  return ok;
}

int main() {
  char tmpl[] = "/tmp/core_keyrec_XXXXXX";
  CHECK(mkdtemp(tmpl));
  std::string card = tmpl;
  CHECK(system(("mkdir -p '" + card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = ::out;
  host_fake_time(true, g_us);
  CHECK(engine_begin() && card_ok);
  const uint8_t proj[] = {0xF0, 0x7D, 0x52, 0x54, 0x10, 'K', 'E', 'Y', 'R', 'E', 'C', 0xF7};
  engine_sysex(proj, sizeof proj);
  for (int i = 0; i < 200000 && project_loading(); ++i) idle_save();
  CHECK(!project_loading());
  g_vi = ui::remote_track_voice(kTrk);
  char o[600];
  CHECK(seq::command("seq=track:1:on", o, sizeof o));
  const int bpm = 120 * 120;
  from_rytm(0x2D, {7, (uint8_t)(bpm >> 14), (uint8_t)(bpm >> 7 & 0x7F), (uint8_t)(bpm & 0x7F)});

  struct M { const char* name; int flag, num; bool sounds; } ms[] = {
      {"6-OP FM", kFm, 40, true}, {"JUNO", kJuno, 41, true}, {"PLAITS", kPlaits, 38, true}, {"DAISYSP", kDaisy, 39, true},
      {"DSP SMP", kDspSample, 42, false}, {"MD", kMd, 42, true}};
  auto machine = [](const M& m) {
    g_vb = m.flag | g_vi;
    std::vector<uint8_t> t33 = {0, 12};
    for (int t = 0; t < 12; ++t) t33.push_back((uint8_t)(t == kTrk ? m.num : 0)), t33.push_back((uint8_t)(t == kTrk ? g_vb : 0x7F));
    from_rytm(0x33, t33);
    report(0x03, g_vb);
    CHECK(seq::owns_track(kTrk) && !seq::owns_track(kOther));
  };
  // ---- a Rytm firmware that does not say which track is selected, but plays the notes it is sent: learned from its trig
  for (const M& m : ms) {
    machine(m);
    fresh();
    g_answers = true;
    CHECK(keys::selected() == -1);
    rec(true), transport(true);
    run_ms(300);
    phrase(0);
    want(phrase_there() && keys::stats().learned > 0, m.name, "RECORD + PLAY, the selection learned: both notes");
    want(ended(), m.name, "RECORD + PLAY, the selection learned: the keys released end");
    transport(false), rec(false);
    keys::reset();
  }
  for (const M& m : ms) {
    machine(m);

    // ---- a trig held in seq mode + a chord on the keyboard: the step's notes
    fresh();
    seqmode(kTrk);
    seq::ui_key(4, true, true);
    for (int n : {60, 64, 67}) key(0x90, n, 100);
    want(!m.sounds || sounding() > 0, m.name, "a held trig: the keys sound");
    want(g_fwd.empty() && keys::stats().forwarded == 0, m.name, "a held trig: nothing goes to the Rytm");
    if (m.flag == kJuno) want(!ended() && sounding() == 3, m.name, "a held trig: the three keys sound as long as they are held");
    for (int n : {60, 64, 67}) key(0x80, n, 0);
    seq::ui_key(4, false, true);
    want(trk()->step[4].n == 3 && notes() == 3, m.name, "a held trig + three keys: the step holds the chord");
    want(ended(), m.name, "a held trig: the keys released end");
    seqmode(-1);

    // ---- RECORD + PLAY, the Rytm on another page than SRC: it says which track is selected (49 02)
    fresh();
    select_track(kOther), select_track(kTrk);
    rec(true), transport(true);
    run_ms(300);
    phrase(0);
    want(phrase_there(), m.name, "RECORD + PLAY, the selected track: both notes, their lengths");
    want(keys::stats().forwarded == 0, m.name, "RECORD + PLAY: nothing goes to the Rytm");
    want(ended(), m.name, "RECORD + PLAY: the keys released end");
    transport(false), rec(false);

    // ---- STOP while a key is held: nothing hangs once it is let go
    fresh();
    select_track(kTrk);
    transport(true);
    run_ms(100);
    key(0x90, 60, 100);
    run_ms(50);
    transport(false);
    run_ms(50);
    key(0x80, 60, 0);
    want(ended(), m.name, "STOP with a key held, then let go: nothing hangs");

    // ---- another (analog) track selected: its notes are the Rytm's, nothing is recorded here
    fresh();
    select_track(kOther);
    rec(true), transport(true);
    run_ms(300);
    phrase(0);
    want(notes() == 0 && keys::stats().forwarded == 2, m.name, "an analog track selected: the Rytm's notes, none here");
    transport(false), rec(false);

    // ---- by channel: channel 1 is BD whatever is selected
    fresh();
    CHECK(keys::command("keys=channel", o, sizeof o));
    rec(true), transport(true);
    run_ms(300);
    phrase(0);
    want(phrase_there(), m.name, "RECORD + PLAY, by channel: both notes");
    transport(false), rec(false);
  }
  // ---- another box after the Rytm: the track the Rytm had selected is not that box's
  fresh();
  select_track(kTrk);
  want(keys::selected() == kTrk, "Rytm", "the selected track is the Rytm's");
  device::g_link.box = &device::kA4;
  want(keys::selected() == -1, "A4", "the Rytm's last selection is not the A4's");
  device::g_link.box = nullptr;
  system(("rm -rf '" + card + "'").c_str());
  printf("test_keyrec: %d failed\n", g_bad);
  CHECK(g_bad == 0);
  printf("test_keyrec: PASS\n");
  return 0;
}
