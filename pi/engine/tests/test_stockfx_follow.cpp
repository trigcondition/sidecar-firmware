// pi/engine/tests/test_stockfx_follow.cpp - the stock pair following the Rytm's FX report in sendfx_pi (`stockfx follow
// on|off`, default off): the report's words reach core 2 through the same sequence count as the console's; with follow off
// a report changes nothing; with it on the pair takes every delay and reverb word, both routes and the sends from the
// latest valid report, keeps the console's levels (DVOL, RVOL, LEV: for now; once the switch takes the report's levels
// this part is inverted), and keeps the last words when no report comes. And
// the return stage: the stock return added after the Rytm's 1/4 scale (AddStockReturn) does not clip where the sum
// before the scale would.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "check.h"
#include "fx/insert.h"
#include "fx/out.h"
#include "fx/send_fx.h"
#include "mod/rytm_fxrep.h"
#include "sendfx_pi.h"

static std::string g_log;
namespace core {
uint32_t cycles() { static uint32_t c; return c += 1000; }
uint32_t cycles_per_second() { return 54000000; }
uint32_t g_ms;
uint32_t now_ms() { return g_ms; }
void log(const char* fmt, ...) {
  char b[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  g_log += b;
  g_log += "\n";
}
}  // namespace core
extern "C" int core_vsnprintf(char* out, size_t n, const char* fmt, va_list ap) { return vsnprintf(out, n, fmt, ap); }
extern "C" int core_snprintf(char* out, size_t n, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vsnprintf(out, n, fmt, ap);
  va_end(ap);
  return r;
}

using namespace core::fx;
using core::mod::FxReport;

// 7 frames: stem g_stem a sine of amp, every channel of OUT preset to 0; the return added (defer: the stock return held for
// AddStockReturn, which comes after the 1/4 scale as FillOut's does)
static int g_k = 0, g_stem = 0;
static void block(int32_t (*o)[12], double amp, bool defer = false, float scale = 1.0f, const float* gain = nullptr) {
  int32_t s[7][8] = {};
  for (int f = 0; f < 7; ++f) s[f][g_stem] = (int32_t)(amp * 2147483647.0 * std::sin(6.2831853 * 220 * (7 * g_k + f) / 48000));
  ++g_k;
  sendfx_pi::FromRytm(s, 7);
  sendfx_pi::Render();
  for (int f = 0; f < 7; ++f)
    for (int c = 0; c < 12; ++c) o[f][c] = 0;
  sendfx_pi::AddReturn(o, 7, nullptr, defer);
  if (scale != 1.0f)
    for (int f = 0; f < 7; ++f)
      for (int c = 0; c < 4; ++c) o[f][c] = (int32_t)(o[f][c] * scale);
  if (defer) sendfx_pi::AddStockReturn(o, 7, scale, gain);
}
// the span of a pair over n blocks: the largest |word| on channels a and b (0/1 POST, 2/3 PRE), as a fraction of full scale
static double peak(int a, int b, int n, double amp, bool defer = false, float scale = 1.0f) {
  int32_t o[7][12];
  int64_t m = 0;
  for (int k = 0; k < n; ++k) {
    block(o, amp, defer, scale);
    for (int f = 0; f < 7; ++f) m = std::max({m, (int64_t)std::llabs(o[f][a]), (int64_t)std::llabs(o[f][b])});   // (int64_t is long on Linux)
  }
  return (double)m / 2147483648.0;
}
static void settle() {   // silence through the rings and the tails
  int32_t o[7][12];
  CHECK(sendfx_pi::Command("stockfx kill"));
  for (int k = 0; k < 400; ++k) block(o, 0.0);
}

// a report: the delay only (no reverb send), the delay on DROUTE, the reverb on RROUTE, VOLs 0, track 1's DEL send 127
static FxReport report(int droute, int rroute, int seq = 1) {
  FxReport r;
  memset(&r, 0, sizeof r);
  r.seq = (uint8_t)seq, r.flags = 1, r.tempo = 120 * 120;
  const int knob[core::mod::kFxWords] = {0, 0, 64, 0, 0, 127, 0, 0, 0, droute, 0, 64, 64, 64, 0, 127, 0, rroute};
  for (int i = 0; i < core::mod::kFxWords; ++i) r.fx[i] = (uint16_t)(knob[i] << 8);
  r.fx[0] = 3 << 8;   // TIM 3 steps
  r.lev = 0;          // the FX level 0 too
  for (auto& t : r.tr) t.pan = 64 << 8;
  r.tr[0].del = 127 << 8;
  return r;
}
static void report_in(const FxReport& r) {
  CHECK(core::mod::fxr_listener() != nullptr);
  core::mod::fxr_listener()(r);
}
static const char* kLoud = "stockfx tim 3 fdb 0 dhpf 0 dlpf 127 wid 64 dvol 127 rvol 127 lev 127 bpm 1200 rdec 20";

int main() {
  static unsigned char* mem = new unsigned char[sendfx_pi::StockBytes() + 64];
  CHECK(core::mod::fxr_listener() == nullptr);   // not reserved: no follower
  sendfx_pi::InitStock((void*)(((uintptr_t)mem + 63) & ~(uintptr_t)63));
  CHECK(core::mod::fxr_listener() != nullptr);
  sendfx_pi::SetOutput(false, true, 3600000u, 0);   // the switch's output (core 3 publishes it each tick): the pair may be heard
  control.send[0][0] = control.send[3][0] = control.send[0][1] = 0;

  // default off, and shown
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("follow off") != std::string::npos);
  CHECK(!sendfx_pi::Command("stockfx follow") && !sendfx_pi::Command("stockfx follow maybe"));
  CHECK(!sendfx_pi::On());

