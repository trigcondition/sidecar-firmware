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

// ---- comp 0 is today's sound: FNV-1a of the output bits of SPACE (every mode, several knob sets, a knob change mid-run)
// and CLOUDSEED (every character), recorded from the tree before the compensation (8098df0), default comp
static uint64_t fnv(uint64_t h, float v) {
  uint32_t b;
  memcpy(&b, &v, 4);
  for (int i = 0; i < 4; ++i) h = (h ^ (b >> (8 * i) & 0xFF)) * 1099511628211ull;
  return h;
}
static float noise_in(uint32_t& s, long i) {
  s = s * 1664525u + 1013904223u;
  return i < 24000 ? 0.4f * ((float)(s >> 8) / 8388608.0f - 1.0f) : 0.0f;   // half a second of noise, then the tail
}
static uint64_t hash_space(const uint8_t* k0, const uint8_t* k1) {
  auto fx = std::make_unique<TapeFx>();
  uint32_t s = 99;
  uint64_t h = 14695981039346656037ull;
  uint8_t k[4];
  float in[12], o[12][2];
  for (int b = 0; b < 4000; ++b) {
    memcpy(k, b < 2000 ? k0 : k1, 4);
    for (int j = 0; j < 12; ++j) in[j] = noise_in(s, b * 12L + j), o[j][0] = o[j][1] = 0.0f;
    fx->Process(in, 12, o, k, kSr, kA, ClockWord::pack(0, 0, false));
    for (int j = 0; j < 12; ++j) h = fnv(fnv(h, o[j][0]), o[j][1]);
  }
  return h;
}
static uint64_t hash_cloud(const uint8_t* k0, const uint8_t* k1) {
  auto fx = std::make_unique<CloudSeedFx>();
  uint32_t s = 99;
  uint64_t h = 14695981039346656037ull;
  uint8_t k[4];
  float in[12], o[12][2];
  for (int b = 0; b < 2000; ++b) {
    memcpy(k, b < 1000 ? k0 : k1, 4);
    for (int j = 0; j < 12; ++j) in[j] = noise_in(s, b * 12L + j), o[j][0] = o[j][1] = 0.0f;
    fx->Process(in, 12, o, k, kSr, kA);
    for (int j = 0; j < 12; ++j) h = fnv(fnv(h, o[j][0]), o[j][1]);
  }
  return h;
}
struct HashCase {
  uint8_t k0[4], k1[4];
};
// TIME RPT MODE AGE; the second set from block 2000 on
static const HashCase kSpaceCases[] = {
    {{32, 40, 0, 0}, {32, 40, 0, 0}},        {{32, 60, 16, 30}, {50, 80, 16, 30}},   {{10, 50, 32, 0}, {10, 50, 32, 90}},
    {{40, 30, 48, 20}, {40, 30, 48, 20}},    {{32, 40, 64, 0}, {32, 90, 64, 0}},    {{32, 40, 80, 0}, {32, 40, 80, 0}},
    {{20, 70, 80, 60}, {60, 100, 80, 127}},  {{70, 40, 80, 10}, {100, 40, 80, 10}},  {{0, 0, 96, 0}, {0, 0, 96, 0}},
    {{32, 40, 112, 0}, {32, 40, 112, 0}},    {{90, 60, 112, 50}, {30, 60, 112, 50}}, {{127, 99, 80, 127}, {127, 99, 80, 127}}};
static const HashCase kCloudCases[] = {{{0, 0, 0, 0}, {0, 0, 0, 0}},   {{32, 20, 10, 5}, {32, 60, 10, 5}},
                                       {{64, 0, 0, 0}, {70, 0, 40, 0}}, {{96, 40, 20, 60}, {96, 40, 20, 100}},
                                       {{127, 127, 127, 127}, {0, 0, 0, 0}}};
// The pins hold only for the toolchain that recorded them (the libm's powf / expf / cosf / tanf, the compiler's FMA contraction
// and its code generation under -ffp-contract=fast, which a small canary cannot show, hence the compiler's version string):
// a canary of all three, recorded with them. If it differs, the pins are skipped (loudly), the timing tests stay strict.
static uint64_t canary() {
  volatile float seed = 0.37f;   // not a compile-time constant
  uint64_t h = 14695981039346656037ull;
  for (const char* p = __VERSION__; *p; ++p) h = (h ^ (uint8_t)*p) * 1099511628211ull;
  float x = seed;
  for (int i = 0; i < 300; ++i) {
    x = x * 1.7f + 0.013f * (float)i;
    x -= floorf(x);
    h = fnv(h, powf(10.0f, x * 3.0f - 1.0f)), h = fnv(h, expf(-6.2831853f * (45.0f + 300.0f * x) / 48000.0f));
    h = fnv(h, 0.2f * powf(40.0f, x)), h = fnv(h, exp2f(x * 5.0f));
    h = fnv(h, cosf(6.2831853f * x * 0.45f)), h = fnv(h, tanf(3.1415927f * x * 0.45f));   // CLOUDSEED's filters
  }
  float a = 0.1f;
  const float b[4] = {0.99991f, 1.00007f, 0.5f, 1.3f};
  for (int i = 0; i < 4000; ++i) a = a * b[i & 3] + 0.001f * seed + 1e-7f * (float)(i & 7), h = fnv(h, a);   // a * b + c: contracted or not
  return h;
}
static const uint64_t kCanary = 0xfee680ddba3d286full;
static const uint64_t kSpaceWant[] = {0xe1ce9db9910bf595ull,
    0x006e56ba18d392bfull,
    0x61ca3d4f53d67237ull,
    0xa53d3b2971b60496ull,
    0x55527dfa7d13a5bdull,
    0x469210d7b44ac13cull,
    0x71ba1c79b9d2bad5ull,
    0x81aa913b58e3cccfull,
    0x401790ca6714b798ull,
    0xd64013a503eb44abull,
    0x20abbad6da94a72full,
    0xef47e6060c62477dull};
