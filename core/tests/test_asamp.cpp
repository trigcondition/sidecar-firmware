// core/tests/test_asamp.cpp - the AUTO-SAMPLER driven through its remote page (core/ui/page_auto.cpp, the Rytm's AUTO
// page) as on the hardware: the list knobs step one entry a detent and stop at their ends (SRC: 6-OP FM .. EXT, however
// far or fast it is turned; B: the patch / track / MIDI output; SAMPLE's knobs too), and YES runs a whole plan for every
// source kind, each take recorded with sound in it: the Sidecar's 6-OP FM, JUNO and a voice copy (offline), a Rytm
// track (a fake Rytm sounding the track whose channel the note came on, on that track's Overbridge stem) and an external
// synth (a fake synth on the USB-A port's and the computer's MIDI, its audio on AUDIO IN L / R: stereo and mono).
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "check.h"
#include "engine.h"
#include "host_link.h"
#include "keys.h"
#include "msamp/msamp.h"
#include "samp/autosamp.h"
#include "samp/dsp.h"
#include "samp/sampler.h"
#include "seq/seq.h"
#include "ui/extra.h"
#include "ui/remote.h"
#include "ui/widgets.h"
#include "voices.h"

using namespace core;

static std::string g_card;
static const char* const kTrk[12] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
static uint64_t g_us = 1000000;
static const ui::ExtraPage& P = ui::kAutoPage;

static std::string slurp(const std::string& p) {
  FILE* f = fopen((g_card + p).c_str(), "rb");
  if (!f) return "";
  std::string t;
  char b[4096];
  size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) t.append(b, n);
  fclose(f);
  return t;
}
static uint32_t rd(const std::string& t, size_t at, int n) {
  uint32_t v = 0;
  for (int i = 0; i < n; ++i) v |= (uint32_t)(uint8_t)t[at + i] << (8 * i);
  return v;
}
// A WAV's channels and the RMS of each channel (24-bit PCM)
static int wav_rms(const std::string& w, double* rms, uint32_t* frames) {
  if (w.size() < 44 || w.compare(0, 4, "RIFF")) return 0;
  int ch = (int)rd(w, 22, 2);
  size_t at = 12;
  while (at + 8 <= w.size()) {
    uint32_t n = rd(w, at + 4, 4);
    if (!w.compare(at, 4, "data")) {
      uint32_t fr = n / (3 * ch);
      double s[2] = {0, 0};
      for (uint32_t i = 0; i < fr; ++i)
        for (int c = 0; c < ch; ++c) {
          int32_t v = (int32_t)(rd(w, at + 8 + (i * ch + c) * 3, 3) << 8) >> 8;
          s[c] += (double)v * v;
        }
      for (int c = 0; c < ch; ++c) rms[c] = fr ? std::sqrt(s[c] / fr) / 8388608.0 : 0;
      *frames = fr;
      return ch;
    }
    at += 8 + n + (n & 1);
  }
  return 0;
}

// ---- the fakes: a Rytm (a note on track t's channel sounds t on its stem) and a synth (AUDIO IN L / R)
struct Voice {
  bool on = false;
  int note = 0, vel = 0, stem = -1, track = 0;
  uint64_t at = 0, off = 0;
  double ph = 0;
};
static Voice g_rytm, g_synth;
static int g_rytm_on = 0, g_synth_on = 0, g_synth_off = 0, g_synth_port = -1, g_synth_ch = -1;
static int g_rytm_only = -1;           // >= 0: the fake Rytm sounds only for this note (a stock track: its pad's note;
                                       // 200: for none)
static double g_rytm_noise = 0;        // > 0: every Overbridge stem carries flat noise of this peak (0..1)
static double g_level = 1;             // scales both fakes' sound
static int g_quiet_below = 0;          // a note on under this velocity sounds 40 dB lower (a quiet low layer)
static int g_synth_silent = -1;        // >= 0: the fake synth does not sound this note (out of its range)
static int g_synth_min = 0, g_synth_max = 128;   // the fake synth sounds notes g_synth_min .. g_synth_max - 1 only
static double g_synth_noise = 0;       // > 0: AUDIO IN L / R carry flat noise of this peak (an input with nothing plugged in)
static bool g_usb_host = true;         // the computer's MIDI output is there (the Pi: a computer has configured the USB-C port)
static bool g_rytm_window = false;     // the unit's chromatic window (measured, OS 1.74): a track sounds only MIDI 12..59 (0..11
                                       // play other tracks, 60 and up nothing)
static int g_rytm_silent_note = -1;    // >= 0: the fake Rytm never sounds this note
static std::vector<int> g_rytm_notes;  // every note on sent to the fake Rytm on a track's channel, sounding or not
// the fake Rytm's mutes: CC 94 on a track's channel (1 = muted), as the song replay sends them; a modded Rytm answers a change with
// a 2D 05 report (queued: block() sends it, outside the hook); g_link false: the host link drops everything
static uint16_t g_mutes = 0;
static bool g_link = true, g_reports = false, g_report_due = false;
static int g_link_dropped = 0;
static std::vector<std::pair<int, int>> g_cc94;   // (channel, value) as they arrived
static std::vector<int> g_log_order;              // 1000 + channel for a CC 94 muted, 2000 + channel unmuted, else the note on's number
static double g_main_r_gain = 0.4, g_main_noise = 0;   // MAIN's R as a share of the stem (L is 0.7); a noise floor of this peak on both
static bool g_main_decor = false;                      // MAIN's R carries another tone (1.5 x the pitch) at a comparable level: a decorrelated stereo sound
static double g_main_echo_us = 0;                  // > 0: MAIN carries 3 delay repeats of the note, this far apart (20 ms bursts, halving)
static double g_main_tail_tau = 0;                // > 0 (s): MAIN carries a reverb tail of this tau after the note-off (the stem's is 80 ms)
static void fake_rytm(const uint8_t* m, int n) {   // hooks.to_rytm: the host link (SysEx dropped here)
  if (n != 3) return;
  if (!g_link) {
    ++g_link_dropped;
    return;
  }
  int ch = m[0] & 15;
  if ((m[0] & 0xF0) == 0xB0 && m[1] == 94 && ch < samp::kATracks) {
    g_cc94.push_back({ch, m[2]});
    g_log_order.push_back((m[2] ? 1000 : 2000) + ch);
    uint16_t was = g_mutes;
    g_mutes = (uint16_t)(m[2] ? g_mutes | 1 << ch : g_mutes & ~(1 << ch));
    if (g_mutes != was && g_reports) g_report_due = true;
    return;
  }
  if ((m[0] & 0xF0) == 0x90 && m[2]) {
    if (ch >= samp::kATracks) return;   // (the auto channel and beyond: no track)
    g_rytm_notes.push_back(m[1]);
    g_log_order.push_back(m[1]);
    if ((g_rytm_only >= 0 && m[1] != g_rytm_only) || (g_rytm_window && (m[1] < 12 || m[1] > 59)) || m[1] == g_rytm_silent_note) {
      g_rytm.on = false;   // a note that does not sound: the last one's tail ends with it (nothing rings into this take)
      return;
    }
    g_rytm.on = true, g_rytm.note = m[1], g_rytm.vel = m[2], g_rytm.stem = samp::track_stem(ch), g_rytm.track = ch;
    g_rytm.at = g_us + 6000, g_rytm.off = 0;
    ++g_rytm_on;
  } else if ((m[0] & 0xF0) == 0x80 || (m[0] & 0xF0) == 0x90) {
    g_rytm.off = g_us + 6000;
  }
}
static bool fake_midi_out(int port, const uint8_t* m, int n) {   // the platform's EXT outputs (the Pi: cores.cpp)
  if (port != samp::kPortUsb && port != samp::kPortDev) return false;
  if (n == 0) return port == samp::kPortUsb ? g_usb_host : true;
  if (n != 3) return false;
  g_synth_port = port, g_synth_ch = m[0] & 15;
  if ((m[0] & 0xF0) == 0x90 && m[2]) {
    g_synth.on = m[1] != g_synth_silent && m[1] >= g_synth_min && m[1] < g_synth_max, g_synth.note = m[1], g_synth.vel = m[2], g_synth.at = g_us + 3000, g_synth.off = 0;
    ++g_synth_on;
  } else {
    g_synth.off = g_us + 3000;
    ++g_synth_off;
  }
  return true;
}
static double g_rytm_hold_tau = 0;   // > 0 (us): the fake Rytm's sound falls while the note is held (a hit); 0: it holds (a pad)
static double sound(Voice& v, uint64_t t, double tau_us, double hold_tau_us = 0) {
  if (!v.on || t < v.at) return 0;
  double env = v.off && t > v.off ? std::exp(-(double)(t - v.off) / tau_us) : 1.0;
  if (hold_tau_us > 0) env *= std::exp(-(double)((v.off && t > v.off ? v.off : t) - v.at) / hold_tau_us);
  v.ph += 2 * M_PI * 440.0 * std::pow(2.0, (v.note - 69) / 12.0) / 48000;
  return 0.4 * v.vel / 127.0 * env * std::sin(v.ph) * g_level * (v.vel < g_quiet_below ? 0.01 : 1.0);
}

// One 250 us block: the Overbridge IN (the fakes' audio), the control core's tick, the card core's polls
static void block() {
  int32_t f[kBlock * 12] = {0};
  for (int k = 0; k < kBlock; ++k) {
    uint64_t t = g_us + k * 1000000ull / 48000;
    double r = sound(g_rytm, t, 80000, g_rytm_hold_tau), s = sound(g_synth, t, 120000);
    if (g_mutes >> g_rytm.track & 1) r = 0;   // a muted track sounds on neither its stem nor MAIN
    if (g_rytm.stem >= 0) f[k * 12 + 2 + g_rytm.stem] = (int32_t)(r * 2147483000.0);
    {   // MAIN: the track panned (L 0.7, R 0.4 of the stem), its reverb tail longer than the stem's
      double rm = r;
      if (g_main_tail_tau > 0 && g_rytm.off && t > g_rytm.off) rm = r * std::exp((double)(t - g_rytm.off) * (1.0 / 80000 - 1.0 / (g_main_tail_tau * 1e6)));
      if (g_main_echo_us > 0 && g_rytm.off && t > g_rytm.off) {
        double dt = (double)(t - g_rytm.off);
        int e = (int)(dt / g_main_echo_us + 0.5);
        if (e >= 1 && e <= 3 && std::fabs(dt - e * g_main_echo_us) < 10000) rm += 0.4 * g_rytm.vel / 127.0 * std::pow(0.5, e) * std::sin(g_rytm.ph) * g_level;
      }
      double rr = g_main_r_gain * rm;
      if (g_main_decor && g_rytm.on && !(g_mutes >> g_rytm.track & 1) && (!g_rytm.off || t < g_rytm.off) && t >= g_rytm.at)
        rr = 0.4 * g_rytm.vel / 127.0 * std::sin(1.5 * g_rytm.ph) * g_level;
      f[k * 12 + 0] = (int32_t)(0.7 * rm * 2147483000.0), f[k * 12 + 1] = (int32_t)(rr * 2147483000.0);
      if (g_main_noise > 0)
        for (int c = 0; c < 2; ++c) f[k * 12 + c] += (int32_t)(g_main_noise * (rand() / (double)RAND_MAX * 2 - 1) * 2147483000.0);
    }
    if (g_rytm_noise > 0)
      for (int c = 2; c < 10; ++c) f[k * 12 + c] += (int32_t)(g_rytm_noise * (rand() / (double)RAND_MAX * 2 - 1) * 2147483000.0);
    f[k * 12 + 10] = (int32_t)(s * 2147483000.0);          // AUDIO IN L
    f[k * 12 + 11] = (int32_t)(-0.5 * s * 2147483000.0);   // AUDIO IN R: half, inverted (told apart from L)
    if (g_synth_noise > 0)
      for (int c = 10; c < 12; ++c) f[k * 12 + c] += (int32_t)(g_synth_noise * (rand() / (double)RAND_MAX * 2 - 1) * 2147483000.0);
  }
  if (g_report_due) {   // a modded Rytm's 2D 05: its mute mask (bit k: track k + 1)
    g_report_due = false;
    uint8_t m[] = {0xf0, 0x7d, 0x52, 0x54, 0x2d, 1, 5, (uint8_t)(g_mutes & 0x7f), (uint8_t)(g_mutes >> 7 & 0x3f), 0xf7};
    host_sysex(m, (int)sizeof m);
  }
  if (samp::asamp_wants_in()) samp::asamp_in_block(f, kBlock, 12);
  for (int i = 0; i < 64 && msamp::step(); ++i) {}
  samp::tick();
  samp::asamp_tick();
  for (int i = 0; i < 4 && samp::poll(); ++i) {}
  for (int i = 0; i < 4 && samp::asamp_poll(); ++i) {}
  g_us += 250;
  host_fake_time(true, g_us);
}

// A 0x03 PARAMS report: voice vb & 7 plays machine vb & 0x78 with P1..P16 p
static void params(int vb, std::vector<float> p) {
  std::vector<uint8_t> m = {0xf0, 0x7d, 0x52, 0x54, 0x03, (uint8_t)vb};
  p.resize(16, 0);
  for (float x : p) {
    int i = (int)x;
    m.push_back(i), m.push_back((int)((x - i) * 128) & 0x7f);
  }
  m.push_back(0xf7);
  host_sysex(m.data(), (int)m.size());
}

// The page's plan with a short range (2 notes, 1 layer, 1 round robin, short hold and tail)
static void short_plan() {
  samp::Plan p = samp::asamp_plan();
  p.lo = 48, p.hi = 60, p.step = 12, p.nvel = 1, p.vels[0] = 100, p.rr = 1;
  p.hold_ms = 400, p.tail_ms = 400, p.gap_ms = 50, p.loop = true;
  samp::asamp_configure(p);
}
static void turn(int e, int d) { P.enc(e, d, false); }

// YES on the page, the run to its end; every take's WAV has sound in each channel; returns the status
static samp::AStatus run(const char* what, int want_ch, int want_takes = 2) {
  CHECK(P.key(0x44));
  samp::AStatus s;
  samp::asamp_status(&s);
  CHECK(s.state == samp::kATaking);
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kADone || s.state == samp::kAFailed || s.state == samp::kACancelled) break;
    block();
  }
  for (int i = 0; i < 400; ++i) block();
  printf("test_asamp: %s: state %d, %d/%d takes written, error '%s', %s\n", what, s.state, s.written, s.total, s.error,
         s.sfz);
  CHECK(s.state == samp::kADone && s.total == want_takes && s.written == want_takes && !s.error[0]);
  std::string t = slurp(s.sfz);
  CHECK(!t.empty());
  std::string dir = std::string(s.sfz).substr(0, std::string(s.sfz).rfind('/'));
  int regions = 0;
  for (size_t at = t.find("<region> sample="); at != std::string::npos; at = t.find("<region> sample=", at + 1), ++regions) {
    size_t e = t.find(' ', at + 16);
    std::string wav = dir + "/samples/" + t.substr(at + 16, e - at - 16);
    double r[2] = {0, 0};
    uint32_t fr = 0;
    int ch = wav_rms(slurp(wav), r, &fr);
    printf("test_asamp:   %s: %d ch, %u frames, rms %.3f %.3f\n", wav.c_str(), ch, fr, r[0], r[1]);
    CHECK(ch == want_ch && fr > 48000 / 4);
    for (int c = 0; c < ch; ++c) CHECK(r[c] > 0.01);   // not silent (normalised to -1 dBFS: well above)
  }
  CHECK(regions == want_takes);
  CHECK(P.key(0x45));   // NO on DONE: the plan again
  return s;
}

