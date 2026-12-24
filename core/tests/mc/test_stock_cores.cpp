// core/tests/mc/test_stock_cores.cpp - the stock-layer voices (core/stock/stock_voice.h) on two render cores at once, as
// the Pi renders them (voices 0-3 on one core, 4-7 on the other) with a control core giving the trigs between blocks:
// the planes equal one thread's doing the same in turn, bit for bit. Built with RYTM_RENDER_CORES=3.
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

#include "../check.h"
#include "stock/stock_voice.h"

using namespace core;

static thread_local int t_core = 2;   // the Pi's render cores 1 and 2 are 0 and 1 here, the control core 2
extern "C" int rytm_render_core() { return t_core; }

constexpr int kN = 12, kBlocks = 3000;
static std::vector<int16_t> pcm;

static void control(int b) {   // between blocks: trigs on voices 1 and 6, LEV and TUN changes, a release
  stock::Sample s;
  s.pcm = pcm.data(), s.frames = (uint32_t)pcm.size();
  stock::Words w;
  if (b % 700 == 0) {
    w.tun = (uint16_t)((52 + b / 700) << 8);
    stock::sv[1].trig(s, w, 36);
    w.lop = 1 << 8, w.end = 20 << 8;
    stock::sv[6].trig(s, w, 40);
  }
  if (b % 700 == 300) {
    w.lev = 60 << 8, w.lop = 1 << 8, w.end = 20 << 8;
    stock::sv[6].params(w);
  }
  if (b % 700 == 500) stock::sv[1].release();
}

static void run(bool two, std::vector<int32_t>& out) {
  for (stock::Voice& v : stock::sv) v = stock::Voice();
  out.assign((size_t)kBlocks * kN * kVoices, 0);
  auto render = [&](int c, int b) { t_core = c; stock::render_plane((int32_t(*)[kVoices]) & out[(size_t)b * kN * kVoices], kN, c * 4, c * 4 + 4); };
  if (two) {
    std::atomic<int> gen{0}, done{0};
    auto worker = [&](int c) {
      for (int b = 0; b < kBlocks; ++b) {
        while (gen.load(std::memory_order_acquire) != b + 1) {}
        render(c, b);
        done.fetch_add(1, std::memory_order_acq_rel);
      }
    };
    std::thread a(worker, 0), w(worker, 1);
    for (int b = 0; b < kBlocks; ++b) {
      control(b);
      gen.store(b + 1, std::memory_order_release);
      while (done.load(std::memory_order_acquire) != 2 * (b + 1)) {}
    }
    a.join(), w.join();
  } else {
    for (int b = 0; b < kBlocks; ++b) control(b), render(0, b), render(1, b);
  }
}

int main() {
  pcm.resize(30000);
  for (int i = 0; i < 30000; ++i) pcm[i] = (int16_t)lrint(20000 * sin(2 * M_PI * 333.0 * i / 48000.0) * (1.0 - i / 40000.0));
  std::vector<int32_t> one, two;
  run(false, one);
  run(true, two);
  CHECK(one == two);
  int on1 = 0, on6 = 0, other = 0;
  for (size_t i = 0; i < one.size(); ++i) {
    int v = (int)(i % kVoices);
    (v == 1 ? on1 : v == 6 ? on6 : other) += one[i] != 0;
  }
  CHECK(on1 > 10000 && on6 > 10000 && other == 0);
  printf("test_stock_cores: OK\n");
  return 0;
}
