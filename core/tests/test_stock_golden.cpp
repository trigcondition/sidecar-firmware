// core/tests/test_stock_golden.cpp - the stock-layer voice (core/stock/stock_voice.h) against the stock sample player's
// own output: STOCK_GOLDEN=<dir> made by tools/stock/prep_golden.py (the vectors are captures of the stock code and are
// kept out of the repo). Without the folder the test says so and passes: it is a named gate, run before a merge and
// before a flash candidate.
//
// Forced mode: each stock block's rate word and gain word come from the vector's control rows (the stock 2^x is only
// known to 1 LSB); everything else is the voice's own: the note's start, its position block by block, the region,
// wraps, ends, stops, the ring-out, BR, the retrig's fade. A vector passes when
//   - S, from the first trig's block to the vector's end, is within kPassCounts counts of S's 32 bits on every frame;
//   - the position after every playing block equals the record's;
//   - the voice's playing / ending / direction flags equal the record's every block;
//   - the laws (law mode) give the record's gain word every block and its rate word within 1 LSB.
// The pass line is one line for every vector (no bit hashes): the reference model in double precision meets the vectors
// within 18 counts (-146.8 dB of the peak or better), this voice within 18.7 on the Mac (arm64, with and without fused
// multiply-add). Another float order (x86, the Pi's compiler) gets a platform slack on top, not measured.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "check.h"
#include "stock/stock_voice.h"

using namespace core::stock;

#if defined(__APPLE__) && defined(__aarch64__)
static const double kPlatformSlack = 0.0;   // measured here
#else
static const double kPlatformSlack = 8.0;
#endif
static const double kPassCounts = 24.0 + kPlatformSlack;   // S's counts (full scale 2^31)

template <class T> static std::vector<T> load(const std::string& p) {
  std::vector<T> v;
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", p.c_str()); exit(1); }
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  v.resize(n / sizeof(T));
  CHECK(fread(v.data(), sizeof(T), v.size(), f) == v.size());
  fclose(f);
  return v;
}

struct Case {
  std::string name, group, s32, ctl, sample;
  int ncols, frames, rate, note;
  long long f0;
};

struct Result {
  double max_err, peak, db;
  int pos_miss, flag_miss, gain_miss, rate_miss, rate_off1;
};

static Result run(const Case& c, const std::string& dir) {
  std::vector<int32_t> s = load<int32_t>(c.s32);
  std::vector<uint32_t> raw = load<uint32_t>(c.ctl);
  std::vector<int16_t> x = load<int16_t>(dir + "/" + c.sample);
  CHECK((int)x.size() == c.frames);
  const int nc = c.ncols, nb = (int)(raw.size() / nc);
  CHECK((int)s.size() == 32 * nb);
  auto ctl = [&](int b, int k) { return raw[(size_t)b * nc + k]; };
  auto playing = [&](int b) { return (ctl(b, 3) >> 24) & 1; };
  auto ending = [&](int b) { return (ctl(b, 3) >> 16) & 0xff; };
  auto backf = [&](int b) { return (ctl(b, 3) >> 8) & 0xff; };
  // the record's fraction before each block (2^-28 frame): the tenth column (2^-32), or rebuilt from the start fraction
  std::vector<uint32_t> frac(nb, 0);
  if (nc >= 10) {
    for (int b = 0; b < nb; ++b) frac[b] = ctl(b, 8) >> 4;
  } else {
    int64_t acc = 0;
    for (int b = 0; b < nb; ++b) {
      if (b > 0) acc += 64 * (int64_t)(int32_t)ctl(b, 0);
      frac[b] = (uint32_t)(((c.f0 + acc) % (1LL << 28) + (1LL << 28)) % (1LL << 28));
    }
  }
  std::vector<bool> start(nb + 1, false);
  int first = -1;
  for (int b = 1; b < nb; ++b) {
    bool lev0 = (ctl(b - 1, 7) & 0xffff) == 0;
    if (playing(b) && (!playing(b - 1) || (ctl(b - 1, 1) == 0 && !ending(b - 1) && !lev0))) {
      start[b] = true;
      if (first < 0) first = b;
    }
  }
  CHECK(first > 0);
  auto words = [&](int b) {
    Words w;
    w.tun = ctl(b, 4) >> 16, w.fin = ctl(b, 4) & 0xffff, w.smp = ctl(b, 5) >> 16, w.br = ctl(b, 5) & 0xffff;
    w.sta = ctl(b, 6) >> 16, w.end = ctl(b, 6) & 0xffff, w.lop = ctl(b, 7) >> 16, w.lev = ctl(b, 7) & 0xffff;
    return w;
  };
  auto sample_of = [&](int b) {
    Sample sm;
    if (words(b).smp >= 256) sm.pcm = x.data(), sm.frames = (uint32_t)x.size(), sm.step = step_word((uint32_t)c.rate);
    return sm;
  };
  Voice v;
  std::vector<double> out(32 * (size_t)nb, 0.0);
  Result r = {0, 0, 0, 0, 0, 0, 0, 0};
  std::vector<bool> given(nb + 1, false);
  for (int b = 0; b < nb; ++b) {
    v.params(words(b));
    // a trig on an idle (or ringing-out) voice: its note starts in this block. Its start fraction is the record's
    // before the block
    if (start[b] && !given[b]) v.trig(sample_of(b), words(b), c.note, frac[b - 1]);
    // a trig on a sounding voice: this block fades the old note to 0, the new one starts in the next
    if (b + 1 < nb && start[b + 1] && v.sounding()) v.trig(sample_of(b + 1), words(b + 1), c.note, frac[b]), given[b + 1] = true;
    v.force((int32_t)ctl(b, 0), ctl(b, 1));
    v.render(&out[32 * (size_t)b], 32);
    const Voice::Record& k = v.last();
    if (b >= first) {
      bool pl = playing(b), en = ending(b) != 0, bk = backf(b) != 0;
      if (pl && (uint32_t)(k.pos & 0xffffffff) != ctl(b, 2)) ++r.pos_miss;
      if (k.playing != pl || (pl && !k.loop && k.ending != en) || (pl && k.back != bk)) {
        if (r.flag_miss < 3)
          fprintf(stderr, "  %s block %d: playing %d/%d ending %d/%d back %d/%d\n", c.name.c_str(), b, k.playing, pl, k.ending, en,
                  k.back, bk);
        ++r.flag_miss;
      }
      if (k.gain_law != ctl(b, 1)) {
        if (r.gain_miss < 3) fprintf(stderr, "  %s block %d: gain law %u, record %u\n", c.name.c_str(), b, k.gain_law, ctl(b, 1));
        ++r.gain_miss;
      }
      if (pl) {
        int64_t d = (int64_t)k.rate_law - (int64_t)(int32_t)ctl(b, 0);
        if (d < -1 || d > 1) ++r.rate_miss;
        else if (d) ++r.rate_off1;
      }
    }
  }
  for (size_t i = 32 * (size_t)first; i < out.size(); ++i) {
    double e = fabs(out[i] - s[i]);
    if (e > r.max_err) r.max_err = e;
    if (fabs((double)s[i]) > r.peak) r.peak = fabs((double)s[i]);
  }
  r.db = 20 * log10((r.max_err > 0.5 ? r.max_err : 0.5) / (r.peak > 1 ? r.peak : 1));
  return r;
}

