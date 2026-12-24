// plugins/ufx_pingpong/test_pingpong.cpp - PINGPONG on the host: the plugin's own render, built native (make host-test), driven
// block by block as the Pi's host does (16 frames, a 4 s arena a side, the Rytm's transport). No core, no Circle.
//   guard   a fixed stimulus (an impulse, then a burst of LCG noise, 3 s) through the 8 TIME settings with the manifest's defaults:
//           an FNV-1a hash of the stereo output's float bits. The hashes below were taken from the code before any control was
//           added: with every new control at its default the output must stay bit for bit what it was. Built with
//           -ffp-contract=off (the Makefile), so the hashes do not depend on the compiler's fused multiply-adds.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

extern "C" {
#include "rmp/rmp_api3.h"
}
extern "C" const rmp_plugin rmp_entry;

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static const rmp3_plugin* g3() { return (const rmp3_plugin*)rmp_entry.reserved[RMP_P_V3]; }

// One effect state with its arena, rendered in blocks of 16 frames
struct Fx {
  std::vector<uint64_t> state;
  std::vector<float> arena;
  float p[16];
  bool have_p = true;      // b->p given (a host with RMP3_CAP_BLOCK_P); false: the four params() gave
  float tick_us = 60e6f / (24.0f * 120.0f);   // 120 BPM
  explicit Fx(uint32_t arena_floats = 2u * 192000u) : state((rmp_entry.state_bytes + 7) / 8, 0), arena(arena_floats, 0.0f) {
    rmp_host h = {};
    h.api = 2, h.sample_rate = 48000.0f, h.max_block = 16;
    CHECK(rmp_entry.init(&h) == 0);
    rmp_entry.voice_init(state.data());
    rmp3_voice v = {};
    v.arena = arena.data(), v.arena_bytes = (uint32_t)(arena_floats * sizeof(float)), v.place = RMP3_AT_SEND;
    g3()->voice_attach(state.data(), &v);
    defaults();
  }
  void defaults() {
    memset(p, 0, sizeof p);
    p[0] = 36, p[1] = 64, p[2] = 96, p[3] = 127;   // the manifest's P1..P4 (P5.. 0: every new control off)
  }
  // render n frames of x (mono in) into l / r
  void run(const float* x, float* l, float* r, int n) {
    rmp3_transport tr = {};
    tr.flags = RMP3_T_RUNNING, tr.bpm = 60e6f / (24.0f * tick_us), tr.tick_us = tick_us;
    if (!have_p) rmp_entry.params(state.data(), p);
    for (int i = 0; i < n; i += 16) {
      int m = n - i < 16 ? n - i : 16;
      rmp3_block b = {};
      b.size = sizeof b, b.n = m;
      b.out[0] = l + i, b.out[1] = r + i;
      b.in[0] = x + i, b.in[1] = nullptr;
      b.p = have_p ? p : nullptr;
      b.place = RMP3_AT_SEND, b.transport = &tr;
      g3()->render(state.data(), &b);
    }
  }
};

static uint64_t fnv(uint64_t h, const float* x, int n) {
  for (int i = 0; i < n; ++i) {
    uint32_t b;
    memcpy(&b, x + i, 4);
    for (int k = 0; k < 4; ++k) h = (h ^ (b >> (8 * k) & 0xFF)) * 1099511628211ull;
  }
  return h;
}
// the stimulus: 3 s, an impulse at frame 1200, then (from 24000) 0.25 s of LCG noise at 0.5
static std::vector<float> stimulus(int n = 144000) {
  std::vector<float> x(n, 0.0f);
  x[1200] = 1.0f;
  uint32_t s = 12345;
  for (int i = 24000; i < 36000; ++i) s = s * 1664525u + 1013904223u, x[i] = 0.5f * ((s >> 8) / 8388608.0f - 1.0f);
  return x;
}
static uint64_t render_hash(Fx& fx, const std::vector<float>& x) {
  std::vector<float> l(x.size()), r(x.size());
  fx.run(x.data(), l.data(), r.data(), (int)x.size());
  uint64_t h = 14695981039346656037ull;
  h = fnv(h, l.data(), (int)l.size());
  return fnv(h, r.data(), (int)r.size());
}

// ---- the guard
// taken from the plugin as it was before the extra controls (commit: the guard comes first)
static const uint64_t kDefaultHash[8] = {
    0x9fa2464af572398dull, 0xcd3aaf1119616a73ull, 0x8e1be854ddc1795full, 0x57372c3add544b6dull,
    0x1212e750aa1f76dfull, 0xd74a7ae7510b20bdull, 0xc7f4a96d0bc8b7adull, 0x78ade7cf7d2a3a19ull};
