// core/tests/test_stockfx_replay.cpp - the host replay of an emulator capture against the stock pair as the report drives
// it: the 8 stems into StockFx with each captured FX report applied at its block (the report's words through
// words_from_report, its DVOL, RVOL and LEV too; comp 0), the summed return (both pairs, before K) compared with the
// Rytm's own FX return as captured (IN 10 / 11), with the report applied 0 and 2400 frames late (the bounds).
// Captures: STOCKFX_REPLAY=<dir> (kept out of the repo, like STOCKFX_GOLDEN) holding, per scene, <scene>.f32 (little-endian
// float32 frames of 10: IN 2..9, then IN 10, IN 11, full scale 1.0) and <scene>.rep (a line per report: the frame it left
// on, then the 2D 01 6E bytes after the kind in hex). The scene's first letter picks its bar: S_* (static delay) -40 dB, D
// (DOV) -25 dB of the captured return's RMS, on the steady part (steady_db); Q_* (open filters, TIM 14 .. 100) -50 dB and
// V*_0 (one echo at DOV 0, four levels) -56 dB, steady; LG_<tim>_<fdb>_<send> (a ring at DOV 0) its first echo on time
// and its repeat-by-repeat level (lg_check); the others print their residual only (the reverb is judged by its gates).
// Without the folder the capture part says so and passes; the folder set with no capture in it fails. The self-check
// always runs: a capture made by this chain replays to nothing, and one whose words change mid-way shows the late
// report's residual (the comparison bites).
#include <dirent.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "check.h"
#include "fx/stock_fx.h"
#include "fx/stockfx_follow.h"
#include "fx/stockfx_laws.h"
#include "mod/rytm_fxrep.h"

using namespace core::fx::sfx;
using core::mod::FxReport;

struct Capture {
  std::vector<float> f;                       // frames x 10
  std::vector<std::pair<long, FxReport>> rep; // (frame, report), in frame order
  long frames() const { return (long)f.size() / 10; }
};

static StockWords words_of(const FxReport& r) {
  StockWords w;
  words_from_report(r, &w);
  w.dvol = r.fx[7] >> 8, w.rvol = r.fx[16] >> 8, w.lev = r.lev >> 8;
  return w;
}
// the chain: the stems through the pair, each report's words from its frame + late on; the summed return in law units.
// A new TIM word was set somewhere between the report before it and its own, and the captures keep a report a second
// (21.6k frames apart around a scene's CCs). The delay time glides with a time constant of 8192 frames, so a word taken
// at its report would still glide where the stock's has nearly landed (TIM 23 -> 9: the first echo 179 frames late,
// +5 dB). So a new TIM is taken from the frame after the report before it; the other words at their own report.
static std::vector<float> render(const Capture& c, long late) {
  std::unique_ptr<StockFx> fx(new StockFx());
  fx->Init();
  std::vector<float> out((size_t)c.frames() * 2, 0.0f);
  size_t next = 0, early = 0;
  float st[StockFx::kChunk][8], pre[StockFx::kChunk][2], post[StockFx::kChunk][2];
  for (long t = 0; t < c.frames(); t += StockFx::kChunk) {
    if (next > 0 && next < c.rep.size() && early != next && c.rep[next - 1].first + late < t &&
        c.rep[next].second.fx[0] != c.rep[next - 1].second.fx[0]) {
      StockWords w = words_of(c.rep[next - 1].second);
      w.del.tim256 = words_of(c.rep[next].second).del.tim256;
      fx->Set(w, 0);
      early = next;
    }
    while (next < c.rep.size() && c.rep[next].first + late <= t) {
      const StockWords w = words_of(c.rep[next].second);
      fx->Set(w, 0);
      if (next == 0) {
        // The stock's delay time at rest depends on how it got there: a TIM word reached by a glide up from below ends
        // about 16 frames short of (TIM + 1) x 90000 / BPM, one reached from above about 2 (x4-plan 2.2; measured on the
        // emulator's stock, the model does the same). The emulator's base booted with TIM 0 and glided up to its kit's, so
        // the replay starts the same way (STOCKFX_REPLAY_REST=1: snapped at rest, as a shadow that joins late does).
        if (!getenv("STOCKFX_REPLAY_REST")) {
          StockWords w0 = w;
          w0.del.tim256 = 0;
          fx->Set(w0, 0);
          fx->Snap();
          fx->Set(w, 0);
        } else {
          fx->Snap();
        }
      }
      ++next;
    }
    const int n = (int)std::min<long>(StockFx::kChunk, c.frames() - t);
    for (int i = 0; i < n; ++i)
      for (int s = 0; s < 8; ++s) st[i][s] = c.f[(size_t)(t + i) * 10 + s];
    fx->Process(st, pre, post, n);
    for (int i = 0; i < n; ++i)
      for (int k = 0; k < 2; ++k) out[(size_t)(t + i) * 2 + k] = (pre[i][k] + post[i][k]) / return_k(true);
  }
  return out;
}
// the residual of a render against the capture's IN 10 / 11, in dB of the capture's RMS (-200: none)
static double residual_db(const Capture& c, const std::vector<float>& y) {
  double e = 0, p = 0;
  for (long t = 0; t < c.frames(); ++t)
    for (int k = 0; k < 2; ++k) {
      const double ref = c.f[(size_t)t * 10 + 8 + k], d = y[(size_t)t * 2 + k] - ref;
      e += d * d, p += ref * ref;
    }
  if (p == 0) return 0;
  return e == 0 ? -200.0 : 10.0 * log10(e / p);
}

