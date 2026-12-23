// core/tests/test_stockfx_regress.cpp - the stock-following delay and reverb's in-repo regression set: a few settings
// of the delay, of each reverb core (the network, the plate) and of DREV through StockFx, on our own test signals
// (seeded noise and a square burst into two stems; no captures), each run's level per window and side checked against
// tests/stockfx_regress_ref.h within kTolDb (levels, not bits: another float order moves a tail by a hair). The
// reference is this code's own output, written once the opt-in golden test (test_stockfx_golden, STOCKFX_GOLDEN) had
// passed, so a routine `make test` sees a drift of a fitted level, a decay or a filter that only the golden test
// would otherwise see.
//   test_stockfx_regress            check
//   test_stockfx_regress --write F  write the reference to F (only after the golden test passes; say why in the commit)
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_fx.h"

using namespace core::fx::sfx;

static const int kWin = 3072, kWins = 16, kN = kWin * kWins;   // frames a window, windows a case
static const double kTolDb = 0.05;                             // a window's level against the reference
static const double kFloorDb = -90.0;                          // windows below it (both sides) are not compared

#if __has_include("stockfx_regress_ref.h")
#include "stockfx_regress_ref.h"
#define HAVE_REF 1
#else
#define HAVE_REF 0
#endif

struct Case {
  const char* name;
  StockWords w;
};

static std::vector<Case> cases() {
  std::vector<Case> c;
  auto base = [] {
    StockWords w;
    w.dvol = 0, w.rvol = 0, w.lev = 100;
    return w;
  };
  auto delay = [&](const char* n, int tim, int x, int wid, int fdb, int dhpf, int dlpf, int dov, int pan0) {
    StockWords w = base();
    w.del.tim256 = tim << 8, w.del.x = x, w.del.wid = wid, w.del.fdb = fdb, w.del.dhpf = dhpf, w.del.dlpf = dlpf;
    w.del.dov = dov, w.dvol = 127, w.del_send[0] = 127, w.del_send[3] = 100, w.pan[0] = (uint8_t)pan0;
    c.push_back({n, w});
  };
  delay("delay_a", 23, 0, 64, 64, 16, 96, 0, 64);
  delay("delay_b", 11, 1, 0, 100, 32, 127, 64, 64);
  delay("delay_c", 5, 0, 127, 120, 40, 60, 127, 0);
  auto reverb = [&](const char* n, int core, int pre, int rdec, int frq, int gai, int rhpf, int rlpf) {
    StockWords w = base();
    w.core = core, w.rev.pre = pre, w.rev.rdec = rdec, w.rev.frq = frq, w.rev.gai = gai, w.rev.rhpf = rhpf, w.rev.rlpf = rlpf;
    w.rvol = 127, w.rev_send[0] = 127, w.rev_send[3] = 90, w.pan[3] = 100;
    c.push_back({n, w});
  };
  reverb("network_a", 0, 0, 64, 64, 64, 0, 127);
  reverb("network_b", 0, 20, 110, 32, 127, 24, 100);
  reverb("network_c", 0, 0, 30, 100, 20, 0, 80);
  reverb("plate_a", 1, 0, 64, 64, 64, 0, 127);
  reverb("plate_b", 1, 20, 110, 32, 127, 24, 100);
  reverb("plate_c", 1, 0, 30, 100, 20, 0, 80);
  {
    StockWords w = base();
    w.del.tim256 = 15 << 8, w.del.fdb = 40, w.dvol = 100, w.rvol = 127, w.drev = 100, w.del_send[0] = 127;
    w.rev.rdec = 90;
    c.push_back({"drev", w});
  }
  return c;
}

// stem 0: seeded noise for 9600 frames; stem 3: a 50 Hz square burst for 4800 frames from frame 2400; then silence
static void stems(float (*s)[8], int at, int n) {
  static uint32_t r;
  if (at == 0) r = 2463534242u;
  for (int i = 0; i < n; ++i) {
    const int f = at + i;
    for (int c = 0; c < 8; ++c) s[i][c] = 0.0f;
    r ^= r << 13, r ^= r >> 17, r ^= r << 5;
    if (f < 9600) s[i][0] = 0.25f * ((float)(int32_t)r * (1.0f / 2147483648.0f));
    if (f >= 2400 && f < 7200) s[i][3] = (f / 480) & 1 ? -0.2f : 0.2f;
  }
}

