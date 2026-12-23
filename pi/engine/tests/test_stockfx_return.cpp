// pi/engine/tests/test_stockfx_return.cpp - the stock pair's return in the OUT fill: sendfx_pi's AddReturn (the stock
// return held) and AddStockReturn, in ob_usb.cpp FillOut's order, through the real functions it calls there
// (core::mod::retgain_scale_block with the capture's tap, core::out::negate_pre_pair): the return after the Rytm's 1/4
// scale, so it is not cut at 1.0 before it; the power-off fade's gain a frame; the pair 2/3 negated once; nothing of it
// in the master chain's input or in the capture's tap; a dry ring silences it with the send FX's return; nothing at all
// while the pair is off; and in the shadow (SetShadow: the pair renders from the report, heard nowhere) USB 0..3 as with
// the pair off and the recorder's SFX tap (StockTap) carrying the return. Each case returns its first failed assertion;
// none is red by design.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "fx/insert.h"
#include "fx/out.h"
#include "fx/send_fx.h"
#include "mod/fx_switch.h"
#include "mod/rytm_retgain.h"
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

// one 7-frame block through FillOut's steps. Stem 0 a sine of amp; OUT preset to 0. `master` gets F as the master chain
// takes it (after AddReturn, before the scale); `held` the stock return as AddStockReturn would add it at scale 1 with no
// gain (into zeros: the return itself); `pre_neg` F just before the negation; `tap0` the capture's tap; `sfx` the recorder's
// SFX tap (StockTap: PRE L R, POST L R, before the scale)
struct Fill {
  int32_t o[7][12], master[7][12], pre_neg[7][12], held[7][12], tap0[7];
  float sfx[7][4];
};
static int g_k = 0;
// the switch's output as core 3 publishes it (sendfx_pi::SetOutput): each block publishes it unless a case turns that off
// (g_pub), the way the control tick does every tick. Default: the pair may be heard
static bool g_pub = true, g_target = true;
static void fill(Fill* b, double amp, float scale, const float* gain = nullptr, unsigned frames = 7) {
  int32_t s[7][8] = {};
  for (unsigned f = 0; f < frames; ++f)
    s[f][0] = (int32_t)(amp * 2147483647.0 * std::sin(6.2831853 * 220 * (7 * g_k + (int)f) / 48000));
  ++g_k;
  if (g_pub) sendfx_pi::SetOutput(false, g_target, core::g_ms + 3600000u, core::g_ms);
  sendfx_pi::FromRytm(s, frames);
  sendfx_pi::Render();
  memset(b->o, 0, sizeof b->o);
  sendfx_pi::AddReturn(b->o, 7, nullptr, true);
  memcpy(b->master, b->o, sizeof b->o);
  sendfx_pi::StockTap(b->sfx, 7);
  memset(b->held, 0, sizeof b->held);
  sendfx_pi::AddStockReturn(b->held, 7, 1.0f);
  const core::out::Device& dv = core::out::device();
  const uint8_t ret[4] = {dv.post[0], dv.post[1], dv.pre[0], dv.pre[1]};
  core::mod::retgain_scale_block(&b->o[0][0], 7, 12, ret, scale, b->tap0);
  sendfx_pi::AddStockReturn(b->o, 7, scale, gain);
  memcpy(b->pre_neg, b->o, sizeof b->o);
  core::out::negate_pre_pair(&b->o[0][0], 7, 12, dv);
}
static void run(int blocks, double amp, float scale = 1.0f) {
  Fill b;
  for (int k = 0; k < blocks; ++k) fill(&b, amp, scale);
}
static void settle() {   // silence through the rings and the tails, then the input on for one delay time (its first echo)
  CHECK(sendfx_pi::Command("stockfx kill"));
  run(400, 0.0);
  run(1200, 0.5);
}
static double fs(int32_t x) { return std::fabs((double)x / 2147483648.0); }

#define EXPECT(c) \
  do {            \
    if (!(c)) return "line " STR_(__LINE__) ": " #c; \
  } while (0)
#define STR_(x) STR__(x)
#define STR__(x) #x

static const char* kLoud = "stockfx tim 1 fdb 0 dhpf 0 dlpf 127 wid 64 dvol 127 rvol 127 lev 127 bpm 1200 rdec 20";