// The residual over the steady part of the return: the capture's stock echo rises over about 600 frames from each hit out
// of silence (the first 1200 frames of a sound after 4800 quiet frames are left out: 0.02 of the model's level at its
// start, 0.95 at 512..1024, a send / input ramp the model does not have; x43 report).
static double steady_db(const Capture& c, const std::vector<float>& y, long* n_steady = nullptr) {
  double e = 0, p = 0;
  long n = 0;
  long quiet = 1 << 20, since = 1 << 20;
  for (long t = 0; t < c.frames(); ++t) {
    const double a = fabs(c.f[(size_t)t * 10 + 8]) + fabs(c.f[(size_t)t * 10 + 9]);
    if (a < 2e-3) {
      ++quiet;
      continue;
    }
    if (quiet >= 4800) since = 0;
    quiet = 0, ++since;
    if (since < 1200) continue;
    ++n;
    for (int k = 0; k < 2; ++k) {
      const double ref = c.f[(size_t)t * 10 + 8 + k], d = y[(size_t)t * 2 + k] - ref;
      e += d * d, p += ref * ref;
    }
  }
  if (n_steady) *n_steady = n;
  return p > 0 && e > 0 ? 10.0 * log10(e / p) : -200.0;
}

// The residual over the frames steady_db leaves out (the first 1200 of a sound after 4800 quiet frames): the stock's input gate
// (STEP 3) opens from 0 as 1 - (7/8)^(n/32) after 28 quiet blocks, which the model now has (-200 when there is none)
static double onset_db(const Capture& c, const std::vector<float>& y) {
  double e = 0, p = 0;
  long quiet = 1 << 20, since = 1 << 20;
  for (long t = 0; t < c.frames(); ++t) {
    const double a = fabs(c.f[(size_t)t * 10 + 8]) + fabs(c.f[(size_t)t * 10 + 9]);
    if (a < 2e-3) {
      ++quiet;
      continue;
    }
    if (quiet >= 4800) since = 0;
    quiet = 0, ++since;
    if (since >= 1200) continue;
    for (int k = 0; k < 2; ++k) {
      const double ref = c.f[(size_t)t * 10 + 8 + k], d = y[(size_t)t * 2 + k] - ref;
      e += d * d, p += ref * ref;
    }
  }
  return p > 0 && e > 0 ? 10.0 * log10(e / p) : -200.0;
}