static const uint64_t kCloudWant[] = {0x3debc48dbaa6cb76ull,
    0x9f6227a2e3469bf3ull,
    0xff69df6fc810ce6cull,
    0x3aebe92c98a4799aull,
    0x05b2451af8e9c13bull};

int main() {
  const int kComp = 289;   // the Rytm's loop_frames
  const uint64_t can = canary();
  const bool pins_ok = can == kCanary;
  if (!pins_ok) printf("test_fxcomp: fxcomp pins SKIPPED (toolchain differs: canary 0x%016llxull)\n", (unsigned long long)can);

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
    // comp 0 is today's sound (recorded from 8098df0; this Mac's compiler flags, -ffp-contract=fast)
    for (size_t i = 0; pins_ok && i < sizeof kSpaceCases / sizeof kSpaceCases[0]; ++i) {
      uint64_t h = hash_space(kSpaceCases[i].k0, kSpaceCases[i].k1);
      if (h != kSpaceWant[i]) fprintf(stderr, "SPACE case %zu: hash 0x%016llx, want 0x%016llx\n", i, (unsigned long long)h, (unsigned long long)kSpaceWant[i]);
      CHECK(h == kSpaceWant[i]);
    }
  }

  // ---- CLOUDSEED AMBIENCE (P2 96): pre-delay 40 ms = 1920 frames; the first output comp frames earlier, never before 0
  {
    uint8_t k[4] = {96, 0, 0, 0};
    auto a = cloud(k, 0.0f, 9600), b = cloud(k, (float)kComp, 9600), c = cloud(k, 100000.0f, 9600);
    int fa = first_over(a, 1e-9f), fb = first_over(b, 1e-9f), fc = first_over(c, 1e-9f);
    printf("test_fxcomp: CLOUDSEED first output: comp 0 at %d, comp %d at %d, comp 100000 at %d\n", fa, kComp, fb, fc);
    CHECK(fa > 0 && fb == fa - kComp);
    CHECK(fc >= 0 && fc < fa - 1800);            // pd floored at 0: not negative, not before frame 0
    for (size_t i = 0; pins_ok && i < sizeof kCloudCases / sizeof kCloudCases[0]; ++i) {
      uint64_t h = hash_cloud(kCloudCases[i].k0, kCloudCases[i].k1);
      if (h != kCloudWant[i]) fprintf(stderr, "CLOUDSEED case %zu: hash 0x%016llx, want 0x%016llx\n", i, (unsigned long long)h, (unsigned long long)kCloudWant[i]);
      CHECK(h == kCloudWant[i]);
    }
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
    CHECK(command("sendfx comp=100", r, sizeof r) && control.comp_hand && strstr(r, "comp 100 frames (set)"));
    comp_update();
    CHECK(control.comp_frames == 100);
    none.loop_frames = 200;
    comp_update();
    CHECK(control.comp_frames == 100);             // a console value stays
    CHECK(command("sendfx comp=0", r, sizeof r) && control.comp_hand);
    comp_update();
    CHECK(control.comp_frames == 0);
    for (const char* bad : {"sendfx comp=961", "sendfx comp=x", "sendfx comp=12abc", "sendfx comp=12 ", "sendfx comp=", "sendfx comp=-5", "sendfx comp=auto "}) {
      CHECK(command(bad, r, sizeof r) && strstr(r, "sendfx comp=FRAMES"));
      comp_update();
      CHECK(control.comp_hand && control.comp_frames == 0);   // nothing changed
    }
    CHECK(command("sendfx comp=960", r, sizeof r));
    comp_update();
    CHECK(control.comp_frames == 960);
    CHECK(command("sendfx comp=auto", r, sizeof r) && !control.comp_hand && strstr(r, "comp 200 frames (auto)"));
    comp_update();
    CHECK(control.comp_frames == 200);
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