// The delay line wraps at its 4 s: 12 s of stimulus at 60 BPM (TIME 7 is 4 s: the longest, the line's clamp), the feedback at its
// 0.9 so the repeats go round, every TIME. Taken, like the first set, from the plugin before any control was added (a scratch
// build of the old source: PP_RECORD=1 prints them).
static const uint64_t kLongHash[8] = {
    0x2ffc2ae0ebe6333eull, 0x8ea0dd0cbfff0706ull, 0x5e101ad46e3678e1ull, 0x970405d6bbbc721bull,
    0x6bb5a571ba0f5f32ull, 0x0edb1e601305cba8ull, 0x9b3dafb632daf4fcull, 0x28869a7ff6fccddfull};
static void test_long_render_hash() {
  std::vector<float> x = stimulus(12 * 48000);
  for (int i = 150000; i < 156000; ++i) x[i] += 0.3f * std::sin(2 * 3.14159265f * 220.0f * i / 48000.0f);
  for (int t = 0; t < 8; ++t) {
    Fx fx;
    fx.tick_us = 60e6f / (24.0f * 60.0f);
    fx.p[0] = (float)(t * 16), fx.p[1] = 127;
    uint64_t h = render_hash(fx, x);
    printf("long hash TIME %d: 0x%016llx\n", t, (unsigned long long)h);
    if (getenv("PP_RECORD")) continue;
    CHECK(h == kLongHash[t]);
  }
  printf("test_pingpong: the long render hashes (the line wraps, 60 BPM, feedback 0.9) PASS\n");
}

static void test_default_render_hash() {
  std::vector<float> x = stimulus();
  for (int t = 0; t < 8; ++t) {
    Fx fx;
    fx.p[0] = (float)(t * 16);
    uint64_t h = render_hash(fx, x);
    printf("hash TIME %d: 0x%016llx\n", t, (unsigned long long)h);
    Fx old;   // a host without b->p: the four params() only: the same output
    old.have_p = false, old.p[0] = (float)(t * 16);
    CHECK(render_hash(old, x) == h);
    if (getenv("PP_RECORD")) continue;   // (taking the hashes from a plugin: PP_RECORD=1)
    CHECK(h == kDefaultHash[t]);
  }
  printf("test_pingpong: the default render hashes PASS\n");
}


// ---- helpers for the controls
static double rms(const std::vector<float>& x, int a, int b) {
  double e = 0;
  for (int i = a; i < b && i < (int)x.size(); ++i) e += (double)x[i] * x[i];
  return std::sqrt(e / (b - a));
}
static double peak(const std::vector<float>& x, int a, int b) {
  double m = 0;
  for (int i = a; i < b && i < (int)x.size(); ++i) m = std::fmax(m, std::fabs((double)x[i]));
  return m;
}
static double db(double a, double b) { return 20 * std::log10((a + 1e-12) / (b + 1e-12)); }
struct Out { std::vector<float> l, r; };
// (9600 frames of silence go first and are cut off again: the controls glide over about 10 ms from their start, so a test of a
// control's level sees it settled, as a player does)
static Out render(Fx& fx, const std::vector<float>& x) {
  const int pad = 9600;
  std::vector<float> xp(x.size() + pad, 0.0f), l(xp.size()), r(xp.size());
  std::copy(x.begin(), x.end(), xp.begin() + pad);
  fx.run(xp.data(), l.data(), r.data(), (int)xp.size());
  Out o;
  o.l.assign(l.begin() + pad, l.end()), o.r.assign(r.begin() + pad, r.end());
  return o;
}
// 1/4 note at 120 BPM: TIME 5 = 24 ticks of 20833 us = 0.5 s = 24000 frames
static const int kQ = 24000;
static std::vector<float> burst(int n, int at, int len, float f, float amp) {   // a sine burst with a short fade
  std::vector<float> x(n, 0.0f);
  for (int i = 0; i < len; ++i) {
    float w = i < 480 ? i / 480.0f : i > len - 480 ? (len - i) / 480.0f : 1.0f;
    x[at + i] = amp * w * std::sin(2 * 3.14159265f * f * i / 48000.0f);
  }
  return x;
}
static Fx quarter() {
  Fx fx;
  fx.p[0] = 80;   // TIME 5: 1/4
  return fx;
}
// P5..P13 are p[4..12]
enum { HP = 4, SPRD, SAT, MOD, RATE, OFFS, MIX, DUCK, ATTN };