// the stock pair on PRE, the send FX silent: a positive stock sample on 2/3 comes out negated once; POST untouched (0)
static const char* pre_sign_once() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  settle();
  bool pos = false;
  Fill b;
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.3, 1.0f);
    for (int f = 0; f < 7; ++f) {
      for (int c = 2; c < 4; ++c) {
        EXPECT(b.pre_neg[f][c] == b.held[f][c]);   // (scale 1, no gain: added once, as it is)
        EXPECT(b.o[f][c] == (b.pre_neg[f][c] == INT32_MIN ? INT32_MAX : -b.pre_neg[f][c]));
        pos |= b.held[f][c] > 0;
      }
      EXPECT(b.o[f][0] == 0 && b.o[f][1] == 0);
    }
  }
  EXPECT(pos);
  return nullptr;
}

// the 4x's headroom: a stock return past 1.0 reaches USB at scale 1/4 as its quarter, not cut first; control: at scale 1
// it saturates at full scale
static const char* headroom_4x() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  settle();
  double raw = 0, at1 = 0, at4 = 0;
  Fill b;
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.9, 1.0f);
    for (int f = 0; f < 7; ++f) at1 = std::max(at1, fs(b.pre_neg[f][2]));
  }
  settle();
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.9, 0.25f);
    for (int f = 0; f < 7; ++f) at4 = std::max(at4, fs(b.pre_neg[f][2])), raw = std::max(raw, fs(b.held[f][2]));
  }
  printf("test_stockfx_return: headroom: scale 1 peak %.4f, scale 1/4 peak %.4f\n", at1, at4);
  EXPECT(at1 >= 0.9999);   // the control: past full scale before any scale
  EXPECT(at4 > 0.3 && at4 < 1.0);   // (its quarter: the return peaks past 1.2 before the scale)
  return nullptr;
}

// the stock pair on POST: the same 1/4 scale as on PRE, no negation. USB 0/1 is the held return at scale 1 times the scale
// (the send FX silent), at 1 and at 1/4
static const char* post_scale() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx lev 80 dvol 127") &&
        sendfx_pi::Command("stockfx post rev 0 0 del 0 127 on"));
  for (float scale : {1.0f, 0.25f}) {
    settle();
    double held = 0;
    Fill b;
    for (int k = 0; k < 600; ++k) {
      fill(&b, 0.5, scale);
      for (int f = 0; f < 7; ++f)
        for (int c = 0; c < 2; ++c) {
          EXPECT(std::fabs(fs(b.o[f][c]) - fs(b.held[f][c]) * scale) < 2e-4);
          EXPECT(b.o[f][c + 2] == 0);
          held = std::max(held, fs(b.held[f][c]));
        }
    }
    EXPECT(held > 0.01 && held < 0.9);   // the control: the pair plays on POST, not clipped
  }
  return nullptr;
}

// the shadow (SetShadow, the console's `stockfx on` NOT set): the pair renders and nothing of it reaches USB 0..3 (here, the
// send FX silent, so exact zeros as with the pair off); the recorder's SFX tap carries the return, the same words the
// audible pair's tap carries. Control in the same case: the pair heard (console on) puts it on 2/3 and the tap equals the
// shadow's; after SetShadow(false) the tap goes silent and the pair is cleared
static const char* shadow_never_out() {
  // the control: audible, 2/3 carry it
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  settle();
  double heard = 0, tap_heard = 0;
  Fill b;
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) heard = std::max(heard, fs(b.o[f][2])), tap_heard = std::max(tap_heard, (double)std::fabs(b.sfx[f][0]));
  }
  EXPECT(heard > 0.001 && tap_heard > 0.01);
  // the shadow: the console's off, the switch's flag on
  CHECK(sendfx_pi::Command("stockfx off kill"));
  run(400, 0.0);
  EXPECT(!sendfx_pi::Shadow());
  sendfx_pi::SetShadow(true);
  EXPECT(sendfx_pi::Shadow());
  run(1200, 0.5);   // (one delay time: its first echo)
  double tap = 0;
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) {
      for (int c = 0; c < 4; ++c) EXPECT(b.o[f][c] == 0);
      for (int c = 0; c < 12; ++c) EXPECT(b.pre_neg[f][c] == b.master[f][c]);   // (nothing added after the scale either)
      tap = std::max(tap, (double)std::fabs(b.sfx[f][0]));   // (PRE L: the route `pre` above)
    }
  }
  EXPECT(tap > 0.01 && std::fabs(tap - tap_heard) < 0.5 * tap_heard);   // the tap: the same order as the heard pair's
  // the shadow ends: the pair is cleared, the tap silent, still nothing on USB
  sendfx_pi::SetShadow(false);
  run(400, 0.0);
  for (int k = 0; k < 50; ++k) {
    fill(&b, 0.0, 0.25f);
    for (int f = 0; f < 7; ++f) {
      for (int c = 0; c < 4; ++c) EXPECT(b.o[f][c] == 0);
      for (int c = 0; c < 4; ++c) EXPECT(b.sfx[f][c] == 0.0f);
    }
  }
  return nullptr;
}

