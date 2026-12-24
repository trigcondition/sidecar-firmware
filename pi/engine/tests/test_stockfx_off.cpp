// pi/engine/tests/test_stockfx_off.cpp - the stock-following delay and reverb (core/fx/stock_fx.h) in sendfx_pi stay out
// of the sound until the console switches them on: with no `stockfx` override the OUT fill's output, the send FX's
// return on 2/3 and 0/1 included, is bit for bit what it was before they were added (a frozen hash of a fixed run, taken
// on the code before the change); On() is unchanged. Then the override: `stockfx on` adds the stock pair's return (x K,
// the PRE pair inverted) on 2/3, `stockfx post` on 0/1, `stockfx off` takes it away again, and the console's words.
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

static uint64_t g_h = 1469598103934665603ull;   // FNV-1a over every OUT word
static unsigned g_moved[12];                      // words the returns changed, by channel (the run is not silent)
static void hash(const int32_t (*o)[12], int n) {
  for (int f = 0; f < n; ++f)
    for (int c = 0; c < 12; ++c) {
      const uint32_t v = (uint32_t)o[f][c];
      g_moved[c] += o[f][c] != 1000 * (c + 1);
      for (int b = 0; b < 4; ++b) g_h = (g_h ^ ((v >> (8 * b)) & 0xff)) * 1099511628211ull;
    }
}
// 7 frames: stems 0 and 3 sines, every channel of OUT preset to its own value
static void block(int k, int32_t (*o)[12], bool render = true) {
  int32_t s[7][8] = {};
  for (int f = 0; f < 7; ++f) {
    s[f][0] = (int32_t)(0.1 * 2147483647.0 * std::sin(6.2831853 * 220 * (7 * k + f) / 48000));
    s[f][3] = (int32_t)(0.05 * 2147483647.0 * std::sin(6.2831853 * 1330 * (7 * k + f) / 48000));
  }
  sendfx_pi::FromRytm(s, 7);
  if (render) sendfx_pi::Render();
  for (int f = 0; f < 7; ++f)
    for (int c = 0; c < 12; ++c) o[f][c] = 1000 * (c + 1);
  sendfx_pi::AddReturn(o, 7);
}

// the run the hash pins: off; COMB on FX 1 (PRE), a send; DELAY-type on FX 2 POST by the slot route; off again
static void pinned_run() {
  int32_t o[7][12];
  for (int k = 0; k < 100; ++k) block(k, o), hash(o, 7);
  control.knob[0][0] = kComb;
  control.send[0][0] = 127, control.send[3][0] = 90;
  for (int k = 0; k < 1500; ++k) block(k, o, k % 3 != 1), hash(o, 7);
  control.route = kRouteSlot;
  control.knob[1][0] = kComb, control.knob[1][1] = 127;
  control.send[0][1] = 100;
  for (int k = 0; k < 1500; ++k) block(k, o), hash(o, 7);
  control.knob[0][0] = control.knob[1][0] = kOff;
  for (int k = 0; k < 200; ++k) block(k, o), hash(o, 7);
}