// ---- 1. the list knobs: one entry a detent, clamped at the ends, the same end however it is turned
static void test_steps() {
  samp::Plan p = samp::asamp_plan();
  p.src = samp::kAJuno, p.pat = 5;
  samp::asamp_configure(p);
  // all the way left, every way: always 6-OP FM, never another kind (the old (src + delta) & 3 landed on any)
  for (int d : {-1, -1, -1, -2, -5, -7, -64, -3}) {
    turn(0, d);
    CHECK(samp::asamp_plan().src == samp::kAFm);
  }
  // one kind a detent, in order, then EXT stays
  const samp::ASrc order[] = {samp::kAJuno, samp::kAVoice, samp::kATrack, samp::kAExt, samp::kAExt, samp::kAExt};
  for (samp::ASrc o : order) {
    turn(0, 1);
    CHECK(samp::asamp_plan().src == o);
  }
  for (int d : {5, 63, 1}) {
    turn(0, d);
    CHECK(samp::asamp_plan().src == samp::kAExt);
  }
  // a turn past an end keeps the entry (B not reset)
  samp::Plan q = samp::asamp_plan();
  q.midi_ch = 6, q.port = samp::kPortDev;
  samp::asamp_configure(q);
  turn(0, 1);
  CHECK(samp::asamp_plan().midi_ch == 6 && samp::asamp_plan().port == samp::kPortDev);
  // EXT's B: USB 1..16, DEV 1..16, RYTM 1..16, clamped; B pushed: the input L+R -> L -> R -> L+R
  turn(1, -100);
  CHECK(samp::asamp_plan().port == samp::kPortUsb && samp::asamp_plan().midi_ch == 0);
  turn(1, 17);
  CHECK(samp::asamp_plan().port == samp::kPortDev && samp::asamp_plan().midi_ch == 1);
  turn(1, 100);
  CHECK(samp::asamp_plan().port == samp::kPortRytm && samp::asamp_plan().midi_ch == 15);
  CHECK(samp::asamp_plan().in == samp::kInLR && P.key(0x71) && samp::asamp_plan().in == samp::kInL);
  CHECK(P.key(0x71) && samp::asamp_plan().in == samp::kInR && P.key(0x71) && samp::asamp_plan().in == samp::kInLR);
  // TRK's B: the 12 tracks BD..CB, clamped, the channel the track's
  turn(0, -1);
  CHECK(samp::asamp_plan().src == samp::kATrack && samp::asamp_plan().track == 0);
  CHECK(!samp::asamp_plan().chro && P.key(0x71) && samp::asamp_plan().chro);   // B pushed: CHRO, as the console's :chro
  CHECK(P.key(0x71) && !samp::asamp_plan().chro);
  for (int t = 1; t < samp::kATracks; ++t) {
    turn(1, 1);
    CHECK(samp::asamp_plan().track == t && samp::asamp_plan().midi_ch == t);
  }
  turn(1, 1), turn(1, 9);
  CHECK(samp::asamp_plan().track == samp::kATracks - 1);
  turn(1, -40);
  CHECK(samp::asamp_plan().track == 0);
  char sn[24], in[40];
  q = samp::asamp_plan();
  const char* names[samp::kATracks] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
  const int stems[samp::kATracks] = {0, 1, 2, 2, 3, 4, 5, 5, 6, 6, 7, 7};
  for (int t = 0; t < samp::kATracks; ++t) {
    q.track = t;
    samp::asamp_names(q, sn, sizeof sn, in, sizeof in);
    CHECK(!strcmp(sn, names[t]) && samp::track_stem(t) == stems[t]);
  }
  // FM's B: clamped to the list (the ROM's 96 here)
  turn(0, -10);
  turn(1, -5);
  CHECK(samp::asamp_plan().src == samp::kAFm && samp::asamp_plan().pat == 0);
  P.enc(1, 50, true);   // FUNC: 8 a detent
  CHECK(samp::asamp_plan().pat == samp::asamp_entries(samp::kAFm) - 1);
  // SAMPLE's knobs clamp as well: A from IN L/R to VOICE 8, B NOW..BAR, D TRANS..OFF
  const ui::ExtraPage& S = ui::kSampPage;
  S.enc(0, -100, false);
  CHECK(samp::config().src == samp::kSrcIn);
  S.enc(0, -1, false);
  CHECK(samp::config().src == samp::kSrcIn);
  S.enc(0, 1, false);
  CHECK(samp::config().src == samp::kSrcMain);
  S.enc(0, 100, false);
  CHECK(samp::config().src == samp::kSrcVoice && samp::config().sub == 7);
  S.enc(0, 3, false);
  CHECK(samp::config().src == samp::kSrcVoice && samp::config().sub == 7);
  S.enc(0, -100, false);
  S.enc(1, -9, false);
  CHECK(samp::config().start == samp::kManual);
  S.enc(1, 9, false);
  CHECK(samp::config().start == samp::kOnBar);
  S.enc(1, -9, false);
  S.enc(3, 9, false);
  CHECK(samp::config().slices == samp::kNoSlices);
  S.enc(3, -9, false);
  CHECK(samp::config().slices == samp::kTransients);
  printf("test_asamp: list knobs (one entry a detent, clamped ends) PASS\n");
}

// ---- 2. a whole run per source kind from the page: every take with sound in it
static void test_runs() {
  short_plan();
  // the Sidecar's engines (offline): 6-OP FM ROM 1, JUNO patch 4, a copy of voice 1
  turn(0, -10);
  turn(1, -200);
  CHECK(samp::asamp_plan().src == samp::kAFm);
  samp::AStatus s = run("6-OP FM", 1);
  CHECK(s.offline);
  turn(0, 1), turn(1, 4);
  CHECK(samp::asamp_plan().src == samp::kAJuno && samp::asamp_plan().pat == 4);
  run("JUNO", 1);
  params(kJuno | 0, {9, 64, 64, 64, 64, 64, 64, 127});   // voice 1 plays JUNO patch 10: its copy
  for (int i = 0; i < 40; ++i) block();
  turn(0, 1);
  CHECK(samp::asamp_plan().src == samp::kAVoice && samp::asamp_plan().voice == 0);
  run("VOICE 1", 1);
  // a Rytm track: CP (track 4, channel 4) sounds on the RS/CP stem (IN 4). Before: the 8 stems were the list and the
  // note went to channel stem + 1, so BT..CY/CB sent their notes to another track (BT's to CP ...): "no sound".
  hooks.to_rytm = fake_rytm;
  turn(0, 1), turn(1, 3);
  CHECK(samp::asamp_plan().src == samp::kATrack && samp::asamp_plan().track == 3 && samp::asamp_plan().midi_ch == 3);
  g_rytm_on = 0;
  s = run("TRK CP", 1, 1);   // (not chromatic: one note, the track's own pitch)
  CHECK(!s.offline && g_rytm_on == 1 && s.zones == 1);
  samp::Plan p = samp::asamp_plan();
  p.rr = 2;   // CY (track 11, channel 11) on the CY/CB stem (IN 9): 2 round robins of its one note
  samp::asamp_configure(p);
  turn(1, 7);
  CHECK(samp::asamp_plan().track == 10);
  g_rytm_on = 0;
  run("TRK CY", 1, 2);
  CHECK(g_rytm_on == 2);
  p = samp::asamp_plan();
  p.rr = 1;
  samp::asamp_configure(p);
  // an external synth: without a MIDI output the start refuses (no silent run); with one, on the USB-A device (stereo,
  // L+R) and on the computer's MIDI (mono, R)
  turn(0, 1);
  CHECK(samp::asamp_plan().src == samp::kAExt);
  samp::asamp_set_midi_out(nullptr);
  char err[100];
  samp::Plan e = samp::asamp_plan();
  e.port = samp::kPortUsb;
  CHECK(!samp::asamp_start(e, err, sizeof err) && strstr(err, "no MIDI out"));
  samp::asamp_set_midi_out(fake_midi_out);
  e.port = samp::kPortDev;
  CHECK(!samp::asamp_start(e, err, sizeof err) && strstr(err, "USB MIDI device"));   // none plugged in
  keys::source(0, true, "Synth");   // a USB MIDI device on the Pi's USB-A
  turn(1, -100), turn(1, 16 + 4);   // DEV 5
  CHECK(samp::asamp_plan().port == samp::kPortDev && samp::asamp_plan().midi_ch == 4 && samp::asamp_plan().in == samp::kInLR);
  g_synth_on = g_synth_off = 0;
  s = run("EXT DEV 5 L+R", 2);
  CHECK(g_synth_on == 2 && g_synth_off == 2 && g_synth_port == samp::kPortDev && g_synth_ch == 4 && !s.offline);
  std::string t = slurp(s.sfz);
  CHECK(t.find("pitch_keycenter=48") != std::string::npos && t.find("pitch_keycenter=60") != std::string::npos);
  {   // the stereo WAV interleaved right: R is -L/2 frame for frame (the fake's AUDIO IN R)
    std::string w = slurp(std::string(s.sfz).substr(0, std::string(s.sfz).rfind('/')) + "/samples/DEV-01_C5_v100_rr1.wav");
    size_t at = w.find("data") + 8;
    double err = 0, pk = 0;
    for (uint32_t i = 0; at + i * 6 + 6 <= w.size(); ++i) {
      double l = (int32_t)(rd(w, at + i * 6, 3) << 8) >> 8, r = (int32_t)(rd(w, at + i * 6 + 3, 3) << 8) >> 8;
      err = std::fmax(err, std::fabs(r + 0.5 * l)), pk = std::fmax(pk, std::fabs(l));
    }
    printf("test_asamp: stereo: |R + L/2| at most %.1f of a peak %.0f\n", err, pk);
    CHECK(pk > 4e6 && err < pk * 1e-3);
  }
  turn(1, -100);   // USB 1, input R
  CHECK(P.key(0x71) && P.key(0x71) && samp::asamp_plan().in == samp::kInR);
  run("EXT USB 1 R", 1);
  CHECK(g_synth_port == samp::kPortUsb && g_synth_ch == 0);
  keys::source(0, false, "");
  printf("test_asamp: a run per source kind (FM, JUNO, VOICE, TRK, EXT stereo / mono), every take sounding PASS\n");
}

// ---- 0. the arena's memory: every block over 512 KB that operator new[] hands out and delete[] takes back (Circle's
// largest bucket: a freed block over it is never used again, so on the Pi each one is lost until the restart)
static std::atomic<void*> g_big[16];
static std::atomic<int> g_big_freed{0};
void* operator new[](size_t n) {
  void* p = malloc(n ? n : 1);
  if (!p) abort();
  if (n > (512u << 10))
    for (auto& b : g_big) {
      void* z = nullptr;
      if (b.compare_exchange_strong(z, p)) break;
    }
  return p;
}
void operator delete[](void* p) noexcept {
  if (p)
    for (auto& b : g_big) {
      void* q = p;
      if (b.compare_exchange_strong(q, nullptr)) {
        ++g_big_freed;
        break;
      }
    }
  free(p);
}
void operator delete[](void* p, size_t) noexcept { operator delete[](p); }

namespace core {
namespace samp {
const float* test_arena();   // autosamp.cpp, with CORE_TEST_SEAMS: the takes' arena (nullptr: not taken yet)
int asamp_name_scans();      // autosamp.cpp, with CORE_TEST_SEAMS: the card scans for a default name's number so far
}
extern int test_big_allocs;  // host/platform_host.cpp, with CORE_TEST_SEAMS: big_alloc's blocks handed out
}  // namespace core

// A plan of notes lo..hi (one layer, one round robin), started and cancelled at once (offline: 6-OP FM)
static bool start_cancel(int lo, int hi, uint32_t hold_ms, char* err, int cap) {
  samp::Plan p;
  p.src = samp::kAFm, p.pat = 0;
  p.lo = lo, p.hi = hi, p.step = 1, p.nvel = 1, p.vels[0] = 100, p.rr = 1;
  p.hold_ms = hold_ms, p.tail_ms = 1000, p.gap_ms = 0;
  if (!samp::asamp_start(p, err, cap)) return false;
  samp::asamp_cancel();
  samp::AStatus s;
  for (int i = 0; i < 100000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kACancelled) break;
    block();
  }
  CHECK(s.state == samp::kACancelled);
  return true;
}
static void test_arena_memory() {
  char err[100];
  samp::AStatus s;
  const int freed0 = g_big_freed, big0 = test_big_allocs;   // (what the start-up freed and took)
  // a start refused for its plan (more than 512 takes) takes no memory
  samp::Plan big;
  big.lo = 0, big.hi = 127, big.step = 1, big.nvel = 8, big.rr = 4;
  for (int i = 0; i < 8; ++i) big.vels[i] = (uint8_t)(16 * i + 15);
  CHECK(!samp::asamp_start(big, err, sizeof err) && strstr(err, "more than"));
  CHECK(!samp::test_arena() && test_big_allocs == big0);   // (on the base: the 96 MB taken, and held)
  // the board without the room: the start says so and changes nothing (on the Pi: never Circle's out-of-memory halt)
  setenv("CORE_BIG_RAM_MB", "64", 1);   // (the arena is 96 MB)
  CHECK(!start_cancel(60, 61, 400, err, sizeof err) && strstr(err, "no memory"));
  samp::asamp_status(&s);
  CHECK(s.state == samp::kAIdle);
  unsetenv("CORE_BIG_RAM_MB");
  // the room back: plans that each need more than the one before (0.6 MB, 7 MB, 70 MB) share one arena; none freed
  CHECK(start_cancel(60, 61, 400, err, sizeof err));
  const float* arena0 = samp::test_arena();
  CHECK(arena0 && test_big_allocs == big0 + 1);
  CHECK(start_cancel(36, 47, 2000, err, sizeof err) && samp::test_arena() == arena0);
  CHECK(start_cancel(36, 107, 4000, err, sizeof err) && samp::test_arena() == arena0);
  CHECK(start_cancel(60, 61, 400, err, sizeof err) && samp::test_arena() == arena0);
  CHECK(g_big_freed == freed0 && test_big_allocs == big0 + 1);   // (one block from big_alloc, for every plan)
  printf("test_asamp: one arena, taken once at its largest and never freed; no room is a refusal PASS\n");
}

// ---- 0b. why a start never rewrites the takes under a block in flight (the sampler's arm() race): asamp_start passes
// only while the state is not taking / writing, and in every such moment nothing is capturing (the block's flag is set
// by the tick only while taking, and cleared at each take's tail, before the take count can reach its end). On the Pi
// the state leaves taking only in core 0's loop (asamp_poll), which never runs while core 0's IN interrupt is mid-block.
// Checked between every two blocks of a Rytm run, one to its end and one cancelled mid-take.
static void test_start_gate() {
  auto to_rytm0 = hooks.to_rytm;
  hooks.to_rytm = fake_rytm;
  samp::Plan p;
  p.src = samp::kATrack, p.track = 3, p.midi_ch = 3;
  p.nvel = 1, p.vels[0] = 100, p.rr = 2, p.hold_ms = 200, p.tail_ms = 200, p.gap_ms = 0;
  char err[100];
  for (int k = 0; k < 2; ++k) {
    CHECK(samp::asamp_start(p, err, sizeof err));
    int captured = 0, startable = 0;
    samp::AStatus s;
    for (int i = 0; i < 100000; ++i) {
      samp::asamp_status(&s);
      const bool open = s.state != samp::kATaking && s.state != samp::kAWriting;
      if (samp::asamp_wants_in()) {
        CHECK(s.state == samp::kATaking);
        ++captured;
      }
      if (open) {
        CHECK(!samp::asamp_wants_in());
        ++startable;
      }
      if (k == 1 && captured == 10) samp::asamp_cancel();
      if (open && startable > 400) break;
      block();
    }
    CHECK(captured > 10 && s.state == (k ? samp::kACancelled : samp::kADone));
  }
  hooks.to_rytm = to_rytm0;
  printf("test_asamp: a start can pass only while nothing is capturing (a run, a cancel) PASS\n");
}

// ---- 0c. the plan's clamps: another core's status never sees the step as asked (0: a divide by zero), and a gap
// given as -1 (49 days) is held to 20 s, so the run ends
namespace core {
namespace samp {
extern void (*test_start_seam)();   // autosamp.cpp, with CORE_TEST_SEAMS (core/Makefile)
extern bool test_pending_write_fails;   // likewise: the pending mutes file cannot be written
}
}  // namespace core
static samp::AStatus g_seen;
static void seam_status() { samp::asamp_status(&g_seen); }
static void test_clamps() {
  char err[100];
  samp::AStatus s;
  samp::Plan p;   // 6-OP FM (offline)
  p.lo = 36, p.hi = 96, p.step = 0, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 100, p.tail_ms = 100;
  samp::test_start_seam = seam_status;
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::test_start_seam = nullptr;
  CHECK(g_seen.zones == 61);   // (on the base: 1, the step 0 divided on arm64; a trap on x86)
  samp::asamp_cancel();
  for (int i = 0; i < 100000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kACancelled) break;
    block();
  }
  CHECK(s.state == samp::kACancelled);
  auto to_rytm0 = hooks.to_rytm;
  hooks.to_rytm = fake_rytm;
  samp::Plan r;
  r.src = samp::kATrack, r.track = 3, r.midi_ch = 3;
  r.nvel = 1, r.vels[0] = 100, r.rr = 2, r.hold_ms = 100, r.tail_ms = 100, r.gap_ms = (uint32_t)-1;
  CHECK(samp::asamp_start(r, err, sizeof err));
  const uint64_t us0 = g_us;
  for (int i = 0; i < 4 * 60000; ++i) {   // 60 s (two takes, each with its gap)
    samp::asamp_status(&s);
    if (s.state != samp::kATaking && s.state != samp::kAWriting) break;
    block();
  }
  printf("test_asamp: a gap of -1: the run %s after %llu ms\n", s.state == samp::kADone ? "done" : "not done",
         (unsigned long long)((g_us - us0) / 1000));
  CHECK(s.state == samp::kADone);
  hooks.to_rytm = to_rytm0;
  printf("test_asamp: the plan's clamps (step as status reads it, gap) PASS\n");
}

// ---- 0d. a cancel is shown only once its step has run: a start in between is refused, so the cancel step cannot
// overwrite the new run (before, render_step / asamp_poll said cancelled first and cancel_step said it again later,
// over a run started meanwhile: it showed cancelled and, for a Rytm or EXT source, a note-on got no note-off)
static std::string g_log;
static void log_keep(const char* l, int n) { g_log.append(l, n), g_log += '\n'; }
static void test_cancel_order() {
  char err[100];
  samp::AStatus s;
  g_log.clear();
  host_set_log_sink(log_keep);
  samp::Plan p;   // 6-OP FM (offline): render_step reaches the cancel at a take's end
  p.lo = 48, p.hi = 60, p.step = 12, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 100, p.tail_ms = 100;
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::asamp_cancel();
  for (int i = 0; i < 10000; ++i) {   // core 0's loop alone, one step at a time
    samp::asamp_status(&s);
    if (s.state != samp::kATaking && s.state != samp::kAWriting) break;
    samp::asamp_poll();
  }
  CHECK(s.state == samp::kACancelled && g_log.find(" cancelled (") != std::string::npos);   // (its step has run)
  CHECK(samp::asamp_start(p, err, sizeof err));   // a new run at once
  for (int i = 0; i < 3; ++i) samp::asamp_poll();
  samp::asamp_status(&s);
  CHECK(s.state == samp::kATaking);   // (on the base: cancelled, by the old run's cancel step)
  samp::asamp_cancel();
  for (int i = 0; i < 10000 && (s.state == samp::kATaking || s.state == samp::kAWriting); ++i) samp::asamp_poll(), samp::asamp_status(&s);
  CHECK(s.state == samp::kACancelled);
  host_set_log_sink(nullptr);
  printf("test_asamp: a cancel shows cancelled only once its step has run PASS\n");
}