// ---- every new control alone at its default stays today's sound, bit for bit; RATE alone (nothing to wobble) too
static void test_defaults_and_inert() {
  std::vector<float> x = stimulus();
  for (int t : {0, 5}) {
    Fx base;
    base.p[0] = (float)(t * 16);
    uint64_t h = render_hash(base, x);
    CHECK(h == kDefaultHash[t]);
    Fx rate;   // RATE without MOD: no wobble: the extended loop does what the old one did (it only flushes values under 1e-20 to 0)
    rate.p[0] = (float)(t * 16), rate.p[RATE] = 127;
    Fx plain;
    plain.p[0] = (float)(t * 16);
    Out oa = render(plain, x), ob = render(rate, x);
    double worst = 0;
    for (size_t i = 0; i < x.size(); ++i) worst = std::fmax(worst, std::fmax(std::fabs((double)oa.l[i] - ob.l[i]), std::fabs((double)oa.r[i] - ob.r[i])));
    CHECK(worst < 1e-19);
    Fx big;   // a host that hands more than 13 values: P14..P16 are not used
    big.p[0] = (float)(t * 16), big.p[13] = 127, big.p[14] = 127, big.p[15] = 127;
    CHECK(render_hash(big, x) == h);
  }
  // the old host (params() only, then 16 values with the new ones 0): the same
  printf("test_pingpong: new controls at their defaults are today's output bit for bit (RATE alone: the same to 1e-19) PASS\n");
}

// ---- HP: the repeats thin out in the lows, the first echo does not; the highs are kept
static void test_hp() {
  const int n = 6 * kQ;
  for (float f : {60.0f, 5000.0f}) {
    std::vector<float> x = burst(n, 0, 4800, f, 0.5f);
    Out off = render(*new Fx(quarter()), x);
    Fx fh = quarter();
    fh.p[HP] = 127;
    Out on = render(fh, x);
    // the echoes' bursts at kQ, 2 kQ, 3 kQ (the L line first, ping-pong): total energy of both channels
    auto en = [&](const Out& o, int k) { return std::sqrt(rms(o.l, k * kQ, k * kQ + 4800) * rms(o.l, k * kQ, k * kQ + 4800) + rms(o.r, k * kQ, k * kQ + 4800) * rms(o.r, k * kQ, k * kQ + 4800)); };
    double first = db(en(on, 1), en(off, 1)), second = db(en(on, 2), en(off, 2)), third = db(en(on, 3), en(off, 3));
    printf("test_pingpong: HP max at %4.0f Hz: first echo %+.2f dB, second %+.2f dB, third %+.2f dB\n", f, first, second, third);
    CHECK(std::fabs(first) < 0.01);   // the first echo is the dry input, delayed
    if (f < 100) CHECK(second < -6.0 && third < second - 3.0);
    else CHECK(second > -1.0);
  }
  printf("test_pingpong: HP takes the lows out of the repeats only PASS\n");
}

// ---- SPRD: the first echo goes from L only to both channels, the sum of the two stays
static void test_sprd() {
  std::vector<float> x = burst(2 * kQ, 0, 4800, 440, 0.5f);
  double suml[3], lo[3], ro[3];
  int k = 0;
  for (float v : {0.0f, 64.0f, 127.0f}) {
    Fx fx = quarter();
    fx.p[SPRD] = v;
    Out o = render(fx, x);
    double sl = 0, sr = 0, ssum = 0;
    for (int i = kQ; i < kQ + 4800; ++i) sl += (double)o.l[i] * o.l[i], sr += (double)o.r[i] * o.r[i], ssum += (double)(o.l[i] + o.r[i]) * (o.l[i] + o.r[i]);
    lo[k] = sl, ro[k] = sr, suml[k] = ssum;
    ++k;
  }
  printf("test_pingpong: SPRD 0 / 64 / 127: R share of the first echo %.3f / %.3f / %.3f, L+R energy %.2f / %.2f / %.2f\n", ro[0] / (lo[0] + ro[0]),
         ro[1] / (lo[1] + ro[1]), ro[2] / (lo[2] + ro[2]), suml[0], suml[1], suml[2]);
  CHECK(ro[0] < 1e-9 * lo[0]);                           // 0: L only, as before
  CHECK(ro[1] / (lo[1] + ro[1]) > 0.1 && ro[2] / (lo[2] + ro[2]) > 0.45 && ro[2] / (lo[2] + ro[2]) < 0.55);   // 127: equal
  for (int j = 1; j < 3; ++j) CHECK(std::fabs(db(suml[j], suml[0])) < 0.1);   // the sum (the mono level) stays within 0.1 dB
  printf("test_pingpong: SPRD spreads the first echo over both channels, the L+R sum stays PASS\n");
}

