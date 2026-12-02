// core/tests/test_live_slots.cpp - gap 3 (two boxes, slot 0 and slot 1 the same): each box's live audio is its own. The
// Rytm in slot 0 and an A4 in slot 1 (its second transport). LIVE IN (core/livein) and GRANULAR's live sources
// (core/granular) read the AUDIO IN / IN stream of their own voice's box only: a tone on one box's IN reaches that box's
// voices and never the other's, and the same input on both renders the same samples on voice k and 8 + k. The browser's
// preview (core/samp/preview) sounds on the stream of the box whose browser started it, never on the other's.
// On an 8-voice engine (the Teensy's) there is one slot and nothing to test.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>

#include "check.h"
#include "device/a4.h"
#include "device/device.h"
#include "engine.h"
#include "fx/out.h"
#include "granular/granular.h"
#include "host_link.h"
#include "livein/livein.h"
#include "pool/pool.h"
#include "pool_util.h"
#include "samp/preview.h"
#include "ui/remote.h"
#include "voices.h"
#include "wg_util.h"

using namespace core;

static std::vector<std::vector<uint8_t>> g_out1;
static void out0(const uint8_t*, int) {}
static void out1(const uint8_t* m, int n) { g_out1.emplace_back(m, m + n); }
static void send(int transport, const std::vector<uint8_t>& m) { engine_sysex_link(transport, m.data(), (int)m.size()); }

static constexpr int kA = 3, kB = kBoxVoices + 3;   // the Rytm's box voice 3, the A4's box voice 3
static constexpr int kRows = kBlock * 800;
static int16_t ring[kRows][kVoices];
static uint64_t mach[kMachines];

// the IN stream of slot s: n frames of the Rytm's 12-channel layout (an A4's block is widened to it by the Pi's driver),
// a sine of hz on AUDIO IN (10 / 11) and on MAIN (0 / 1), 0 elsewhere; hz 0: silence
static uint64_t g_t[2];
static void feed(int s, double hz, int n) {
  int32_t f[kBlock * 12];
  for (int i = 0; i < n; ++i) {
    const uint64_t t = g_t[s]++;
    const int32_t x = hz > 0 ? (int32_t)(0.25 * 2147483647.0 * std::sin(2 * M_PI * hz * (double)t / 20000.0)) : 0;
    for (int c = 0; c < 12; ++c) f[i * 12 + c] = (c >= 10 || c < 2) ? x : 0;
  }
  livein::in_block(s, &out::kRytmMk2, f, n, 12);
  gr::live_in(s, f, n, 12);
}
// blocks: each slot's stream gets kBlock frames (hz0 / hz1), then one render of every voice
static void run(int blocks, double hz0, double hz1, bool gr_steps = false) {
  memset(ring, 0, sizeof ring);
  for (int b = 0; b < blocks; ++b) {
    if (gr_steps)
      for (int i = 0; i < 50 && gr::step(); ++i) {}
    feed(0, hz0, kBlock), feed(1, hz1, kBlock);
    render_voices(ring, kRows, b * kBlock, 0, kVoices, mach);
  }
}
// voice vi's amplitude at hz over the second half of the rows run wrote
static double tone(int vi, double hz, int rows) {
  double c = 0, s = 0;
  const int a = rows / 2;
  for (int i = a; i < rows; ++i) {
    const double x = ring[i][vi] / 32767.0;
    c += x * std::cos(2 * M_PI * hz * i / 20000.0), s += x * std::sin(2 * M_PI * hz * i / 20000.0);
  }
  return 2 * std::sqrt(c * c + s * s) / (double)(rows - a);
}
static double rms(int vi, int rows) {
  double s = 0;
  for (int i = 0; i < rows; ++i) s += (double)ring[i][vi] * ring[i][vi];
  return std::sqrt(s / rows) / 32767.0;
}