// where the render sits against the capture's return, on the mono sum: the lag (frames the render is late, + / early, -) with
// the largest |correlation|, that correlation (its sign is the polarity: + the same sign as the stock's return), and the gain
// that fits the render to the capture at that lag (the capture's RMS over the render's, in dB, for the equal-energy level)
struct Fit {
  int lag = 0;
  double corr = 0, gain_db = 0, fit_res_db = 0;   // fit_res_db: the residual after the best lag and the best gain
};
static double xcorr(const std::vector<double>& a, const std::vector<double>& b, int lag, double* ea = nullptr, double* eb = nullptr) {
  double s = 0, pa = 0, pb = 0;
  const long n = (long)a.size();
  for (long t = std::max<long>(0, lag); t < n && t - lag < n; ++t) {
    const double x = a[(size_t)t], y = b[(size_t)(t - lag)];   // a (the render) at t against b (the capture) at t - lag
    s += x * y, pa += x * x, pb += y * y;
  }
  if (ea) *ea = pa;
  if (eb) *eb = pb;
  return pa > 0 && pb > 0 ? s / sqrt(pa * pb) : 0.0;
}
static Fit fit(const Capture& c, const std::vector<float>& y) {
  std::vector<double> m((size_t)c.frames()), r((size_t)c.frames());
  for (long t = 0; t < c.frames(); ++t) m[(size_t)t] = y[(size_t)t * 2] + y[(size_t)t * 2 + 1], r[(size_t)t] = c.f[(size_t)t * 10 + 8] + c.f[(size_t)t * 10 + 9];
  Fit f;
  double best = 0;
  for (int lag = -480; lag <= 4800; lag += 8) {
    const double v = xcorr(m, r, -lag);   // lag > 0: the render is early against the capture by lag frames
    if (fabs(v) > fabs(best)) best = v, f.lag = lag;
  }
  for (int lag = f.lag - 8; lag <= f.lag + 8; ++lag) {
    const double v = xcorr(m, r, -lag);
    if (fabs(v) > fabs(best)) best = v, f.lag = lag;
  }
  double ea = 0, eb = 0;
  f.corr = xcorr(m, r, -f.lag, &ea, &eb);
  f.gain_db = ea > 0 && eb > 0 ? 10.0 * log10(eb / ea) : 0.0;
  f.fit_res_db = f.corr * f.corr < 1.0 ? 10.0 * log10(1.0 - f.corr * f.corr) : -200.0;   // 1 - rho^2 of the energy after the best gain
  return f;
}