// ---- MIX: the dry input into the return: nothing before the first echo at 0, the input itself at 127
static void test_mix() {
  std::vector<float> x = burst(kQ, 0, 4800, 440, 0.5f);
  Fx off = quarter(), full = quarter(), half = quarter();
  full.p[MIX] = 127, half.p[MIX] = 64;
  Out a = render(off, x), b = render(full, x), c = render(half, x);
  CHECK(peak(a.l, 0, kQ - 100) == 0.0 && peak(a.r, 0, kQ - 100) == 0.0);   // (nothing before the first echo)
  double pf = peak(b.l, 0, 4800), ph = peak(c.l, 0, 4800);
  printf("test_pingpong: MIX 127 / 64: dry peak %.3f / %.3f of the input's 0.500\n", pf, ph);
  CHECK(std::fabs(pf - 0.5) < 0.01 && std::fabs(ph - 0.5 * 64.0 / 127.0) < 0.01);
  CHECK(std::fabs(b.l[2000] - x[2000]) < 0.01 && std::fabs(b.r[2000] - x[2000]) < 0.01);   // both channels: the input
  printf("test_pingpong: MIX adds the dry input (0: none, 127: unity) PASS\n");
}

// ---- SAT: loud repeats compress, small ones stay (within 1 dB)
static void test_sat() {
  for (float amp : {0.01f, 0.8f}) {
    std::vector<float> x = burst(5 * kQ, 0, 4800, 300, amp);
    Out lin = render(*new Fx(quarter()), x);
    Fx f = quarter();
    f.p[SAT] = 127;
    Out sat = render(f, x);
    double d3 = db(rms(sat.l, 3 * kQ, 3 * kQ + 4800) + rms(sat.r, 3 * kQ, 3 * kQ + 4800), rms(lin.l, 3 * kQ, 3 * kQ + 4800) + rms(lin.r, 3 * kQ, 3 * kQ + 4800));
    double d1 = db(rms(sat.l, kQ, kQ + 4800) + rms(sat.r, kQ, kQ + 4800), rms(lin.l, kQ, kQ + 4800) + rms(lin.r, kQ, kQ + 4800));
    printf("test_pingpong: SAT max, input %.2f: the first echo %+.2f dB, the third %+.2f dB\n", amp, d1, d3);
    CHECK(std::fabs(d1) < 0.01);   // the first echo is before the loop
    if (amp < 0.1f) CHECK(d3 > -1.5);
    else CHECK(d3 < -3.0);
  }
  printf("test_pingpong: SAT compresses loud repeats only PASS\n");
}

// ---- MOD and RATE: the delay wobbles (the output differs, bounded), RATE changes how fast
static void test_mod_rate() {
  std::vector<float> x = burst(4 * kQ, 0, 24000, 440, 0.5f);
  Fx f0 = quarter(), f1 = quarter(), f2 = quarter();
  f1.p[MOD] = 127, f1.p[RATE] = 10;
  f2.p[MOD] = 127, f2.p[RATE] = 120;
  Out a = render(f0, x), b = render(f1, x), c = render(f2, x);
  double dab = 0, dbc = 0;
  for (size_t i = kQ; i < a.l.size(); ++i) dab += std::fabs(a.l[i] - b.l[i]), dbc += std::fabs(b.l[i] - c.l[i]);
  CHECK(dab > 1.0 && dbc > 1.0);   // wobble moves the echoes; the rate matters
  CHECK(peak(b.l, 0, (int)b.l.size()) < 1.5 && peak(c.l, 0, (int)c.l.size()) < 1.5);
  // the time stays inside the line at the shortest and longest TIME with the full wobble and offset
  for (float t : {0.0f, 112.0f}) {
    Fx f = quarter();
    f.p[0] = t, f.p[MOD] = 127, f.p[OFFS] = 127, f.p[RATE] = 127;
    Out o = render(f, x);
    for (size_t i = 0; i < o.l.size(); ++i) CHECK(std::isfinite(o.l[i]) && std::isfinite(o.r[i]));
  }
  printf("test_pingpong: MOD wobbles the echoes, RATE sets how fast, the line is never left PASS\n");
}

// ---- OFFS: the R line's echo comes later than the L line's by up to half the time
static void test_offs() {
  std::vector<float> x = burst(4 * kQ, 0, 2400, 1000, 0.5f);
  auto first_above = [](const std::vector<float>& v, int from) {
    for (int i = from; i < (int)v.size(); ++i)
      if (std::fabs(v[i]) > 0.05f) return i;
    return -1;
  };
  Fx f0 = quarter(), f1 = quarter();
  f1.p[OFFS] = 127;
  Out a = render(f0, x), b = render(f1, x);
  // the first echo is on L (kQ); its repeat (the R line's echo, fed back L -> R) comes at 2 kQ, later with OFFS
  int ra = first_above(a.r, kQ + 5000), rb = first_above(b.r, kQ + 5000);
  printf("test_pingpong: OFFS 127: the R echo at frame %d (0: %d), expected +50 %%: %d\n", rb, ra, ra + kQ / 2);
  CHECK(ra > 0 && rb > ra + kQ / 2 - 600 && rb < ra + kQ / 2 + 600);
  CHECK(first_above(b.l, kQ - 100) == first_above(a.l, kQ - 100));   // L is where it was
  printf("test_pingpong: OFFS staggers the R line's echoes PASS\n");
}