  // follow off: a report changes nothing (the console's words, every send 0: the pair is silent)
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre on") && sendfx_pi::On());
  report_in(report(0, 0, 1));
  settle();
  const double off_pre = peak(2, 3, 600, 0.5);
  CHECK(off_pre == 0.0);

  // follow on: `follow on` is not `on`/`off` (the pair stays as it was), the report received before it applies at once;
  // the VOLs of the report are 0 and the console's are 127: the pair sounds, on PRE (DROUTE 0, RROUTE 0), the delay only
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx follow on"));
  CHECK(sendfx_pi::On() && g_log.find("follow on") != std::string::npos);
  peak(2, 3, 1500, 0.5);   // (the delay's time glides from its default to the report's)
  const double pre = peak(2, 3, 600, 0.5);
  const double post_idle = peak(0, 1, 100, 0.5);
  printf("test_stockfx_follow: follow on, PRE %.4f, POST pair %.4f\n", pre, post_idle);
  CHECK(pre > 0.01 && post_idle == 0.0);

  // a new report moves the routes: DROUTE 1 -> POST (the PRE pair falls silent once the ring's frames have gone)
  report_in(report(1, 1, 2));
  peak(2, 3, 200, 0.5);
  const double post = peak(0, 1, 600, 0.5);
  const double pre_after = peak(2, 3, 100, 0.5);
  CHECK(post > 0.01 && pre_after == 0.0);

  // the console keeps the levels: dvol 0 silences the pair although the report says nothing about it; the report's VOL
  // words (0 above) did not. For now only: once the switch takes the report's DVOL / RVOL / LEV, this is inverted
  CHECK(sendfx_pi::Command("stockfx dvol 0"));
  peak(0, 1, 400, 0.5);   // (the return's gain ramps down over 2400 frames, 343 blocks)
  CHECK(peak(0, 1, 300, 0.5) == 0.0);
  CHECK(sendfx_pi::Command("stockfx dvol 127"));
  CHECK(peak(0, 1, 600, 0.5) > 0.01);

  // a console word the report owns is not taken (the next block already has the report's)
  CHECK(sendfx_pi::Command("stockfx del 0 0 tim 40 pre"));
  CHECK(peak(0, 1, 600, 0.5) > 0.01);

  // no report any more (stale, link lost): the last valid words stay, the sound goes on while there is input
  for (int k = 0; k < 3000; ++k) {
    int32_t o[7][12];
    block(o, 0.5);
  }
  CHECK(peak(0, 1, 300, 0.5) > 0.01);