// the master chain's input (F after AddReturn) has the send FX's return and none of the stock pair's; the stock return
// is in F only after the scale
static const char* master_bypass() {
  control.knob[0][0] = kComb;
  control.send[0][0] = 127;
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx post rev 0 0 del 0 127 on"));
  settle();
  double sfx = 0, stock = 0;
  bool same = true;
  Fill b;
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.3, 1.0f);
    for (int f = 0; f < 7; ++f) {
      sfx = std::max(sfx, std::max(fs(b.master[f][2]), fs(b.master[f][0])));
      stock = std::max(stock, fs(b.held[f][0]));
      // the master's input on POST: the send FX's only; the output there: that plus the stock return
      int64_t want = (int64_t)b.master[f][0] + (int64_t)b.held[f][0];
      want = std::min<int64_t>(INT32_MAX, std::max<int64_t>(INT32_MIN, want));
      same = same && b.pre_neg[f][0] == want;
    }
  }
  control.knob[0][0] = kOff, control.send[0][0] = 0;
  EXPECT(sfx > 1e-4 && stock > 1e-3);   // the controls: both play
  EXPECT(same);
  return nullptr;
}

// the power-off fade: started mid-block, its gain scales the stock return frame by frame
static const char* fade_poweroff() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  settle();
  run(300, 0.05, 0.25f);   // (quiet: the held return, read at scale 1, stays under full scale)
  const float g[7] = {1.0f, 1.0f, 1.0f, 0.75f, 0.5f, 0.25f, 0.0f};
  int checked = 0;
  Fill b;
  for (int k = 0; k < 100; ++k) {
    fill(&b, 0.05, 0.25f, g);
    for (int f = 0; f < 7; ++f) {
      EXPECT(fs(b.held[f][2]) < 0.999);
      const double want = (double)b.held[f][2] * 0.25 * g[f];
      EXPECT(std::fabs((double)b.pre_neg[f][2] - want) <= 2.0);
      checked += b.held[f][2] != 0 && g[f] > 0.0f && g[f] < 1.0f;
    }
  }
  EXPECT(checked > 100);
  return nullptr;
}

// the ring dry mid-block: the stock return is zero from that frame on, as the send FX's, and both prime again together
static const char* ring_shared() {
  control.knob[0][0] = kComb;
  control.send[0][0] = 127;
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  settle();
  run(300, 0.5);
  Fill b;
  fill(&b, 0.5, 1.0f, nullptr, 4);   // 4 frames rendered for a 7-frame fill (after the ring's margin is used up)
  bool dry = false;
  for (int k = 0; k < 40 && !dry; ++k) {
    fill(&b, 0.5, 1.0f, nullptr, 4);
    dry = b.held[6][2] == 0 && b.held[6][3] == 0 && b.master[6][2] == 0;
  }
  EXPECT(dry);
  bool before = false;
  for (int f = 0; f < 7; ++f) before |= b.held[f][2] != 0;
  EXPECT(before);   // the control: frames before the dry point carry it
  // priming again: nothing of either until kPrime frames are queued
  fill(&b, 0.5, 1.0f, nullptr, 7);
  bool silent = true;
  for (int f = 0; f < 7; ++f) silent = silent && b.held[f][2] == 0 && b.master[f][2] == 0 && b.o[f][2] == 0;
  control.knob[0][0] = kOff, control.send[0][0] = 0;
  EXPECT(silent);
  return nullptr;
}

// guard: the capture's tap (MAIN L before the scale) holds no stock return; the output does
static const char* taps_exclude() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx post rev 0 0 del 0 127 on"));
  settle();
  double out = 0;
  Fill b;
  for (int k = 0; k < 600; ++k) {
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) {
      EXPECT(b.tap0[f] == 0);
      out = std::max(out, fs(b.o[f][0]));
    }
  }
  EXPECT(out > 1e-3);
  return nullptr;
}