// ---- DUCK: the wet gives way while the input plays
static void test_duck() {
  std::vector<float> x(4 * kQ, 0.0f);
  std::vector<float> a = burst(4 * kQ, 0, 4800, 440, 0.5f), c = burst(4 * kQ, kQ, 4800, 440, 0.5f);   // a first burst, then the echo meets a second
  for (size_t i = 0; i < x.size(); ++i) x[i] = a[i] + c[i];
  Fx f0 = quarter(), f1 = quarter();
  f1.p[DUCK] = 127;
  Out o0 = render(f0, x), o1 = render(f1, x);
  double during = db(rms(o1.l, kQ, kQ + 4800) + rms(o1.r, kQ, kQ + 4800), rms(o0.l, kQ, kQ + 4800) + rms(o0.r, kQ, kQ + 4800));
  double after = db(rms(o1.l, 2 * kQ + 2400, 2 * kQ + 7200) + rms(o1.r, 2 * kQ + 2400, 2 * kQ + 7200), rms(o0.l, 2 * kQ + 2400, 2 * kQ + 7200) + rms(o0.r, 2 * kQ + 2400, 2 * kQ + 7200));
  printf("test_pingpong: DUCK max: the echo that meets the input %+.1f dB\n", during);
  CHECK(during < -12.0);   // ducked while the input plays
  (void)after;
  // after the input has stopped the wet is back
  Fx f2 = quarter();
  f2.p[DUCK] = 127;
  Out o2 = render(f2, burst(3 * kQ, 0, 4800, 440, 0.5f));
  Out o3 = render(*new Fx(quarter()), burst(3 * kQ, 0, 4800, 440, 0.5f));
  double back = db(rms(o2.l, kQ, kQ + 4800), rms(o3.l, kQ, kQ + 4800));
  printf("test_pingpong: DUCK max: an echo 0.4 s after the input stopped %+.2f dB\n", back);
  CHECK(std::fabs(back) < 1.5);   // (an echo with no input at its time: back, within the envelope's release)
  printf("test_pingpong: DUCK lowers the wet while the input plays and gives it back PASS\n");
}

// ---- ATTN: unity at 0, about -24 dB at 127
static void test_attn() {
  std::vector<float> x = burst(2 * kQ, 0, 4800, 440, 0.5f);
  Fx f0 = quarter(), f1 = quarter(), f2 = quarter();
  f1.p[ATTN] = 127, f2.p[ATTN] = 64;
  Out a = render(f0, x), b = render(f1, x), c = render(f2, x);
  double d1 = db(rms(b.l, kQ, kQ + 4800), rms(a.l, kQ, kQ + 4800)), d2 = db(rms(c.l, kQ, kQ + 4800), rms(a.l, kQ, kQ + 4800));
  printf("test_pingpong: ATTN 127 / 64: %+.1f / %+.1f dB\n", d1, d2);
  CHECK(d1 < -23.0 && d1 > -25.0 && d2 < -15.0 && d2 > -20.0);
  printf("test_pingpong: ATTN lowers the output up to about -24 dB PASS\n");
}

// ---- no clicks: a step in a control glides over about 10 ms
static void test_smoothing() {
  const int n = 3 * kQ;
  std::vector<float> x(n);
  for (int i = 0; i < n; ++i) x[i] = 0.5f * std::sin(2 * 3.14159265f * 220.0f * i / 48000.0f);   // a steady tone
  for (int ctl : {MIX, ATTN, SPRD, DUCK, HP, SAT}) {
    Fx f = quarter();
    f.p[ctl] = 0;
    std::vector<float> l(n), r(n);
    // blocks of 16: the control steps from 0 to 127 at frame 40000
    rmp3_transport tr = {};
    tr.tick_us = f.tick_us, tr.bpm = 120;
    double worst = 0, ref_worst = 0;
    for (int run = 0; run < 2; ++run) {
      Fx g = quarter();
      for (int i = 0; i < n; i += 16) {
        if (run == 1 && i == 40000) g.p[ctl] = 127;   // (run 0: never stepped)
        if (run == 0 && i == 40000) g.p[ctl] = 0;
        g.run(x.data() + i, l.data() + i, r.data() + i, 16);
      }
      for (int i = 41000; i < n; ++i) {}
      static std::vector<float> keep0;
      if (run == 0) keep0 = l;
      else {
        // the largest sample-to-sample change of the stepped render's difference from the unstepped one, right after the step
        for (int i = 40001; i < 40001 + 4800; ++i) {
          double d1 = (double)l[i] - keep0[i], d0 = (double)l[i - 1] - keep0[i - 1];
          worst = std::fmax(worst, std::fabs(d1 - d0));
        }
        printf("test_pingpong: a step of control %d: the largest change per sample %.4f (the signal's 0.5)\n", ctl + 1, worst);
        CHECK(worst < 0.1);    // an unsmoothed step would jump by a good part of 0.5 at once (MIX: 0.5)
      }
    }
    (void)ref_worst;
  }
  printf("test_pingpong: a step in a control glides, no click PASS\n");
}

