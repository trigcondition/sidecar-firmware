// core/tests/test_stock_regress.cpp - the stock-layer voice's in-repo regression set: a dozen short notes on our own test
// signals (seeded noise, a full-scale square; no stock captures), each frame of S checked against
// tests/stock_regress_ref.h within a tolerance (no bit hashes: another float order moves S by a few counts). The
// reference is this voice's own output, written once its golden A/B (test_stock_golden, STOCK_GOLDEN) had passed, so a
// routine `make test` sees what the private gate sees: the forward and backward ends, the fade's quartering, the stop
// and its ring-out, BR's tail, a backward note's ring read, loops both ways, a retrig, a release, the clamp.
//   test_stock_regress            check
//   test_stock_regress --write F  write the reference to F (only after the golden A/B passes; say why in the commit)
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "check.h"
#include "stock/stock_voice.h"

using namespace core::stock;

static const int kN = 768;   // frames a case
#include "stock_regress_ref.h"

#if defined(__APPLE__) && defined(__aarch64__)
static const double kTol = 32.0;
#else
static const double kTol = 64.0;   // (another float order: a few counts more, not measured)
#endif

static uint16_t cc(int v) { return (uint16_t)(v << 8); }

struct Case {
  const char* name;
  bool square;
  Words w;
  int note, retrig_at, release_at;
};

static std::vector<int16_t> noise(int n) {
  std::vector<int16_t> x(n);
  uint32_t r = 2463534242u;
  for (int i = 0; i < n; ++i) {
    r ^= r << 13, r ^= r >> 17, r ^= r << 5;
    x[i] = (int16_t)((int32_t)(r >> 16) - 32768) * 5 / 8;   // +-20480
  }
  return x;
}
static std::vector<int16_t> square(int n) {
  std::vector<int16_t> x(n);
  for (int i = 0; i < n; ++i) x[i] = (i / 32) & 1 ? -32767 : 32767;
  return x;
}

static std::vector<Case> cases() {
  std::vector<Case> c;
  auto add = [&](const char* name, bool sq, int tun, int fin, int br, int sta, int end, int lop, int lev, int note = 36,
                 int retrig = -1, int rel = -1) {
    Words w;
    w.tun = cc(tun), w.fin = cc(fin), w.br = cc(br), w.sta = cc(sta), w.end = cc(end), w.lop = cc(lop), w.lev = cc(lev);
    w.smp = cc(1);
    c.push_back({name, sq, w, note, retrig, rel});
  };
  // (3840 frames: a word of 8 << 8 is 256 frames exactly, so a backward note at unity meets its start on a block's edge)
  add("fwd_end", false, 64, 64, 0, 0, 8, 0, 100);
  add("fwd_end_slow", false, 40, 64, 0, 0, 4, 0, 100);         // rate 0.25, the shortest region
  add("fwd_end_fast", false, 84, 80, 0, 0, 40, 0, 100);        // rate ~3.3
  add("back_end", false, 64, 64, 0, 24, 8, 0, 100);            // backwards 512 frames, the start met on a block's edge
  add("back_sta_is_end", false, 64, 64, 0, 60, 60, 0, 100);    // STA = END: backwards over the shortest region
  add("back_end_fast", false, 76, 64, 0, 40, 8, 0, 100);       // backwards at 2x
  add("loop_fwd", false, 64, 64, 0, 30, 31, 127, 100);         // a 141-frame ring
  add("loop_back", false, 64, 64, 0, 31, 30, 127, 100);
  add("br_tail", false, 64, 64, 110, 0, 8, 0, 120);            // BR's quantiser and its ring-out click rule
  add("retrig", false, 64, 64, 0, 0, 120, 0, 100, 36, 300);    // a trig on the sounding note at frame 300
  add("release", false, 64, 64, 0, 0, 120, 0, 100, 48, -1, 204);
  add("clamp", true, 64, 64, 0, 0, 30, 0, 127);                // a full-scale square: the clamp at 16-bit full scale
  return c;
}

static std::vector<int32_t> render(const Case& k) {
  static std::vector<int16_t> nz = noise(3840), sq = square(3840);
  Sample s;
  s.pcm = k.square ? sq.data() : nz.data(), s.frames = 3840;
  Voice v;
  v.trig(s, k.w, k.note);
  std::vector<int32_t> out(kN);
  double b[12];
  for (int i = 0; i < kN; i += 12) {
    if (i == k.retrig_at) v.trig(s, k.w, k.note);
    if (i == k.release_at) v.release();
    v.render(b, 12);
    for (int j = 0; j < 12; ++j) out[i + j] = (int32_t)lrint(b[j]);
  }
  return out;
}

int main(int argc, char** argv) {
  std::vector<Case> cs = cases();
  for (const Case& k : cs) CHECK((k.retrig_at < 0 || k.retrig_at % 12 == 0) && (k.release_at < 0 || k.release_at % 12 == 0));   // (on the 12-frame call grid; -1 neither)
  if (argc > 2 && !strcmp(argv[1], "--write")) {
    FILE* f = fopen(argv[2], "w");
    CHECK(f);
    fprintf(f, "// tests/stock_regress_ref.h - written by test_stock_regress --write (the voice's own output once its golden\n"
               "// A/B passed): S, frame by frame, for each case of test_stock_regress.cpp in order\n");
    fprintf(f, "static const int kRegressCases = %d;\nstatic const int32_t kRegress[%d][%d] = {\n", (int)cs.size(), (int)cs.size(), kN);
    for (const Case& k : cs) {
      std::vector<int32_t> o = render(k);
      fprintf(f, "  {  // %s\n", k.name);
      for (int i = 0; i < kN; ++i) fprintf(f, "%s%d,%s", i % 10 ? " " : "    ", o[i], i % 10 == 9 || i == kN - 1 ? "\n" : "");
      fprintf(f, "  },\n");
    }
    fprintf(f, "};\n");
    fclose(f);
    printf("test_stock_regress: %d cases written to %s\n", (int)cs.size(), argv[2]);
    return 0;
  }
  CHECK(kRegressCases == (int)cs.size());
  int fails = 0;
  for (size_t c = 0; c < cs.size(); ++c) {
    std::vector<int32_t> o = render(cs[c]);
    double worst = 0, peak = 0;
    int at = -1, sounding = 0;
    for (int i = 0; i < kN; ++i) {
      double e = fabs((double)o[i] - (double)kRegress[c][i]);
      if (e > worst) worst = e, at = i;
      peak = fmax(peak, fabs((double)kRegress[c][i]));
      sounding += kRegress[c][i] != 0;
    }
    const bool ok = worst <= kTol;
    printf("  %-16s worst %8.0f counts (frame %3d), peak %.3g, %d frames sounding%s\n", cs[c].name, worst, at, peak, sounding,
           ok ? "" : "  FAIL");
    CHECK(sounding > 50 && peak > 1e8);   // (a case that says something)
    fails += !ok;
  }
  CHECK(fails == 0);
  printf("test_stock_regress: OK\n");
  return 0;
}