static void test_livein() {
  // LIVE IN on the Rytm's voice 3 and the A4's voice 3 (livein=voice:3 in each box's hand), GAIN 0 dB, MON ALW
  {
    device::Scope in(device::g_links[0]);
    char o[400];
    CHECK(livein::command("livein=voice:3", o, sizeof o));
  }
  {
    device::Scope in(device::g_links[1]);
    char o[400];
    CHECK(livein::command("livein=voice:3", o, sizeof o));
  }
  CHECK(livein::forced(kA) && livein::forced(kB) && v[kA].li && v[kB].li);
  voice_wake(kA), voice_wake(kB);   // (the A4's attach silenced slot 1's voices until a trig, as a link reset does slot 0's)
  for (int vi : {kA, kB})   // INPT L, GAIN 0 dB, GATE OFF, HOLD 0, MON ALW
    for (int k = 0; k < 16; ++k) v[vi].p[k] = k == 1 ? 64.0f : 0.0f;
  CHECK(livein::wanted(0) && livein::wanted(1));
  const int blocks = 600, rows = blocks * kBlock;
  // a 440 Hz tone on the Rytm's AUDIO IN, 660 Hz on the A4's: each voice plays its own box's input only
  run(blocks, 440, 660);
  const double a440 = tone(kA, 440, rows), a660 = tone(kA, 660, rows), b440 = tone(kB, 440, rows), b660 = tone(kB, 660, rows);
  printf("  LIVE IN, 440 Hz on slot 0's IN, 660 Hz on slot 1's: voice 3 %.4f / %.4f, voice 11 %.4f / %.4f\n", a440, a660, b440, b660);
  CHECK(a440 > 0.01 && b660 > 0.01);
  CHECK(a660 < a440 * 0.05 && b440 < b660 * 0.05);   // (the window's leakage: no crosstalk, the other box's tone absent)
  // only the A4's input: the Rytm's voice is silent (before gap 3 it played the base box's IN on both)
  run(blocks, 0, 440);
  printf("  LIVE IN, slot 1's IN only: voice 3 rms %.6f, voice 11 rms %.4f\n", rms(kA, rows), rms(kB, rows));
  CHECK(rms(kA, rows) < 1e-6 && rms(kB, rows) > 0.005);
  CHECK(livein::stats(kA).frames_in == livein::stats(kA).frames_in && livein::stats(kB).frames_in > 0);
  // and the other way round
  run(blocks, 440, 0);
  CHECK(rms(kB, rows) < 1e-6 && rms(kA, rows) > 0.005);
  // the same input on both: the same samples (the read points start from fresh on both)
  livein::silence(kA), livein::silence(kB);
  g_t[1] = g_t[0];
  run(blocks, 440, 440);
  int diff = 0;
  for (int i = 0; i < rows; ++i) diff += ring[i][kA] != ring[i][kB];
  printf("  LIVE IN, the same input on both slots: %d of %d samples differ\n", diff, rows);
  CHECK(diff == 0 && rms(kA, rows) > 0.005);
  // the console's status is the slot in hand's box
  {
    device::Scope in(device::g_links[1]);
    char o[1200];
    CHECK(livein::command("livein", o, sizeof o));
    CHECK(strstr(o, "voice 11:") && !strstr(o, "voice 3:"));
  }
  {
    char o[400];
    device::Scope in(device::g_links[0]);
    CHECK(livein::command("livein=voice:3:off", o, sizeof o));
  }
  {
    char o[400];
    device::Scope in(device::g_links[1]);
    CHECK(livein::command("livein=voice:3:off", o, sizeof o));
  }
  CHECK(!livein::wanted(0) && !livein::wanted(1));
}

// GRANULAR: each slot's SAMPLES pool lists the inputs (A001 IN ...); gr=voice:3 in each box's hand plays its IN
static void test_granular() {
  for (int s = 0; s < 2; ++s) {
    device::Scope in(device::g_links[s]);
    pu::clear(pools::kSamples);
    for (int i = 0; i < pools::kInputs; ++i) {
      char r[8], n[16];
      snprintf(r, sizeof r, "A%03d", i + 1), snprintf(n, sizeof n, "@%s", pools::input_name(i));
      CHECK(pu::put(pools::kSamples, r, n) == pools::kOk);
    }
    char o[400];
    CHECK(gr::command("gr=voice:3", o, sizeof o));
  }
  for (int i = 0; i < 4000 && gr::step(); ++i) {}
  CHECK(gr::forced(kA) && gr::forced(kB));
  // P1 SRC A001 (IN), a 50 ms grain, 30 a second; HOLD 0 (recording, no feedback)
  const std::vector<float> p = {1, 0, 0, 64, 64, 0, 0, 0, 0, 40, 0, 0, 0, 0, 0, 0};
  for (int vi : {kA, kB}) {   // a GRANULAR trig on each box's voice 3 (as its report arrives: the voice's machine and knobs)
    const std::vector<uint8_t> m = wg::report(0x04, kGranMachine | box_voice(vi), 60, 100, p);
    voice_report_at(vi, 0x04, m.data(), (int)m.size());
  }
  CHECK(v[kA].gr && v[kB].gr);
  CHECK(gr::live_wanted(0) && gr::live_wanted(1));
  // only the A4's IN: the A4's voice's ring takes it, the Rytm's stays silent (before gap 3 both took the base box's)
  run(60, 0, 440, true);
  const uint32_t a0 = gr::ring_written(kA), b0 = gr::ring_written(kB);
  run(200, 0, 440, true);
  double ea = 0, eb = 0;
  const uint32_t a1 = gr::ring_written(kA), b1 = gr::ring_written(kB);
  for (uint32_t k = 1; k < 2000; ++k) ea += std::fabs(gr::ring_at(kA, a1 - k)), eb += std::fabs(gr::ring_at(kB, b1 - k));
  printf("  GRANULAR, slot 1's IN only: voice 3's ring %.4f, voice 11's %.4f (mean |x| of the newest 2000 frames); taken %u / %u frames\n",
         ea / 2000, eb / 2000, (unsigned)(a1 - a0), (unsigned)(b1 - b0));
  CHECK(a1 - a0 == b1 - b0 && b1 - b0 == 200u * kBlock);
  CHECK(ea == 0 && eb / 2000 > 0.05);
  // the other way round
  run(200, 440, 0, true);
  ea = eb = 0;
  for (uint32_t k = 1; k < 2000; ++k)
    ea += std::fabs(gr::ring_at(kA, gr::ring_written(kA) - k)), eb += std::fabs(gr::ring_at(kB, gr::ring_written(kB) - k));
  CHECK(eb == 0 && ea / 2000 > 0.05);
  // the same input on both: each ring holds the same frames
  g_t[1] = g_t[0];
  run(200, 440, 440, true);
  int bad = 0;
  for (uint32_t k = 1; k < 2000; ++k) bad += gr::ring_at(kA, gr::ring_written(kA) - k) != gr::ring_at(kB, gr::ring_written(kB) - k);
  CHECK(bad == 0);
  for (int s = 0; s < 2; ++s) {
    device::Scope in(device::g_links[s]);
    char o[400];
    CHECK(gr::command("gr=voice:3:off", o, sizeof o));
  }
}

