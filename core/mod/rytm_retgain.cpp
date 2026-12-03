// core/mod/rytm_retgain.cpp - see rytm_retgain.h. Control side only, cold.
#include "mod/rytm_retgain.h"

#include <string.h>

#include "hooks.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

bool g_want = false;       // the offload's switch
bool g_up = false;         // the Rytm's hello is through and the port has not gone down since
bool g_on = false;         // the Rytm said 5C 01
bool g_asked = false;      // 5B 01 + the ask are out since the last start (the 5C 01 is then an answer)
int g_tries = 0;
uint32_t g_sent_ms = 0;

CORE_COLD void send(uint8_t v) {
  const uint8_t m[7] = {0xF0, 0x7D, 0x52, 0x54, kRetGainSet, v, 0xF7};
  to_rytm(m, 7);
}
CORE_COLD void stock() {   // K and the output back, at once
  g_on = false;
  detail::g_out_scale = 1.0f;
}

}  // namespace

CORE_COLD void retgain_set(bool want) {
  if (want == g_want) return;
  g_want = want;
  g_asked = false, g_tries = 0;
  if (!want) {
    stock();
    if (g_up) send(0);
  }
}
CORE_COLD bool retgain_want() { return g_want; }
CORE_COLD bool retgain_on() { return g_on; }
CORE_COLD RetGainState retgain_state() {
  if (!g_want) return kRgOff;
  if (!g_up) return kRgNoLink;
  if (g_on) return kRgOn;
  return g_tries >= kRetGainTries ? kRgUnsupported : kRgAsking;
}
CORE_COLD const char* retgain_state_name(RetGainState s) {
  static const char* const k[] = {"off", "no link", "asking", "on", "unsupported"};
  return k[s <= kRgUnsupported ? s : 0];
}
CORE_COLD float retgain_k() { return g_on ? kReturnKStock / kReturnFactor : kReturnKStock; }

CORE_COLD void retgain_hello() {
  stock();
  g_up = true, g_asked = false, g_tries = 0;
  send(0);   // (the Rytm reset itself on the hello ask; this one is for a Rytm that did not hear it: stock, said aloud)
}
CORE_COLD void retgain_link_lost() {
  stock();
  g_up = false, g_asked = false, g_tries = 0;
}
CORE_COLD void retgain_state_seen(int s) {
  if (s == 1) {
    if (!g_want) {   // an answer to a 5B 01 we have since withdrawn: back to stock
      if (g_up) send(0);
      return;
    }
    if (!g_asked) return;   // not asked: not an answer, nothing scaled
    g_on = true;
    detail::g_out_scale = 1.0f / kReturnFactor;
  } else if (s == 0) {
    stock();   // stock: the scale never stays up against it (the Rytm may have reset on its own)
  }
}
CORE_COLD void retgain_tick(uint32_t ms) {
  if (!g_want || !g_up || g_on || g_tries >= kRetGainTries) return;
  if (g_asked && ms - g_sent_ms < kRetGainRetryMs) return;
  send(1);        // 4x on
  send(0x7F);     // and ask: the 5C 01 is what scales
  g_asked = true, g_sent_ms = ms, ++g_tries;
}
CORE_COLD int retgain_json(char* o, int cap) {
  return sniprintf(o, cap, CORE_STR("{\"want\":%d,\"on\":%d,\"state\":\"%s\"}"), g_want, g_on, retgain_state_name(retgain_state()));
}
CORE_COLD bool retgain_command(const char* p, char* o, int cap) {
  if (strncmp(p, "retgain", 7) != 0 || (p[7] && p[7] != '=')) return false;
  if (cap <= 0) return true;
  if (p[7] == '=') {
    const char* a = p + 8;
    if ((a[0] != '0' && a[0] != '1') || a[1]) {
      sniprintf(o, cap, CORE_STR("retgain: cannot (retgain=0|1: the Rytm's USB returns at 4x, the Pi's output and K at 1/4)"));
      return true;
    }
    retgain_set(a[0] == '1');
  }
  const float k = retgain_k();
  const int kc = (int)(k * 100.0f + 0.5f);
  sniprintf(o, cap, CORE_STR("retgain: want %d, %s, K %d.%02d, USB 0..3 x1/%d"), g_want, retgain_state_name(retgain_state()), kc / 100,
            kc % 100, g_on ? (int)kReturnFactor : 1);
  return true;
}
CORE_COLD void retgain_reset() {
  g_want = g_up = g_on = g_asked = false;
  g_tries = 0, g_sent_ms = 0, detail::g_out_scale = 1.0f;
}

}  // namespace mod
}  // namespace core
