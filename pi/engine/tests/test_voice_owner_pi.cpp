// pi/engine/tests/test_voice_owner_pi.cpp - which track a shared voice plays, through the Pi's own path (sendfx_pi): the Rytm's MIDI
// bytes and the IN blocks as core 0 gets them, the stems' ring to core 2, the send FX and FX OFFLOAD's pair. CH and OH alternate in 16ths at
// 200 BPM on one stem, CH dry and OH wet: nothing of CH may reach an effect, all of OH must, from its first frame on.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "fx/out.h"
#include "fx/send_fx.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_owner.h"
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

static std::vector<float> g_in;   // SEND FX 1's input as its effect gets it (a user effect that only listens)
static long kLate = 156;          // the stem's lateness on the arrival of a message sent with its block (measured on a unit: voice_owner.h kLag)
static constexpr long kHit = 5400;   // frames a 16th
struct Msg { long t; std::vector<uint8_t> b; };
static std::vector<Msg> g_q;
static long g_f = 0;              // stem frames so far
static uint32_t g_blk0 = 16000;   // (the block counter goes round its 14 bits in every run)
static void tell(long frame, uint8_t own, long wait) {   // a change (or a state) at stem frame `frame`, its message `wait` frames later
  const uint32_t b = g_blk0 + (uint32_t)(frame / 32);
  g_q.push_back({frame - kLate + wait, {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x1A, own, (uint8_t)(b >> 7 & 0x7F), (uint8_t)(b & 0x7F), 0xF7}});
}
static bool g_first = true;
// the pair's return over the block that starts at g_f: largest |word| on MAIN and MAIN FX
static float block(float amp, unsigned lost = 0) {
  for (auto& m : g_q)
    if (m.t <= g_f && !m.b.empty()) {
      for (size_t i = 0; i < m.b.size(); i += 3) sendfx_pi::OwnerMidi(m.b.data() + i, (unsigned)std::min<size_t>(3, m.b.size() - i));   // (USB MIDI packets)
      m.b.clear();
    }
  sendfx_pi::OwnerBlock(7, lost, g_first);
  g_first = false;
  int32_t s[7][8] = {}, o[7][12] = {};
  for (int i = 0; i < 7; ++i) s[i][6] = (int32_t)(amp * 2147483647.0f);
  sendfx_pi::FromRytm(s, 7);
  sendfx_pi::Render();
  sendfx_pi::AddReturn(o, 7);
  g_f += 7;
  int64_t m = 0;
  for (auto& f : o)
    for (int c = 0; c < 4; ++c) m = std::max(m, (int64_t)std::llabs((int64_t)f[c]));
  return (float)((double)m / 2147483648.0);
}
static FxReport report(int ch, int oh) {   // the delay alone, FDB 0, at TIM's shortest step
  FxReport r;
  memset(&r, 0, sizeof r);
  r.flags = 1, r.tempo = 120 * 120;
  r.fx[0] = 1 << 8, r.fx[2] = 64 << 8, r.fx[5] = 127 << 8, r.fx[7] = 127 << 8, r.fx[15] = 127 << 8, r.lev = 127 << 8;
  for (auto& t : r.tr) t.pan = 64 << 8;
  r.tr[8].del = (uint16_t)(ch << 8), r.tr[9].del = (uint16_t)(oh << 8);
  return r;
}
// 16 hits, CH first; only `sound`'s (0 CH, 1 OH) make a sound (0.1, for a third of the step). how: 0 the owners told in time, 1 not told,
// 2 each 12 ms late, 3 the 4th change lost and repeated as a state 20 ms after it. -> the FX's input by the frame from the run's first hit
static float g_ret;
static std::vector<float> hits(int sound, int how) {
  g_q.clear();
  for (int k = 0; k < 4000 || g_f % 32; ++k) block(0.0f);   // (the run before it has rung out)
  const long t0 = g_f + 9600 - (g_f + 9600) % 32;
  if (how != 1)
    for (int k = -1; k < 16; ++k) {
      const uint8_t own = k & 1 ? 4 : 0;
      const long at = k < 0 ? g_f + kLate : t0 + k * kHit - (t0 + k * kHit) % 32;
      if (k < 0) tell(at, 4 | 0x40, 32);
      else if (how == 3 && k == 3) tell(at + 30 * 32, own | 0x40, 32);
      else tell(at, own, 64 + (k & 1) * 32 + (how == 2 ? 576 : 0));
    }
  g_in.clear(), g_ret = 0;
  const long from = g_f;
  while (g_f < t0 + 16 * kHit + 9600) {
    const long k = (g_f - t0) / kHit;
    const bool on = g_f >= t0 && k < 16 && (k & 1) == sound && g_f - (t0 + k * kHit) < kHit / 3;
    g_ret = std::max(g_ret, block(on ? 0.1f : 0.0f));
  }
  if (!g_in.empty()) g_in.erase(g_in.begin(), g_in.begin() + (t0 - from));
  return g_in;
}

