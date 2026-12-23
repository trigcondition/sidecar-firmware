// core/tests/test_offload_default_off.cpp - the offload (core/mod/rytm_cp.h, scmode.h) is off by default and inert today:
// with both switches off a Rytm whose mod answers the hello gets no new byte (no 5A 01 62, never a 5A 01 63), and with a
// switch on but a Rytm that has no capability bits (every build today) it still gets none; /status reports both off.
#include <cstdio>
#include <cstring>
#include <vector>

#include "check.h"
#include "core.h"
#include "mod/mod.h"
#include "mod/rytm_cp.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "mod/scmode.h"
#include "ui/remote.h"

using namespace core;
using Msg = std::vector<uint8_t>;

static std::vector<Msg> g_out;
static void out(const uint8_t* m, int n) { g_out.emplace_back(m, m + n); }
static uint64_t g_us = 1000000;
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) g_us += 250, host_fake_time(true, g_us), mod::tick(now_us());
}
static int new_msgs() {   // 5A 01 62 (the ask) and 5A 01 63 (the experiment's gates): the op is m[6]
  int n = 0;
  for (const Msg& m : g_out)
    if (m.size() >= 8 && m[4] == mod::kHostCmd && (m[6] == mod::kOpCp || m[6] == 0x63)) ++n;
  return n;
}

int main() {
  hooks.to_rytm = out;
  host_fake_time(true, g_us);
  engine_begin();
  mod::reset();
  char o[256];

  // nothing set: nothing new, and no byte at all to the Rytm, even for a Rytm that could be asked
  CHECK(mod::cp_want() == 0 && scmode::bits() == 0 && scmode::def_bits() == 0 && mod::cp_state() == mod::kCpOff);
  const uint32_t bytes0 = to_rytm_bytes();
  mod::cp_hello(true, 3);
  run_ms(5000);
  CHECK(new_msgs() == 0 && to_rytm_bytes() == bytes0 && g_out.empty());
  CHECK(mod::command("scmode", o, sizeof o) && strstr(o, "sample offload off, fx offload off"));
  CHECK(scmode::json(o, sizeof o) > 0 && strstr(o, "\"samples\":false") && strstr(o, "\"fx\":false"));
  run_ms(2000);
  CHECK(new_msgs() == 0 && to_rytm_bytes() == bytes0);

  // switched on, but the Rytm's hello has no capability bits (the hello of every build today): still no byte, and the
  // state says why
  CHECK(mod::command("scmode=on", o, sizeof o));
  mod::cp_hello(true, 0);
  run_ms(5000);
  CHECK(new_msgs() == 0 && to_rytm_bytes() == bytes0 && mod::cp_state() == mod::kCpNeedsBuild);
  CHECK(scmode::json(o, sizeof o) > 0 && strstr(o, "\"state\":\"needs build\""));
  CHECK(ui::remote_offload_caps(0x7F) == 0 && ui::remote_offload_caps(0) == 0);   // no caps2 bit assigned so far claims it

  // the real hello path: F0 7D 52 54 35 01 00 28 <caps | mod command> <caps2> F7 for every caps2 value, both switches on:
  // not one op 62 / 63 while remote_offload_caps is 0 (a raw caps2 passed on in remote.cpp would be caught here)
  for (int c2 = 0; c2 < 128; ++c2) {
    g_out.clear();
    const uint8_t hello[] = {0xF0, 0x7D, 0x52, 0x54, 0x35, 1, 0x00, 0x28, (uint8_t)(0x1F), (uint8_t)c2, 0xF7};
    engine_sysex(hello, (int)sizeof hello);
    run_ms(200);
    CHECK(new_msgs() == 0 && mod::cp_state() == mod::kCpNeedsBuild);
  }
  g_out.clear();

  // positive control: the filter sees the ask once the Rytm can
  mod::cp_hello(true, 3);
  run_ms(1500);
  CHECK(new_msgs() == 1 && to_rytm_bytes() > bytes0);
  run_ms(5000);
  CHECK(new_msgs() == 1);   // never renewed
  mod::command("scmode=off", o, sizeof o);
  printf("offload_default_off: nothing new sent to the Rytm with both switches off or without capability bits; the filter sees the ask when it can\n");
  return 0;
}