// ---- 0e. the start never waits on the card on the control core (core 3): the instrument's folder is made by core 0's
// loop (asamp_poll) before the first take; a folder that cannot be made fails the run there, before any note is sent
static bool is_dir(const std::string& p) {
  struct stat st;
  return stat((g_card + p).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
static void test_start_off_card() {
  char err[100];
  samp::AStatus s;
  samp::Plan p;   // 6-OP FM (offline)
  p.lo = 48, p.hi = 60, p.step = 12, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 100, p.tail_ms = 100;
  snprintf(p.name, sizeof p.name, "DIRTEST");
  host_card_model(true);
  host_card_core(3);
  const uint64_t c3 = host_card_us(3);
  CHECK(samp::asamp_start(p, err, sizeof err));
  CHECK(host_card_us(3) == c3 && !is_dir("/MULTISAMPLE/DIRTEST/samples"));   // (on the base: mkdirs here, core 3)
  host_card_core(0);
  samp::asamp_poll();
  host_card_core(3);
  host_card_model(false);
  CHECK(is_dir("/MULTISAMPLE/DIRTEST/samples"));
  samp::asamp_cancel();
  for (int i = 0; i < 10000; ++i) {
    samp::asamp_status(&s);
    if (s.state != samp::kATaking && s.state != samp::kAWriting) break;
    block();
  }
  CHECK(s.state == samp::kACancelled);
  // EXT on USB, its folder blocked by a file of that name: the run fails before its first note
  CHECK(system(("touch '" + g_card + "/MULTISAMPLE/EXT_BLOCKED'").c_str()) == 0);
  samp::asamp_set_midi_out(fake_midi_out);
  samp::Plan e;
  e.src = samp::kAExt, e.port = samp::kPortUsb, e.midi_ch = 0, e.in = samp::kInL;
  e.lo = 60, e.hi = 60, e.nvel = 1, e.vels[0] = 100, e.rr = 1, e.hold_ms = 100, e.tail_ms = 100;
  snprintf(e.name, sizeof e.name, "EXT_BLOCKED");
  g_synth_on = 0;
  CHECK(samp::asamp_start(e, err, sizeof err));
  for (int i = 0; i < 100; ++i) block();
  samp::asamp_status(&s);
  CHECK(s.state == samp::kAFailed && strstr(s.error, "cannot make") && g_synth_on == 0);
  printf("test_asamp: the start makes no folder on the control core; one that cannot be made fails the run PASS\n");
}

// ---- a stock Rytm track: a take's run on the fake Rytm, started as the console does; its end status
static samp::AStatus run_track(int track, int rr, int chro) {
  hooks.to_rytm = fake_rytm;
  samp::Plan p;
  p.src = samp::kATrack, p.track = track, p.midi_ch = track, p.chro = chro != 0;
  snprintf(p.name, sizeof p.name, "RYTM_%s", kTrk[track]);   // (a fixed name: the paths below)
  p.lo = 24, p.hi = 48, p.step = 24;
  p.nvel = 1, p.vels[0] = 100, p.rr = rr, p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;
  char err[100];
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kADone || s.state == samp::kAFailed || s.state == samp::kACancelled) break;
    block();
  }
  for (int i = 0; i < 400; ++i) block();
  samp::asamp_status(&s);
  return s;
}
static bool exists(const std::string& rel) {
  struct stat st;
  return stat((g_card + rel).c_str(), &st) == 0;
}

// Noise only on every stem (a note that plays nothing): the run stops after the first take, with no gain, no file and
// no folder left. Before: the noise was normalised up to +60 dB and the run ended DONE with a noise file.
static void test_no_signal() {
  g_rytm_only = 200, g_rytm_noise = 6.5e-5;   // (no note sounds; the stems' floor: -83.8 dBFS, the unit's take)
  g_rytm_notes.clear();
  samp::AStatus s = run_track(5, 2, 0);   // LT, 2 round robins: both are taken, then the run stops
  printf("test_asamp: noise only: state %d, %d takes written, error '%s'\n", s.state, s.written, s.error);
  CHECK(s.state == samp::kAFailed);
  CHECK(!strncmp(s.error, "no signal", 9));
  CHECK(!strcmp(ui::samp_error_text(s.error), "NO SIGNAL"));
  CHECK(s.written == 0 && s.gain_db == 0);
  CHECK(g_rytm_notes.size() == 2);   // (the first note's two round robins; no take of a second note)
  CHECK(!exists("/MULTISAMPLE/RYTM_LT/RYTM_LT.sfz") && !exists("/MULTISAMPLE/RYTM_LT/samples"));
  CHECK(!exists("/MULTISAMPLE/RYTM_LT"));
  g_rytm_noise = 0;
  printf("test_asamp: a take under -60 dBFS stops the run (NO SIGNAL), nothing written, the folder removed PASS\n");
}

// A stock track plays its own sound only for note 36: the run sends 36 (the sound mapped on key 60), chromatic runs
// still send the plan's notes. Before: the run sent 60, the fake stayed silent, and the run failed.
static void test_trigger_note() {
  g_rytm_only = 36, g_rytm_noise = 0;
  g_rytm_notes.clear();
  samp::AStatus s = run_track(6, 1, 0);   // MT
  printf("test_asamp: note 36 only: state %d, %d takes written, error '%s'\n", s.state, s.written, s.error);
  CHECK(s.state == samp::kADone && s.written == 1 && !s.error[0]);
  CHECK(g_rytm_notes.size() == 1 && g_rytm_notes[0] == 36);
  std::string t = slurp(s.sfz);
  CHECK(t.find("pitch_keycenter=60") != std::string::npos);     // (the sample stays on C4)
  CHECK(t.find("notes 36..96 every 6") == std::string::npos);    // (the plan's unused defaults: not claimed)
  CHECK(t.find("note 36") != std::string::npos);
  // chromatic: the plan's own notes
  g_rytm_only = -1;
  g_rytm_notes.clear();
  s = run_track(7, 1, 1);   // HT
  CHECK(s.state == samp::kADone && s.written == 2);
  CHECK(g_rytm_notes.size() == 2 && g_rytm_notes[0] == 24 && g_rytm_notes[1] == 48);
  g_rytm_only = -1;
  printf("test_asamp: a stock track gets note 36 (chromatic runs the plan's notes), the .sfz says so PASS\n");
}

// A run's end status for a plan, started as the console does
static samp::AStatus run_plan(const samp::Plan& p) {
  char err[100];
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kADone || s.state == samp::kAFailed || s.state == samp::kACancelled) break;
    block();
  }
  for (int i = 0; i < 400; ++i) block();
  samp::asamp_status(&s);
  return s;
}

// The first take alone does not decide. An external synth that does not sound its lowest note, and a quiet low
// velocity layer: both leave that take out (or soft), the run goes on. Before: the run stopped as NO SIGNAL at take 1.
static void test_no_signal_first_note() {
  samp::asamp_set_midi_out(fake_midi_out);
  samp::Plan e;
  e.src = samp::kAExt, e.port = samp::kPortUsb, e.midi_ch = 0, e.in = samp::kInL;
  e.lo = 48, e.hi = 60, e.step = 12, e.nvel = 1, e.vels[0] = 100, e.rr = 1, e.hold_ms = 300, e.tail_ms = 300, e.gap_ms = 20;
  e.loop = false;
  snprintf(e.name, sizeof e.name, "EXT_SILENT_LOW");
  g_synth_silent = 48;
  samp::AStatus s = run_plan(e);
  g_synth_silent = -1;
  printf("test_asamp: EXT, lowest note silent: state %d, %d/%d takes written, error '%s'\n", s.state, s.written, s.total,
         s.error);
  CHECK(s.state == samp::kADone && !s.error[0] && s.written == 1 && s.total == 2);   // (the silent take is left out, not written)
  CHECK(exists("/MULTISAMPLE/EXT_SILENT_LOW/EXT_SILENT_LOW.sfz"));
  // a track at two layers: the low one under -60 dBFS (raw), the high one sounding
  hooks.to_rytm = fake_rytm;
  samp::Plan p;
  p.src = samp::kATrack, p.track = 4, p.midi_ch = 4, p.chro = false;
  p.nvel = 2, p.vels[0] = 20, p.vels[1] = 100, p.rr = 1, p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;
  g_rytm_only = -1, g_quiet_below = 40;
  g_rytm_notes.clear();
  s = run_plan(p);
  g_quiet_below = 0;
  printf("test_asamp: quiet low layer: state %d, %d/%d takes written, error '%s'\n", s.state, s.written, s.total, s.error);
  CHECK(s.state == samp::kADone && !s.error[0] && s.written == 2);
  CHECK(g_rytm_notes.size() == 2);
  printf("test_asamp: a silent lowest note / a quiet low layer does not stop the run PASS\n");
}

// The threshold: a first note peaking just under -60 dBFS stops, just over goes on
static void test_no_signal_boundary() {
  hooks.to_rytm = fake_rytm;
  samp::Plan p;
  p.src = samp::kATrack, p.track = 6, p.midi_ch = 6, p.chro = false;
  p.nvel = 1, p.vels[0] = 127, p.rr = 1, p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;   // (peak 0.4 * level)
  g_rytm_only = -1;
  g_level = 0.002228;   // 0.4 * level = -61 dBFS
  samp::AStatus s = run_plan(p);
  printf("test_asamp: -61 dBFS: state %d, error '%s'\n", s.state, s.error);
  CHECK(s.state == samp::kAFailed && !strncmp(s.error, "no signal", 9));
  g_level = 0.0028;     // -59 dBFS
  s = run_plan(p);
  printf("test_asamp: -59 dBFS: state %d, error '%s'\n", s.state, s.error);
  CHECK(s.state == samp::kADone && !s.error[0]);
  g_level = 1;
  printf("test_asamp: -61 dBFS stops (NO SIGNAL), -59 dBFS goes on PASS\n");
}

// A folder that holds anything is kept when the run stops: the removes take an empty directory only
static void test_no_signal_keeps_files() {
  CHECK(system(("mkdir -p '" + g_card + "/MULTISAMPLE/RYTM_LT/samples' && echo x > '" + g_card +
                "/MULTISAMPLE/RYTM_LT/RYTM_LT.sfz' && echo x > '" + g_card + "/MULTISAMPLE/RYTM_LT/samples/keep.wav'").c_str()) == 0);
  g_rytm_only = 200, g_rytm_noise = 6.5e-5;
  samp::AStatus s = run_track(5, 1, 0);
  g_rytm_only = -1, g_rytm_noise = 0;
  CHECK(s.state == samp::kAFailed && !strncmp(s.error, "no signal", 9));
  CHECK(exists("/MULTISAMPLE/RYTM_LT/RYTM_LT.sfz") && !exists("/MULTISAMPLE/RYTM_LT/RYTM_LT.sfz.old") && exists("/MULTISAMPLE/RYTM_LT/samples/keep.wav"));   // (nothing was written: the folder is as it was)
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_LT'").c_str()) == 0);
  printf("test_asamp: a stopped run keeps a folder that holds files PASS\n");
}

// The take files carry the Rytm's note names (MIDI 0 = C0, 60 = C5; sharps as Cs); the .sfz stays numeric (the SFZ
// standard reads its numbers the same whatever the files are called)
static void test_take_file_names() {
  g_rytm_only = -1, g_rytm_noise = 0;
  samp::Plan p;
  p.src = samp::kATrack, p.track = 0, p.midi_ch = 0, p.chro = true;
  snprintf(p.name, sizeof p.name, "RYTM_BD");
  p.lo = 12, p.hi = 36, p.step = 12, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;
  hooks.to_rytm = fake_rytm;
  samp::AStatus s = run_plan(p);
  CHECK(s.state == samp::kADone && s.written == 3);
  CHECK(exists("/MULTISAMPLE/RYTM_BD/samples/RYTM_BD_C1_v100_rr1.wav") && exists("/MULTISAMPLE/RYTM_BD/samples/RYTM_BD_C2_v100_rr1.wav") &&
        exists("/MULTISAMPLE/RYTM_BD/samples/RYTM_BD_C3_v100_rr1.wav"));
  std::string t = slurp(s.sfz);
  CHECK(t.find("sample=RYTM_BD_C1_v100_rr1.wav lokey=0 hikey=18 pitch_keycenter=12 ") != std::string::npos);
  CHECK(t.find("pitch_keycenter=36") != std::string::npos && t.find("notes 12..36 every 12") != std::string::npos);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_BD'").c_str()) == 0);
  p.lo = p.hi = 13;   // a sharp: C#1, "Cs1" in a file name
  s = run_plan(p);
  CHECK(s.state == samp::kADone && s.written == 1 && exists("/MULTISAMPLE/RYTM_BD/samples/RYTM_BD_Cs1_v100_rr1.wav"));
  CHECK(slurp(s.sfz).find("pitch_keycenter=13") != std::string::npos);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_BD'").c_str()) == 0);
  printf("test_asamp: take files named C1 / C2 / C3 / Cs1, the .sfz numeric PASS\n");
}

// The console's notes: are typed the way they are shown (c3 = 36, c5 = 60); the web default "c3:c7:3" is the notes the
// old "c2:c6:3" meant
static void test_console_notes() {
  char o[400];
  samp::asamp_reset();
  samp::asamp_command("asamp=notes:c3:c7:3", o, sizeof o);
  CHECK(samp::asamp_plan().lo == 36 && samp::asamp_plan().hi == 84 && samp::asamp_plan().step == 3);
  samp::asamp_command("asamp=notes:c1:b4", o, sizeof o);
  CHECK(samp::asamp_plan().lo == 12 && samp::asamp_plan().hi == 59);
  samp::asamp_command("asamp=notes:0:127:12", o, sizeof o);
  CHECK(samp::asamp_plan().lo == 0 && samp::asamp_plan().hi == 127);
  samp::asamp_command("asamp=notes:c#2:g9", o, sizeof o);
  CHECK(samp::asamp_plan().lo == 25 && samp::asamp_plan().hi == 115);
  samp::asamp_command("asamp=notes:c-1:c2", o, sizeof o);   // below C0: not a note
  CHECK(strstr(o, "notes:LO:HI") && samp::asamp_plan().lo == 25);
  samp::asamp_reset();
  printf("test_asamp: console notes c3 = 36, c5 = 60, c-1 refused PASS\n");
}

// ---- a Rytm track played chromatically sounds MIDI 12..59 only (measured on the unit's OS 1.74 in the emulator, on
// the track's own channel and on the auto channel alike): 0..11 play the tracks 1..12, 60 and up play nothing
static void turn_to_track() {   // the page's SRC knob from 6-OP FM to TRK
  samp::asamp_configure(samp::Plan());
  for (int i = 0; i < 3; ++i) turn(0, 1);
  CHECK(samp::asamp_plan().src == samp::kATrack);
}
static void cancel_and_wait() {
  samp::asamp_cancel();
  samp::AStatus s;
  for (int i = 0; i < 100000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kACancelled) break;
    block();
  }
  CHECK(s.state == samp::kACancelled);
}
static void test_chro_page_bounds() {
  turn_to_track();
  CHECK(P.key(0x71) && samp::asamp_plan().chro);   // B pushed: CHRO on
  CHECK(samp::asamp_plan().lo == 12 && samp::asamp_plan().hi == 59);   // (the default plan's 36 .. 96 pulled in)
  turn(2, -100), P.enc(2, -9, true);
  CHECK(samp::asamp_plan().lo == 12);
  turn(3, 100), P.enc(3, 9, true);
  CHECK(samp::asamp_plan().hi == 59);
  turn(2, 100);   // LO can rise to HI, HI can fall to LO, both inside the window
  CHECK(samp::asamp_plan().lo == 59);
  turn(3, -100), turn(2, -100), turn(3, 100);
  CHECK(samp::asamp_plan().lo == 12 && samp::asamp_plan().hi == 59);
  CHECK(P.key(0x71) && !samp::asamp_plan().chro);   // CHRO off: the bounds are free again
  turn(2, -100), turn(3, 200);
  CHECK(samp::asamp_plan().lo == 0 && samp::asamp_plan().hi == 127);
  // another kind of source is never held to the window
  samp::asamp_configure(samp::Plan());
  turn(2, -100), turn(3, 200);
  CHECK(samp::asamp_plan().src == samp::kAFm && samp::asamp_plan().lo == 0 && samp::asamp_plan().hi == 127);
  // the console's chro: the same
  char o[400];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3:3:chro", o, sizeof o);
  CHECK(samp::asamp_plan().chro && samp::asamp_plan().lo == 12 && samp::asamp_plan().hi == 59);
  samp::asamp_command("asamp=notes:c2:c4", o, sizeof o);   // (what is typed after stays)
  CHECK(samp::asamp_plan().lo == 24 && samp::asamp_plan().hi == 48);
  samp::asamp_configure(samp::Plan());
  printf("test_asamp: a chromatic track's LO / HI default to 12..59 and stay inside it (the page and the console) PASS\n");
}

static samp::Plan chro_plan(int lo, int hi, int step) {
  samp::Plan p;
  p.src = samp::kATrack, p.track = 2, p.midi_ch = 2, p.chro = true;
  snprintf(p.name, sizeof p.name, "RYTM_RS");
  p.lo = lo, p.hi = hi, p.step = step, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;
  return p;
}
static void test_chro_start_clamps() {
  g_rytm_window = true, g_rytm_only = -1, g_rytm_noise = 0;
  g_rytm_notes.clear();
  g_log.clear();
  host_set_log_sink(log_keep);
  char o[400];
  samp::asamp_command("asamp=src:track:3:3:chro", o, sizeof o);
  samp::asamp_command("asamp=notes:0:127:12", o, sizeof o);
  samp::Plan p = samp::asamp_plan();
  p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;
  samp::AStatus s = run_plan(p);
  host_set_log_sink(nullptr);
  CHECK(s.state == samp::kADone && s.written == 4 && s.zones == 4);
  CHECK(g_rytm_notes == (std::vector<int>{12, 24, 36, 48}));   // (60 and up are outside: never sent)
  CHECK(samp::asamp_plan().lo == 0 && samp::asamp_plan().hi == 127);   // (the console's plan is left as typed)
  CHECK(g_log.find("held to the chromatic window 12..59") != std::string::npos);
  CHECK(slurp(s.sfz).find("notes 12..59 every 12") != std::string::npos);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  // a plan wholly outside the window is refused, nothing sent
  g_rytm_notes.clear();
  char err[100];
  p = chro_plan(70, 90, 6);
  CHECK(!samp::asamp_start(p, err, sizeof err) && !strncmp(err, "notes outside", 13));
  CHECK(!strcmp(ui::samp_error_text(err), "OUTSIDE C1-B4") && strlen(ui::samp_error_text(err)) <= 13);
  p = chro_plan(0, 11, 1);
  CHECK(!samp::asamp_start(p, err, sizeof err) && !strncmp(err, "notes outside", 13));
  CHECK(g_rytm_notes.empty());
  // a plan that only touches the window is clamped, not refused
  p = chro_plan(59, 90, 6);
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s2;
  samp::asamp_status(&s2);
  CHECK(s2.zones == 1);   // (59 only)
  cancel_and_wait();
  g_rytm_window = false;
  printf("test_asamp: a chromatic start holds the notes to 12..59 and says so; a plan outside is refused PASS\n");
}