// The reference was pinned while the single Process still cut its sum at 1.0 (the Pi's old full scale); the delay cases
// that pass 1.0 (delay_b, delay_c: peaks 3.2 .. 3.7) read 6 .. 9 dB higher unclamped. X4.2 took the clamp out of StockFx
// (the return stage after it scales and saturates), so the harness cuts the samples here, at the same place, and the
// reference stays as it was (not re-recorded). test_stockfx_wire pins the unclamped output.
static inline float cut(float v) { return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v; }

// the level (dB, rms) of each window, L then R. pair: through the two-output Process (both routes equal: pre + post is
// the single output's sample)
static std::vector<double> levels(const StockWords& w, bool pair = false) {
  std::unique_ptr<StockFx> f(new StockFx());
  f->Init();
  f->Set(w, 0);
  f->Snap();
  float z[12][8] = {}, y[12][2];
  while (f->Clearing()) f->Process(z, y, 12);
  std::vector<double> e(2 * kWins, 0.0);
  float s[48][8], o[48][2], q[48][2];
  for (int k = 0; k < kN; k += 48) {
    stems(s, k, 48);
    if (pair) {
      f->Process(s, o, q, 48);
      for (int i = 0; i < 48; ++i)
        for (int c = 0; c < 2; ++c) o[i][c] += q[i][c];   // (one of the two is zero)
    } else {
      f->Process(s, o, 48);
    }
    for (int i = 0; i < 48; ++i)
      for (int c = 0; c < 2; ++c) e[2 * ((k + i) / kWin) + c] += (double)cut(o[i][c]) * cut(o[i][c]);
  }
  CHECK(f->Faults() == 0);
  for (double& v : e) v = v > 0 ? 10 * log10(v / kWin) : -200.0;
  return e;
}

int main(int argc, char** argv) {
  const std::vector<Case> cs = cases();
  if (argc == 3 && strcmp(argv[1], "--write") == 0) {
    FILE* f = fopen(argv[2], "w");
    CHECK(f);
    fprintf(f, "// tests/stockfx_regress_ref.h - written by test_stockfx_regress --write (this code's own output once the\n"
               "// golden test passed): each case's level per %d-frame window, L and R (dB rms), in test_stockfx_regress.cpp's order\n",
            kWin);
    fprintf(f, "static const int kRefCases = %d;\nstatic const float kRef[%d][%d] = {\n", (int)cs.size(), (int)cs.size(), 2 * kWins);
    for (const Case& c : cs) {
      const std::vector<double> l = levels(c.w);
      fprintf(f, "  {  // %s\n   ", c.name);
      for (int i = 0; i < 2 * kWins; ++i) fprintf(f, " %.3f,%s", l[i], i % 8 == 7 && i + 1 < 2 * kWins ? "\n   " : "");
      fprintf(f, "\n  },\n");
    }
    fprintf(f, "};\n");
    fclose(f);
    printf("test_stockfx_regress: wrote %s\n", argv[2]);
    return 0;
  }
  CHECK(HAVE_REF);
#if HAVE_REF
  CHECK(kRefCases == (int)cs.size());
  int bad = 0;
  for (size_t k = 0; k < cs.size(); ++k) {
    const std::vector<double> l = levels(cs[k].w);
    double worst = 0;
    int compared = 0;
    for (int i = 0; i < 2 * kWins; ++i) {
      if (l[i] < kFloorDb && kRef[k][i] < kFloorDb) continue;
      ++compared;
      worst = fmax(worst, fabs(l[i] - kRef[k][i]));
    }
    printf("test_stockfx_regress: %-10s %2d windows, worst %.3f dB\n", cs[k].name, compared, worst);
    if (worst > kTolDb || compared < 4) ++bad;
    // guard (X4.2): the two-output Process with both routes equal gives the reference too, and the same windows bit for bit
    const std::vector<double> lp = levels(cs[k].w, true);
    if (lp != l) ++bad, printf("test_stockfx_regress: %-10s the two-output Process differs from the single one\n", cs[k].name);
  }
  CHECK(bad == 0);
#endif
  printf("test_stockfx_regress: OK\n");
  return 0;
}