// ---- the delay's own controls glide per sample like TIME: the largest sample step after a jump or a sweep stays within 1.5 times
// what the same control holds at its end value makes (OFFS used to move a block at a time: x5.7 on a jump)
static double max_step(const std::vector<float>& v, int a, int b) {
  double m = 0;
  for (int i = a + 1; i < b; ++i) m = std::fmax(m, std::fabs((double)v[i] - v[i - 1]));
  return m;
}
static void test_smoothing_delay_controls() {
  const int n = 9 * kQ, at = 5 * kQ;   // (the repeats of a steady tone are going round on both channels by then)
  std::vector<float> x(n);
  for (int i = 0; i < n; ++i) x[i] = 0.5f * std::sin(2 * 3.14159265f * 220.0f * i / 48000.0f);
  struct C { const char* name; int ctl; int base_mod; };
  for (C c : {C{"OFFS", OFFS, 0}, C{"MOD", MOD, 0}, C{"RATE (MOD on)", RATE, 127}}) {
    for (int sweep = 0; sweep < 2; ++sweep) {
      std::vector<float> lh(n), rh(n), ls(n), rs(n);
      Fx ref = quarter(), st = quarter();
      ref.p[c.ctl] = 127, ref.p[MOD] = c.base_mod ? 127.0f : ref.p[MOD], ref.p[RATE] = c.ctl == RATE ? 127 : ref.p[RATE];
      st.p[MOD] = c.base_mod ? 127.0f : st.p[MOD];
      if (c.ctl == MOD) ref.p[RATE] = st.p[RATE] = 60;
      for (int i = 0; i < n; i += 16) {
        if (!sweep && i == at) st.p[c.ctl] = 127;
        if (sweep && i >= at && i < at + 48000) st.p[c.ctl] = 127.0f * (i - at) / 48000.0f;
        if (sweep && i >= at + 48000) st.p[c.ctl] = 127;
        ref.run(x.data() + i, lh.data() + i, rh.data() + i, 16);
        st.run(x.data() + i, ls.data() + i, rs.data() + i, 16);
      }
      int a = sweep ? at : at, b = sweep ? at + 60000 : at + 12000;
      double ratio = std::fmax(max_step(ls, a, b) / max_step(lh, a, b), max_step(rs, a, b) / max_step(rh, a, b));
      printf("test_pingpong: %-14s %s: the largest sample step x%.2f of the control held at 127\n", c.name, sweep ? "swept over 1 s" : "jumped 0 -> 127", ratio);
      CHECK(ratio < 1.5);
    }
  }
  // ATTN's first block: the gain starts where it was (a block-wise start of 3 % was -3 dB at once)
  std::vector<float> l0(n), r0(n), l1(n), r1(n);
  Fx a0 = quarter(), a1 = quarter();
  for (int i = 0; i < n; i += 16) {
    if (i == at) a1.p[ATTN] = 127;
    a0.run(x.data() + i, l0.data() + i, r0.data() + i, 16);
    a1.run(x.data() + i, l1.data() + i, r1.data() + i, 16);
  }
  double dev = 0, pk = peak(l0, at, at + 64);
  for (int i = at; i < at + 32; ++i) dev = std::fmax(dev, std::fabs((double)l1[i] - l0[i]));
  printf("test_pingpong: ATTN jumped: the first block and a half differs by %.4f of the level %.3f (a block-wise start was -3 dB: 0.31)\n", dev / pk, pk);
  CHECK(dev < 0.05 * pk);
  printf("test_pingpong: OFFS / MOD / RATE glide per sample, ATTN starts from where it was PASS\n");
}

