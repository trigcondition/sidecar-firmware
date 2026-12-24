// core/tests/test_stock_voice.cpp - the stock-layer voice (core/stock/stock_voice.h) on synthetic samples: what it does
// block by block without the golden vectors (test_stock_golden.cpp has those): idle, call size, level and onset, edges,
// live END / LOP / LEV, backwards, retrig, release, CC 120, the OFF sample.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "check.h"
#include "stock/stock_voice.h"

using namespace core::stock;

static uint16_t cc(int v) { return (uint16_t)(v << 8); }
static const double kLev100 = 1310720000.0;   // gain word of LEV 100
static double dc_level(double x, double gain = kLev100) { return x * 26513.0 * gain / 2147483648.0; }   // S of a DC sample

static std::vector<int16_t> dc(int n, int16_t x) { return std::vector<int16_t>(n, x); }
static std::vector<int16_t> sine(int n, double hz, double amp = 16000) {
  std::vector<int16_t> s(n);
  for (int i = 0; i < n; ++i) s[i] = (int16_t)lrint(amp * sin(2 * M_PI * hz * i / 48000.0));
  return s;
}
static std::vector<int16_t> ramp(int n) {   // x = frame - n / 2: the value names the frame
  std::vector<int16_t> s(n);
  for (int i = 0; i < n; ++i) s[i] = (int16_t)(i - n / 2);
  return s;
}
static Sample smp(const std::vector<int16_t>& x) {
  Sample s;
  s.pcm = x.data(), s.frames = (uint32_t)x.size();
  return s;
}
static std::vector<double> run(Voice& v, int n, int chunk = 32) {
  std::vector<double> o(n);
  for (int i = 0; i < n; i += chunk) v.render(&o[i], n - i < chunk ? n - i : chunk);
  return o;
}

static void idle_is_zero() {
  Voice v;
  double o[100];
  for (double& x : o) x = 1.0;
  CHECK(v.idle());
  CHECK(!v.render(o, 100));   // the early return
  for (double x : o) CHECK(x == 0.0);
}

static void call_size_free() {
  std::vector<int16_t> x = sine(20000, 997.0);
  Words w;
  w.tun = cc(59), w.fin = cc(37);   // an irrational rate
  Voice a, b;
  a.trig(smp(x), w, 36), b.trig(smp(x), w, 36);
  std::vector<double> ra = run(a, 30000, 32);
  std::vector<double> rb(30000);
  const int sizes[] = {12, 7, 32, 1};
  for (int i = 0, k = 0; i < 30000; ++k) {
    int n = sizes[k % 4];
    if (n > 30000 - i) n = 30000 - i;
    b.render(&rb[i], n);
    i += n;
  }
  CHECK(!memcmp(ra.data(), rb.data(), sizeof(double) * ra.size()));
  double pk = 0;
  for (double s : ra) pk = fabs(s) > pk ? fabs(s) : pk;
  CHECK(pk > 1e8);
}

static void level_and_onset() {
  // a DC sample at unity: S = x x 26513 x gain / 2^31 once the onset is past; the first two frames are all but lost
  std::vector<int16_t> x = dc(20000, 16384);
  Voice v;
  Words w;
  v.trig(smp(x), w, 36);
  std::vector<double> o = run(v, 4000);
  const double want = dc_level(16384);
  CHECK(fabs(o[1000] / want - 1.0) < 1e-4);
  // (one frame late: frames 0 and 1 of the note are all but lost, the third comes at 0.73)
  CHECK(fabs(o[0]) < 0.1 * want && fabs(o[1]) < 0.1 * want && fabs(o[2]) < 0.1 * want);
  CHECK(o[3] > 0.7 * want && o[3] < 0.75 * want && o[4] > 0.9 * want);
  // LEV 127 (word 0x7e020000), velocity plays no part (the voice has none)
  Voice u;
  w.lev = cc(127);
  u.trig(smp(x), w, 36);
  o = run(u, 2000);
  CHECK(fabs(o[1000] / dc_level(16384, 2114060288.0) - 1.0) < 1e-4);
  // the large-sample read: x > 16384 is read one LSB smaller
  std::vector<int16_t> y = dc(20000, 20000);
  Voice t;
  t.trig(smp(y), Words(), 36);
  o = run(t, 2000);
  CHECK(fabs(o[1000] / dc_level(19999) - 1.0) < 1e-6);
}

