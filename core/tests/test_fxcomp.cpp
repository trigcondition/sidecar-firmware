// core/tests/test_fxcomp.cpp - the send FX's latency compensation (Control::comp_frames; core/fx/send_fx.h): SPACE's
// output taps read comp frames earlier than its feedback taps, CLOUDSEED's pre-delay is shortened by comp (to 0 at
// least); comp 0 changes nothing. Also comp_update (the device's loop_frames, or a console value) and `sendfx comp=`.
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "check.h"
#include "fx/out.h"
#include "fx/send_fx.h"

using namespace core;
using namespace core::fx;

static const float kSr = 48000.0f;
static const float kA = 1.0f - std::exp(-1.0f / (0.010f * kSr));

// SPACE alone, 12-frame blocks, an impulse at frame 0: the mono sum L + R
static std::vector<float> space(const uint8_t* k, float comp, int frames, bool pass_comp = true) {
  auto fx = std::make_unique<TapeFx>();
  std::vector<float> y;
  float in[12], o[12][2];
  for (int i = 0; i < frames; i += 12) {
    for (int j = 0; j < 12; ++j) in[j] = (i + j == 0) ? 0.5f : 0.0f, o[j][0] = o[j][1] = 0.0f;
    if (pass_comp) fx->Process(in, 12, o, k, kSr, kA, ClockWord::pack(0, 0, false), comp);
    else fx->Process(in, 12, o, k, kSr, kA, ClockWord::pack(0, 0, false));
    for (int j = 0; j < 12; ++j) y.push_back(o[j][0] + o[j][1]);
  }
  return y;
}
static std::vector<float> cloud(const uint8_t* k, float comp, int frames, bool pass_comp = true) {
  auto fx = std::make_unique<CloudSeedFx>();
  std::vector<float> y;
  float in[12], o[12][2];
  for (int i = 0; i < frames; i += 12) {
    for (int j = 0; j < 12; ++j) in[j] = (i + j == 0) ? 0.5f : 0.0f, o[j][0] = o[j][1] = 0.0f;
    if (pass_comp) fx->Process(in, 12, o, k, kSr, kA, comp);
    else fx->Process(in, 12, o, k, kSr, kA);
    for (int j = 0; j < 12; ++j) y.push_back(o[j][0] + o[j][1]);
  }
  return y;
}
// the largest |y| in [lo, hi) and where
static int peak_in(const std::vector<float>& y, int lo, int hi, float* v = nullptr) {
  int best = lo;
  float m = 0;
  for (int i = lo < 0 ? 0 : lo; i < hi && i < (int)y.size(); ++i)
    if (std::fabs(y[i]) > m) m = std::fabs(y[i]), best = i;
  if (v) *v = m;
  return best;
}
static int first_over(const std::vector<float>& y, float t) {
  for (size_t i = 0; i < y.size(); ++i)
    if (std::fabs(y[i]) > t) return (int)i;
  return -1;
}