// Notes 0..11 are silent on the unit: the first note judged is the first one inside the window, so a LO under 12 no
// longer fails the run as "no signal"
static void test_chro_first_note_in_window() {
  g_rytm_window = true, g_rytm_only = -1, g_rytm_noise = 0;
  g_rytm_notes.clear();
  samp::AStatus s = run_plan(chro_plan(0, 59, 12));
  CHECK(s.state == samp::kADone && s.written == 4 && !s.error[0]);
  CHECK(!g_rytm_notes.empty() && g_rytm_notes[0] == 12);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  g_rytm_window = false;
  printf("test_asamp: the first note judged is the first inside the window (LO 0 runs) PASS\n");
}

// Every take silent on a chromatic run: the message says what to set; the plain run keeps "no signal"
static void test_chro_silent_hint() {
  g_rytm.on = false;   // (the last test's note must not ring into this one)
  g_rytm_only = 200, g_rytm_noise = 6.5e-5;
  samp::AStatus s = run_plan(chro_plan(24, 48, 12));
  g_rytm_only = -1, g_rytm_noise = 0;
  printf("test_asamp: chromatic, all silent: state %d, error '%s'\n", s.state, s.error);
  CHECK(s.state == samp::kAFailed && strstr(s.error, "CHROMATIC") && strstr(s.error, "Sound settings"));
  CHECK(!strcmp(ui::samp_error_text(s.error), "NOT CHROMATIC") && strlen(s.error) < sizeof s.error);
  CHECK(!exists("/MULTISAMPLE/RYTM_RS"));
  g_rytm_only = 200, g_rytm_noise = 6.5e-5;
  s = run_track(5, 1, 0);   // (not chromatic: the old text, nothing about CHROMATIC)
  g_rytm_only = -1, g_rytm_noise = 0;
  CHECK(s.state == samp::kAFailed && !strncmp(s.error, "no signal", 9) && !strstr(s.error, "CHROMATIC"));
  printf("test_asamp: every take silent on a chromatic run says to set CHROMATIC; a plain run says no signal PASS\n");
}

// A note that never sounds is named, not left out quietly: the status, the console line, the JSON, the log, the DONE page
static void test_silent_notes_named() {
  g_rytm_window = false, g_rytm_only = -1, g_rytm_noise = 0, g_rytm_silent_note = 24;
  g_log.clear();
  host_set_log_sink(log_keep);
  {   // (a draw while idle: the page leaves its plan view)
    static ui::Canvas c0;
    c0.clear();
    P.draw(c0, 0, 1, 900);
  }
  samp::AStatus s = run_plan(chro_plan(12, 48, 12));
  host_set_log_sink(nullptr);
  g_rytm_silent_note = -1;
  printf("test_asamp: silent note 24: state %d, %d/%d written, error '%s'\n", s.state, s.written, s.total, s.error);
  CHECK(s.state == samp::kADone && s.written == 3 && s.total == 4);
  CHECK(s.nsilent == 1 && s.silent[0] == 24);
  char o[600];
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(strstr(o, "silent C2"));
  samp::asamp_json(o, sizeof o);
  CHECK(strstr(o, "\"silent\":[24]"));
  CHECK(g_log.find("(1 silent left out)") != std::string::npos && g_log.find("silent notes: C2") != std::string::npos);
  static ui::Canvas c;   // the DONE view: a row names it
  c.clear();
  P.draw(c, 0, 1, 1000);
  bool row = false;
  for (int i = 0; i < ui::kTextSlots; ++i) row = row || !strcmp(c.txt[i].s, "SILENT C2");
  CHECK(row);
  // the same run without a silent note: the row says the instrument is in the pool, nothing about silence
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  s = run_plan(chro_plan(12, 48, 12));
  CHECK(s.nsilent == 0 && s.written == 4);
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(!strstr(o, "silent ") && (samp::asamp_json(o, sizeof o), strstr(o, "\"silent\":[]")));
  c.clear();
  P.draw(c, 0, 1, 1000);
  row = false;
  for (int i = 0; i < ui::kTextSlots; ++i) row = row || strstr(c.txt[i].s, "SILENT");
  CHECK(!row);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  printf("test_asamp: a silent note is named (status, console, JSON, log, the DONE row) PASS\n");
}

// Many silent notes: the row stays inside its 25 characters and counts the rest
static void test_silent_notes_fit_the_row() {
  samp::AStatus a;
  memset(&a, 0, sizeof a);
  for (int n = 12; n < 32; ++n) a.silent[a.nsilent++] = (uint8_t)n;   // 20 notes
  char b[64];
  ui::samp_silent_text(a, b, sizeof b);
  printf("test_asamp: 20 silent notes: '%s'\n", b);
  CHECK(strlen(b) <= 25 && !strncmp(b, "SILENT C1 C#1", 13));
  char* plus = strrchr(b, '+');   // "... +N": the names that did not fit
  CHECK(plus && plus > b && plus[-1] == ' ' && atoi(plus + 1) >= 1);
  int shown = 0;
  for (char* t = strtok(b + 7, " "); t && t[0] != '+'; t = strtok(nullptr, " ")) ++shown;
  CHECK(shown >= 2 && shown + atoi(plus + 1) == 20);
  a.nsilent = 2, a.silent[0] = 13, a.silent[1] = 60;
  ui::samp_silent_text(a, b, sizeof b);
  CHECK(!strcmp(b, "SILENT C#1 C5"));
  // a whole run: only note 12 sounds, the other 47 are named as far as the row reaches (the page's fit check watches it)
  g_rytm_window = false, g_rytm_only = 12, g_rytm_noise = 0;
  {
    static ui::Canvas c0;
    c0.clear();
    P.draw(c0, 0, 1, 1800);   // (idle: the page's plan view first)
  }
  samp::AStatus s = run_plan(chro_plan(12, 59, 1));
  g_rytm_only = -1;
  printf("test_asamp: 47 silent notes: state %d, %d written, %d silent, error '%s'\n", s.state, s.written, s.nsilent, s.error);
  CHECK(s.state == samp::kADone && s.written == 1 && s.nsilent == 47);
  static ui::Canvas c;
  c.clear();
  P.draw(c, 0, 1, 2000);
  const char* row = nullptr;
  for (int i = 0; i < ui::kTextSlots; ++i)
    if (!strncmp(c.txt[i].s, "SILENT", 6)) row = c.txt[i].s;
  CHECK(row && strlen(row) <= 25 && strrchr(row, '+') && atoi(strrchr(row, '+') + 1) > 30);
  char o[1200];
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(strstr(o, "silent C#1 D1") && strstr(o, " +31"));   // (the console line names 16, then counts the rest; the log has more)
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  printf("test_asamp: the silent row fits 25 characters and ends with +N PASS\n");
}

// A source that is not a chromatic track keeps its whole range
static void test_clamp_non_track_unchanged() {
  char err[100];
  samp::Plan p;   // 6-OP FM (offline)
  p.lo = 0, p.hi = 127, p.step = 12, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 100, p.tail_ms = 100;
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  samp::asamp_status(&s);
  CHECK(s.zones == 11);
  samp::asamp_cancel();
  for (int i = 0; i < 100000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kACancelled) break;
    block();
  }
  CHECK(s.state == samp::kACancelled);
  samp::asamp_set_midi_out(fake_midi_out);
  samp::Plan e;
  e.src = samp::kAExt, e.port = samp::kPortUsb, e.midi_ch = 0, e.in = samp::kInL;
  e.lo = 0, e.hi = 127, e.step = 12, e.nvel = 1, e.vels[0] = 100, e.rr = 1, e.hold_ms = 100, e.tail_ms = 100;
  CHECK(samp::asamp_start(e, err, sizeof err));
  samp::asamp_status(&s);
  CHECK(s.zones == 11);
  samp::asamp_cancel();
  for (int i = 0; i < 100000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kACancelled) break;
    block();
  }
  CHECK(s.state == samp::kACancelled);
  printf("test_asamp: EXT and the Sidecar's own sources keep 0..127 PASS\n");
}

// ---- EXT over the computer's USB-C with nothing connected. The Pi's output answered "the gadget object exists",
// not "a computer has configured the port": the run started and recorded silence. The core asks the platform (the
// fake's g_usb_host is the Pi's g_bComputerHostUp); only a Pi shows the real flag (docs/SAMPLING.md)
static samp::Plan ext_plan(int lo, int hi, int step, int rr) {
  samp::Plan e;
  e.src = samp::kAExt, e.port = samp::kPortUsb, e.midi_ch = 9, e.in = samp::kInLR;
  snprintf(e.name, sizeof e.name, "EXT_CH10");
  e.lo = lo, e.hi = hi, e.step = step, e.nvel = 1, e.vels[0] = 100, e.rr = rr, e.hold_ms = 300, e.tail_ms = 300, e.gap_ms = 20, e.loop = false;
  return e;
}
static void test_ext_usb_no_host_refused() {
  samp::asamp_set_midi_out(fake_midi_out);
  char err[100];
  samp::Plan e = ext_plan(48, 60, 12, 1);
  g_usb_host = false;
  g_synth_on = 0;
  CHECK(!samp::asamp_start(e, err, sizeof err));
  printf("test_asamp: EXT USB, no host: refused '%s'\n", err);
  CHECK(!strncmp(err, "no computer on USB", 18) && !strcmp(ui::samp_error_text(err), "NO USB HOST"));
  CHECK(g_synth_on == 0);
  keys::source(0, true, "Synth");   // a device on the USB-A ports is still a way out
  e.port = samp::kPortDev;
  CHECK(samp::asamp_start(e, err, sizeof err));
  cancel_and_wait();
  keys::source(0, false, "");
  g_usb_host = true;   // a host configured the port: the same plan starts again
  e.port = samp::kPortUsb;
  CHECK(samp::asamp_start(e, err, sizeof err));
  cancel_and_wait();
  // a platform with no output at all keeps the old wording
  samp::asamp_set_midi_out(nullptr);
  CHECK(!samp::asamp_start(e, err, sizeof err) && strstr(err, "no MIDI out"));
  samp::asamp_set_midi_out(fake_midi_out);
  printf("test_asamp: EXT on USB is refused while no computer has set the port up (NO USB HOST) PASS\n");
}

// Every take of the first two notes silent (an input with nothing on it, with or without a noise floor): the run
// stops there, not after eight takes and a +60 dB noise file
static void test_ext_all_silent_early_stop() {
  samp::asamp_set_midi_out(fake_midi_out);
  for (int noisy = 0; noisy < 2; ++noisy) {
    g_level = 0, g_synth_noise = noisy ? 6.5e-5 : 0;
    g_synth.on = false;
    g_synth_on = 0;
    samp::AStatus s = run_plan(ext_plan(48, 84, 12, 2));
    g_level = 1, g_synth_noise = 0;
    printf("test_asamp: EXT, nothing on AUDIO IN%s: state %d, %d notes sent, error '%s'\n", noisy ? " (a noise floor)" : "", s.state, g_synth_on, s.error);
    CHECK(s.state == samp::kAFailed && !strncmp(s.error, "no signal", 9) && strstr(s.error, "first two notes"));
    CHECK(!strcmp(ui::samp_error_text(s.error), "NO SIGNAL"));
    CHECK(g_synth_on == 4);   // (two notes of two round robins; no third)
    CHECK(s.written == 0 && !exists("/MULTISAMPLE/EXT_CH10/EXT_CH10.sfz") && !exists("/MULTISAMPLE/EXT_CH10"));
  }
  printf("test_asamp: EXT with nothing on AUDIO IN stops after the first two notes PASS\n");
}

// The first two notes both silent stop the run even when the third sounds (the rule: a synth that starts higher raises LO)
static void test_ext_first_two_silent_third_sounds() {
  samp::asamp_set_midi_out(fake_midi_out);
  g_synth_min = 72;   // 48 and 60 are below the synth's range
  g_synth_on = 0;
  samp::AStatus s = run_plan(ext_plan(48, 84, 12, 1));
  g_synth_min = 0;
  CHECK(s.state == samp::kAFailed && strstr(s.error, "first two notes") && g_synth_on == 2);
  // the lowest note alone silent goes on (test_no_signal_first_note); a synth that drops out later is not stopped
  g_synth_max = 72;   // 72 and 84 are above it: taken, silent, named
  g_synth_on = 0;
  s = run_plan(ext_plan(48, 84, 12, 1));
  g_synth_max = 128;
  printf("test_asamp: EXT drops out after two notes: state %d, %d/%d written, %d silent\n", s.state, s.written, s.total, s.nsilent);
  CHECK(s.state == samp::kADone && s.written == 2 && s.total == 4 && g_synth_on == 4);
  CHECK(s.nsilent == 2 && s.silent[0] == 72 && s.silent[1] == 84);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/EXT_CH10'").c_str()) == 0);
  printf("test_asamp: EXT: two silent notes stop the run; a synth that drops out later does not, and its silent notes are named PASS\n");
}

// ---- a loop only for a sound that holds: a Rytm track that falls while it is held (a slow decay) gets no loop in any
// take; one that holds (a pad) does, and the loop the .sfz names is the WAV's smpl chunk's
static samp::Plan loop_plan() {
  samp::Plan p = chro_plan(48, 59, 4);   // 48, 52, 56: 130 .. 207 Hz (the loop finder looks for periods up to 30 Hz)
  p.hold_ms = 1500, p.tail_ms = 600, p.loop = true;
  return p;
}
static void test_track_hit_no_loop() {
  g_rytm_only = -1, g_rytm_noise = 0, g_rytm_window = false, g_rytm_hold_tau = 1.8e6;   // tau 1.8 s: inside +-3 dB of its mean
  g_rytm.on = false;
  samp::AStatus s = run_plan(loop_plan());
  g_rytm_hold_tau = 0;
  std::string t = slurp(s.sfz);
  printf("test_asamp: a slow decay (tau 1.8 s): state %d, %d takes written, %d loops\n", s.state, s.written, s.loops);
  CHECK(s.state == samp::kADone && s.written == 3 && s.loops == 0);
  CHECK(t.find("loop_mode=loop_sustain") == std::string::npos && t.find("loop_mode=no_loop") != std::string::npos);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  printf("test_asamp: a Rytm track that decays while held gets no loops PASS\n");
}
static void test_track_pad_loops() {
  g_rytm_only = -1, g_rytm_noise = 0, g_rytm_window = false, g_rytm_hold_tau = 0;
  g_rytm.on = false;
  samp::AStatus s = run_plan(loop_plan());
  std::string t = slurp(s.sfz);
  printf("test_asamp: a held pad: state %d, %d takes written, %d loops\n", s.state, s.written, s.loops);
  CHECK(s.state == samp::kADone && s.written == 3 && s.loops == 3);
  size_t at = t.find("loop_start=");
  CHECK(at != std::string::npos);
  uint32_t ls = (uint32_t)atoi(t.c_str() + at + 11), le = (uint32_t)atoi(t.c_str() + t.find("loop_end=", at) + 9);
  size_t sa = t.find("sample=") + 7;
  std::string w = slurp("/MULTISAMPLE/RYTM_RS/samples/" + t.substr(sa, t.find(' ', sa) - sa));
  CHECK(w.size() > 112 && w.substr(36, 4) == "smpl");
  printf("test_asamp: the .sfz's loop %u..%u, the WAV's smpl chunk %u..%u\n", ls, le, rd(w, 36 + 8 + 44, 4), rd(w, 36 + 8 + 48, 4));
  CHECK(rd(w, 36 + 8 + 44, 4) == ls && rd(w, 36 + 8 + 48, 4) == le && le > ls + 4800);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  printf("test_asamp: a held Rytm track loops, the .sfz and the WAV agree PASS\n");
}

// LOOP is off for a Rytm track source (a hit has none to find) and back on for the others, on the page and the console
static void test_loop_default_off_for_track() {
  samp::asamp_configure(samp::Plan());
  CHECK(samp::asamp_plan().loop);
  for (int i = 0; i < 3; ++i) turn(0, 1);   // FM -> JUNO -> VOICE -> TRK
  CHECK(samp::asamp_plan().src == samp::kATrack && !samp::asamp_plan().loop);
  CHECK(P.key(0x74) && samp::asamp_plan().loop);   // E pushed: on again, kept
  turn(1, 1);
  CHECK(samp::asamp_plan().loop);
  turn(0, 1);   // EXT
  CHECK(samp::asamp_plan().src == samp::kAExt && samp::asamp_plan().loop);
  turn(0, -1);
  CHECK(samp::asamp_plan().src == samp::kATrack && !samp::asamp_plan().loop);   // (back to a track: off again)
  turn(0, -1);
  CHECK(samp::asamp_plan().src == samp::kAVoice && samp::asamp_plan().loop);
  char o[400];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3", o, sizeof o);
  CHECK(!samp::asamp_plan().loop && strstr(o, "loop off"));
  samp::asamp_command("asamp=loop:on", o, sizeof o);
  CHECK(samp::asamp_plan().loop);
  samp::asamp_command("asamp=src:track:4", o, sizeof o);   // (the same source again: what was set stays)
  CHECK(samp::asamp_plan().loop);
  samp::asamp_command("asamp=src:fm:0", o, sizeof o);
  CHECK(samp::asamp_plan().loop);
  samp::asamp_command("asamp=loop:off", o, sizeof o);
  samp::asamp_command("asamp=src:track:3", o, sizeof o);
  samp::asamp_command("asamp=src:ext:usb:1", o, sizeof o);
  CHECK(samp::asamp_plan().loop);   // (leaving a track: on)
  samp::asamp_command("asamp=loop:off", o, sizeof o);   // the user's choice stays across sources that are no track, as on the page
  samp::asamp_command("asamp=src:juno:3", o, sizeof o);
  samp::asamp_command("asamp=src:fm:1", o, sizeof o);
  CHECK(!samp::asamp_plan().loop);
  samp::asamp_configure(samp::Plan());
  printf("test_asamp: LOOP defaults off for a Rytm track source, on for the others (page and console) PASS\n");
}