static void edge_reads() {
  // a 1-frame sample and the OFF sample's 248 frames: no read outside, the note ends, the voice goes idle
  for (int n : {1, 2, 248, 141}) {
    std::vector<int16_t> x = dc(n, 30000);
    Voice v;
    v.trig(smp(x), Words(), 36);
    std::vector<double> o = run(v, 48000);
    for (double s : o) CHECK(isfinite(s) && fabs(s) < 2147483648.0);
    CHECK(v.idle() && v.done());
  }
  // reads past the last frame are zero: a DC sample cut at the end gives the same tail as one cut by END inside it
  std::vector<int16_t> a = dc(6000, 10000), b = dc(12000, 10000);
  Words wa, wb;
  wb.end = cc(60);   // frame 6000 of 12000
  Voice va, vb;
  va.trig(smp(a), wa, 36), vb.trig(smp(b), wb, 36);
  std::vector<double> oa = run(va, 8000), ob = run(vb, 8000);
  for (int i = 0; i < 8000; ++i) CHECK(fabs(oa[i] - ob[i]) < 1e-6);
}

static void smp_at_trig_only() {
  std::vector<int16_t> x = sine(20000, 440.0);
  Voice a, b;
  Words w;
  w.smp = cc(1);
  a.trig(smp(x), w, 36), b.trig(smp(x), w, 36);
  std::vector<double> ra = run(a, 3200), rb = run(b, 3200);
  w.smp = cc(5);   // a new SMP mid-note: ignored
  b.params(w);
  std::vector<double> ra2 = run(a, 6400), rb2 = run(b, 6400);
  CHECK(!memcmp(ra2.data(), rb2.data(), sizeof(double) * ra2.size()));
}

static int first_idle_frame(Voice& v, int max) {
  double o[32];
  for (int i = 0; i < max; i += 32) {
    if (v.idle()) return i;
    v.render(o, 32);
  }
  return -1;
}

static void end_live() {
  // END moved to 30 (15000 of 60000 frames) mid-note: the note stops at the first block past it, then rings out
  std::vector<int16_t> x = ramp(60000);
  Voice v;
  Words w;
  v.trig(smp(x), w, 36);
  run(v, 3200);
  w.end = cc(30);
  v.params(w);
  int idle = 3200 + first_idle_frame(v, 40000);
  CHECK(idle >= 15008 && idle <= 15008 + 3 * 32);
  CHECK(v.done());
}

static void end_behind_position() {
  // END moved behind the position (frame 5000 while it reads at 20000): the voice stops at the next block
  std::vector<int16_t> x = ramp(60000);
  Voice v;
  Words w;
  v.trig(smp(x), w, 36);
  run(v, 20000);
  w.end = cc(10);
  v.params(w);
  double o[32];
  v.render(o, 32);
  CHECK(!v.last().playing);
  int idle = first_idle_frame(v, 1000);
  CHECK(idle >= 0 && idle <= 64);
}

static void lop_on_late() {
  // a one-shot DC note with END 1 (500 frames) starts its fade at block 12; LOP on at block 13: it loops on at full level
  std::vector<int16_t> x = dc(60000, 8000);
  Voice v;
  Words w;
  w.end = cc(1);
  v.trig(smp(x), w, 36);
  std::vector<double> o = run(v, 13 * 32 + 16);
  CHECK(o[13 * 32 + 15] < 0.5 * dc_level(8000));   // fading
  w.lop = cc(1);
  v.params(w);
  o = run(v, 4000);
  CHECK(fabs(o[3000] / dc_level(8000) - 1.0) < 1e-3);
  CHECK(v.last().playing && v.last().loop);
}