// ---- OFFS turned fast on the unit: the Rytm sends a few big steps a second (0 -> 127 in 4..8 messages over about a second, and
// back). The measure is the largest second difference (a kink: the read position's speed changing at once) of a steady tone through
// the sweep, against the same tone with OFFS held at either end (the repeats' pitch changes while the delay moves, so a little
// more than the held is the glide's own; a kink in the read position's speed is several times that)
static double max_d2(const std::vector<float>& v, int a, int b) {
  double m = 0;
  for (int i = a + 2; i < b; ++i) m = std::fmax(m, std::fabs((double)v[i] - 2.0 * v[i - 1] + v[i - 2]));
  return m;
}
static void test_offs_fast_steps() {
  const int n = 12 * kQ, at = 5 * kQ, span = 48000;
  std::vector<float> x(n);
  for (int i = 0; i < n; ++i) x[i] = 0.5f * std::sin(2 * 3.14159265f * 440.0f * i / 48000.0f);
  for (int msgs : {4, 6, 8}) {
    for (int back = 0; back < 2; ++back) {
      std::vector<float> l(n), r(n), l0(n), r0(n), l1(n), r1(n);
      Fx st = quarter(), h0 = quarter(), h1 = quarter();
      st.p[OFFS] = back ? 127.0f : 0.0f, h1.p[OFFS] = 127;
      for (int i = 0; i < n; i += 16) {
        if (i >= at && i < at + span) {   // msgs messages evenly over the span, the first at once, the last at the end value
          int k = (i - at) * msgs / span;
          float v = 127.0f * k / (msgs - 1);
          st.p[OFFS] = back ? 127.0f - v : v;
        } else if (i >= at + span) st.p[OFFS] = back ? 0.0f : 127.0f;
        st.run(x.data() + i, l.data() + i, r.data() + i, 16);
        h0.run(x.data() + i, l0.data() + i, r0.data() + i, 16);
        h1.run(x.data() + i, l1.data() + i, r1.data() + i, 16);
      }
      const int a = at, b = at + span + 12000;
      double held = std::fmax(std::fmax(max_d2(l0, a, b), max_d2(r0, a, b)), std::fmax(max_d2(l1, a, b), max_d2(r1, a, b)));
      double sw = std::fmax(max_d2(l, a, b), max_d2(r, a, b));
      printf("test_pingpong: OFFS %s in %d steps over 1 s: the largest second difference %.5f, x%.2f of the held values' %.5f\n",
             back ? "127 -> 0" : "0 -> 127", msgs, sw, sw / held, held);
      CHECK(sw < 1.5 * held);
    }
  }
  printf("test_pingpong: OFFS turned fast in big steps stays smooth PASS\n");
}

// ---- OFFS settles: after a step to a large offset the extra delay is exactly the target within a bounded time (the speed used to fall
// below half an ulp of the position, so the delay stalled a few frames short and never reached it)
struct PpMirror {   // pingpong.c's state, field for field (the size is checked against state_bytes)
  float *buf;
  uint32_t frames, w;
  float d, lp[2], p[16], hpz[2], lfo, env, sm[9], ex, gm, gi, ga, exv;
};
static void test_offs_settles() {
  CHECK(sizeof(PpMirror) == rmp_entry.state_bytes);
  struct C { const char* name; float time; float bpm; };
  for (C c : {C{"1/4 at 120 BPM", 80.0f, 120.0f}, C{"4 s at 60 BPM", 127.0f, 60.0f}, C{"1/2 at 120 BPM", 112.0f, 120.0f}}) {
    Fx f(2u * 192000u);
    f.tick_us = 60e6f / (24.0f * c.bpm);
    f.p[0] = c.time;
    const int n = 10 * 48000;   // 10 s, the bound (the speed is at most 0.4 frame a sample: 96000 frames take 5 s)
    std::vector<float> x(n, 0.0f), l(n), r(n);
    f.run(x.data(), l.data(), r.data(), 48000);   // the delay arrives at its time
    f.p[OFFS] = 127;
    int settled = -1;
    const PpMirror* m = (const PpMirror*)f.state.data();
    for (int i = 0; i < n; i += 16) {
      f.run(x.data() + i, l.data() + i, r.data() + i, 16);
      if (settled < 0 && m->ex == m->d * 0.5f * m->sm[5] && m->sm[5] == 1.0f) settled = i + 16;
    }
    printf("test_pingpong: OFFS 0 -> 127, %s: target %.1f frames, ex %.4f, exact after %d frames (bound %d)\n", c.name, m->d * 0.5f, m->ex, settled, n);
    CHECK(settled > 0);
    CHECK(m->ex == m->d * 0.5f && m->exv == 0.0f);
    int back = -1;   // and home again
    f.p[OFFS] = 0;
    for (int i = 0; i < n; i += 16) {
      f.run(x.data() + i, l.data() + i, r.data() + i, 16);
      if (back < 0 && m->ex == 0.0f && m->exv == 0.0f) back = i + 16;
    }
    CHECK(back > 0);
  }
  printf("test_pingpong: OFFS settles exactly on a large target PASS\n");
}