// A tiny JSON check: balanced braces / brackets outside strings, strings closed, nothing after the object
static bool json_ok(const char* t) {
  int depth = 0;
  bool str = false;
  for (const char* p = t; *p; ++p) {
    if (str) {
      if (*p == '\\') ++p;
      else if (*p == '"') str = false;
      continue;
    }
    if (*p == '"') str = true;
    else if (*p == '{' || *p == '[') ++depth;
    else if (*p == '}' || *p == ']') {
      if (--depth < 0) return false;
      if (depth == 0 && p[1]) return false;
    }
  }
  return depth == 0 && !str && t[0] == '{';
}

// Every silent note is in the status, but what goes out is bounded by construction: /status holds the sampler's and the
// auto-sampler's JSON in one fixed buffer, the console's reply in another (480 bytes on the Pi)
static void test_silent_list_bounded() {
  samp::asamp_set_midi_out(fake_midi_out);
  g_synth_min = 0, g_synth_max = 2;   // two notes of 128 sound (a run is stopped when the first two are silent)
  samp::Plan e = ext_plan(0, 127, 1, 1);
  e.hold_ms = 100, e.tail_ms = 100, e.gap_ms = 0;
  snprintf(e.name, sizeof e.name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ01234");   // 31 characters
  samp::AStatus s = run_plan(e);
  g_synth_min = 0, g_synth_max = 128;
  printf("test_asamp: 126 silent notes: state %d, %d written, %d silent\n", s.state, s.written, s.nsilent);
  CHECK(s.state == samp::kADone && s.written == 2 && s.nsilent == 126);
  char j[2000];
  int n = samp::asamp_json(j, sizeof j);
  printf("test_asamp: its JSON is %d bytes\n", n);
  CHECK(n == (int)strlen(j) && n <= 560 && json_ok(j));   // (the 640-byte /status slice holds it with the sampler's)
  CHECK(strstr(j, "\"silentMore\":102"));   // (24 named, the rest counted)
  int listed = 0;
  const char* l = strstr(j, "\"silent\":[");
  for (const char* p = l + 10; *p && *p != ']'; ++p) listed += *p == ',' || p == l + 10;
  CHECK(listed == 24);
  char o[480];   // the console's reply buffer on the Pi
  samp::asamp_command("asamp", o, sizeof o);
  printf("test_asamp: console line (%d bytes): %s\n", (int)strlen(o), o);
  CHECK(strlen(o) < sizeof o - 1 && strstr(o, "silent ") && strrchr(o, '+') && atoi(strrchr(o, '+') + 1) > 100);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/ABCDEFGHIJKLMNOPQRSTUVWXYZ01234'").c_str()) == 0);
  printf("test_asamp: 126 silent notes: the JSON and the console line stay bounded (24 and 16 named, then the count) PASS\n");
}

// A run into a folder that already holds an instrument moves its .sfz aside when it writes its first take file: a run that
// ends before that leaves the folder as it was, one that goes on leaves no mapping onto files it overwrote (the names changed meaning: the same name can now be another pitch)
static void test_rerun_moves_sfz_aside() {
  const std::string d = "/MULTISAMPLE/RYTM_RS";
  CHECK(system(("mkdir -p '" + g_card + d + "/samples' && echo old > '" + g_card + d + "/RYTM_RS.sfz' && echo x > '" + g_card + d +
                "/samples/RYTM_RS_C4_v100_rr1.wav'").c_str()) == 0);
  g_rytm_only = -1, g_rytm_noise = 0, g_rytm.on = false;
  samp::Plan p = chro_plan(48, 59, 4);
  char err[100];
  CHECK(samp::asamp_start(p, err, sizeof err));
  for (int i = 0; i < 40; ++i) block();   // (the folder is made; no take file is written before the gain step)
  CHECK(exists(d + "/RYTM_RS.sfz") && !exists(d + "/RYTM_RS.sfz.old"));
  cancel_and_wait();   // a run that ends before any file is written leaves the folder as it was
  CHECK(exists(d + "/RYTM_RS.sfz") && !exists(d + "/RYTM_RS.sfz.old") && slurp(d + "/RYTM_RS.sfz") == "old\n");
  // a finished run: the old .sfz aside when the first file is written, the new one in its place; a repeat replaces the .old
  CHECK(system(("echo older > '" + g_card + d + "/RYTM_RS.sfz.old'").c_str()) == 0);
  samp::AStatus s = run_plan(p);
  CHECK(s.state == samp::kADone && slurp(d + "/RYTM_RS.sfz").find("pitch_keycenter=48") != std::string::npos);
  CHECK(slurp(d + "/RYTM_RS.sfz.old") == "old\n");
  // an .sfz that cannot be moved aside (the .old's place is a folder that holds something): the run stops before it writes a file
  CHECK(system(("rm -rf '" + g_card + d + "/RYTM_RS.sfz.old' && mkdir -p '" + g_card + d + "/RYTM_RS.sfz.old/keep' && rm -f '" + g_card + d + "/samples/'*.wav").c_str()) == 0);
  s = run_plan(p);
  CHECK(s.state == samp::kAFailed && strstr(s.error, "earlier .sfz") && exists(d + "/RYTM_RS.sfz"));
  CHECK(system(("ls '" + g_card + d + "/samples/' | grep -c wav | grep -q '^0$'").c_str()) == 0);   // (no take file written)
  CHECK(system(("rm -rf '" + g_card + d + "'").c_str()) == 0);
  printf("test_asamp: a run moves an existing .sfz aside before its first take PASS\n");
}

// A chromatic plan typed outside 12..59 runs inside it: the console and the status say the range actually used
static void test_range_used_shown() {
  char o[600];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3:3:chro", o, sizeof o);
  samp::asamp_command("asamp=notes:c3:c7:3", o, sizeof o);
  CHECK(strstr(o, "notes 36..59 (typed 36..84, held to 12..59)"));
  samp::asamp_command("asamp=notes:c1:c4:3", o, sizeof o);   // inside: nothing to say
  CHECK(strstr(o, "notes 12..48 step 3") && !strstr(o, "typed"));
  samp::asamp_command("asamp=src:fm:0", o, sizeof o);
  samp::asamp_command("asamp=notes:c3:c7:3", o, sizeof o);   // (another source: as typed)
  CHECK(strstr(o, "notes 36..84") && !strstr(o, "typed"));
  g_rytm_window = true, g_rytm_only = -1, g_rytm_noise = 0, g_rytm.on = false;
  samp::AStatus s = run_plan(chro_plan(36, 84, 12));
  g_rytm_window = false;
  CHECK(s.state == samp::kADone);
  samp::asamp_json(o, sizeof o);
  CHECK(strstr(o, "\"lo\":36,\"hi\":59"));
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_RS'").c_str()) == 0);
  printf("test_asamp: the console and the status show the range a chromatic run used PASS\n");
}

// ---- MAIN L+R for a Rytm track: the main out (Overbridge IN 0 / 1, pan and FX), the other tracks muted for the run and
// restored after it, an adaptive tail
static void report_mutes(uint16_t mask) {   // the Rytm says its mute mask (2D 05): a modded one does, and the Pi has "seen" it
  g_mutes = mask;
  uint8_t m[] = {0xf0, 0x7d, 0x52, 0x54, 0x2d, 1, 5, (uint8_t)(mask & 0x7f), (uint8_t)(mask >> 7 & 0x3f), 0xf7};
  host_sysex(m, (int)sizeof m);
  for (int i = 0; i < 40; ++i) block();
}
static void set_transport(int state) {
  uint32_t b = (uint32_t)((int64_t)seq::frames() / 32) & ((1u << 28) - 1);
  uint8_t m[] = {0xf0, 0x7d, 0x52, 0x54, 0x2d, 1, seq::kTransport, (uint8_t)state, (uint8_t)(b >> 21 & 0x7f), (uint8_t)(b >> 14 & 0x7f),
                 (uint8_t)(b >> 7 & 0x7f), (uint8_t)(b & 0x7f), 0xf7};
  host_sysex(m, (int)sizeof m);
  for (int i = 0; i < 40; ++i) block();
}
static samp::Plan main_plan(int track, int lo, int hi, int step) {   // RS is track 2 (channel 3)
  samp::Plan p;
  p.src = samp::kATrack, p.track = track, p.midi_ch = track, p.main = true, p.chro = lo != hi || step != 1 ? true : false;
  snprintf(p.name, sizeof p.name, "RYTM_%s_MAIN", kTrk[track]);
  p.lo = lo, p.hi = hi, p.step = step, p.nvel = 1, p.vels[0] = 100, p.rr = 1, p.hold_ms = 300, p.tail_ms = 600, p.gap_ms = 20, p.loop = false;
  return p;
}
static void settle();
static void fresh_rytm() {
  settle();   // (the last test's restore, if pending, has gone out)
  g_main_r_gain = 0.4, g_main_noise = 0, g_main_decor = false;
  g_link = true, g_reports = true, g_rytm_only = -1, g_rytm_noise = 0, g_rytm_window = false, g_main_tail_tau = 0, g_rytm_hold_tau = 0;
  g_rytm.on = false, g_rytm_silent_note = -1;
  hooks.to_rytm = fake_rytm;
  g_cc94.clear(), g_log_order.clear(), g_rytm_notes.clear();
}
static void settle() { for (int i = 0; i < 8000; ++i) block(); }   // 2 s: pending restores retry (500 ms) and confirm
static int cc_count(int value, int not_ch = -1) {
  int n = 0;
  for (auto& c : g_cc94) n += c.second == value && c.first != not_ch;
  return n;
}
static void rm_main() { CHECK(system(("cd '" + g_card + "/MULTISAMPLE' && rm -rf RYTM_RS_MAIN RYTM_RS RS-M-* RS-[0-9]* 2>/dev/null; true").c_str()) == 0); }

// A Rytm that never reported its mutes (a stock one, or none yet): the Pi cannot put them back, so it touches none: no CC 94
// at all, the run goes on, and it says so on the page, the console, the status and the log. (First of the group: the Pi has
// seen no mute report yet.)
static void test_main_mutes_unknown() {
  fresh_rytm();
  g_reports = false, g_mutes = 0b1001;
  g_log.clear();
  host_set_log_sink(log_keep);
  CHECK(!samp::asamp_mutes_known());
  samp::asamp_reset();   // (idle: the page leaves its DONE / plan states)
  char o[600];
  samp::asamp_command("asamp=src:track:3:main", o, sizeof o);
  CHECK(strstr(o, "MUTES NOT KNOWN: mute the other tracks yourself"));
  static ui::Canvas c;
  c.clear();
  P.draw(c, 0, 1, 600);   // the plan's footer
  bool foot = false;
  for (int i = 0; i < ui::kTextSlots; ++i) foot = foot || !strcmp(c.txt[i].s, "MUTES UNKNOWN");
  CHECK(foot);
  samp::Plan p = samp::asamp_plan();
  p.hold_ms = 300, p.tail_ms = 600, p.gap_ms = 20, p.loop = false;
  char err[100];
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  bool json_flag = false;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kADone || s.state == samp::kAFailed) break;
    if (!json_flag && s.state == samp::kATaking) {
      char j[700];
      samp::asamp_json(j, sizeof j);
      json_flag = strstr(j, "\"mutesUnknown\":1") != nullptr;
    }
    block();
  }
  settle();
  host_set_log_sink(nullptr);
  CHECK(s.state == samp::kADone && s.written == 1 && s.mutes_unknown);
  CHECK(json_flag && g_cc94.empty() && g_mutes == 0b1001);   // (nothing sent, nothing unmuted)
  CHECK(g_log.find("NOT muted") != std::string::npos);
  CHECK(!exists("/MULTISAMPLE/asamp-mutes.pending"));
  rm_main();
  printf("test_asamp: MAIN without a mute report: no mute sent, nothing unmuted, said so (page, console, status, log) PASS\n");
}

static void test_main_two_channels() {
  fresh_rytm();
  report_mutes(0);
  char o[500];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3:main", o, sizeof o);
  CHECK(samp::asamp_plan().main && strstr(o, "main"));
  samp::Plan p = samp::asamp_plan();
  p.hold_ms = 400, p.tail_ms = 600, p.gap_ms = 20, p.loop = false;
  samp::AStatus s = run_plan(p);
  CHECK(s.state == samp::kADone && s.total == 1 && s.written == 1 && !s.error[0]);
  CHECK(strstr(s.sfz, "RS-M-01/RS-M-01.sfz") && !exists("/MULTISAMPLE/RS-01"));   // (generated: the track, "-M" for MAIN, the stem's name is another)
  std::string w = slurp("/MULTISAMPLE/RS-M-01/samples/RS-M-01_C5_v100_rr1.wav");
  double r[2] = {0, 0};
  uint32_t fr = 0;
  CHECK(wav_rms(w, r, &fr) == 2 && fr > 48000 / 4);
  printf("test_asamp: MAIN: 2 channels, rms %.3f %.3f (L : R %.2f, the fake's pan 1.75)\n", r[0], r[1], r[0] / r[1]);
  CHECK(r[0] > 0.05 && r[1] > 0.03 && std::fabs(r[0] / r[1] - 1.75) < 0.1);
  CHECK(g_mutes == 0);
  rm_main();
  printf("test_asamp: a MAIN run records two channels (IN 0 / 1), instrument RYTM_RS_MAIN PASS\n");
}

static void test_main_console_and_page() {
  char o[500];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3:main", o, sizeof o);
  CHECK(samp::asamp_plan().main && !samp::asamp_plan().chro && samp::asamp_plan().midi_ch == 2);
  samp::asamp_command("asamp=src:track:3:chro:main", o, sizeof o);
  CHECK(samp::asamp_plan().main && samp::asamp_plan().chro);
  samp::asamp_command("asamp=src:track:3:main:chro", o, sizeof o);
  CHECK(samp::asamp_plan().main && samp::asamp_plan().chro);
  samp::asamp_command("asamp=src:track:4:5:main", o, sizeof o);   // a channel too
  CHECK(samp::asamp_plan().main && samp::asamp_plan().midi_ch == 4 && samp::asamp_plan().track == 3);
  samp::asamp_command("asamp=src:track:3:chro", o, sizeof o);
  CHECK(!samp::asamp_plan().main && samp::asamp_plan().chro);
  samp::asamp_command("asamp=src:track:3:bogus", o, sizeof o);
  CHECK(strstr(o, "src:"));
  // the page: A pushed on a TRK source toggles STEM / MAIN, the SRC cell says it; B (CHRO) is independent
  turn_to_track();
  static ui::Canvas c;
  auto cell_has = [&](const char* t) {
    c.clear();
    P.draw(c, 0, 1, 700);
    bool h = false;
    for (int i = 0; i < ui::kTextSlots; ++i) h = h || !strcmp(c.txt[i].s, t);
    return h;
  };
  CHECK(cell_has("TRK") && !samp::asamp_plan().main);
  CHECK(P.key(0x70) && samp::asamp_plan().main && cell_has("TRK M"));
  CHECK(P.key(0x71) && samp::asamp_plan().chro && samp::asamp_plan().main);
  CHECK(P.key(0x70) && !samp::asamp_plan().main && samp::asamp_plan().chro && cell_has("TRK"));
  CHECK(P.key(0x70) && P.key(0x71));   // (main on, chro off)
  turn(0, 1);   // EXT: no MAIN
  CHECK(samp::asamp_plan().src == samp::kAExt && !samp::asamp_plan().main && !P.key(0x70));
  samp::asamp_configure(samp::Plan());
  printf("test_asamp: :main on the console, A pushed on the page (TRK M), independent of CHRO PASS\n");
}

static void test_main_mutes_during() {
  fresh_rytm();
  report_mutes(0b100);   // RS muted by the user: the run unmutes it for its own note
  g_log_order.clear(), g_cc94.clear();
  samp::AStatus s = run_plan(main_plan(2, 48, 59, 8));   // two notes (48, 56), a chromatic MAIN run
  CHECK(s.state == samp::kADone && s.written == 2);
  CHECK(!g_log_order.empty());
  size_t first_note = 0;
  while (first_note < g_log_order.size() && g_log_order[first_note] < 1000) ++first_note;
  int before = 0, between = 0, after = 0;
  size_t note_first = 0, note_last = 0;
  for (size_t i = 0; i < g_log_order.size(); ++i)
    if (g_log_order[i] < 1000) {
      if (!note_first) note_first = i;
      note_last = i;
    }
  for (size_t i = 0; i < g_log_order.size(); ++i)
    if (g_log_order[i] >= 1000) (i < note_first ? before : i < note_last ? between : after)++;
  printf("test_asamp: MAIN mutes: %d CCs before the first note, %d between the takes, %d after\n", before, between, after);
  CHECK(note_first && before == samp::kATracks && between == 0 && after >= samp::kATracks);
  bool rs_unmuted = false;
  for (size_t i = 0; i < note_first; ++i) rs_unmuted = rs_unmuted || g_log_order[i] == 2000 + 2;
  CHECK(rs_unmuted);
  int muted_others = 0;
  for (size_t i = 0; i < note_first; ++i) muted_others += g_log_order[i] >= 1000 && g_log_order[i] < 2000 && g_log_order[i] != 1002;
  CHECK(muted_others == 11);
  CHECK(g_rytm_notes == (std::vector<int>{48, 56}));   // every take's note sounded
  settle();
  CHECK(g_mutes == 0b100);   // restored exactly (RS muted as the user had it)
  samp::AStatus s2;
  samp::asamp_status(&s2);
  CHECK(!s2.mutes_pending);
  rm_main();
  printf("test_asamp: MAIN mutes the 11 others (and unmutes the track) once before the first note, none between takes PASS\n");
}