int main() {
  // not reserved (the Pi without its stockfx=1 boot option): every stockfx line says so and nothing switches on
  CHECK(sendfx_pi::Command("stockfx on") && !sendfx_pi::On());
  CHECK(g_log.find("not reserved") != std::string::npos);
  static unsigned char* mem = new unsigned char[sendfx_pi::StockBytes() + 64];
  sendfx_pi::InitStock((void*)(((uintptr_t)mem + 63) & ~(uintptr_t)63));
  // reserved, words set (a stem into both), but not on: the pinned run must not hear it
  CHECK(sendfx_pi::Command("stockfx tim 3 fdb 64 dvol 127 rvol 127 lev 100 del 0 127 rev 0 127 del 3 127"));
  CHECK(!sendfx_pi::On());
  pinned_run();
  printf("test_stockfx_off: the pinned run's hash %016llx\n", (unsigned long long)g_h);
  // taken on the code before the stock pair was added (d3ee0a43's sendfx_pi.cpp); see the header
  CHECK(g_moved[2] > 10000 && g_moved[3] > 10000 && g_moved[0] > 5000 && g_moved[4] == 0);
#if defined(__APPLE__) && defined(__aarch64__)   // the pin's machine: another compiler or CPU rounds the floats' last bits its own way
  CHECK(g_h == 0x705cbb40afbd8954ull);
#endif
  CHECK(!sendfx_pi::On());

  // the override: `stockfx on` (every send FX off, no sends): On(), the stock pair's return on 2/3 (PRE: inverted), the
  // rest of OUT untouched; one stem with DEL 127 and a short time. (The send FX were switched off while no stems came,
  // so their fade-out plays when the stems come back: 100 blocks pass before OUT is checked.)
  control.send[0][0] = control.send[3][0] = control.send[0][1] = 0;
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx tim 3 fdb 0 dhpf 0 dlpf 127 wid 64 dvol 127 rvol 110 lev 100 bpm 1200"));
  CHECK(sendfx_pi::Command("stockfx del 0 127") && sendfx_pi::Command("stockfx rev 0 0") &&
        sendfx_pi::Command("stockfx del 3 0"));
  CHECK(!sendfx_pi::On());   // (words alone switch nothing on)
  CHECK(sendfx_pi::Command("stockfx on") && sendfx_pi::On());
  sendfx_pi::SetOutput(false, true, 3600000u, 0);   // the switch's output: the gate closed, the pair may be heard
  CHECK(!sendfx_pi::Command("stockfx tim") && !sendfx_pi::Command("stockfx nonsense 3") && !sendfx_pi::Command("stockfx del 9 1"));
  int32_t o[7][12];
  int64_t pre_min = 0, pre_max = 0;
  bool others = true;
  for (int k = 0; k < 100; ++k) block(k, o);
  for (int k = 100; k < 1500; ++k) {
    block(k, o);
    for (int f = 0; f < 7; ++f) {
      pre_min = std::min(pre_min, (int64_t)o[f][2] - 3000), pre_max = std::max(pre_max, (int64_t)o[f][2] - 3000);
      for (int c = 0; c < 12; ++c)
        if (c != 2 && c != 3 && o[f][c] != 1000 * (c + 1)) {
          if (others) printf("test_stockfx_off: channel %d moved at block %d: %d\n", c, k, o[f][c]);
          others = false;
        }
    }
  }
  printf("test_stockfx_off: stockfx on, PRE: 2/3 moved %lld .. %lld\n", (long long)pre_min, (long long)pre_max);
  CHECK(others && pre_max - pre_min > 100000000);
  // `stockfx post`: onto 0/1, 2/3 untouched
  CHECK(sendfx_pi::Command("stockfx post"));
  int64_t post_span = 0;
  bool pre_still = true;
  for (int k = 0; k < 20; ++k) block(k, o);   // (the return ring's frames still on 2/3)
  for (int k = 20; k < 1500; ++k) {
    block(k, o);
    for (int f = 0; f < 7; ++f) post_span = std::max(post_span, std::abs((int64_t)o[f][0] - 1000)), pre_still &= o[f][2] == 3000 && o[f][3] == 4000;
  }
  CHECK(post_span > 10000000 && pre_still);
  // the console's line, then off: no work and OUT untouched again
  g_log.clear();
  CHECK(sendfx_pi::Command("stockfx"));
  printf("%s", g_log.c_str());
  CHECK(g_log.find("stockfx: on") != std::string::npos && g_log.find("core 0") != std::string::npos);
  CHECK(sendfx_pi::Command("stockfx core 1") && sendfx_pi::Command("stockfx kill"));
  CHECK(sendfx_pi::Command("stockfx off") && !sendfx_pi::On());
  for (int k = 0; k < 400; ++k) block(k, o);
  for (int c = 0; c < 12; ++c) CHECK(o[6][c] == 1000 * (c + 1));
  // `stockfx off` clears the tails: a long reverb on, off, then on again with no sends: nothing comes back
  CHECK(sendfx_pi::Command("stockfx pre core 0 rdec 126 rvol 127 rev 0 127 on"));
  for (int k = 0; k < 600; ++k) block(k, o);
  CHECK(sendfx_pi::Command("stockfx off"));
  for (int k = 0; k < 20; ++k) block(k, o);
  CHECK(sendfx_pi::Command("stockfx rev 0 0 del 0 0 on"));
  bool stale = false;
  for (int k = 0; k < 300; ++k) {
    block(k, o);
    for (int f = 0; f < 7; ++f) stale |= o[f][2] != 3000 || o[f][3] != 4000;
  }
  CHECK(!stale);
  CHECK(sendfx_pi::Command("stockfx off"));
  printf("test_stockfx_off: PASS\n");
  return 0;
}