int main() {
  static unsigned char* mem = new unsigned char[sendfx_pi::StockBytes() + 64];
  sendfx_pi::InitStock((void*)(((uintptr_t)mem + 63) & ~(uintptr_t)63));
  sendfx_pi::Init(new unsigned char[sendfx_pi::Bytes() + 64]);
  CHECK(core::mod::vo_board != nullptr);
  user_ready = [](int) { return true; };
  user_run = [](int, int slot, const float* x, int n, float (*)[2], const uint8_t*) { if (!slot) g_in.insert(g_in.end(), x, x + n); };
  control.knob[0][0] = kFirstUser;
  control.send[8][0] = 0, control.send[9][0] = 127;     // CH dry, OH all the way (a gain of 1)
  for (int k = 0; k < 400; ++k) block(0.0f);            // (its fade-in)

  // SEND FX: nobody tells: CH goes in at OH's level (the gap this closes)
  std::vector<float> x = hits(0, 1);
  CHECK(*std::max_element(x.begin(), x.end()) > 0.099f);
  // told in time (2 or 3 blocks after the hit; 4 ends its ramp up to 0.2 ms into it): nothing of CH, every sample of OH
  x = hits(0, 0);
  CHECK(x.size() > 16 * kHit && *std::max_element(x.begin(), x.end()) == 0.0f);
  x = hits(1, 0);
  for (int k = 1; k < 16; k += 2)
    for (long f = 7; f < kHit / 3 - 40; ++f) CHECK(x[(size_t)(k * kHit + f)] > 0.0999f);   // (7: the test's hits start with a USB block)
  const auto& st = core::mod::vo_board->owners().stats();
  CHECK(st.late == 0 && st.margin_min > 0);
  // 12 ms late: taken as it comes; the hit's attack goes to the wrong place, its rest and the next hit do not
  x = hits(1, 2);
  CHECK(x[kHit + 7] == 0.0f && x[kHit + 1000] > 0.0999f && x[3 * kHit + 1000] > 0.0999f && st.late >= 16);
  // kLag against the stem's real delay: at 160 every sample of OH; at 100 it is too long, and OH's first ms shows it (not all wet, all wet
  // after the ramp)
  for (long late : {160, 100}) {
    kLate = late, sendfx_pi::OwnerBlock(7, 0, true), g_f += 7;   // (another device: a new stream)
    int32_t quiet[7][8] = {};
    sendfx_pi::FromRytm(quiet, 7), sendfx_pi::Render();
    x = hits(1, 0);
    int short_ = 0;
    for (int k = 1; k < 16; k += 2) {
      for (long f = 7; f < 96; ++f) short_ += x[(size_t)(k * kHit + f)] < 0.0999f;
      for (long f = 96; f < kHit / 3 - 40; ++f) CHECK(x[(size_t)(k * kHit + f)] > 0.0999f);
    }
    printf("  stem at %ld: %d samples of the 8 hits' first 2 ms not at OH's level\n", late, short_);
    CHECK(late == 160 ? short_ == 0 : short_ > 0);
  }
  kLate = 156, sendfx_pi::OwnerBlock(7, 0, true), g_f += 7;
  {
    int32_t quiet[7][8] = {};
    sendfx_pi::FromRytm(quiet, 7), sendfx_pi::Render();
  }
  // one lost: this hit until the repeat, the next ones right
  x = hits(1, 3);
  CHECK(x[3 * kHit + 7] == 0.0f && x[3 * kHit + 1400] > 0.0999f && x[5 * kHit + 7] > 0.0999f && x[kHit + 7] > 0.0999f);
  // CH a Sidecar voice routed PRE, its send 100, after a dry OH: it stands in the stem as it was rendered, before the switch's frame. The pair goes by the
  // old rule: wet from its first sample; the other pairs and the route back on TRK by the owner
  control.send[8][0] = 100, control.send[9][0] = 0;
  const float full = 0.1f * (100.0f / 127.0f) * (100.0f / 127.0f);
  int ch = 0;                                           // the voice of CH / OH: its stem is 6
  while (ch < 7 && core::out::device().stem[ch] != 6) ++ch;
  CHECK(core::out::device().stem[ch] == 6);
  auto stand_in = [&](bool routed) {
    core::out::set_route(ch, routed ? core::out::kPre : core::out::kTrk);
    for (int k = 0; k < 2000 || g_f % 32; ++k) block(0.0f);
    const long t = g_f + 960;
    tell(t - 640, 4, 64);                               // OH before it
    tell(t, 0, 64);                                     // CH at t, its stem (silent) on time, its sound 100 frames before that
    g_in.clear();
    const long from = g_f;
    while (g_f < t + 4800) {
      const int16_t v[7][8] = {};
      float feed[7][8] = {};
      for (int i = 0; i < 7; ++i) feed[i][ch] = g_f + i >= t - 100 ? 0.1f : 0.0f;
      if (routed) sendfx_pi::FromVoices(v, 7, feed);
      block(routed || g_f < t - 100 ? 0.0f : 0.1f);     // (not routed: the stem's own sound, as if that early)
    }
    return g_in[(size_t)(t - 100 - from) + 48] / full;  // 1 ms into it
  };
  const float first = stand_in(true), stem = stand_in(false);
  printf("  CH routed PRE after a dry OH: %.2f of its send 1 ms in; the stem by the owner there: %.2f\n", first, stem);
  CHECK(first > 0.99f && stem < 0.5f);
  core::out::set_route(ch, core::out::kTrk);
  control.send[8][0] = 0, control.send[9][0] = 127;
  for (int k = 0; k < 400; ++k) block(0.0f);
  // the link lost: the rule again; FX OFFLOAD off so far: the pair renders nothing
  core::mod::vo_board->forget();
  for (int k = 0; k < 1200; ++k) block(0.1f);
  CHECK(core::mod::vo_board->owners().Now() == vo::kNone && g_in.back() > 0.0999f);
  printf("test_voice_owner_pi: the send FX's input by the hit OK\n");

  // FX OFFLOAD: the pair from the report, the switch's output on; the send FX off
  control.knob[0][0] = kOff;
  core::mod::fxr_listener()(report(0, 127));
  sendfx_pi::SetOutput(true, true, 3600000u, 0);
  for (int k = 0; k < 1200; ++k) block(0.0f);
  hits(0, 1);
  const float gap = g_ret;
  hits(1, 0);
  const float oh = g_ret;
  hits(0, 0);
  printf("  FX OFFLOAD: the return with CH's hits alone: not told %.4f, told %.6f; with OH's %.4f\n", gap, g_ret, oh);
  CHECK(oh > 0.01f && gap > 0.8f * oh && g_ret < 1e-4f * oh);
  // OH's sends and pan while it plays, CH's from its next hit: the other way round (CH wet), and the mutes change nothing told
  core::mod::fxr_listener()(report(127, 0));
  for (int k = 0; k < 1200; ++k) block(0.0f);
  hits(1, 0);
  CHECK(g_ret < 1e-4f * oh);
  set_silenced(1 << 9);                                 // OH muted while CH plays: the owner's sends, as the rule's
  hits(0, 0);
  CHECK(g_ret > 0.8f * oh);
  set_silenced(0);
  // the console's words are a stem's, whoever plays
  sendfx_pi::SetOutput(false, false, 0, 0);
  CHECK(sendfx_pi::Command("stockfx tim 1 fdb 0 dvol 127 lev 127 del 6 127 on"));
  sendfx_pi::SetOutput(false, true, 3600000u, 0);
  for (int k = 0; k < 1200; ++k) block(0.0f);
  hits(0, 0);
  CHECK(g_ret > 0.01f);
  CHECK(sendfx_pi::Command("stockfx off"));
  printf("test_voice_owner_pi: FX OFFLOAD's return by the hit OK\n");

  // voiceown=measure: the stem's onset after the change's block
  core::mod::vo_board->measure(true);
  control.knob[0][0] = kFirstUser;
  hits(1, 0);
  uint32_t n = 0;
  const int32_t lag = core::mod::vo_board->onset(&n);
  printf("  measured: %u onsets, the last %d frames after a message sent with its block (made: %ld)\n", n, lag, kLate);
  CHECK(n >= 8 && std::abs(lag - (int)kLate) < 40);
  core::mod::vo_board->measure(false);
  hits(1, 0);
  uint32_t n2 = 0;
  core::mod::vo_board->onset(&n2);
  CHECK(n2 == n);
  // voiceown=off with a message in flight: passed by
  core::mod::vo_board->take(false), core::mod::vo_board->forget();
  hits(1, 0);
  CHECK(core::mod::vo_board->owners().Now() == vo::kNone);
  printf("test_voice_owner_pi: PASS\n");
  return 0;
}