static void test_main_mutes_restored_cancel_fail_refused() {
  // cancelled in take 2
  fresh_rytm();
  report_mutes(0b1001);
  char err[100];
  samp::Plan p = main_plan(2, 48, 59, 4);   // 48, 52, 56
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.done >= 1) break;
    block();
  }
  CHECK(g_mutes != 0b1001);   // (the run has muted them)
  cancel_and_wait();
  settle();
  CHECK(g_mutes == 0b1001);
  // no signal: nothing sounds
  fresh_rytm();
  g_rytm_only = 200, g_rytm_noise = 6.5e-5;
  report_mutes(0b10);
  s = run_plan(main_plan(2, 36, 36, 1));
  settle();
  CHECK(s.state == samp::kAFailed && !strncmp(s.error, "no signal", 9));
  CHECK(g_mutes == 0b10);
  // the folder cannot be made: nothing was muted, nothing sent
  fresh_rytm();
  report_mutes(0b10);
  g_cc94.clear();
  CHECK(system(("touch '" + g_card + "/MULTISAMPLE/RYTM_RS_MAIN'").c_str()) == 0);
  s = run_plan(main_plan(2, 36, 36, 1));
  CHECK(s.state == samp::kAFailed && strstr(s.error, "cannot make"));
  settle();
  CHECK(g_cc94.empty() && g_mutes == 0b10);
  CHECK(system(("rm -f '" + g_card + "/MULTISAMPLE/RYTM_RS_MAIN'").c_str()) == 0);
  // a start that is refused (600 takes) sends none
  fresh_rytm();
  g_cc94.clear();
  samp::Plan big = main_plan(2, 12, 59, 1);
  big.nvel = 8, big.rr = 4;
  for (int i = 0; i < 8; ++i) big.vels[i] = (uint8_t)(16 * i + 15);
  CHECK(!samp::asamp_start(big, err, sizeof err));
  settle();
  CHECK(g_cc94.empty());
  rm_main();
  printf("test_asamp: the mutes are restored after a cancel and a no-signal stop; a failed folder / a refused start send none PASS\n");
}

// The link to the Rytm drops mid-run and the run is cancelled: the restore is lost; once the link is back it goes out again
// (retried every 500 ms until the Rytm's report confirms), then the retries stop
static void test_main_mutes_port_drop() {
  fresh_rytm();
  report_mutes(0b100000);
  char err[100];
  samp::Plan p = main_plan(2, 48, 59, 4);
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.done >= 1) break;
    block();
  }
  g_link = false;   // the Pi loses the Rytm
  cancel_and_wait();
  for (int i = 0; i < 12000; ++i) block();   // 3 s: the restore is tried, dropped
  CHECK(g_mutes != 0b100000 && g_link_dropped > 0);
  char o[500];
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(strstr(o, "restoring mutes"));
  g_link = true;
  for (int i = 0; i < 12000; ++i) block();   // within 3 s the restore goes out, the report confirms
  CHECK(g_mutes == 0b100000);
  size_t sent = g_cc94.size();
  for (int i = 0; i < 12000; ++i) block();
  CHECK(g_cc94.size() == sent);   // (confirmed: the retries stopped)
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(!strstr(o, "restoring mutes"));
  // a drop at the start: the mutes are sent again until the Rytm reports them, then the run goes on
  fresh_rytm();
  report_mutes(0);
  g_link = false;
  CHECK(samp::asamp_start(main_plan(2, 36, 36, 1), err, sizeof err));
  for (int i = 0; i < 6000; ++i) block();
  CHECK(g_rytm_notes.empty());   // (no note before the mutes are confirmed)
  g_link = true;
  s = samp::AStatus();
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.state == samp::kADone || s.state == samp::kAFailed) break;
    block();
  }
  settle();
  CHECK(s.state == samp::kADone && g_mutes == 0);
  rm_main();
  printf("test_asamp: a link drop: the restore is retried until the Rytm confirms; a drop at the start waits for the mutes PASS\n");
}

// The Rytm's sequencer playing would add its trigs to the take: the start is refused
static void test_main_refused_while_playing() {
  fresh_rytm();
  report_mutes(0);
  set_transport(seq::kPlay);
  char err[100];
  g_cc94.clear();
  CHECK(!samp::asamp_start(main_plan(2, 36, 36, 1), err, sizeof err) && !strncmp(err, "stop the Rytm", 13));
  CHECK(!strcmp(ui::samp_error_text(err), "STOP THE RYTM") && g_cc94.empty());
  set_transport(seq::kStop);
  CHECK(samp::asamp_start(main_plan(2, 36, 36, 1), err, sizeof err));
  cancel_and_wait();
  settle();
  rm_main();
  printf("test_asamp: MAIN is refused while the Rytm plays (STOP THE RYTM) PASS\n");
}

// The tail ends when MAIN has been under -75 dBFS for 600 ms after the note-off, at most tail_ms; a reverb that is still above
// -60 dBFS at the maximum is flagged
static void test_main_tail_adaptive() {
  fresh_rytm();
  report_mutes(0);
  g_main_tail_tau = 0.5;
  samp::Plan p = main_plan(2, 36, 36, 1);
  p.hold_ms = 400, p.tail_ms = 8000;
  const uint64_t us0 = g_us;
  samp::AStatus s = run_plan(p);
  const double secs = (double)(g_us - us0) / 1e6;
  printf("test_asamp: MAIN with a reverb (tau 0.5 s), max tail 8 s: the run took %.1f s (hold 0.4)\n", secs);
  CHECK(s.state == samp::kADone && s.written == 1 && s.tail_cut == 0);
  CHECK(secs < 0.4 + 8.0 - 2.5);   // ended long before the maximum: about 0.4 + 3.6 + 0.6 s
  std::string w = slurp("/MULTISAMPLE/RYTM_RS_MAIN/samples/RYTM_RS_MAIN_C5_v100_rr1.wav");
  CHECK(w.size() > 100);
  size_t at = w.find("data") + 8;
  uint32_t fr = (uint32_t)((w.size() - at) / 6);
  double tail = 0;
  for (uint32_t i = fr - 2400; i < fr; ++i) tail = std::fmax(tail, std::fabs((double)((int32_t)(rd(w, at + i * 6, 3) << 8) >> 8)) / 8388608.0);
  CHECK(tail < 0.003);   // the last 50 ms under -50 dBFS after the gain: the tail was not cut
  rm_main();
  // the maximum reached with the reverb still loud: flagged
  fresh_rytm();
  report_mutes(0);
  g_main_tail_tau = 2.0;
  p.tail_ms = 1000;
  {
    static ui::Canvas c0;
    samp::asamp_reset();   // (idle, drawn once: the page leaves its plan view)
    c0.clear();
    P.draw(c0, 0, 1, 1100);
  }
  s = run_plan(p);
  CHECK(s.state == samp::kADone && s.tail_cut == 1);
  char o[500];
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(strstr(o, "tail cut 1"));
  static ui::Canvas c;
  c.clear();
  P.draw(c, 0, 1, 1200);
  bool row = false;
  for (int i = 0; i < ui::kTextSlots; ++i) row = row || strstr(c.txt[i].s, "TAIL CUT");
  CHECK(row);
  rm_main();
  g_main_tail_tau = 0;
  printf("test_asamp: the MAIN tail ends on quiet (not at the maximum); a tail still loud at the maximum is flagged TAIL CUT PASS\n");
}

// The arena is 96 MB: 48 stereo takes at a fixed 4 s tail would be 103 MB. The adaptive tail's maximum is the plan's tail_ms; a
// full chromatic plan at the defaults fits, one that does not is refused saying how many takes fit
static void test_main_arena() {
  fresh_rytm();
  char err[100];
  samp::Plan p = main_plan(2, 12, 59, 1);   // all 48 notes of the window
  p.hold_ms = 1500, p.tail_ms = 2500;
  CHECK(samp::asamp_start(p, err, sizeof err));   // the defaults: 48 x (1.5 + 2.5 + 0.1) s x 2 ch = 75.6 MB
  samp::AStatus s;
  samp::asamp_status(&s);
  CHECK(s.total == 48);
  cancel_and_wait();
  settle();
  p.tail_ms = 4000;   // 48 x 5.6 s x 2 ch x 4 B = 103 MB
  CHECK(!samp::asamp_start(p, err, sizeof err));
  printf("test_asamp: MAIN 48 takes at a 4 s tail: '%s'\n", err);
  CHECK(strstr(err, "48 takes need 99 MB") && strstr(err, "46 fit") && strlen(err) < 64 && !strcmp(ui::samp_error_text(err), "PLAN TOO BIG"));
  p.hi = 12 + 45;   // 46 takes
  CHECK(samp::asamp_start(p, err, sizeof err));
  cancel_and_wait();
  settle();
  rm_main();
  printf("test_asamp: MAIN: a full chromatic plan fits (75.6 MB); too big is refused with how many fit PASS\n");
}

// A held MAIN pad: one loop point for both channels (the louder one decides), one gain, the stereo WAV carries the smpl loop
static void test_main_loop_and_gain() {
  fresh_rytm();
  report_mutes(0);
  samp::Plan p = main_plan(2, 48, 56, 4);
  p.hold_ms = 1500, p.tail_ms = 600, p.loop = true;
  samp::AStatus s = run_plan(p);
  CHECK(s.state == samp::kADone && s.written == 3 && s.loops == 3);
  std::string t = slurp(s.sfz);
  size_t at = t.find("loop_start=");
  CHECK(at != std::string::npos);
  uint32_t ls = (uint32_t)atoi(t.c_str() + at + 11), le = (uint32_t)atoi(t.c_str() + t.find("loop_end=", at) + 9);
  size_t sa = t.find("sample=") + 7;
  std::string w = slurp("/MULTISAMPLE/RYTM_RS_MAIN/samples/" + t.substr(sa, t.find(' ', sa) - sa));
  CHECK(w.substr(36, 4) == "smpl" && rd(w, 36 + 8 + 44, 4) == ls && rd(w, 36 + 8 + 48, 4) == le);
  double r[2] = {0, 0};
  uint32_t fr = 0;
  CHECK(wav_rms(w, r, &fr) == 2 && r[0] > r[1]);   // (L over R as panned; one gain for both: the ratio kept)
  CHECK(std::fabs(r[0] / r[1] - 1.75) < 0.15);
  rm_main();
  printf("test_asamp: a MAIN pad loops (one loop point, stereo WAV, one gain: the pan kept) PASS\n");
}

// STEM stays what it was: no mute message, no MAIN channel, the stem instrument's name, one channel
static void test_stem_unchanged() {
  fresh_rytm();
  report_mutes(0b10);
  g_cc94.clear();
  samp::AStatus s = run_track(5, 1, 0);   // LT, the plain run of test_runs
  settle();
  CHECK(s.state == samp::kADone && s.written == 1 && strstr(s.sfz, "RYTM_LT/RYTM_LT.sfz"));
  CHECK(g_cc94.empty() && g_mutes == 0b10);
  std::string w = slurp("/MULTISAMPLE/RYTM_LT/samples/RYTM_LT_C5_v100_rr1.wav");
  double r[2] = {0, 0};
  uint32_t fr = 0;
  CHECK(wav_rms(w, r, &fr) == 1);
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_LT'").c_str()) == 0);
  printf("test_asamp: a STEM run sends no mutes and records the stem as before PASS\n");
}

// The user's mask is kept on the card from before the first CC until the restore is confirmed; a Pi that restarts in the middle of
// a run puts it back as soon as the Rytm has reported its mutes
static void test_main_mutes_persist() {
  fresh_rytm();
  report_mutes(0b100);
  char err[100];
  samp::Plan p = main_plan(2, 48, 59, 4);
  CHECK(samp::asamp_start(p, err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.done >= 1) break;
    block();
  }
  std::string f = slurp("/MULTISAMPLE/asamp-mutes.pending");
  CHECK(f == "sidecar-asamp-mutes 2 4 4091\n");   // the user's mask, and the run's own (all but RS)
  CHECK(g_mutes != 0b100);   // (the run's mutes are on)
  samp::asamp_reset();       // the Pi restarts mid-run: its RAM is gone
  g_cc94.clear();
  for (int i = 0; i < 12000; ++i) block();
  CHECK(g_mutes == 0b100 && !exists("/MULTISAMPLE/asamp-mutes.pending"));
  CHECK(cc_count(0) > 0);
  // after a finished run the file is gone too
  fresh_rytm();
  report_mutes(0b10);
  s = run_plan(main_plan(2, 36, 36, 1));
  settle();
  CHECK(s.state == samp::kADone && g_mutes == 0b10 && !exists("/MULTISAMPLE/asamp-mutes.pending"));
  // a file from a cut-short run found at boot, before any report: waits for the first report, then restores
  fresh_rytm();
  g_mutes = 0xFFB;
  seq::reset();   // (a fresh Pi: no mute report seen yet)
  CHECK(system(("printf 'sidecar-asamp-mutes 2 1 4091\\n' > '" + g_card + "/MULTISAMPLE/asamp-mutes.pending'").c_str()) == 0);
  samp::asamp_reset();
  for (int i = 0; i < 4000; ++i) block();
  CHECK(g_mutes == 0xFFB);   // (nothing is sent before the Rytm has reported: the Pi does not know it is there)
  report_mutes(0xFFB);   // the Rytm's first report after the boot
  for (int i = 0; i < 12000; ++i) block();
  CHECK(g_mutes == 1 && !exists("/MULTISAMPLE/asamp-mutes.pending"));
  rm_main();
  printf("test_asamp: the user's mutes are kept on the card during a MAIN run and put back after a restart PASS\n");
}

// A restore that gave up (2 minutes without the Rytm) keeps the user's mask for the next run (not the run's own mutes)
static void test_main_mutes_giveup_keeps_mask() {
  fresh_rytm();
  report_mutes(0b100000);
  char err[100];
  CHECK(samp::asamp_start(main_plan(2, 48, 59, 4), err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.done >= 1) break;
    block();
  }
  g_link = false;
  cancel_and_wait();
  for (int i = 0; i < 4 * 130000; ++i) block();   // 130 s: it gives up
  samp::asamp_status(&s);
  CHECK(!s.mutes_pending && g_mutes != 0b100000);
  g_link = true;
  s = run_plan(main_plan(2, 36, 36, 1));   // the next run restores to the user's mask, not to the run's own state
  settle();
  CHECK(s.state == samp::kADone && g_mutes == 0b100000);
  rm_main();
  printf("test_asamp: a restore that gave up keeps the user's mask for the next run PASS\n");
}

// A play started in the middle of a run puts the Rytm's trigs into the take: the run stops, the mutes go back
static void test_main_play_midrun() {
  fresh_rytm();
  report_mutes(0b10);
  char err[100];
  CHECK(samp::asamp_start(main_plan(2, 48, 59, 4), err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.done >= 1) break;
    block();
  }
  set_transport(seq::kPlay);
  for (int i = 0; i < 4000; ++i) block();
  samp::asamp_status(&s);
  CHECK(s.state == samp::kAFailed && strstr(s.error, "started playing") && !strcmp(ui::samp_error_text(s.error), "RYTM PLAYING"));
  set_transport(seq::kStop);
  settle();
  CHECK(g_mutes == 0b10);
  rm_main();
  printf("test_asamp: the Rytm starting to play in a MAIN run stops it (RYTM PLAYING), the mutes go back PASS\n");
}

// The quiet that ends a take follows the Rytm's tempo: one beat + 10 % (600..2000 ms), 1000 ms when the tempo is not known; the plan's
// own (:hold=MS) wins. Delay repeats 667 ms apart (a quarter note at 90 BPM) are kept; the old fixed 600 ms cut the later ones.
static void test_main_quiet_hold_tempo() {
  auto take_len = [&](const char* how, uint32_t quiet_ms) {
    fresh_rytm();
    report_mutes(0);
    g_main_tail_tau = 0.02, g_main_echo_us = 667000;
    samp::Plan p = main_plan(2, 36, 36, 1);
    p.hold_ms = 300, p.tail_ms = 4000, p.quiet_ms = quiet_ms;
    samp::AStatus s = run_plan(p);
    g_main_tail_tau = 0, g_main_echo_us = 0;
    CHECK(s.state == samp::kADone);
    std::string w = slurp("/MULTISAMPLE/RYTM_RS_MAIN/samples/RYTM_RS_MAIN_C5_v100_rr1.wav");
    double secs = (double)((w.size() - 44) / 6) / 48000.0;
    printf("test_asamp: MAIN %s: the take is %.2f s long (hold 0.3 s)\n", how, secs);
    rm_main();
    return secs;
  };
  const int t90 = 90 * 120;   // 90 BPM: kTempo's value is bpm * 120
  uint8_t m[] = {0xf0, 0x7d, 0x52, 0x54, 0x2d, 1, seq::kTempo, (uint8_t)(t90 >> 14 & 0x7f), (uint8_t)(t90 >> 7 & 0x7f), (uint8_t)(t90 & 0x7f), 0xf7};
  double fixed600 = take_len("fixed 600 ms (:hold=600)", 600);
  host_sysex(m, (int)sizeof m);
  for (int i = 0; i < 40; ++i) block();
  double beat = take_len("at 90 BPM (667 ms beat + 10 %)", 0);
  double manual = take_len("with :hold=1500", 1500);
  CHECK(fixed600 < 0.3 + 1.7);   // the old rule: the take ends before the third repeat (at 2.0 s after the note-off)
  CHECK(beat > 0.3 + 1.95 && manual > 0.3 + 1.95);   // kept: the three repeats are in the take
  CHECK(samp::asamp_mutes_known());
  printf("test_asamp: the MAIN quiet hold follows the tempo (repeats 667 ms apart at 90 BPM kept) and :hold=MS overrides PASS\n");
}