// A ring at DOV 0 (LG_*: one hit, delay only, open filters, a FDB and a send): (1) its first echo on time: the lag of the
// render's first delay period against the capture's, by correlation of the mono sums within +-320 frames, at most 2
// frames; (2) the repeat-by-repeat level: per delay period from the capture's first echo, the capture's level over the
// render's (dB), over the periods whose peak and the next one's stay between 0.0044 and 0.73 of the return's full scale
// (over 0.73 the stock's knee into the clip starts, a separate thing); drift = that level at the loudest period minus at
// the quietest, within 0.01 dB plus 1.5 x the noise (the capture's own scatter: the spread of its period-to-period gain,
// dB, over the periods under 0.027 of full scale, where the stage's compression stays under 0.05 %). A scene the stock
// leaves silent (a send under the input gate) must stay silent in the render.
struct LgCheck {
  bool silent = false, ok = true;
  int lag = 0, n = 0;
  double drift = 0, noise = 0;
};
static LgCheck lg_check(const Capture& c, const std::vector<float>& y) {
  LgCheck g;
  const FxReport& r = c.rep.back().second;
  const long N = (long)((((r.fx[0] >> 8) + 1) * 90000.0 * 120.0) / std::max<int>(r.tempo, 3600));
  const double fs = delay_return(r.fx[7] >> 8, r.lev >> 8);   // the return's full scale (the line's clip)
  const long n = c.frames();
  auto cap = [&](long t) { return (double)c.f[(size_t)t * 10 + 8] + c.f[(size_t)t * 10 + 9]; };
  auto ren = [&](long t) { return (double)y[(size_t)t * 2] + y[(size_t)t * 2 + 1]; };
  long e1 = -1;
  for (long t = 0; t < n && e1 < 0; ++t)
    if (fabs(c.f[(size_t)t * 10 + 8]) + fabs(c.f[(size_t)t * 10 + 9]) > 1e-5) e1 = t;
  if (e1 < 0) {
    g.silent = true;
    for (long t = 0; t < n; ++t) g.ok = g.ok && fabs(y[(size_t)t * 2]) + fabs(y[(size_t)t * 2 + 1]) <= 1e-5;
    return g;
  }
  const long s0 = std::max<long>(e1 - 200, 320);
  double best = -2;
  for (int lag = -320; lag <= 320; ++lag) {
    double sab = 0, saa = 0, sbb = 0;
    for (long t = s0; t < s0 + N && t + lag < n && t < n; ++t) {
      const double a = cap(t), b = ren(t + lag);
      sab += a * b, saa += a * a, sbb += b * b;
    }
    const double v = saa > 0 && sbb > 0 ? sab / sqrt(saa * sbb) : 0;
    if (v > best) best = v, g.lag = lag;
  }
  std::vector<double> es, em, pk;
  for (long s = s0; s + N <= n; s += N) {
    double a = 0, b = 0, p = 0;
    for (long t = s; t < s + N; ++t)
      for (int k = 0; k < 2; ++k) {
        const double u = c.f[(size_t)t * 10 + 8 + k], v = y[(size_t)t * 2 + k];
        a += u * u, b += v * v, p = std::max(p, fabs(u));
      }
    es.push_back(a), em.push_back(b), pk.push_back(p / fs);
  }
  double lo_pk = 2, hi_pk = -1, lo_lv = 0, hi_lv = 0, nmin = 1e9, nmax = -1e9;
  int nn = 0;
  for (size_t k = 0; k + 1 < pk.size(); ++k) {
    if (pk[k] < 0.0044 || pk[k] >= 0.73 || pk[k + 1] >= 0.73 || em[k] <= 0) continue;
    const double lv = 10.0 * log10(es[k] / em[k]);
    ++g.n;
    if (pk[k] < lo_pk) lo_pk = pk[k], lo_lv = lv;
    if (pk[k] > hi_pk) hi_pk = pk[k], hi_lv = lv;
    if (pk[k] < 0.027 && pk[k + 1] < 0.027 && k + 2 < pk.size()) {   // the capture's own gain from this period to the next
      const double gk = 10.0 * log10(es[k + 1] / es[k]);
      nmin = std::min(nmin, gk), nmax = std::max(nmax, gk), ++nn;
    }
  }
  g.drift = g.n >= 2 ? hi_lv - lo_lv : 0;
  g.noise = nn >= 2 ? nmax - nmin : 0;
  // a ring with under 2 usable periods has no drift to judge: it fails (a lag alone proves nothing about the repeats)
  g.ok = g.n >= 2 && abs(g.lag) <= 2 && fabs(g.drift) <= 0.01 + 1.5 * g.noise;
  return g;
}

static FxReport report(int tim, int dvol) {
  FxReport r;
  memset(&r, 0, sizeof r);
  r.seq = 1, r.tempo = 120 * 120;
  for (auto& w : r.fx) w = 64 << 8;
  r.fx[0] = (uint16_t)(tim << 8), r.fx[3] = 40 << 8, r.fx[7] = (uint16_t)(dvol << 8), r.fx[8] = 0, r.fx[9] = 0;
  r.fx[16] = 0, r.fx[17] = 0, r.lev = 100 << 8;
  for (auto& t : r.tr) t.pan = 64 << 8;
  r.tr[0].del = 127 << 8;
  return r;
}