static void lop_off() {
  std::vector<int16_t> x = dc(48000, 8000);
  Voice v;
  Words w;
  w.end = cc(4);   // 1600 frames
  w.lop = cc(127);
  v.trig(smp(x), w, 36);
  std::vector<double> o = run(v, 20000);
  CHECK(fabs(o[19000] / dc_level(8000) - 1.0) < 1e-3);   // looping
  w.lop = 0;
  v.params(w);
  int idle = first_idle_frame(v, 10000);
  CHECK(idle > 0 && idle <= 1600 + 4 * 32);   // ends at the next END
}

static void loop_ring() {
  // a loop of whole sine periods through the ring read: the output repeats with the region's period exactly
  std::vector<int16_t> x = sine(48000, 480.0);   // 100 frames a period
  Voice v;
  Words w;
  w.sta = 0, w.end = cc(10);   // 4000 frames = 40 periods
  w.lop = cc(1);
  v.trig(smp(x), w, 36);
  std::vector<double> o = run(v, 20000);
  for (int i = 5000; i < 12000; ++i) CHECK(fabs(o[i] - o[i + 4000]) < 4.0);   // a few counts of S's 32 bits
}

static void backward_offset() {
  // the ramp backwards from its end: S[n] follows x[start - n - 9] (the read point 14 frames below the position); forwards
  // x[start + n - 1]
  std::vector<int16_t> x = ramp(60000);
  Voice v;
  Words w;
  w.sta = cc(120), w.end = 0;
  v.trig(smp(x), w, 36);
  std::vector<double> o = run(v, 2000);
  CHECK(v.last().back);
  double k = dc_level(1.0);
  for (int n = 500; n < 2000; n += 97) {
    double want = read_law(x[60000 - n - 9]);
    CHECK(fabs(o[n] / k - want) < 3.0);
  }
  Voice f;
  w.sta = cc(10), w.end = cc(120);
  f.trig(smp(x), w, 36);
  o = run(f, 2000);
  CHECK(!f.last().back);
  for (int n = 500; n < 2000; n += 97) CHECK(fabs(o[n] / k - read_law(x[5000 + n - 1])) < 3.0);
}

static void retrig_fade() {
  // a trig on a sounding voice: one stock block in which the old note runs linearly to 0, then the new note from its
  // frame 0, equal to a first trig's (empty history)
  std::vector<int16_t> x = sine(30000, 300.0), y = dc(30000, 12000);
  Voice v, fresh;
  v.trig(smp(x), Words(), 36);
  run(v, 32 * 50);
  Voice old = v;   // the old note without the trig
  v.trig(smp(y), Words(), 36);
  std::vector<double> o = run(v, 32 * 20), r = run(old, 32);
  CHECK(v.last().playing);
  // the fade block: frame j at (32 - j) / 32 of the old note's level
  for (int j = 0; j < 32; ++j) CHECK(fabs(o[j] - r[j] * (32 - j) / 32.0) < 1e-6 * (1 + fabs(r[j])));
  fresh.trig(smp(y), Words(), 36);
  std::vector<double> f = run(fresh, 32 * 19);
  CHECK(!memcmp(o.data() + 32, f.data(), sizeof(double) * f.size()));
}

static void release_fade() {
  std::vector<int16_t> x = dc(30000, 12000);
  Voice v;
  v.trig(smp(x), Words(), 36);
  run(v, 32 * 10);
  v.release();
  std::vector<double> o = run(v, 32 * 3);
  CHECK(o[0] > 0.9 * dc_level(12000) && o[31] < 0.04 * dc_level(12000));
  for (int i = 32; i < 96; ++i) CHECK(o[i] == 0.0);
  CHECK(v.idle() && v.done());
}