int main() {
  const int kComp = 289;   // the Rytm's loop_frames

  // ---- SPACE, head 1 alone, TIME 32 (free), REPEAT 40: echoes at d1, 2 d1 ... ; compensated: d1 - comp, 2 d1 - comp
  {
    const float d1 = TapeFx::FreeDelay(32, kSr);
    uint8_t k[4] = {32, 40, 0, 0};
    auto a = space(k, 0.0f, 48000), b = space(k, (float)kComp, 48000);
    float pa;
    int a1 = peak_in(a, (int)d1 - 40, (int)d1 + 40, &pa), a2 = peak_in(a, (int)(2 * d1) - 40, (int)(2 * d1) + 40);
    int b1 = peak_in(b, (int)d1 - kComp - 40, (int)d1 - kComp + 40), b2 = peak_in(b, (int)(2 * d1) - kComp - 40, (int)(2 * d1) - kComp + 40);
    printf("test_fxcomp: SPACE d1 %.1f: peaks %d %d; comp %d: %d %d\n", d1, a1, a2, kComp, b1, b2);
    CHECK(std::abs(a1 - (int)std::lround(d1)) <= 1 && std::abs(a2 - (int)std::lround(2 * d1)) <= 1);
    CHECK(b1 == a1 - kComp && b2 == a2 - kComp);   // every repeat early by comp: exact (integer comp)
    CHECK(b2 - b1 == a2 - a1);                     // the repeats' spacing unchanged
    float before = 0;
    for (int i = 0; i < (int)d1 - kComp - 10; ++i) before = std::fmax(before, std::fabs(b[i]));
    CHECK(before < 1e-6f);                        // nothing earlier
    float pb;
    peak_in(b, b1 - 3, b1 + 3, &pb);
    CHECK(pb > 0.5f * pa);                        // the same echo, not a weaker one
    // heads 1..3 (MODE H123): each head's echo early by comp
    uint8_t k3[4] = {32, 0, 80, 0};
    auto c = space(k3, 0.0f, 48000), e = space(k3, (float)kComp, 48000);
    for (int h = 1; h <= 3; ++h) {
      int at = (int)std::lround(h * d1);
      CHECK(peak_in(e, at - kComp - 40, at - kComp + 40) == peak_in(c, at - 40, at + 40) - kComp);
    }
    // the spring mode (MODE 6, H23 + spring) runs and stays finite
    uint8_t ks[4] = {32, 40, 96, 0};
    auto sp = space(ks, (float)kComp, 48000);
    for (float v : sp) CHECK(v == v && std::fabs(v) < 10.0f);
    // comp over the head: clamped under d1 (TIME 0: d1 = 40 ms = 1920 frames): the echo comes out soon after frame 0
    uint8_t k0[4] = {0, 0, 0, 0};
    auto big = space(k0, 100000.0f, 9600);
    int f = first_over(big, 1e-3f);
    printf("test_fxcomp: SPACE comp 100000 (clamped): first echo at frame %d\n", f);
    CHECK(f >= 0 && f < 40);
    for (float v : big) CHECK(v == v);
    // comp 0 is today: the default argument and an explicit 0 are bit for bit the same
    auto z0 = space(k, 0.0f, 24000), z1 = space(k, 0.0f, 24000, false);
    CHECK(z0.size() == z1.size() && memcmp(z0.data(), z1.data(), z0.size() * sizeof(float)) == 0);
  }

  // ---- CLOUDSEED AMBIENCE (P2 96): pre-delay 40 ms = 1920 frames; the first output comp frames earlier, never before 0
  {
    uint8_t k[4] = {96, 0, 0, 0};
    auto a = cloud(k, 0.0f, 9600), b = cloud(k, (float)kComp, 9600), c = cloud(k, 100000.0f, 9600);
    int fa = first_over(a, 1e-9f), fb = first_over(b, 1e-9f), fc = first_over(c, 1e-9f);
    printf("test_fxcomp: CLOUDSEED first output: comp 0 at %d, comp %d at %d, comp 100000 at %d\n", fa, kComp, fb, fc);
    CHECK(fa > 0 && fb == fa - kComp);
    CHECK(fc >= 0 && fc < fa - 1800);            // pd floored at 0: not negative, not before frame 0
    auto z0 = cloud(k, 0.0f, 9600, false);
    CHECK(z0.size() == a.size() && memcmp(z0.data(), a.data(), a.size() * sizeof(float)) == 0);
    // a change of comp while playing reconfigures (the pre-delay glides there); no NaN
    auto fx = std::make_unique<CloudSeedFx>();
    float in[12] = {0.5f}, o[12][2];
    for (int i = 0; i < 400; ++i) {
      for (auto& p : o) p[0] = p[1] = 0.0f;
      fx->Process(in, 12, o, k, kSr, kA, i < 200 ? 0.0f : (float)kComp);
      in[0] = 0;
      for (auto& p : o) CHECK(p[0] == p[0] && p[1] == p[1]);
    }
  }

  // ---- through SendFx: Control::comp_frames reaches both
  {
    auto run = [&](uint8_t type, int comp, int frames) {
      Control c{};
      c.knob[0][0] = type;
      c.knob[0][1] = 0, c.knob[0][2] = 32, c.knob[0][3] = 40;
      if (type == kCloudSeed) c.knob[0][2] = 96, c.knob[0][3] = 0;
      for (int t = 0; t < kTracks; ++t) c.send[t][0] = 127;
      c.comp_frames = (uint16_t)comp;
      SendFx f(kSr);
      std::vector<float> y;
      float st[12][kStems], out[12][2];
      for (int i = 0; i < frames; i += 12) {
        for (int j = 0; j < 12; ++j)
          for (int v = 0; v < kStems; ++v) st[j][v] = (v == 0 && i + j == 4800) ? 0.5f : 0.0f;
        f.Process(st, 12, out, c);
        for (int j = 0; j < 12; ++j) y.push_back(out[j][0] + out[j][1]);
      }
      return y;
    };
    // (the stem's impulse at frame 4800: after the TYPE's clear and fade-in)
    auto a = run(kTape, 0, 24000), b = run(kTape, kComp, 24000);
    int pa = peak_in(a, 0, 24000) - 4800, pb = peak_in(b, 0, 24000) - 4800;
    printf("test_fxcomp: through SendFx, SPACE: peak at %d, with comp %d at %d\n", pa, kComp, pb);
    CHECK(pa > kComp && std::abs(pb - (pa - kComp)) <= 2);
    auto c0 = run(kCloudSeed, 0, 14400), c1 = run(kCloudSeed, kComp, 14400);
    int g0 = first_over(c0, 1e-7f), g1 = first_over(c1, 1e-7f);
    printf("test_fxcomp: through SendFx, CLOUDSEED: first output at %d, with comp %d at %d\n", g0, kComp, g1);
    CHECK(g0 >= 4800 && g1 == g0 - kComp);
  }

  // ---- comp_update and the console: auto = the device's loop_frames (clamped), `sendfx comp=N` holds, auto goes back
  {
    char r[400];
    out::g_device = &out::kRytmMk2;
    control.comp_frames = 0, control.comp_hand = 0;
    comp_update();
    CHECK(control.comp_frames == 289 && !control.comp_hand);
    out::Device none = out::kRytmMk2;
    none.loop_frames = 0;
    out::g_device = &none;
    comp_update();
    CHECK(control.comp_frames == 0);               // not measured: no compensation
    none.loop_frames = 5000;
    comp_update();
    CHECK(control.comp_frames == kCompMax);        // clamped
    CHECK(command("sendfx comp=100", r, sizeof r) && control.comp_frames == 100 && control.comp_hand && strstr(r, "comp 100 frames (set)"));
    none.loop_frames = 200;
    comp_update();
    CHECK(control.comp_frames == 100);             // a console value stays
    CHECK(command("sendfx comp=0", r, sizeof r) && control.comp_frames == 0 && control.comp_hand);
    CHECK(command("sendfx comp=961", r, sizeof r) && strstr(r, "sendfx comp=FRAMES") && control.comp_frames == 0);
    CHECK(command("sendfx comp=x", r, sizeof r) && strstr(r, "sendfx comp=FRAMES"));
    CHECK(command("sendfx comp=auto", r, sizeof r) && !control.comp_hand && control.comp_frames == 200 && strstr(r, "comp 200 frames (auto)"));
    CHECK(command("sendfx", r, sizeof r) && strstr(r, "comp 200"));
    out::g_device = &out::kRytmMk2;
    comp_update();
    CHECK(control.comp_frames == 289);
    control.comp_frames = 0;
  }
  // ---- the cost of the second read (printed, not checked: a wall-clock number on the Mac, docs/pi-engine.md)
  {
    auto time_space = [&](const uint8_t* k, float comp) {
      auto fx = std::make_unique<TapeFx>();
      float in[12], o[12][2];
      for (int j = 0; j < 12; ++j) in[j] = 0.1f * std::sin(0.3f * j);
      double best = 1e9;
      for (int rep = 0; rep < 5; ++rep) {
        auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < 40000; ++b) fx->Process(in, 12, o, k, kSr, kA, ClockWord::pack(0, 0, false), comp);
        best = std::fmin(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 40000);
      }
      return best;
    };
    uint8_t k3[4] = {32, 40, 80, 0}, ks[4] = {32, 40, 112, 0};   // H123 + repeat; H23 + spring
    for (auto* kk : {k3, ks}) {
      double a = time_space(kk, 0.0f), b = time_space(kk, (float)kComp);
      printf("test_fxcomp: SPACE mode %d, ns a 12-frame block: comp 0 %.0f, comp %d %.0f (+%.0f ns, +%.0f%%)\n", kk[2] >> 4, a,
             kComp, b, b - a, 100.0 * (b - a) / a);
    }
  }
  printf("test_fxcomp: PASS\n");
  return 0;
}
