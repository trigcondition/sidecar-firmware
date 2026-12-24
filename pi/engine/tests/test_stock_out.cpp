// pi/engine/tests/test_stock_out.cpp - the stock-layer plane in the output stage (output.h Push's stock rows): zeros
// leave every byte as before; in TRACKS mode each voice's word is added to its own channel past the limit and the trim
// (the voice's own sound unchanged under it), with the stream's fade-in, saturating and counted; MAIN mode and the taps
// (voices, L / R, the send FX feeds, the pairs) never carry it.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#include "check.h"
#include "output.h"

using core::out::kPost;
using core::out::kPre;

static const uint64_t kOldPathHash = 0xcf642cde877f55f3ull;   // origin/dev d3ee0a43's output stage, this harness (old_path_frozen)

static int16_t blk[12][8];
static int32_t pl[12][8];

static void fill(int16_t a, int16_t b, int32_t w3) {
  for (int s = 0; s < 12; ++s)
    for (int v = 0; v < 8; ++v) blk[s][v] = v == 2 ? a : v == 3 ? b : 0, pl[s][v] = v == 3 ? w3 : 0;
}

// a stream up and its 200 ms fade-in over, in mode m
static void settle(Output& o, Output::Mode m) {
  int32_t f[12][12];
  o.SetMode(m);
  o.Reset();
  for (int k = 0; k < 1000; ++k) {
    o.Push(blk, 12, nullptr, 0, pl);
    o.Pull(f, 12);
  }
}

// with every stock word zero the output is the old one, byte for byte: Push without the plane against Push with zeros,
// MAIN and TRACKS, TRK voices and a POST voice (the mixer's path), a hot voice in the limit
static void plane_zero_is_old() {
  for (int mode = 0; mode < 2; ++mode)
    for (int post = 0; post < 2; ++post) {
      std::unique_ptr<Output> oa(new Output()), ob(new Output());   // (an Output points into itself: never copied)
      Output &a = *oa, &b = *ob;
      a.OwnControl().route[2] = b.OwnControl().route[2] = post ? kPost : core::out::kTrk;
      a.OwnControl().trk10 = b.OwnControl().trk10 = -30;
      a.SetMode((Output::Mode)mode), b.SetMode((Output::Mode)mode);
      a.Reset(), b.Reset();
      int32_t fa[12][12], fb[12][12];
      int16_t va[12][8], vb[12][8], la[12][16], lb[12][16];
      float fda[12][8], fdb[12][8], pa[12][4], pb[12][4];
      Output::Taps ta, tb;
      ta.lr = la, ta.feed = fda, ta.pairs = pa, tb.lr = lb, tb.feed = fdb, tb.pairs = pb;
      static int32_t zero[12][8];
      for (int k = 0; k < 900; ++k) {
        fill((int16_t)(30000 * std::sin(k * 0.37)), (int16_t)(-2000 + k), 0);
        a.Push(blk, 12);
        b.Push(blk, 12, nullptr, 0, zero);
        a.Pull(fa, 12, va, &ta);
        b.Pull(fb, 12, vb, &tb);
        CHECK(!memcmp(fa, fb, sizeof fa) && !memcmp(va, vb, sizeof va) && !memcmp(la, lb, sizeof la));
        CHECK(!memcmp(fda, fdb, sizeof fda) && !memcmp(pa, pb, sizeof pa));
      }
    }
  printf("test_stock_out: plane zero is the old output\n");
}

// The output stage's old path against a frozen reference: Push without a plane, MAIN and TRACKS, route mixes
// (every voice TRK: the old fast path; TRK / PRE / POST per voice, LEV / PAN / WID / trim off their defaults, R planes and real-stereo bits), loud, quiet and
// silent stretches, an underflow now and then; every word of the frames, the voices, L / R, the feeds and the pairs
// hashed. The pin is the hash the output stage gave before the stock layer existed (origin/dev d3ee0a43's output.cpp,
// this same function): the stock plane changed nothing on the old path. One 16-bit LSB on any of the four mixer lines
// (MAIN / TRACKS, fast / mixed) changes the hash. (Old API only, on purpose.)
static uint64_t old_path_hash() {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&](const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
  };
  uint32_t rnd = 12345;
  auto next = [&]() { return rnd = rnd * 1664525u + 1013904223u; };
  static int16_t l[12][8], r[12][8];
  for (int mode = 0; mode < 2; ++mode)
    for (int mixn = 0; mixn < 4; ++mixn) {
      std::unique_ptr<Output> po(new Output());
      Output& o = *po;
      for (int v = 0; v < 8; ++v) {
        o.OwnControl().route[v] = (uint8_t)(mixn == 3 || (v + mixn) % 3 == 0 ? core::out::kTrk : (v + mixn) % 3 == 1 ? kPre : kPost);
        o.OwnControl().lev[v] = (uint8_t)(next() >> 25), o.OwnControl().pan[v] = (uint8_t)(next() >> 25);
        o.OwnControl().wid[v] = (uint8_t)(next() >> 25);
      }
      o.OwnControl().trk10 = (int16_t)(-5 * mixn);
      o.SetMode((Output::Mode)mode);
      o.Reset();
      int32_t f[12][12];
      int16_t vo[12][8], lr[12][16];
      float fd[12][8], pr[12][4];
      Output::Taps t;
      t.lr = lr, t.feed = fd, t.pairs = pr;
      for (int k = 0; k < 1500; ++k) {
        const int amp = k % 500 < 200 ? 32767 : k % 500 < 400 ? 300 : 0;
        for (int s = 0; s < 12; ++s)
          for (int v = 0; v < 8; ++v)
            l[s][v] = (int16_t)((int32_t)(next() >> 16) % (amp + 1)), r[s][v] = (int16_t)((int32_t)(next() >> 16) % (amp + 1));
        const uint8_t st = (uint8_t)(next() >> 24);
        if (k % 97 != 50) o.Push(l, 12, r, st);   // (an underflow: the block after it pushes twice)
        if (k % 97 == 51) o.Push(l, 12, r, st);
        o.Pull(f, 12, vo, &t);
        mix(f, sizeof f), mix(vo, sizeof vo), mix(lr, sizeof lr), mix(fd, sizeof fd), mix(pr, sizeof pr);
      }
    }
  return h;
}
static void old_path_frozen() {
  const uint64_t h = old_path_hash();
  printf("test_stock_out: old path hash %016llx\n", (unsigned long long)h);
  CHECK(h != 0);
#if defined(__APPLE__) && defined(__aarch64__)   // the pin's machine: another compiler or libm rounds the floats' last bits its own way
  CHECK(h == kOldPathHash);
#endif
}