// the browser's preview: started in a box's hand (its page's Scope), only that box's stream mixes it
static std::string g_card;
static void test_preview() {
  const std::string path = g_card + "/Samples/tone.wav";
  wg::write_file(path, wg::wav_bytes(24000, 1, 16, 48000, 1, "", [](int i, int) { return 0.5 * std::sin(2 * M_PI * 1000.0 * i / 48000); }));
  for (int s = 0; s < 2; ++s) {
    preview::stop();
    for (int i = 0; i < 400; ++i) preview::step();
    {
      device::Scope in(device::g_links[s]);
      CHECK(preview::start("/Samples/tone.wav") == 0);
    }
    for (int i = 0; i < 400 && preview::status().loaded < preview::kStartFrames; ++i) preview::step();
    double e[2] = {0, 0};
    for (int b = 0; b < 200; ++b) {
      for (int k = 0; k < 2; ++k) {   // each box's stream, as the Pi's OUT fill calls it: its own slot, its POST pair 0 / 1
        int32_t out[kBlock][12] = {};
        preview::mix(out, kBlock, 0, 1, k);
        if (b >= 40)   // (the earlier preview's 5 ms fade on its own box's stream before that)
          for (int i = 0; i < kBlock; ++i) e[k] += std::fabs((double)out[i][0]);
      }
      preview::step();
    }
    printf("  preview started in slot %d's hand: slot 0's stream %.0f, slot 1's %.0f\n", s, e[0], e[1]);
    CHECK(e[s] > 0 && e[1 - s] == 0);
  }
  preview::stop();
}

int main() {
  if (kVoiceSlots < 2) {
    printf("test_live_slots: PASS (an 8-voice engine: one slot, nothing to test)\n");
    return 0;
  }
  char tmpl[] = "/tmp/core-liveslots-XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  host_set_card(tmpl);
  Fs fs;
  CHECK(fs.begin() && fs.mkdir("/Samples"));
  hooks.to_rytm = out0;
  card_ok = cards.begin(log, shared, sizeof shared);
  CHECK(card_ok);
  host_fake_time(true, 1000000);
  voices_init();
  device::set_out(1, out1);
  device::rytm_on_usb(true);   // the Rytm in slot 0 (on USB), the A4 joins in slot 1
  const uint8_t hello[] = {0xf0, 0x7d, 0x52, 0x54, device::kCmdHello, 1, (uint8_t)(device::kIdA4 >> 7),
                           (uint8_t)(device::kIdA4 & 0x7f), 1, 0xf7};
  send(1, std::vector<uint8_t>(hello, hello + sizeof hello));
  for (int k = 0; k < 20; ++k) device::step();
  CHECK(device::g_links[1].box == &device::kA4 && device::held(0) && device::held(1));
  srclib::begin(true);
  pools::begin(true);
  gr::begin(true);
  preview::begin();
  pu::steps();

  test_livein();
  test_granular();
  test_preview();
  system(("rm -rf '" + g_card + "'").c_str());
  printf("test_live_slots: PASS (LIVE IN and GRANULAR's live sources play their own box's IN, either slot alike; the "
         "browser's preview sounds on the stream of the box whose browser started it)\n");
  return 0;
}