  // follow off: the report no longer moves the words
  CHECK(sendfx_pi::Command("stockfx follow off"));
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("follow off") != std::string::npos);
  CHECK(sendfx_pi::Command("stockfx del 0 0"));
  peak(0, 1, 300, 0.5);
  report_in(report(0, 0, 3));
  const double f_pre = peak(2, 3, 600, 0.5), f_post = peak(0, 1, 600, 0.5);
  CHECK(f_pre == 0.0 && f_post < 1e-3);   // (the last words stay: POST, the delay's filters' tail only; the new report's PRE not taken)

  // a route each: DROUTE 0, RROUTE 1 and both effects sent from track 1: the delay on PRE, the reverb on POST
  CHECK(sendfx_pi::Command("stockfx del 0 0 rev 0 0 follow on"));
  FxReport sp = report(0, 1, 4);
  sp.tr[0].rev = 127 << 8;
  report_in(sp);
  settle();
  const double sp_pre = peak(2, 3, 800, 0.3), sp_post = peak(0, 1, 800, 0.3);
  printf("test_stockfx_follow: split routes, PRE %.4f POST %.4f\n", sp_pre, sp_post);
  CHECK(sp_pre > 0.005 && sp_post > 0.005);
  // each effect on its own route, both ways round: one effect sent at a time, the pair it lands on asserted
  for (int dr = 0; dr < 2; ++dr) {
    for (int only_rev = 0; only_rev < 2; ++only_rev) {
      FxReport rp = report(dr, 1 - dr, 5);
      rp.tr[0].del = (only_rev ? 0 : 127) << 8, rp.tr[0].rev = (only_rev ? 127 : 0) << 8;
      report_in(rp);
      settle();
      peak(0, 3, 300, 0.3);
      const bool post_wanted = only_rev ? (1 - dr) != 0 : dr != 0;   // the reverb rides RROUTE, the delay DROUTE
      const double want = post_wanted ? peak(0, 1, 800, 0.3) : peak(2, 3, 800, 0.3);
      const double other = post_wanted ? peak(2, 3, 300, 0.3) : peak(0, 1, 300, 0.3);
      printf("test_stockfx_follow: %s only, DROUTE %d RROUTE %d -> %s %.4f, other %.4f\n", only_rev ? "reverb" : "delay", dr,
             1 - dr, post_wanted ? "POST" : "PRE", want, other);
      CHECK(want > 0.005 && other == 0.0);
    }
  }

  // follow off after a split report: the console's route moves BOTH effects, as before follow was ever on
  report_in(sp);
  settle();
  CHECK(sendfx_pi::Command("stockfx follow off"));
  CHECK(sendfx_pi::Command("stockfx pre"));
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("PRE") != std::string::npos && g_log.find("delay") == std::string::npos);   // one route, both effects
  peak(0, 3, 400, 0.3);
  CHECK(peak(2, 3, 800, 0.3) > 0.005 && peak(0, 1, 300, 0.3) == 0.0);
  CHECK(sendfx_pi::Command("stockfx post"));
  peak(0, 3, 400, 0.3);
  CHECK(peak(0, 1, 800, 0.3) > 0.005 && peak(2, 3, 300, 0.3) == 0.0);

  // and every other word the report owned is the console's again: a later report moves none of them
  report_in(report(0, 0, 6));
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx tim 9 fdb 11 dov 12 rdec 50 gai 22 drev 33 bpm 777 del 3 44 rev 3 55 pan 3 66"));
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("TIM 9 FDB 11 DOV 12, RDEC 50 GAI 22, DREV 33") != std::string::npos && g_log.find("BPM/10 777") != std::string::npos);
  report_in(report(0, 0, 7));
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("TIM 9 FDB 11 DOV 12, RDEC 50 GAI 22, DREV 33") != std::string::npos && g_log.find("BPM/10 777") != std::string::npos);
  CHECK(g_log.find("follow off") != std::string::npos);
  CHECK(sendfx_pi::Command("stockfx dov 0 gai 64 drev 0 del 3 0 rev 3 0 pan 3 64"));   // (back to the words the next part expects)

  CHECK(sendfx_pi::Command("stockfx off follow off"));
  settle();

  // ---- the return stage: the stock return after the Rytm's 1/4 scale
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  settle();   // (the sends and returns ramp in over 2400 frames, 343 blocks: measured settled, as the next ones are)
  const double quiet_a = peak(2, 3, 600, 0.02, false, 0.25f);   // (the sum before the scale, as before)
  settle();
  const double quiet_b = peak(2, 3, 600, 0.02, true, 0.25f);  // (the stock return after it)
  settle();
  const double loud_a = peak(2, 3, 600, 0.9, false, 0.25f);  // a loud return clips at 1.0 before the 1/4: 0.25
  settle();
  const double loud_b = peak(2, 3, 600, 0.9, true, 0.25f);   // after it: raw / 4
  printf("test_stockfx_follow: return stage quiet %.5f / %.5f, loud %.4f / %.4f\n", quiet_a, quiet_b, loud_a, loud_b);
  CHECK(quiet_a > 1e-4 && std::fabs(quiet_b / quiet_a - 1.0) < 0.02);   // (the quiet one is the same path, +-the scale's rounding)
  CHECK(std::fabs(loud_a - 0.25) < 1e-3);
  CHECK(loud_b > 0.3 && loud_b <= 1.0);
  // the power-off fade's gain scales it, per frame
  float half[7];
  for (float& g : half) g = 0.5f;
  settle();
  int32_t o[7][12];
  double fm = 0;
  for (int k = 0; k < 600; ++k) {
    block(o, 0.9, true, 0.25f, half);
    for (int f = 0; f < 7; ++f) fm = std::max(fm, std::fabs((double)o[f][2] / 2147483648.0));
  }
  CHECK(std::fabs(fm / loud_b - 0.5) < 0.01);
  CHECK(sendfx_pi::Command("stockfx off"));

  // link_lost_drops_words: the link's loss drops the last report's words; with follow on nothing is followed until the
  // first report of the next link (a console word is taken meanwhile, where the old report's would have won)
  CHECK(sendfx_pi::Command("stockfx follow on"));
  report_in(report(0, 0, 9));
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx tim 40 off"));   // (off: the line shows the words)
  CHECK(g_log.find("TIM 3 ") != std::string::npos);   // following: the report's TIM wins
  CHECK(core::mod::fxr_link_listener() != nullptr);
  core::mod::fxr_link_listener()();
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx tim 40 off"));   // (off: the line shows the words)
  CHECK(g_log.find("TIM 40 ") != std::string::npos && g_log.find("no report yet") != std::string::npos);
  report_in(report(0, 0, 10));   // the next link's first report
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx tim 40 off"));   // (off: the line shows the words)
  CHECK(g_log.find("TIM 3 ") != std::string::npos && g_log.find("following report #10") != std::string::npos);
  CHECK(sendfx_pi::Command("stockfx follow off"));

  // X4.3 shadow: the console off, follow off, the switch's flag on (SetShadow): the pair follows the report (its DVOL / RVOL /
  // LEV too, which the audible follow keeps the console's) and is heard nowhere; the recorder's tap has it. A report with
  // DVOL 0 silences the tap (the console's dvol 127 would keep it up: the report's levels are the ones that count here), and
  // the report's words keep arriving on later reports. Control: the report before the flag applies at once.
  CHECK(sendfx_pi::Command("stockfx off kill follow off"));
  CHECK(!sendfx_pi::Shadow());
  settle();
  FxReport rs = report(0, 0, 20);
  rs.fx[7] = 127 << 8, rs.lev = 100 << 8;   // DVOL 127, LEV 100 (the console says dvol 127 lev 127: the tap tells whose)
  report_in(rs);   // (kept: no follower is on, the shadow flag comes next)
  sendfx_pi::SetShadow(true);
  CHECK(sendfx_pi::Shadow() && sendfx_pi::On());
  auto tap_peak = [&](int n) {
    double m = 0;
    int32_t o[7][12];
    float t[7][4];
    for (int k = 0; k < n; ++k) {
      block(o, 0.5, true);
      sendfx_pi::StockTap(t, 7);
      for (int f = 0; f < 7; ++f) {
        for (int c = 0; c < 4; ++c) CHECK(o[f][c] == 0);   // never on USB 0..3
        m = std::max(m, std::fabs((double)t[f][2]));      // (DROUTE 0, RROUTE 0: PRE)
        m = std::max(m, std::fabs((double)t[f][0]));
      }
    }
    return m;
  };
  tap_peak(1500);   // (the delay's time glides to the report's)
  const double tap_on = tap_peak(600);
  CHECK(tap_on > 0.01);
  const double lev100 = tap_on;
  FxReport r0 = rs;
  r0.seq = 21, r0.fx[7] = 0;   // DVOL 0
  report_in(r0);
  tap_peak(400);   // (the 2400-frame ramp: 343 blocks)
  const double tap_off = tap_peak(300);
  printf("test_stockfx_follow: shadow tap with the report's DVOL 127 %.4f, DVOL 0 %.6f\n", lev100, tap_off);
  CHECK(tap_off < 0.001 * lev100);
  FxReport r1 = rs;
  r1.seq = 22, r1.lev = 50 << 8;   // LEV 50: the tap follows the report's LEV (the delay return is (DVOL x LEV)^2: a quarter)
  const double lev_before = tap_peak(1);
  (void)lev_before;
  report_in(r1);
  tap_peak(400);
  const double tap_lev = tap_peak(600);
  CHECK(tap_lev < 0.5 * lev100 && tap_lev > 0.05 * lev100);
  sendfx_pi::SetShadow(false);   // ends: the pair is cleared and, the console off, nothing renders
  CHECK(!sendfx_pi::Shadow());
  tap_peak(400);   // (the ring and the tails run out)
  CHECK(tap_peak(100) == 0.0);
  CHECK(!sendfx_pi::On());

  // X4.4: the switch's render flag (SetOutput): the pair renders from the report, the console off and follow off, and takes the
  // report's DVOL / RVOL / LEV too (the Pi follows the Rytm's own volumes, not the hand-set ones); a later report moves them;
  // render off clears the pair and a report no longer moves anything. The console's audible words stay the console's
  CHECK(sendfx_pi::Command("stockfx off kill follow off"));
  settle();
  FxReport rm = report(0, 0, 30);
  rm.fx[7] = 33 << 8, rm.fx[16] = 44 << 8, rm.lev = 55 << 8;   // DVOL 33, RVOL 44, LEV 55
  report_in(rm);   // (kept: nothing renders yet)
  CHECK(!sendfx_pi::On());
  sendfx_pi::SetOutput(true, false, 3600000u, 0);   // ARMING: renders, not heard yet
  CHECK(sendfx_pi::On());
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("DVOL 33 RVOL 44 LEV 55") != std::string::npos);
  rm.seq = 31, rm.fx[7] = 70 << 8;
  report_in(rm);
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("DVOL 70 RVOL 44 LEV 55") != std::string::npos);
  sendfx_pi::SetOutput(false, false, 0, 0);   // the Rytm's FX are back: the pair stops
  CHECK(!sendfx_pi::On());
  rm.seq = 32, rm.fx[7] = 90 << 8;
  report_in(rm);
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("DVOL 70 RVOL 44 LEV 55") != std::string::npos);   // (not followed while it does not render)
  sendfx_pi::SetOutput(false, true, 3600000u, 0);   // (the file's other cases: the gate open for the console's pair)

  // X4.3 review: the console's pair audible with hand-set words and follow off; the shadow flag comes and a report arrives:
  // the words stay the console's (the line shows TIM 40, not the report's 3). 
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx off kill follow off"));
  CHECK(sendfx_pi::Command("stockfx tim 40 dvol 127 lev 127 on"));
  sendfx_pi::SetShadow(true);
  report_in(report(0, 0, 31));
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  CHECK(g_log.find("TIM 40 ") != std::string::npos && g_log.find("TIM 3 ") == std::string::npos);
  sendfx_pi::SetShadow(false);
  CHECK(sendfx_pi::Command("stockfx off kill"));

  // a shared voice (stem 6 = CH / OH): the Rytm mutes one of the two and no new report comes (it can be a second away): the
  // pair takes the heard track's sends from the last report at once; the console's own words are left alone
  {
    g_stem = 6;
    CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx follow on") && sendfx_pi::Command("stockfx on"));
    FxReport r = report(0, 0, 40);
    r.tr[0].del = 0, r.tr[8].del = 0, r.tr[9].del = 127 << 8;   // CH 0, OH 127
    report_in(r);
    settle();
    peak(2, 3, 600, 0.3);
    const double both = peak(2, 3, 600, 0.3);
    CHECK(both > 0.01);
    core::fx::set_silenced(1u << 9);   // OH muted: CH's 0
    peak(2, 3, 2000, 0.3);
    const double ch = peak(2, 3, 300, 0.3);
    core::fx::set_silenced(0);
    peak(2, 3, 2000, 0.3);
    const double back = peak(2, 3, 600, 0.3);
    core::fx::set_silenced(1u << 8);   // CH muted: OH's
    peak(2, 3, 2000, 0.3);
    const double oh = peak(2, 3, 600, 0.3);
    printf("test_stockfx_follow: CH / OH %.4f, OH muted %.6f, unmuted %.4f, CH muted %.4f\n", both, ch, back, oh);
    CHECK(ch < 1e-3 * both && std::fabs(back / both - 1.0) < 0.02 && std::fabs(oh / both - 1.0) < 0.02);
    // follow off: a mute changes none of the console's words
    CHECK(sendfx_pi::Command("stockfx follow off") && sendfx_pi::Command("stockfx tim 40 del 6 99"));
    core::fx::set_silenced(1u << 9);
    g_log.clear();
    CHECK(sendfx_pi::Command("stockfx"));
    CHECK(g_log.find("TIM 40 ") != std::string::npos);
    core::fx::set_silenced(0);
    // the link gone: the last report is no longer followed, by a mute neither
    CHECK(sendfx_pi::Command("stockfx follow on"));
    core::mod::fxr_link_listener()();
    CHECK(sendfx_pi::Command("stockfx tim 41"));
    core::fx::set_silenced(1u << 9);
    g_log.clear();
    CHECK(sendfx_pi::Command("stockfx"));
    CHECK(g_log.find("TIM 41 ") != std::string::npos);
    core::fx::set_silenced(0);
    CHECK(sendfx_pi::Command("stockfx follow off") && sendfx_pi::Command("stockfx off kill"));
    g_stem = 0;
  }
  printf("test_stockfx_follow: PASS\n");
  return 0;
}