// The mute reports are forgotten together with the mutes they reported (a reset of the sequencer): "known" cannot be stale
static void test_main_known_follows_reset() {
  CHECK(samp::asamp_mutes_known());
  seq::reset();
  CHECK(!samp::asamp_mutes_known());
  printf("test_asamp: a sequencer reset forgets the mute reports with the mutes PASS\n");
}

// ---- generated instrument names: <BASE>-NN, the base from the source (FM, JUNO, EXT, DEV; a Rytm track: its machine's name when
// the Rytm has told the Pi which machine that track plays, else the track's), the next free number from /MULTISAMPLE; an explicit
// name always wins and is never renumbered
static std::string def_name(const samp::Plan& p) {
  char sn[24], in[40];
  samp::asamp_names(p, sn, sizeof sn, in, sizeof in);   // (a look at the sampler: asks the card core for the number)
  for (int i = 0; i < 20; ++i) block();                 // (the scan answers)
  samp::asamp_names(p, sn, sizeof sn, in, sizeof in);
  return in;
}
static void mk_inst(const char* rel, bool dir) {
  CHECK(system(((dir ? "mkdir -p '" : "touch '") + g_card + "/MULTISAMPLE/" + rel + "'").c_str()) == 0);
}
static void rm_names() { CHECK(system(("cd '" + g_card + "/MULTISAMPLE' && rm -rf FM-* FMX-* BD-* SD-* RS-* CP-* DEV-* EXT-* JUNO-* SYRAW-* ABCDEFG-* ABCDEFGHIJKL-* ZZZ-* TRK-* 2>/dev/null; true").c_str()) == 0); }
static void machine_report(int track, int machine, const char* name) {   // 49 1 2 <track> <machine> <12 characters>: the Rytm's selected track
  std::vector<uint8_t> v = {0xf0, 0x7d, 0x52, 0x54, 0x49, 1, 2, (uint8_t)track, (uint8_t)machine};
  for (int i = 0; i < 12; ++i) v.push_back(i < (int)strlen(name) ? (uint8_t)name[i] : ' ');
  v.push_back(0xf7);
  host_sysex(v.data(), (int)v.size());
  for (int i = 0; i < 20; ++i) block();
}
static void age_names() { for (int i = 0; i < 24000; ++i) block(); }   // 6 s: a shown default is scanned again
static void test_name_generator() {
  rm_names();
  samp::Plan p;   // 6-OP FM
  CHECK(def_name(p) == "FM-01");
  p.src = samp::kAJuno;
  CHECK(def_name(p) == "JUNO-01");
  p.src = samp::kAExt, p.port = samp::kPortUsb;
  CHECK(def_name(p) == "EXT-01");
  p.port = samp::kPortDev;
  CHECK(def_name(p) == "DEV-01");
  p.src = samp::kATrack, p.track = 0;   // BD: no machine reported yet: the track's name
  CHECK(def_name(p) == "BD-01");
  p.main = true;
  CHECK(def_name(p) == "BD-M-01");   // MAIN: "-M" after the base, so its numbers are its own
  p.main = false;
  // numbering: the next after the highest, with gaps, a loose .sfz.old, other bases and non-numbers ignored; two digits grow to three
  p = samp::Plan();
  mk_inst("FM-01", true), mk_inst("FM-02", true), mk_inst("FM-04", true), mk_inst("FM-07.sfz.old", false), mk_inst("FMX-09", true), mk_inst("FM-x", true);
  CHECK(def_name(p) == "FM-08");
  mk_inst("FM-99", true);
  age_names();
  CHECK(def_name(p) == "FM-100");
  rm_names();
  // the Rytm's machine name for the selected track: "SY RAW" -> SYRAW; another track keeps its own name; clean-up and the length limit
  p.src = samp::kATrack, p.track = 2;
  machine_report(2, 20, "SY RAW");
  CHECK(def_name(p) == "SYRAW-01");
  p.track = 3;
  CHECK(def_name(p) == "CP-01");
  p.track = 2;
  machine_report(2, 20, "ab-c_d!e f gh ijklmnop");   // (the Rytm sends 12 characters)
  CHECK(def_name(p) == "ABCDEFG-01");   // letters and digits only, upper case
  machine_report(2, 20, "abcdefghijkl");
  CHECK(def_name(p) == "ABCDEFGHIJKL-01");   // at most 12 characters
  machine_report(2, 20, "!!!");
  CHECK(def_name(p) == "RS-01");   // nothing left: the track's name
  // an explicit name always wins, and is not renumbered; auto / empty / reset return to the generated one
  mk_inst("RS-01", true);
  char o[600];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3", o, sizeof o);
  samp::asamp_command("asamp=name:RS-01", o, sizeof o);
  CHECK(def_name(samp::asamp_plan()) == "RS-01" && samp::asamp_plan().name[0]);   // taken, and still what the user typed
  samp::asamp_command("asamp=name:auto", o, sizeof o);
  CHECK(!samp::asamp_plan().name[0]);
  samp::asamp_command("asamp=name:MINE", o, sizeof o);
  samp::asamp_command("asamp=name:", o, sizeof o);
  CHECK(!samp::asamp_plan().name[0]);
  samp::asamp_command("asamp=name:MINE", o, sizeof o);
  samp::asamp_command("asamp=name:reset", o, sizeof o);
  CHECK(!samp::asamp_plan().name[0]);
  samp::asamp_command("asamp=name:my sound!", o, sizeof o);   // sanitised as before: letters, digits, _ and -
  CHECK(!strcmp(samp::asamp_plan().name, "my_sound_"));
  samp::asamp_configure(samp::Plan());
  rm_names();
  printf("test_asamp: generated names: bases, MAIN -M, numbering with gaps / .old / 99 -> 100, sanitising, explicit names win PASS\n");
}

// The console line, the status the web reads and the page's title bar carry the default; two runs in a row do not collide, and a
// number taken between the default's being shown and the start moves on
static void test_name_default_shown_and_runs() {
  rm_names();
  fresh_rytm();
  samp::asamp_reset();
  char o[700];
  samp::asamp_command("asamp=src:track:2", o, sizeof o);   // SD
  for (int i = 0; i < 20; ++i) block();
  samp::asamp_command("asamp", o, sizeof o);
  CHECK(strstr(o, "name SD-01"));
  char j[900];
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"defaultName\":\"SD-01\""));
  static ui::Canvas c;
  c.clear();
  P.draw(c, 0, 1, 500);
  bool title = false;
  for (int i = 0; i < ui::kTextSlots; ++i) title = title || !strcmp(c.txt[i].s, "SD-01");
  CHECK(title);
  mk_inst("SD-01", true);   // taken in the meantime: the start moves on
  samp::Plan p = samp::asamp_plan();
  p.lo = p.hi = 36, p.hold_ms = 300, p.tail_ms = 300, p.gap_ms = 20, p.loop = false;
  samp::AStatus s = run_plan(p);
  CHECK(s.state == samp::kADone && !strcmp(s.name, "SD-02") && strstr(s.sfz, "/SD-02/SD-02.sfz"));
  CHECK(exists("/MULTISAMPLE/SD-02/samples/SD-02_C5_v100_rr1.wav"));
  s = run_plan(p);   // again: no collision
  CHECK(s.state == samp::kADone && !strcmp(s.name, "SD-03"));
  samp::asamp_json(j, sizeof j);
  for (int i = 0; i < 20; ++i) block();
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"defaultName\":\"SD-04\""));   // (the next one after the runs)
  // an explicit name is used as typed, twice over the same folder
  snprintf(p.name, sizeof p.name, "SD-01");
  s = run_plan(p);
  CHECK(s.state == samp::kADone && !strcmp(s.name, "SD-01"));
  rm_names();
  printf("test_asamp: the default name is in the console line, /status (defaultName) and the page's title; runs take the next free number PASS\n");
}

// A pending mask is applied only while the Rytm still shows the run's own mutes (its target): a file left by a crash that a power
// cycle of both devices has outlived must not re-mute tracks. Any other report drops it (the file goes) and nothing is sent.
static void test_main_stale_pending_dropped() {
  fresh_rytm();
  seq::reset();
  g_mutes = 0b1;
  CHECK(system(("printf 'sidecar-asamp-mutes 2 1 4091\\n' > '" + g_card + "/MULTISAMPLE/asamp-mutes.pending'").c_str()) == 0);
  samp::asamp_reset();
  for (int i = 0; i < 4000; ++i) block();
  g_cc94.clear();
  g_log.clear();
  host_set_log_sink(log_keep);
  report_mutes(0b10);   // the Rytm's first report: not the run's target (4091)
  for (int i = 0; i < 12000; ++i) block();
  host_set_log_sink(nullptr);
  CHECK(g_cc94.empty() && g_mutes == 0b10 && !exists("/MULTISAMPLE/asamp-mutes.pending"));
  CHECK(g_log.find("dropped") != std::string::npos);
  // the same after a restore that gave up: the held mask is dropped when the Rytm no longer shows the run's mutes
  fresh_rytm();
  report_mutes(0b100000);
  char err[100];
  CHECK(samp::asamp_start(main_plan(2, 48, 59, 4), err, sizeof err));
  samp::AStatus s;
  for (int i = 0; i < 4000000; ++i) {
    samp::asamp_status(&s);
    if (s.done >= 1) break;
    block();
  }
  g_link = false;
  cancel_and_wait();
  for (int i = 0; i < 4 * 130000; ++i) block();   // it gives up
  g_link = true;
  report_mutes(0b11);   // the user's own change since: not the run's mutes
  s = run_plan(main_plan(2, 36, 36, 1));
  settle();
  CHECK(s.state == samp::kADone && g_mutes == 0b11);   // restored to what the Rytm showed at this run's start, not to the old mask
  rm_main();
  printf("test_asamp: a pending restore is applied only while the Rytm still shows the run's mutes; else dropped, nothing sent PASS\n");
}

// A hard-panned dry sound (R only the noise floor) loops: the quiet channel is not judged; a decorrelated stereo sound does not
static void test_main_loop_quiet_channel() {
  fresh_rytm();
  report_mutes(0);
  g_main_r_gain = 0, g_main_noise = 2e-5;   // R empty but for a floor about -94 dBFS
  samp::Plan p = main_plan(2, 48, 56, 4);
  p.hold_ms = 1500, p.tail_ms = 600, p.loop = true;
  samp::AStatus s = run_plan(p);
  printf("test_asamp: hard-panned MAIN pad: %d of %d loops\n", s.loops, s.written);
  CHECK(s.state == samp::kADone && s.written == 3 && s.loops == 3);
  rm_main();
  fresh_rytm();
  report_mutes(0);
  g_main_decor = true;
  s = run_plan(p);
  printf("test_asamp: decorrelated MAIN pad: %d of %d loops\n", s.loops, s.written);
  CHECK(s.state == samp::kADone && s.written == 3 && s.loops == 0);
  rm_main();
  printf("test_asamp: MAIN loops: a quiet channel (under 36 dB) is not judged, a decorrelated one still vetoes PASS\n");
}

// The pending file cannot be written: no mute without that safety net: the run goes on as "mutes unknown"
static void test_main_unwritable_pending() {
  fresh_rytm();
  report_mutes(0b1);   // (BD muted by the user, the played RS not)
  samp::test_pending_write_fails = true;   // (the card refuses the file)
  g_cc94.clear();
  g_log.clear();
  host_set_log_sink(log_keep);
  samp::AStatus s = run_plan(main_plan(2, 36, 36, 1));
  settle();
  host_set_log_sink(nullptr);
  CHECK(s.state == samp::kADone && s.mutes_unknown && g_cc94.empty() && g_mutes == 0b1);
  CHECK(g_log.find("cannot keep the Rytm's mutes on the card") != std::string::npos && g_log.find("NOT muted") != std::string::npos);
  // the same as the no-report case: the console answer and the AUTO page say MUTES NOT KNOWN / MUTES UNKNOWN, also after the run
  CHECK(!samp::asamp_mutes_known());
  char o[600];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3:main", o, sizeof o);
  CHECK(strstr(o, "MUTES NOT KNOWN: mute the other tracks yourself"));
  {
    static ui::Canvas c;
    P.key(0x45);   // NO on the DONE view: the plan again
    c.clear();
    P.draw(c, 0, 1, 600);
    bool foot = false;
    for (int i = 0; i < ui::kTextSlots; ++i) foot = foot || !strcmp(c.txt[i].s, "MUTES UNKNOWN");
    CHECK(foot);
  }
  samp::test_pending_write_fails = false;
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/asamp-mutes.pending'").c_str()) == 0);
  rm_main();
  printf("test_asamp: a pending file that cannot be written: no mute is sent, the run says mutes unknown PASS\n");
}

// A pending file without both numbers, or with a target of 0, is not a restore (0 would match a Rytm that shows no mutes): dropped
static void test_main_pending_file_parse() {
  for (const char* body : {"sidecar-asamp-mutes 2 1\\n", "sidecar-asamp-mutes 2 1 0\\n", "sidecar-asamp-mutes 2\\n", "sidecar-asamp-mutes 2 x y\\n"}) {
    fresh_rytm();
    seq::reset();
    g_mutes = 0;
    CHECK(system(("printf '" + std::string(body) + "' > '" + g_card + "/MULTISAMPLE/asamp-mutes.pending'").c_str()) == 0);
    samp::asamp_reset();
    for (int i = 0; i < 4000; ++i) block();
    g_cc94.clear();
    report_mutes(0);   // a Rytm that shows no mutes: equal to a missing / zero target if that were read as 0
    for (int i = 0; i < 12000; ++i) block();
    CHECK(g_cc94.empty() && !exists("/MULTISAMPLE/asamp-mutes.pending"));
  }
  printf("test_asamp: a pending file without both numbers or with a target of 0 is dropped, nothing sent PASS\n");
}

// :hold=MS: 0 (from the tempo) or 100..10000 ms; anything else is refused
static void test_main_hold_range() {
  char o[400];
  samp::asamp_configure(samp::Plan());
  samp::asamp_command("asamp=src:track:3:main:hold=1500", o, sizeof o);
  CHECK(samp::asamp_plan().quiet_ms == 1500);
  for (const char* bad : {"asamp=src:track:3:main:hold=50", "asamp=src:track:3:main:hold=20000", "asamp=src:track:3:main:hold=99999999999"}) {
    samp::asamp_command(bad, o, sizeof o);
    CHECK(strstr(o, "hold 100..10000") && samp::asamp_plan().quiet_ms == 1500);   // (refused: the plan as it was)
  }
  samp::asamp_command("asamp=src:track:3:main:hold=0", o, sizeof o);
  CHECK(samp::asamp_plan().quiet_ms == 0);
  samp::Plan p = main_plan(2, 36, 36, 1);
  p.quiet_ms = 4000000000u;   // a plan built another way: clamped at the start
  char err[100];
  CHECK(samp::asamp_start(p, err, sizeof err));
  cancel_and_wait();
  settle();
  rm_main();
  printf("test_asamp: :hold=MS is 0 or 100..10000 ms, anything else refused PASS\n");
}

// The status the web reads shows "mutes unknown" as soon as MAIN is selected, before Start
static void test_main_unknown_before_start() {
  seq::reset();   // (no mute report seen)
  samp::asamp_reset();
  char o[400], j[900];
  samp::asamp_command("asamp=src:track:3:main", o, sizeof o);
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"mutesUnknown\":1"));
  samp::asamp_command("asamp=src:track:3", o, sizeof o);   // STEM: nothing to say
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"mutesUnknown\":0"));
  report_mutes(0);
  samp::asamp_command("asamp=src:track:3:main", o, sizeof o);
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"mutesUnknown\":0"));
  printf("test_asamp: /status mutesUnknown shows before Start whenever MAIN is selected and the mutes are unknown PASS\n");
}

// The number scan ignores case, and does not run on idle status polls: only while the sampler is looked at
static void test_name_scan_rules() {
  rm_names();
  samp::asamp_reset();
  samp::Plan p;
  mk_inst("fm-05", true);
  mk_inst("Fm-06.SFZ", false);
  CHECK(def_name(p) == "FM-07");   // (a console / page asking: scanned)
  const int scans = samp::asamp_name_scans();
  char j[900];
  for (int i = 0; i < 24000 * 5; ++i) {   // 30 s of idle /status polls, none of them a look at the sampler
    if (i % 4000 == 0) samp::asamp_json(j, sizeof j);
    block();
  }
  CHECK(samp::asamp_name_scans() == scans);
  mk_inst("FM-08", true);
  char o[400];
  samp::asamp_command("asamp", o, sizeof o);   // the card / console is open again: scanned
  for (int i = 0; i < 20; ++i) block();
  samp::asamp_json(j, sizeof j);
  CHECK(samp::asamp_name_scans() > scans && strstr(j, "\"defaultName\":\"FM-09\""));
  rm_names();
  printf("test_asamp: the number scan ignores case and does not run on idle status polls PASS\n");
}