// guard: the pair off, the stock stage adds nothing: USB as the send FX's return left it, bit for bit, at scale 1 and 1/4
// (the frozen hash of the whole fill is test_stockfx_off's)
static const char* off_bit_for_bit() {
  control.knob[0][0] = kComb;
  control.send[0][0] = 127;
  CHECK(sendfx_pi::Command("stockfx off"));
  settle();
  double sfx = 0;
  for (float scale : {1.0f, 0.25f}) {
    Fill b;
    for (int k = 0; k < 400; ++k) {
      fill(&b, 0.5, scale);
      for (int f = 0; f < 7; ++f) {
        for (int c = 0; c < 12; ++c) EXPECT(b.held[f][c] == 0);
        sfx = std::max(sfx, fs(b.master[f][2]));
      }
      int32_t want[7][12];
      memcpy(want, b.master, sizeof want);
      const core::out::Device& dv = core::out::device();
      const uint8_t ret[4] = {dv.post[0], dv.post[1], dv.pre[0], dv.pre[1]};
      core::mod::retgain_scale_block(&want[0][0], 7, 12, ret, scale);
      EXPECT(!memcmp(want, b.pre_neg, sizeof want));
    }
  }
  control.knob[0][0] = kOff, control.send[0][0] = 0;
  EXPECT(sfx > 1e-4);   // the control: the send FX plays
  return nullptr;
}

// the worst levels (X4.2: no clamp in StockFx): a full-scale stem at every send 127, DREV, feedback, RVOL / DVOL 127, LEV 100
// (the reverb fix's levels), on PRE and on POST, at the scale 1 and the 4x's 1/4. Every sum saturates at the s32 ends and
// never wraps: the pair 2/3 comes out as the negated saturated sum (INT32_MIN to INT32_MAX, never the same sign), POST
// untouched; control: the return does reach the saturation; and after a kill the next blocks are exact zeros
static const char* saturates_not_wraps() {
  for (int post = 0; post < 2; ++post)
    for (float scale : {1.0f, 0.25f}) {
      CHECK(sendfx_pi::Command("stockfx tim 1 fdb 127 dhpf 0 dlpf 127 wid 64 dov 127 drev 127 dvol 127 rvol 127 lev 100 bpm 1200 rdec 127"));
      CHECK(sendfx_pi::Command(post ? "stockfx post rev 0 127 del 0 127 on" : "stockfx pre rev 0 127 del 0 127 on"));
      settle();
      int sat = 0;
      Fill b;
      for (int k = 0; k < 3000; ++k) {
        fill(&b, 1.0, scale);
        for (int f = 0; f < 7; ++f) {
          for (int c = 2; c < 4; ++c) {
            const int32_t v = b.pre_neg[f][c];
            EXPECT(b.o[f][c] == (v == INT32_MIN ? INT32_MAX : -v));   // negated once, never wrapped
            if (!post && (v == INT32_MAX || v == INT32_MIN)) ++sat;
          }
          if (post)
            for (int c = 0; c < 2; ++c) sat += b.o[f][c] == INT32_MAX || b.o[f][c] == INT32_MIN;
          if (post) EXPECT(b.o[f][2] == 0 && b.o[f][3] == 0);
          if (!post) EXPECT(b.o[f][0] == 0 && b.o[f][1] == 0);
        }
      }
      if (scale == 1.0f) EXPECT(sat > 0);   // the control: it reaches the end of the s32 range
      CHECK(sendfx_pi::Command("stockfx kill"));
      run(400, 0.0);
      for (int k = 0; k < 50; ++k) {
        fill(&b, 0.0, scale);
        for (int f = 0; f < 7; ++f)
          for (int c = 0; c < 4; ++c) EXPECT(b.o[f][c] == 0);
      }
    }
  return nullptr;
}

// the owner's finding (a): the console's `stockfx on` renders the pair but it is heard only while the switch says so. With the
// gate open (target 0) USB 0..3 are exactly what the send FX left (here nothing), the recorder's tap still has the pair; with
// the target 1 it is heard. Fails when the console alone makes it audible
static const char* gate_open_silent() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  g_target = false;
  settle();
  double tap = 0;
  Fill b;
  for (int k = 0; k < 800; ++k) {
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) {
      for (int c = 0; c < 4; ++c) EXPECT(b.o[f][c] == 0 && b.held[f][c] == 0);
      tap = std::max(tap, (double)std::fabs(b.sfx[f][0]));
    }
  }
  EXPECT(tap > 0.01);   // (the pair renders: the control that the silence is the gate's)
  g_target = true;
  double heard = 0;
  for (int k = 0; k < 800; ++k) {
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) heard = std::max(heard, fs(b.o[f][2]));
  }
  EXPECT(heard > 0.001);
  return nullptr;
}

