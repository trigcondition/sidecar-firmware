// core/tests/test_stock_path.cpp - the stock-layer plane in render_voices (core/voices.h's stock rows): with no stock note
// the plane is zeros and the voices' rows are the same bytes with or without it; a stock note on one voice and a
// Sidecar machine on its neighbour leave each other alone; the plane is 2 x S of the voice; the stock column of the
// machine times counts it.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "check.h"
#include "stock/stock_voice.h"
#include "voices.h"

using namespace core;

static std::vector<uint8_t> report(int vb, int note, int vel, std::vector<float> p) {
  std::vector<uint8_t> m = {0xf0, 0x7d, 0x52, 0x54, 0x04, (uint8_t)vb, (uint8_t)note, (uint8_t)vel};
  p.resize(16, 0);
  for (float x : p) { int i = (int)x; m.push_back(i); m.push_back((int)((x - i) * 128) & 0x7f); }
  m.push_back(0xf7);
  return m;
}

constexpr int kRows = kBlock * 64, kBlocks = 600;
static int16_t ring_a[kRows][kVoices], ring_b[kRows][kVoices], rr_a[kRows][kVoices], rr_b[kRows][kVoices];
static int32_t plane[kRows][kVoices];

// a PLAITS note on voice 2 (and on 5), the same blocks rendered twice: once with the plane, once without
static void run(bool with_plane, bool stock_note, std::vector<int16_t>& rows, std::vector<int32_t>& pl, uint64_t* mach) {
  voices_init();
  for (stock::Voice& v : stock::sv) v = stock::Voice();
  const std::vector<float> P = {(5 * 128 + 64) / 17.0f, 64, 64, 64, 64, 64, 64, 100, 64, 64, 0, 0, 0, 120, 0, 100};
  for (int vi : {2, 5}) {
    auto t = report(kPlaits | vi, 48, 100, P);
    voice_report(0x04, t.data(), (int)t.size());
  }
  static std::vector<int16_t> pcm(48000);
  for (int i = 0; i < 48000; ++i) pcm[i] = (int16_t)lrint(12000 * sin(2 * M_PI * 220.0 * i / 48000.0));
  if (stock_note) {
    stock::Sample s;
    s.pcm = pcm.data(), s.frames = (uint32_t)pcm.size();
    stock::sv[3].trig(s, stock::Words(), 36);
  }
  int16_t (*ring)[kVoices] = with_plane ? ring_a : ring_b;
  int16_t (*rr)[kVoices] = with_plane ? rr_a : rr_b;
  rows.clear(), pl.clear();
  memset(plane, 0x7f, sizeof plane);
  for (int b = 0; b < kBlocks; ++b) {
    const int w = (b % 64) * kBlock;
    render_voices(ring, kRows, w, 0, kVoices, mach, rr, nullptr, with_plane ? plane : nullptr);
    for (int s = 0; s < kBlock; ++s)
      for (int v = 0; v < kVoices; ++v) {
        rows.push_back(ring[w + s][v]), rows.push_back(rr[w + s][v]);
        if (with_plane) pl.push_back(plane[w + s][v]);
      }
  }
}

int main() {
  hooks.to_rytm = [](const uint8_t*, int) {};
  std::vector<int16_t> a, b, c;
  std::vector<int32_t> pa, pb, pc;
  uint64_t ma[kMachines] = {0}, mb[kMachines] = {0}, mc[kMachines] = {0};
  // plane_zero_is_old: no stock note: the plane all zeros, the rows the same bytes as without it
  run(true, false, a, pa, ma);
  run(false, false, b, pb, mb);
  CHECK(a == b);
  for (int32_t x : pa) CHECK(x == 0);
  int sound = 0;
  for (int16_t x : a) sound += x != 0;
  CHECK(sound > 1000);   // (the PLAITS voices did sound)
  // stock_and_machine_voice: a stock note on voice 3 beside PLAITS on 2 and 5: the rows unchanged, the plane only on 3
  run(true, true, c, pc, mc);
  CHECK(c == a);
  int on3 = 0;
  for (size_t i = 0; i < pc.size(); ++i) {
    if (i % kVoices != 3) CHECK(pc[i] == 0);
    else on3 += pc[i] != 0;
  }
  CHECK(on3 > 6000);
  // plane_level: the plane is saturate(2 x S) of the same note on a voice of its own
  {
    stock::Voice v;
    static std::vector<int16_t> pcm(48000);
    for (int i = 0; i < 48000; ++i) pcm[i] = (int16_t)lrint(12000 * sin(2 * M_PI * 220.0 * i / 48000.0));
    stock::Sample s;
    s.pcm = pcm.data(), s.frames = (uint32_t)pcm.size();
    v.trig(s, stock::Words(), 36);
    std::vector<double> o(kBlocks * kBlock);
    for (int k = 0; k < kBlocks; ++k) v.render(&o[k * kBlock], kBlock);
    for (int i = 0; i < kBlocks * kBlock; ++i) CHECK(std::fabs(pc[(size_t)i * kVoices + 3] - 2.0 * o[i]) <= 0.5);
  }
  CHECK(mc[kMStock] > 0 && ma[kMStock] >= 0);
  printf("test_stock_path: OK\n");
  return 0;
}