// The base changing without a command (the Rytm reports another machine for the selected track): the shown default is the
// next free number of the new base, scanned once, and an idle status poll after that does not scan again
static void test_name_after_base_change() {
  rm_names();
  seq::reset();
  samp::asamp_reset();
  mk_inst("SYRAW-04", true);
  mk_inst("ABCDEFG-06", true);
  char o[400], j[900];
  samp::asamp_command("asamp=src:track:3", o, sizeof o);
  machine_report(2, 20, "SY RAW");
  samp::asamp_command("asamp", o, sizeof o);   // the card is open: scanned
  for (int i = 0; i < 20; ++i) block();
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"defaultName\":\"SYRAW-05\""));
  machine_report(2, 21, "abcdefg");   // another machine: another base, and no command
  for (int i = 0; i < 4400; ++i) block();   // (at most one scan a second)
  samp::asamp_json(j, sizeof j);      // (the status poll asks for the number)
  for (int i = 0; i < 20; ++i) block();
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"defaultName\":\"ABCDEFG-07\""));
  const int scans = samp::asamp_name_scans();
  for (int i = 0; i < 24000 * 5; ++i) {   // 30 s of idle status polls: no scan
    if (i % 4000 == 0) samp::asamp_json(j, sizeof j);
    block();
  }
  CHECK(samp::asamp_name_scans() == scans);
  rm_names();
  printf("test_asamp: a base changed by the Rytm's machine report shows its own next number, scanned once PASS\n");
}

// What arms the scan after a base change, case by case (the Rytm reporting another machine for the selected track, no command):
// none before the card was looked at once; exactly one per change, however many idle polls follow; at most one a second, and a
// change inside that second is picked up after it, not lost; A -> B -> A ends with A's number; none while a job runs
static void test_name_scan_arming() {
  rm_names();
  seq::reset();
  samp::asamp_reset();
  mk_inst("SYRAW-04", true);
  mk_inst("ABCDEFG-06", true);
  mk_inst("ZZZ-02", true);
  char o[400], j[900];
  auto polls = [&](int blocks) {   // idle status polls (no look at the sampler) every 100 ms over this many blocks
    for (int i = 0; i < blocks; ++i) {
      if (i % 400 == 0) samp::asamp_json(j, sizeof j);
      block();
    }
    samp::asamp_json(j, sizeof j);
    for (int i = 0; i < 20; ++i) block();   // (the card core's scan)
    samp::asamp_json(j, sizeof j);
  };
  const int s0 = samp::asamp_name_scans();
  machine_report(2, 20, "SY RAW");   // (the card was not looked at since the reset: polls and a machine report scan nothing)
  polls(8000);
  CHECK(samp::asamp_name_scans() == s0);
  samp::asamp_command("asamp=src:track:3", o, sizeof o);   // a look: one scan
  machine_report(2, 21, "abcdefg");
  polls(400);
  CHECK(samp::asamp_name_scans() == s0 + 1);
  polls(24000);   // the look's scan answered; the change of machine inside that second is scanned after it, once, then no more
  CHECK(samp::asamp_name_scans() == s0 + 2);
  const int s1 = samp::asamp_name_scans();
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"defaultName\":\"ABCDEFG-07\""));
  // a change after a long idle: scanned at once, and once
  machine_report(2, 22, "zzz");
  polls(400);
  CHECK(samp::asamp_name_scans() == s1 + 1 && strstr(j, "\"defaultName\":\"ZZZ-03\""));
  // a change right after that scan waits for the second and is then scanned (not lost)
  machine_report(2, 21, "abcdefg");
  polls(1000);   // 250 ms
  CHECK(samp::asamp_name_scans() == s1 + 1 && strstr(j, "\"defaultName\":\"ABCDEFG-01\""));   // (not known yet)
  polls(4000);
  CHECK(samp::asamp_name_scans() == s1 + 2 && strstr(j, "\"defaultName\":\"ABCDEFG-07\""));
  polls(24000 * 2);   // 12 s of idle polls: no more
  CHECK(samp::asamp_name_scans() == s1 + 2);
  // A -> B -> A inside the second: ends with A's number, a scan or two at most
  polls(4400);
  const int a0 = samp::asamp_name_scans();
  machine_report(2, 22, "zzz");
  samp::asamp_json(j, sizeof j);   // (B armed)
  machine_report(2, 21, "abcdefg");
  polls(24000);
  CHECK(samp::asamp_name_scans() >= a0 && samp::asamp_name_scans() <= a0 + 2);
  CHECK(strstr(j, "\"defaultName\":\"ABCDEFG-07\""));
  // a job running: its start takes the number, and no scan is armed by a change while it runs. The plan has no typed name
  // and is on the track the Rytm reports, so a new machine there really changes its base (the number is scanned for before
  // the start, so that without the start's clearing of it a change would arm a scan)
  samp::asamp_reset();
  report_mutes(0);
  machine_report(2, 20, "SY RAW");
  samp::Plan p = main_plan(2, 36, 84, 1);
  p.name[0] = 0;
  samp::asamp_configure(p);
  samp::asamp_command("asamp=src:track:3", o, sizeof o);   // a look: the number of SYRAW is scanned
  polls(24000);
  const int j1 = samp::asamp_name_scans();
  CHECK(j1 > 0 && strstr(j, "\"defaultName\":\"SYRAW-05\""));
  CHECK(samp::asamp_start(p, o, sizeof o));
  for (int i = 0; i < 2000; ++i) block();
  const int j0 = samp::asamp_name_scans();
  machine_report(2, 21, "abcdefg");   // (the base changes: ABCDEFG)
  polls(4000);
  samp::asamp_json(j, sizeof j);
  CHECK(strstr(j, "\"defaultName\":\"ABCDEFG-01\""));   // (the base did change, and nothing scanned its number)
  { samp::AStatus st; samp::asamp_status(&st); CHECK(st.state != samp::kADone && st.state != samp::kAIdle); }   // (still running)
  CHECK(samp::asamp_name_scans() == j0);
  cancel_and_wait();
  settle();
  rm_main();
  rm_names();
  printf("test_asamp: the scan after a base change: none before a look, one per change, at most one a second, nothing lost, none during a job PASS\n");
}

// The DONE line, the console line and /status say STEREO or MONO from the files as written (the channel count read back from the first
// WAV's header), not from the plan
static void test_done_channels() {
  samp::asamp_set_midi_out(fake_midi_out);
  struct Case { const char* what; int want; };
  auto check = [&](const samp::AStatus& s, int want, const char* what) {
    char o[700], j[900];
    samp::asamp_command("asamp", o, sizeof o);
    samp::asamp_json(j, sizeof j);
    printf("test_asamp: %s: channels %d; console '...%s'\n", what, s.channels, strstr(o, want == 2 ? "stereo" : "mono") ? (want == 2 ? "stereo" : "mono") : "?");
    CHECK(s.state == samp::kADone && s.channels == want);
    CHECK(strstr(o, want == 2 ? ", stereo" : ", mono") && !strstr(o, want == 2 ? ", mono" : ", stereo"));
    char key[24];
    snprintf(key, sizeof key, "\"channels\":%d", want);
    CHECK(strstr(j, key));
    CHECK(strlen(o) < 470 && strlen(j) < 620);   // (the Pi's console reply buffer is 480, the /status slice 1024 with the sampler's)
    static ui::Canvas c;
    c.clear();
    P.draw(c, 0, 1, 1500);   // the DONE view
    bool row = false;
    for (int i = 0; i < ui::kTextSlots; ++i) row = row || (strstr(c.txt[i].s, "MB") && strstr(c.txt[i].s, want == 2 ? "STEREO" : "MONO") && strlen(c.txt[i].s) <= 25);
    CHECK(row);
  };
  auto fresh_view = [&] {   // (the page leaves its plan view only through a state that is not DONE)
    static ui::Canvas c0;
    samp::asamp_reset();
    c0.clear();
    P.draw(c0, 0, 1, 1400);
  };
  fresh_rytm();
  fresh_view();
  samp::AStatus s = run_track(5, 1, 0);   // a stem: mono
  check(s, 1, "a Rytm stem");
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/RYTM_LT'").c_str()) == 0);
  fresh_view();
  g_level = 1;
  s = run_plan(ext_plan(48, 60, 12, 1));   // EXT L+R: stereo
  check(s, 2, "EXT L+R");
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/EXT_CH10'").c_str()) == 0);
  fresh_view();
  samp::Plan m = ext_plan(48, 60, 12, 1);
  m.in = samp::kInL;
  s = run_plan(m);
  check(s, 1, "EXT L");
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/EXT_CH10'").c_str()) == 0);
  fresh_view();
  report_mutes(0);
  s = run_plan(main_plan(2, 36, 36, 1));
  settle();
  check(s, 2, "a MAIN run");
  rm_main();
  fresh_view();
  samp::Plan fm;   // 6-OP FM, offline
  fm.lo = 48, fm.hi = 60, fm.step = 12, fm.nvel = 1, fm.vels[0] = 100, fm.rr = 1, fm.hold_ms = 200, fm.tail_ms = 200, fm.name[0] = 0;
  snprintf(fm.name, sizeof fm.name, "CHTEST_FM");
  s = run_plan(fm);
  check(s, 1, "6-OP FM");
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/CHTEST_FM'").c_str()) == 0);
  // a run that does not end DONE shows no channels, whatever the run before it wrote
  auto none = [&](const samp::AStatus& r, int state, const char* what) {
    char o[700], j[900];
    samp::asamp_command("asamp", o, sizeof o);
    samp::asamp_json(j, sizeof j);
    printf("test_asamp: %s: state %d, channels %d\n", what, r.state, r.channels);
    CHECK(r.state == state && r.channels == 0);
    CHECK(!strstr(o, ", stereo") && !strstr(o, ", mono"));
    CHECK(strstr(j, "\"channels\":0"));
    static ui::Canvas c;
    c.clear();
    P.draw(c, 0, 1, 1500);
    for (int i = 0; i < ui::kTextSlots; ++i) CHECK(!strstr(c.txt[i].s, "STEREO") && !strstr(c.txt[i].s, "MONO"));
  };
  fresh_view();
  g_level = 1;
  s = run_plan(ext_plan(48, 60, 12, 1));   // a run that wrote stereo ...
  check(s, 2, "EXT L+R before the failed run");
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/EXT_CH10'").c_str()) == 0);
  CHECK(system(("touch '" + g_card + "/MULTISAMPLE/EXT_BLOCKED'").c_str()) == 0);
  samp::Plan bad = ext_plan(60, 60, 12, 1);
  snprintf(bad.name, sizeof bad.name, "EXT_BLOCKED");
  s = run_plan(bad);   // ... then one that fails (its folder cannot be made): channels 0
  CHECK(s.state == samp::kAFailed && strstr(s.error, "cannot make"));
  none(s, samp::kAFailed, "a failed run after a stereo one");
  CHECK(system(("rm -f '" + g_card + "/MULTISAMPLE/EXT_BLOCKED'").c_str()) == 0);
  fresh_view();
  g_level = 0, g_synth_noise = 0;
  g_synth.on = false;
  g_synth_on = 0;
  s = run_plan(ext_plan(48, 60, 12, 1));   // nothing on AUDIO IN: every take silent, NO SIGNAL
  g_level = 1;
  CHECK(s.state == samp::kAFailed && !strncmp(s.error, "no signal", 9));
  none(s, samp::kAFailed, "an all-silent run");
  // an unreadable header: the first take's file is damaged before the run writes its .sfz
  fresh_view();
  g_synth.on = true;
  {
    char err[100];
    samp::Plan e = ext_plan(48, 48, 12, 1);
    CHECK(samp::asamp_start(e, err, sizeof err));
    std::string wav = g_card + "/MULTISAMPLE/EXT_CH10/samples";
    int damaged = 0;
    for (int i = 0; i < 4000000; ++i) {
      samp::asamp_status(&s);
      if (s.state == samp::kADone || s.state == samp::kAFailed || s.state == samp::kACancelled) break;
      block();
      if (!damaged) {
        DIR* d = opendir(wav.c_str());
        while (d) {
          dirent* de = readdir(d);
          if (!de) break;
          if (!strstr(de->d_name, ".wav")) continue;
          FILE* f = fopen((wav + "/" + de->d_name).c_str(), "r+b");
          char h[24];
          if (f && fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h, "RIFF", 4)) {
            fseek(f, 0, SEEK_SET);
            fwrite("RIFX", 1, 4, f);
            damaged = 1;
          }
          if (f) fclose(f);
        }
        if (d) closedir(d);
      }
    }
    for (int i = 0; i < 400; ++i) block();
    samp::asamp_status(&s);
    CHECK(damaged);
  }
  CHECK(s.state == samp::kADone && s.channels == 0);
  {
    char o[700], j[900];
    samp::asamp_command("asamp", o, sizeof o);
    samp::asamp_json(j, sizeof j);
    printf("test_asamp: a damaged header: state %d, channels %d\n", s.state, s.channels);
    CHECK(!strstr(o, ", stereo") && !strstr(o, ", mono") && strstr(j, "\"channels\":0"));
    static ui::Canvas c;
    c.clear();
    P.draw(c, 0, 1, 1500);   // the DONE row with no channels: the size and STREAM only, no STEREO / MONO
    bool row = false;
    for (int i = 0; i < ui::kTextSlots; ++i) {
      CHECK(!strstr(c.txt[i].s, "STEREO") && !strstr(c.txt[i].s, "MONO"));
      row = row || strstr(c.txt[i].s, "MB");
    }
    CHECK(row);
  }
  CHECK(system(("rm -rf '" + g_card + "/MULTISAMPLE/EXT_CH10'").c_str()) == 0);
  printf("test_asamp: STEREO / MONO from the written files in the DONE line, the console and /status PASS\n");
}

static const char* g_only = nullptr;   // argv[1]: run this one test of the last group only (with the set-up)
static bool want(const char* n) { return !g_only || !strcmp(g_only, n); }
int main(int argc, char** argv) {
  g_only = argc > 1 ? argv[1] : nullptr;
  char tmpl[] = "/tmp/core_asamp_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples' '" + g_card + "/MULTISAMPLE'").c_str()) == 0);
  setenv("CORE_MSAMP_RAM_MB", "64", 1);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin() && card_ok);
  for (int i = 0; i < 4000 && msamp::step(); ++i) {}
  test_arena_memory();   // (first: the arena is taken at the first start)
  test_start_gate();
  test_clamps();
  test_cancel_order();
  test_start_off_card();
  test_steps();
  test_runs();
  test_no_signal_first_note();
  test_no_signal_boundary();
  test_no_signal();
  test_no_signal_keeps_files();
  test_trigger_note();
  test_take_file_names();
  test_console_notes();
  if (want("test_chro_page_bounds")) test_chro_page_bounds();
  if (want("test_chro_start_clamps")) test_chro_start_clamps();
  if (want("test_chro_first_note_in_window")) test_chro_first_note_in_window();
  if (want("test_chro_silent_hint")) test_chro_silent_hint();
  if (want("test_silent_notes_named")) test_silent_notes_named();
  if (want("test_silent_notes_fit_the_row")) test_silent_notes_fit_the_row();
  if (want("test_clamp_non_track_unchanged")) test_clamp_non_track_unchanged();
  if (want("test_track_hit_no_loop")) test_track_hit_no_loop();
  if (want("test_track_pad_loops")) test_track_pad_loops();
  if (want("test_loop_default_off_for_track")) test_loop_default_off_for_track();
  if (want("test_name_generator")) test_name_generator();
  if (want("test_name_default_shown_and_runs")) test_name_default_shown_and_runs();
  if (want("test_main_mutes_unknown")) test_main_mutes_unknown();   // (first: the Pi has seen no mute report yet)
  if (want("test_main_two_channels")) test_main_two_channels();
  if (want("test_main_console_and_page")) test_main_console_and_page();
  if (want("test_main_mutes_during")) test_main_mutes_during();
  if (want("test_main_mutes_restored_cancel_fail_refused")) test_main_mutes_restored_cancel_fail_refused();
  if (want("test_main_mutes_port_drop")) test_main_mutes_port_drop();
  if (want("test_main_refused_while_playing")) test_main_refused_while_playing();
  if (want("test_main_tail_adaptive")) test_main_tail_adaptive();
  if (want("test_main_arena")) test_main_arena();
  if (want("test_main_loop_and_gain")) test_main_loop_and_gain();
  if (want("test_main_mutes_persist")) test_main_mutes_persist();
  if (want("test_main_mutes_giveup_keeps_mask")) test_main_mutes_giveup_keeps_mask();
  if (want("test_main_stale_pending_dropped")) test_main_stale_pending_dropped();
  if (want("test_main_loop_quiet_channel")) test_main_loop_quiet_channel();
  if (want("test_main_unwritable_pending")) test_main_unwritable_pending();
  if (want("test_main_pending_file_parse")) test_main_pending_file_parse();
  if (want("test_main_hold_range")) test_main_hold_range();
  if (want("test_main_unknown_before_start")) test_main_unknown_before_start();
  if (want("test_name_scan_rules")) test_name_scan_rules();
  if (want("test_name_after_base_change")) test_name_after_base_change();
  if (want("test_name_scan_arming")) test_name_scan_arming();
  if (want("test_done_channels")) test_done_channels();
  if (want("test_main_play_midrun")) test_main_play_midrun();
  if (want("test_main_quiet_hold_tempo")) test_main_quiet_hold_tempo();
  if (want("test_stem_unchanged")) test_stem_unchanged();
  if (want("test_main_known_follows_reset")) test_main_known_follows_reset();
  if (want("test_silent_list_bounded")) test_silent_list_bounded();
  if (want("test_rerun_moves_sfz_aside")) test_rerun_moves_sfz_aside();
  if (want("test_range_used_shown")) test_range_used_shown();
  if (want("test_ext_usb_no_host_refused")) test_ext_usb_no_host_refused();
  if (want("test_ext_all_silent_early_stop")) test_ext_all_silent_early_stop();
  if (want("test_ext_first_two_silent_third_sounds")) test_ext_first_two_silent_third_sounds();
  system(("rm -rf '" + g_card + "'").c_str());
  printf("test_asamp: PASS\n");
  return 0;
}