static bool read_capture(const std::string& dir, const std::string& scene, Capture* c);
// a capture in the folder's format (the report as the wire carries it: a word as hi = w >> 8 & 0x7F, lo = w >> 1 & 0x7F)
static void write_capture(const std::string& dir, const std::string& scene, const Capture& c) {
  FILE* f = fopen((dir + "/" + scene + ".f32").c_str(), "wb");
  CHECK(f && fwrite(c.f.data(), sizeof(float), c.f.size(), f) == c.f.size());
  fclose(f);
  FILE* r = fopen((dir + "/" + scene + ".rep").c_str(), "w");
  CHECK(r);
  for (auto& e : c.rep) {
    const FxReport& x = e.second;
    std::vector<uint8_t> d = {core::mod::kFxVer, x.seq, x.flags, (uint8_t)(x.tempo >> 14 & 0x7F), (uint8_t)(x.tempo >> 7 & 0x7F),
                              (uint8_t)(x.tempo & 0x7F)};
    auto w = [&](uint16_t v) { d.push_back((uint8_t)(v >> 8 & 0x7F)), d.push_back((uint8_t)(v >> 1 & 0x7F)); };
    for (uint16_t v : x.fx) w(v);
    w(x.lev);
    for (auto& t : x.tr) w(t.del), w(t.rev), w(t.pan);
    fprintf(r, "%ld ", e.first);
    for (uint8_t b : d) fprintf(r, "%02x", b);
    fprintf(r, "\n");
  }
  fclose(r);
}

// the self-check: a capture this chain made, with the words changed at 1 s; written in the folder's format and read back
static void self_check() {
  Capture c;
  const long n = 96000;
  c.f.assign((size_t)n * 10, 0.0f);
  for (long t = 0; t < n; ++t) c.f[(size_t)t * 10] = (t % 12000) < 600 ? 0.5f * (float)sin(0.06 * t) : 0.0f;
  c.rep.push_back({0, report(3, 100)});
  c.rep.push_back({48000, report(6, 60)});
  const std::vector<float> y = render(c, 0);
  for (long t = 0; t < n; ++t) c.f[(size_t)t * 10 + 8] = y[(size_t)t * 2], c.f[(size_t)t * 10 + 9] = y[(size_t)t * 2 + 1];
  const double r0 = residual_db(c, render(c, 0)), r2400 = residual_db(c, render(c, 2400));
  printf("test_stockfx_replay: self-check: residual %.1f dB on time, %.1f dB 2400 frames late\n", r0, r2400);
  CHECK(r0 <= -120.0);
  CHECK(r2400 > -60.0);
  char tmpl[] = "/tmp/core_replay_XXXXXX";
  CHECK(mkdtemp(tmpl));
  write_capture(tmpl, "Sself", c);
  Capture back;
  CHECK(read_capture(tmpl, "Sself", &back) && back.frames() == n && back.rep.size() == 2 && back.rep[1].first == 48000);
  CHECK(residual_db(back, render(back, 0)) <= -120.0);
  CHECK(system(("rm -rf '" + std::string(tmpl) + "'").c_str()) == 0);
}

static bool read_capture(const std::string& dir, const std::string& scene, Capture* c) {
  FILE* f = fopen((dir + "/" + scene + ".f32").c_str(), "rb");
  if (!f) return false;
  float b[10];
  while (fread(b, sizeof b, 1, f) == 1) c->f.insert(c->f.end(), b, b + 10);
  fclose(f);
  FILE* r = fopen((dir + "/" + scene + ".rep").c_str(), "r");
  if (!r) return false;
  char line[1024];
  while (fgets(line, sizeof line, r)) {
    long at = 0;
    int off = 0;
    if (sscanf(line, "%ld %n", &at, &off) < 1) continue;
    uint8_t d[400];
    int n = 0;
    unsigned x;
    for (const char* p = line + off; n < (int)sizeof d && sscanf(p, "%2x", &x) == 1; p += 2) d[n++] = (uint8_t)x;
    FxReport rp;
    if (core::mod::fxr_decode(d, n, &rp)) c->rep.push_back({at, rp});
  }
  fclose(r);
  return c->frames() > 0 && !c->rep.empty();
}