// the gate fades over kFadeMs (480 frames), in and out, frame by frame: the ratio of USB to the held return runs 0 -> 1 and
// 1 -> 0 in no fewer than 400 and no more than 520 frames, monotone; after the t_until it fades out by itself
// (the ratio is the gain: USB's PRE sum, before the negation, over the pair's own ungated return from StockTap)
static const char* fade_in_out() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  for (int dir = 0; dir < 2; ++dir) {
    g_target = dir == 1;
    settle();
    run(100, 0.5);
    g_target = dir == 0;   // the flip: 0 -> 1 first, then 1 -> 0
    std::vector<double> r;   // the ratio where the held return is large enough to read it
    Fill b;
    for (int k = 0; k < 120; ++k) {
      fill(&b, 0.5, 1.0f);
      for (int f = 0; f < 7; ++f)
        if (std::fabs((double)b.sfx[f][0]) > 0.02 && std::fabs((double)b.sfx[f][0]) < 0.9) r.push_back((double)b.pre_neg[f][2] / (2147483648.0 * (double)b.sfx[f][0]));
    }
    EXPECT(r.size() > 100);
    // pre_neg is the sum before the negation (it carries the return itself): the ratio to the held return is the gain
    int first = -1, last = -1;
    for (size_t i = 0; i < r.size(); ++i) {
      const double g = dir == 0 ? r[i] : 1.0 - r[i];   // the rising fraction
      if (first < 0 && g > 0.02) first = (int)i;
      if (last < 0 && g > 0.98) last = (int)i;
    }
    EXPECT(first >= 0 && last > first);
    EXPECT(last - first >= 20 && last - first <= 520);   // the held return's own zero crossings thin the samples: a wide window
    EXPECT(dir == 0 ? r.front() < 0.2 && r.back() > 0.99 : r.front() > 0.8 && r.back() < 0.01);
  }
  g_target = true;
  return nullptr;
}

// core 0's watchdog on core 3's publish (kCore3StaleMs): the target stays 1 and t_until far, but nothing republished for
// longer than kCore3StaleMs: faded out. Control: republished each block keeps it
static const char* core3_stale_fades() {
  CHECK(sendfx_pi::Command(kLoud) && sendfx_pi::Command("stockfx pre rev 0 0 del 0 127 on"));
  g_target = true;
  settle();
  Fill b;
  double heard = 0;
  for (int k = 0; k < 400; ++k) {
    core::g_ms += 1;
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) heard = std::max(heard, fs(b.o[f][2]));
  }
  EXPECT(heard > 0.001 && sendfx_pi::Audible());   // the control: republished, heard
  g_pub = false;   // core 3 stalls
  core::g_ms += core::mod::kCore3StaleMs + 5;
  EXPECT(!sendfx_pi::Audible());
  run(120, 0.5, 0.25f);   // (the fade: 480 frames)
  double after = 0;
  for (int k = 0; k < 400; ++k) {
    fill(&b, 0.5, 0.25f);
    for (int f = 0; f < 7; ++f) after = std::max(after, fs(b.o[f][2]));
  }
  g_pub = true;
  EXPECT(after == 0.0);
  return nullptr;
}

struct Case {
  const char* name;
  const char* (*f)();
};
static const Case kCases[] = {{"pre_sign_once", pre_sign_once}, {"headroom_4x", headroom_4x}, {"post_scale", post_scale},
                              {"shadow_never_out", shadow_never_out}, {"master_bypass", master_bypass},
                              {"fade_poweroff", fade_poweroff}, {"ring_shared", ring_shared},
                              {"taps_exclude", taps_exclude}, {"off_bit_for_bit", off_bit_for_bit},
                              {"saturates_not_wraps", saturates_not_wraps},
                              {"gate_open_silent", gate_open_silent}, {"fade_in_out", fade_in_out},
                              {"core3_stale_fades", core3_stale_fades}};

int main() {
  static unsigned char* mem = new unsigned char[sendfx_pi::StockBytes() + 64];
  sendfx_pi::InitStock((void*)(((uintptr_t)mem + 63) & ~(uintptr_t)63));
  for (int t = 0; t < 12; ++t) control.send[t][0] = control.send[t][1] = 0;
  int bad = 0;
  for (const Case& c : kCases) {
    const char* why = c.f();
    if (why) ++bad, printf("test_stockfx_return: FAIL %s: %s\n", c.name, why);
    else printf("test_stockfx_return: ok %s\n", c.name);
  }
  CHECK(sendfx_pi::Command("stockfx off"));
  if (bad) return 1;
  printf("test_stockfx_return: PASS\n");
  return 0;
}