static void silence_ramp() {
  std::vector<int16_t> x = dc(30000, 12000);
  Voice v;
  v.trig(smp(x), Words(), 36);
  run(v, 32 * 10 + 5);
  v.silence();
  std::vector<double> o = run(v, 300, 12);
  const double l = dc_level(12000);
  CHECK(fabs(o[119] / l - 0.5) < 0.01);   // half way after 120 frames
  CHECK(o[239] == 0.0 && o[299] == 0.0);
  CHECK(v.idle());
  v.trig(smp(x), Words(), 36);   // a trig brings it back at once
  o = run(v, 2000);
  CHECK(fabs(o[1000] / l - 1.0) < 1e-4);
}

static void trig_smp_zero() {
  // a trig with no sample (SMP 0, an empty slot): the old note fades over one block, then the OFF sample plays silence
  std::vector<int16_t> x = dc(30000, 12000);
  Voice v;
  v.trig(smp(x), Words(), 36);
  run(v, 32 * 10);
  v.trig(Sample(), Words(), 36);
  std::vector<double> o = run(v, 32 * 40);
  CHECK(o[0] > 0.9 * dc_level(12000));
  for (int i = 32; i < 32 * 40; ++i) CHECK(o[i] == 0.0);
  CHECK(v.idle());
}

static void param_latency() {
  // a word written mid-block takes effect at the next stock block's start, not before
  std::vector<int16_t> x = sine(30000, 300.0);
  Voice a, b;
  a.trig(smp(x), Words(), 36), b.trig(smp(x), Words(), 36);
  std::vector<double> ra = run(a, 32 * 10 + 12), rb = run(b, 32 * 10 + 12);
  Words w;
  w.lev = cc(50);
  b.params(w);
  ra = run(a, 20), rb = run(b, 20);   // the rest of the block
  CHECK(!memcmp(ra.data(), rb.data(), sizeof(double) * 20));
  ra = run(a, 32), rb = run(b, 32);   // the next block: LEV ramps toward 50
  CHECK(fabs(rb[31]) < fabs(ra[31]) || fabs(ra[31]) < 1.0);
  CHECK(b.last().gain == 2u * 12800u * 12800u);
}

static void plane() {
  // the plane: 2 x S, saturated; idle voices write zeros
  std::vector<int16_t> x = dc(30000, 16384);
  for (Voice& v : sv) v = Voice();
  sv[3].trig(smp(x), Words(), 36);
  int32_t pl[48][core::kVoices];
  memset(pl, 0x55, sizeof pl);
  uint32_t m = render_plane(pl, 48, 0, core::kVoices);
  CHECK(m == 1u << 3);
  for (int i = 0; i < 48; ++i)
    for (int k = 0; k < core::kVoices; ++k)
      if (k != 3) CHECK(pl[i][k] == 0);
  for (int b = 0; b < 30; ++b) render_plane(pl, 48, 0, core::kVoices);
  CHECK(fabs(pl[20][3] / (2.0 * dc_level(16384)) - 1.0) < 1e-4);
  // a full-scale DC at LEV 127 stays under full scale: the stock clamp before the gain
  std::vector<int16_t> y = dc(30000, 32767);
  Words w;
  w.lev = cc(127);
  sv[3].trig(smp(y), w, 36);
  const uint32_t c0 = clamps();
  for (int b = 0; b < 200; ++b) render_plane(pl, 48, 0, core::kVoices);
  CHECK(clamps() == c0);
  CHECK(pl[10][3] > 1700000000 && pl[10][3] < 2113000000);   // 2 x 32766 x 26513 x gain: 0.80 of full scale
  sv[3] = Voice();
}

int main() {
  idle_is_zero();
  call_size_free();
  level_and_onset();
  edge_reads();
  smp_at_trig_only();
  end_live();
  end_behind_position();
  lop_on_late();
  lop_off();
  loop_ring();
  backward_offset();
  retrig_fade();
  release_fade();
  silence_ramp();
  trig_smp_zero();
  param_latency();
  plane();
  printf("test_stock_voice: OK\n");
  return 0;
}