// TRACKS: the voice's channel = its own word (limit, trim) + the stock word, exactly once the fade is over
static void plane_level() {
  std::unique_ptr<Output> po(new Output()), pr(new Output());
  Output &o = *po, &ref = *pr;
  int32_t f[12][12], r[12][12];
  fill(0, 0, 123456789);
  settle(o, Output::kTracks);
  o.Push(blk, 12, nullptr, 0, pl);
  o.Pull(f, 12);
  const int ch = Output::kVoiceToChannel[3];
  for (int s = 0; s < 12; ++s) CHECK(f[s][ch] == 123456789);
  for (int c = 0; c < 12; ++c)
    if (c != ch) CHECK(f[0][c] == 0);
  // with the voice's own sound hot (in the limit) and the trim at -3 dB: the voice's word as without the plane, plus S
  o.OwnControl().trk10 = ref.OwnControl().trk10 = -30;
  fill(0, 32000, 0);
  settle(ref, Output::kTracks);
  ref.Push(blk, 12);
  ref.Pull(r, 12);
  fill(0, 32000, 200000000);
  settle(o, Output::kTracks);
  o.Push(blk, 12, nullptr, 0, pl);
  o.Pull(f, 12);
  for (int s = 0; s < 12; ++s) CHECK(f[s][ch] == r[s][ch] + 200000000);
  // during the fade-in the layer fades with the stream
  o.Reset();
  fill(0, 0, 1000000000);
  o.Push(blk, 12, nullptr, 0, pl);
  o.Pull(f, 12);
  CHECK(f[0][ch] == 0 && f[11][ch] > 0 && f[11][ch] < 10000000);
  printf("test_stock_out: plane level ok\n");
}

// saturation at the channel's full scale, counted; MAIN mode ignores the plane; the taps never carry it
static void plane_clamp_and_taps() {
  std::unique_ptr<Output> po(new Output());
  Output& o = *po;
  int32_t f[12][12];
  fill(0, 30000, 2100000000);
  settle(o, Output::kTracks);
  const uint32_t c0 = o.StockClamps();
  o.Push(blk, 12, nullptr, 0, pl);
  o.Pull(f, 12);
  CHECK(f[0][Output::kVoiceToChannel[3]] == 2147483647);
  CHECK(o.StockClamps() - c0 == 12 && o.StockClamps() - c0 == 12);   // (monotonic: reading takes nothing)
  // MAIN: the same frames with and without the plane
  std::unique_ptr<Output> pm1(new Output()), pm2(new Output());
  Output &m1 = *pm1, &m2 = *pm2;
  int32_t g[12][12];
  fill(1000, 2000, 0);
  settle(m1, Output::kMain);
  fill(1000, 2000, 500000000);
  settle(m2, Output::kMain);
  fill(1000, 2000, 0);
  m1.Push(blk, 12, nullptr, 0, pl);
  fill(1000, 2000, 500000000);
  m2.Push(blk, 12, nullptr, 0, pl);
  m1.Pull(f, 12), m2.Pull(g, 12);
  CHECK(!memcmp(f, g, sizeof f));
  // the taps: the voices as rendered (IN 13-20), L / R, the feeds and the pairs equal those without the plane
  std::unique_ptr<Output> pt1(new Output()), pt2(new Output());
  Output &t1 = *pt1, &t2 = *pt2;
  t1.OwnControl().route[3] = t2.OwnControl().route[3] = kPre;
  int16_t v1[12][8], v2[12][8], l1[12][16], l2[12][16];
  float d1[12][8], d2[12][8], p1[12][4], p2[12][4];
  Output::Taps a, b;
  a.lr = l1, a.feed = d1, a.pairs = p1, b.lr = l2, b.feed = d2, b.pairs = p2;
  fill(500, 7000, 0);
  settle(t1, Output::kTracks);
  t1.Push(blk, 12, nullptr, 0, pl);
  fill(500, 7000, 900000000);
  settle(t2, Output::kTracks);
  t2.Push(blk, 12, nullptr, 0, pl);
  t1.Pull(f, 12, v1, &a), t2.Pull(g, 12, v2, &b);
  CHECK(!memcmp(v1, v2, sizeof v1) && !memcmp(l1, l2, sizeof l1) && !memcmp(d1, d2, sizeof d1) && !memcmp(p1, p2, sizeof p1));
  CHECK(g[0][Output::kVoiceToChannel[3]] - f[0][Output::kVoiceToChannel[3]] == 900000000);   // only its own channel
  printf("test_stock_out: clamp, MAIN and taps ok\n");
}

int main() {
  old_path_frozen();
  plane_zero_is_old();
  plane_level();
  plane_clamp_and_taps();
  printf("test_stock_out: OK\n");
  return 0;
}