// ---- silence: the loop dies out to exactly 0 (no denormals left), nothing NaN
static void test_silence_and_flush() {
  const int n = 70 * 48000;
  std::vector<float> x(n, 0.0f);
  for (int i = 0; i < 4800; ++i) x[i] = 0.7f * std::sin(2 * 3.14159265f * 300.0f * i / 48000.0f);
  Fx f;
  f.p[0] = 0;   // 1/16: the shortest time: the most repeats a second
  f.p[1] = 127;   // feedback 0.9
  f.p[HP] = 10, f.p[SAT] = 20;   // the extended path
  std::vector<float> l(n), r(n);
  f.run(x.data(), l.data(), r.data(), n);
  bool finite = true;
  for (int i = 0; i < n; ++i) finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
  CHECK(finite);
  double tail = 0;
  for (int i = n - 48000; i < n; ++i) tail = std::fmax(tail, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
  printf("test_pingpong: 70 s after a burst (feedback 0.9, 1/16): the last second's peak %g\n", tail);
  CHECK(tail == 0.0);   // flushed: no denormal tail
  printf("test_pingpong: the loop dies out to exactly 0 and nothing goes NaN PASS\n");
}

// ---- stability: maximum feedback with every filter in the loop, 60 s, bounded
static void test_stability() {
  const int n = 60 * 48000;
  std::vector<float> x(n, 0.0f);
  uint32_t s = 99;
  for (int i = 0; i < 10 * 48000; ++i) s = s * 1664525u + 1013904223u, x[i] = ((s >> 8) / 8388608.0f - 1.0f);   // 10 s of full-scale noise
  struct Case { const char* name; float p[13]; };
  Case cases[] = {
      {"basic, feedback max", {36, 127, 127, 127, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
      {"HP + SAT + MOD", {36, 127, 127, 127, 127, 0, 127, 127, 60, 0, 0, 0, 0}},
      {"all at 127", {36, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127}},
      {"1/16, filters in the loop", {0, 127, 127, 127, 64, 127, 64, 127, 127, 127, 0, 0, 0}},
  };
  for (auto& c : cases) {
    Fx f;
    for (int k = 0; k < 13; ++k) f.p[k] = c.p[k];
    std::vector<float> l(n), r(n);
    f.run(x.data(), l.data(), r.data(), n);
    double pk = 0, last = 0;
    for (int i = 0; i < n; ++i) {
      CHECK(std::isfinite(l[i]) && std::isfinite(r[i]));
      pk = std::fmax(pk, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
    }
    for (int i = n - 48000; i < n; ++i) last = std::fmax(last, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
    printf("test_pingpong: 60 s, %-28s: peak %.2f, the last second's %.5f\n", c.name, pk, last);
    CHECK(pk < 12.0);   // (feedback 0.9: at most 1 / (1 - 0.9) of the input's 1.0)
    CHECK(last < 0.01);   // the 50 s after the noise: decayed
  }
  printf("test_pingpong: maximum feedback with the filters in the loop stays bounded and dies out PASS\n");
}

// PP_BENCH=1: the cost of the render per frame on this machine (not the Pi): the defaults (the old loop), then the controls in play
static void bench() {
  const int n = 48000 * 20;
  std::vector<float> x(n), l(n), r(n);
  uint32_t s = 5;
  for (auto& v : x) s = s * 1664525u + 1013904223u, v = 0.3f * ((s >> 8) / 8388608.0f - 1.0f);
  struct B { const char* name; float p[13]; };
  B cases[] = {{"defaults (the old loop)", {36, 64, 96, 127, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
               {"HP", {36, 64, 96, 127, 64, 0, 0, 0, 0, 0, 0, 0, 0}},
               {"all nine on", {36, 64, 96, 127, 64, 64, 64, 64, 64, 64, 64, 64, 64}}};
  for (auto& c : cases) {
    double best = 1e9;
    for (int rep = 0; rep < 5; ++rep) {
      Fx fx;
      for (int k = 0; k < 13; ++k) fx.p[k] = c.p[k];
      struct timespec a, b;
      clock_gettime(CLOCK_MONOTONIC, &a);
      fx.run(x.data(), l.data(), r.data(), n);
      clock_gettime(CLOCK_MONOTONIC, &b);
      best = std::fmin(best, ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / n);
    }
    printf("bench: %-26s %6.1f ns a frame (best of 5)\n", c.name, best);
  }
}

int main() {
  if (getenv("PP_BENCH")) return bench(), 0;
  test_default_render_hash();
  test_long_render_hash();
  test_defaults_and_inert();
  test_hp();
  test_sprd();
  test_mix();
  test_sat();
  test_mod_rate();
  test_offs();
  test_duck();
  test_attn();
  test_smoothing();
  test_smoothing_delay_controls();
  test_offs_fast_steps();
  test_offs_settles();
  test_silence_and_flush();
  test_stability();
  printf("test_pingpong: PASS\n");
  return 0;
}