int main(int argc, char** argv) {
  const char* dir = getenv("STOCK_GOLDEN");
  if (!dir || !*dir) {
    printf("test_stock_golden: STOCK_GOLDEN not set: the golden A/B skipped (a gate before merge and flash candidates)\n");
    return 0;
  }
  FILE* f = fopen((std::string(dir) + "/cases.txt").c_str(), "r");
  CHECK(f);
  std::vector<Case> cases;
  char a[256], b[64], cpath[1024], dpath[1024], sp[512];
  int nc, fr, rt, nt;
  long long f0;
  while (fscanf(f, "%255s %63s %1023s %1023s %d %511s %d %d %d %lld", a, b, cpath, dpath, &nc, sp, &fr, &rt, &nt, &f0) == 10)
    cases.push_back({a, b, cpath, dpath, sp, nc, fr, rt, nt, f0});
  fclose(f);
  CHECK(!cases.empty());
  int fails = 0, n = 0, pos_miss = 0, flag_miss = 0, gain_miss = 0, rate_miss = 0, off1 = 0;
  double worst_db = -400, worst_counts = 0;
  for (const Case& c : cases) {
    if (argc > 1 && !strstr(c.name.c_str(), argv[1])) continue;
    Result r = run(c, dir);
    const bool ok_s = r.max_err <= kPassCounts;
    const bool ok = ok_s && !r.pos_miss && !r.flag_miss && !r.gain_miss && !r.rate_miss;
    printf("%-6s %-30s max %7.1f dB  %9.1f counts  pos %d  flags %d  gain law %d  rate law %d (+-1: %d)%s\n", c.group.c_str(),
           c.name.c_str(), r.db, r.max_err, r.pos_miss, r.flag_miss, r.gain_miss, r.rate_miss, r.rate_off1, ok ? "" : "  FAIL");
    fails += !ok, ++n;
    pos_miss += r.pos_miss, flag_miss += r.flag_miss, gain_miss += r.gain_miss, rate_miss += r.rate_miss, off1 += r.rate_off1;
    if (r.max_err > 2.0 && r.db > worst_db) worst_db = r.db;   // (where the error is above the vector's own 2 counts)
    if (r.max_err > worst_counts) worst_counts = r.max_err;
  }
  printf("test_stock_golden: %d vectors, %d fail; worst %.1f dB of the peak, %.1f counts; position misses %d, flag misses %d, "
         "gain law misses %d, rate law misses %d (one LSB off: %d blocks)\n",
         n, fails, worst_db, worst_counts, pos_miss, flag_miss, gain_miss, rate_miss, off1);
  CHECK(fails == 0);
  printf("test_stock_golden: OK\n");
  return 0;
}