int main() {
  self_check();
  const char* dir = getenv("STOCKFX_REPLAY");
  if (!dir) {
    printf("test_stockfx_replay: no captures (STOCKFX_REPLAY not set): the capture part skipped\n");
    printf("test_stockfx_replay: PASS\n");
    return 0;
  }
  std::vector<std::string> scenes;
  if (DIR* d = opendir(dir)) {
    while (dirent* e = readdir(d)) {
      const std::string n = e->d_name;
      if (n.size() > 4 && n.compare(n.size() - 4, 4, ".f32") == 0) scenes.push_back(n.substr(0, n.size() - 4));
    }
    closedir(d);
  }
  int bad = 0;
  if (scenes.empty()) ++bad, printf("test_stockfx_replay: FAIL no capture in %s\n", dir);
  for (const std::string& s : scenes) {
    Capture c;
    if (!read_capture(dir, s, &c)) {
      ++bad, printf("test_stockfx_replay: FAIL %s: unreadable, or no report\n", s.c_str());
      continue;
    }
    const double r0 = residual_db(c, render(c, 0)), r2400 = residual_db(c, render(c, 2400));
    // the bars after the input gate (STEP 3, 2026-12-11): S_* -40 (whole file too), D_dov64 -45, D_dov127 -35; S_fdb0's onset -39;
    // Q_* -50 and V*_0 -56 (DOV 0's compression)
    const bool v0 = s[0] == 'V' && s.size() > 2 && s.compare(s.size() - 2, 2, "_0") == 0;
    double bar = s.size() > 1 && s[1] == '_' ? (s[0] == 'S' ? -40.0 : s.compare(0, 8, "D_dov127") == 0 ? -35.0 : s[0] == 'D' ? -45.0 : s[0] == 'Q' ? -50.0 : 0.0) : 0.0;   // S_* / D_* / Q_* (S2, S3 are no static-delay scenes)
    if (v0) bar = -56.0;
    const std::vector<float> y0 = render(c, 0);
    const Fit ft = fit(c, y0);
    // the bar is judged on the steady part (a hit's echo rises over its first ~600 frames in the stock and not in the
    // model: x43 report); the gate is in the model now, so there is no known gap (DOV 127 was -9 dB steady without it).
    long n_steady = 0;
    const double st = steady_db(c, y0, &n_steady);
    const double on = onset_db(c, y0);
    const bool onset_ok = s.compare(0, 6, "S_fdb0") != 0 || on <= -39.0;
    bool ok = bar == 0.0 || (st <= bar && n_steady >= 4800 && onset_ok && (s[0] != 'S' || r0 <= -40.0));   // (a capture with no steady part proves nothing)
    if (s.compare(0, 3, "LG_") == 0) {
      const LgCheck g = lg_check(c, y0);
      ok = ok && g.ok;
      if (g.silent) printf("test_stockfx_replay: %s: the capture is silent (send under the gate): the render %s\n", s.c_str(), g.ok ? "too" : "is NOT");
      else if (g.n < 2)
        printf("test_stockfx_replay: %s: only %d usable period(s) in the repeats (need 2): NOT judged, fails\n", s.c_str(), g.n);
      else
        printf("test_stockfx_replay: %s: first echo lag %+d frames (bar 2); level over %d repeats drifts %+.4f dB, noise %.4f (bar %.4f)\n", s.c_str(),
               g.lag, g.n, g.drift, g.noise, 0.01 + 1.5 * g.noise);
    }
    if (!ok) ++bad;
    if (const char* dd = getenv("STOCKFX_REPLAY_DUMP")) {   // the render next to the capture, for a closer look (float32 pairs)
      FILE* df = fopen((std::string(dd) + "/" + s + ".render.f32").c_str(), "wb");
      if (df) fwrite(y0.data(), sizeof(float), y0.size(), df), fclose(df);
    }
    printf("test_stockfx_replay: %s %s: residual %.1f dB on time, %.1f dB 2400 late%s; polarity corr %+.3f at lag %d frames, "
           "capture over render %+.2f dB; after that lag and gain %.1f dB; steady (ramps left out) %.1f dB, onset %.1f dB\n", ok ? "ok" : "FAIL", s.c_str(), r0, r2400, bar == 0.0 ? " (no bar)" : "", ft.corr, ft.lag,
           ft.gain_db, ft.fit_res_db, st, on);
  }
  if (bad) return 1;
  printf("test_stockfx_replay: PASS\n");
  return 0;
}
