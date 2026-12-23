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
bool g_wd = false;         // withdrawing: 5B 00 + ask out, the Rytm may still be at 4x: the 1/4 stays until 5C 00
int g_tries = 0;           // asks (on) or withdraws (wd) sent
uint32_t g_sent_ms = 0;
volatile bool g_mirror = false;   // usb=mirror (set from the kernel's core, taken by tick)

// the duck (rytm_retgain.h "THE DUCK"): down (fading, the 5B owed), wait (the 5B out, its 5C awaited), hold (the 5C in: up soon)
enum Duck : uint8_t { kDkIdle, kDkDown, kDkWait, kDkHold };
Duck g_dk = kDkIdle;
uint8_t g_dk_v = 0;          // down: the 5B owed (1: 5B 01 + ask, 0: 5B 00 + ask); wait: the 5C that ends it
bool g_dk_zero = false;      // down: the output has said it is at 0 (since g_dk_t)
uint32_t g_dk_t0 = 0, g_dk_t = 0;   // the start (the cap's clock); the phase's clock
uint32_t g_dk_seq = 0;

CORE_COLD void send(uint8_t v) {
  const uint8_t m[7] = {0xF0, 0x7D, 0x52, 0x54, kRetGainSet, v, 0xF7};
  to_rytm(m, 7);
}
CORE_COLD void duck_word(bool up) {   // a new word for the output (a new seq: its echo is this word's)
  ++g_dk_seq;
  detail::g_duck_cmd = g_dk_seq << 1 | (up ? 1u : 0u);
}
CORE_COLD void duck_up() {   // back up (from wherever the fade is), the duck over
  if (g_dk != kDkIdle) duck_word(true);
  g_dk = kDkIdle;
}
// a switch's first 5B: true = ducking, the tick sends it when the output is at 0; false = send it now (the Pi's USB 0..3
// silent: nothing to hear), the duck going down behind it (F1: a hit before the 5C meets it): the caller's duck_wait follows
CORE_COLD bool duck_start(uint8_t v, uint32_t ms) {
  if (g_dk == kDkIdle || g_dk == kDkHold) duck_word(false);   // (from hold: still at 0, a new word all the same)
  if (retgain_pi_quiet()) {
    g_dk = kDkWait, g_dk_v = v, g_dk_t0 = ms;
    return false;
  }
  g_dk = kDkDown, g_dk_v = v, g_dk_zero = false, g_dk_t0 = ms;
  return true;
}
CORE_COLD void duck_wait(uint8_t v, uint32_t ms) {   // a 5B sent while ducked: the 5C v ends it (a new cap)
  g_dk = kDkWait, g_dk_v = v, g_dk_t0 = ms;
}
CORE_COLD void duck_answered(uint8_t s) {   // a 5C s: the one awaited ends the wait, the scale is set: up after the hold
  if (g_dk == kDkWait && g_dk_v == s) g_dk = kDkHold, g_dk_t = now_ms();
}
CORE_COLD void stock() {   // the output back to 1, at once
  g_on = false, g_wd = false;
  detail::g_out_scale = 1.0f;
}
CORE_COLD void withdraw_send(uint32_t ms) {   // 5B 00 and the ask
  send(0);
  send(0x7F);
  g_sent_ms = ms, ++g_tries;
}
// Back to stock without a loud blip. The Rytm may be at 4x only if the Pi's scale is up (g_on): then 5B 00 + ask and the
// 1/4 stays until its 5C 00. Not on (asking, or never): the Pi is at 1 already, 5B 00 (port up) and done.
// The duck: an OFF (not a hello: the Rytm reset itself there) ducks when the Pi sounds; one already down for the same withdraw
// goes on; one in its wait or hold (the 0 already there) stays down until the 5C 00. An ON's duck the OFF ends: nothing sent
// yet = back up at once; its 5B 01 out = 5B 00 + ask, down until the 5C 00 (the Rytm may have stepped to 4x).
CORE_COLD void to_stock(bool up_hello) {
  g_asked = false;
  const uint32_t ms = now_ms();
  if (g_on && g_up) {
    if (g_dk == kDkDown && g_dk_v == 0) return;   // ducking for this very withdraw: its 5B 00 is owed
    g_wd = true, g_tries = 0;
    if (g_dk == kDkIdle && !up_hello && duck_start(0, ms)) return;
    withdraw_send(ms);
    if (g_dk != kDkIdle) duck_wait(0, ms);
    return;
  }
  stock();
  if (g_up || up_hello) send(0);
  if (g_dk == kDkDown && g_dk_v == 1) duck_up();
  else if (g_dk == kDkWait && g_dk_v == 1) {
    if (g_up || up_hello) send(0x7F), duck_wait(0, ms);
    else duck_up();
  }
}

}  // namespace

CORE_COLD bool retgain_set(bool want) {
  if (want && g_mirror) {
    if (g_want) g_want = false, to_stock(false);
    log(CORE_STR("retgain: refused: usb=mirror (the computer's audio reaches the Rytm without the 1/4 scale)"));
    return false;
  }
  if (want == g_want) return true;
  g_want = want;
  g_tries = g_wd ? g_tries : 0;
  if (!want) to_stock(false);
  else if (!g_wd) g_asked = false;
  return true;
}
CORE_COLD void retgain_mirror(bool m) { g_mirror = m; }
CORE_COLD bool retgain_want() { return g_want; }
CORE_COLD bool retgain_on() { return g_on; }
CORE_COLD bool retgain_withdrawing() { return g_wd; }
CORE_COLD RetGainState retgain_state() {
  if (g_mirror && !g_on) return kRgMirror;
  if (!g_want) return kRgOff;
  if (!g_up) return kRgNoLink;
  if (g_on) return kRgOn;
  return g_tries >= kRetGainTries ? kRgUnsupported : kRgAsking;
}
CORE_COLD const char* retgain_state_name(RetGainState s) {
  static const char* const k[] = {"off", "no link", "asking", "on", "unsupported", "mirror"};
  return k[s <= kRgMirror ? s : 0];
}
CORE_COLD float retgain_k() { return kReturnKStock; }
CORE_COLD float retgain_clamp() { return g_on ? kReturnFactor : 1.0f; }

CORE_COLD void retgain_hello() {
  // The Rytm reset itself before this hello (port down / the re-hello ask), but the Pi does not bet on it: with the 1/4 up
  // it stays until the Rytm answers the 5B 00 + ask with 5C 00 (a wrong guess would be a 12 dB hot blip).
  g_up = true;
  to_stock(true);
  g_tries = g_wd ? g_tries : 0;
}
CORE_COLD void retgain_link_lost() {
  stock();   // the Rytm's port is down: it is at stock (it resets itself there); nothing can be sent
  g_up = false, g_asked = false, g_tries = 0;
  duck_up();
}
CORE_COLD void retgain_state_seen(int s) {
  if (s == 1) {
    if (g_wd) return;   // withdrawing: the tick repeats the 5B 00
    if (!g_want) {   // an answer to a 5B 01 we have since withdrawn: back to stock
      if (g_up) send(0);
      return;
    }
    if (!g_asked) return;   // not asked: not an answer, nothing scaled
    g_on = true;
    detail::g_out_scale = 1.0f / kReturnFactor;
    duck_answered(1);
  } else if (s == 0) {
    const bool was_wd = g_wd;
    stock();   // stock: the scale never stays up against it (the Rytm may have reset on its own); ends a withdraw
    if (was_wd) g_tries = 0;
    duck_answered(0);
  }
}
namespace {
// The duck's clock: the owed 5B kDuckLeadMs after the output is at 0 (or at the cap), the cap, the hold. True: a 5B is still
// owed (the tick sends nothing else).
CORE_COLD bool duck_tick(uint32_t ms) {
  if (g_dk == kDkDown) {
    const bool ok = g_up && (g_dk_v == 1 ? g_want && !g_on && !g_wd : g_wd);
    if (!ok) {   // (what it was owed for is gone: nothing to send)
      duck_up();
      return false;
    }
    if (!g_dk_zero && detail::g_duck_echo == (g_dk_seq << 1 | 1u)) g_dk_zero = true, g_dk_t = ms;
    const bool cap = ms - g_dk_t0 >= kDuckCapMs;
    if (!cap && !(g_dk_zero && ms - g_dk_t >= kDuckLeadMs)) return true;
    if (g_dk_v == 1) {
      send(1);
      send(0x7F);
      g_asked = true, g_sent_ms = ms, ++g_tries;
    } else {
      withdraw_send(ms);
    }
    if (cap) {
      log(CORE_STR("retgain: the output did not reach 0 in %u ms: the 5B goes, back up"), (unsigned)kDuckCapMs);
      duck_up();
    } else {
      g_dk = kDkWait;   // (the 5C g_dk_v awaited; g_dk_t0 kept: the cap counts from the start)
    }
    return false;
  }
  if (g_dk == kDkWait && ms - g_dk_t0 >= kDuckCapMs) {
    log(CORE_STR("retgain: no 5C in %u ms: back up at the old scale"), (unsigned)kDuckCapMs);
    duck_up();
  }
  if (g_dk == kDkHold && ms - g_dk_t >= kDuckHoldMs) duck_up();
  return false;
}
}  // namespace

CORE_COLD void retgain_tick(uint32_t ms) {
  if (g_mirror && (g_want || g_on) && !g_wd) {   // the USB-C mode went to mirror: off (a loud blip would be the computer's audio)
    log(CORE_STR("retgain: off: usb=mirror (the computer's audio reaches the Rytm without the 1/4 scale)"));
    g_want = false;
    to_stock(false);
  }
  if (duck_tick(ms)) return;
  if (g_wd) {
    if (ms - g_sent_ms < kRetGainRetryMs) return;
    if (g_tries >= kRetGainTries) {   // no 5C 00 in all the tries: stock now
      log(CORE_STR("retgain: the Rytm did not answer the switch-off (5B 00): stock now"));
      stock();
      g_tries = 0;
      return;
    }
    withdraw_send(ms);
    return;
  }
  if (!g_want || !g_up || g_on || g_tries >= kRetGainTries) return;
  if (g_mirror) return;
  if (g_asked && ms - g_sent_ms < kRetGainRetryMs) return;
  if (g_tries == 0 && g_dk != kDkWait && duck_start(1, ms)) return;   // the switch's first ask: ducked when the Pi sounds
  send(1);        // 4x on
  send(0x7F);     // and ask: the 5C 01 is what scales
  g_asked = true, g_sent_ms = ms, ++g_tries;
  if (g_dk == kDkWait) duck_wait(1, ms);   // (an ON again while an OFF's 5C 00 is awaited: down until the 5C 01)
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
      sniprintf(o, cap, CORE_STR("retgain: cannot (retgain=0|1: the Rytm's USB returns at 4x, the Pi's output at 1/4)"));
      return true;
    }
    retgain_set(a[0] == '1');
  }
  const int kc = (int)(retgain_k() * 100.0f + 0.5f);
  sniprintf(o, cap, CORE_STR("retgain: want %d, %s, K %d.%02d, USB 0..3 x1/%d"), g_want, retgain_state_name(retgain_state()), kc / 100,
            kc % 100, g_on ? (int)kReturnFactor : 1);
  return true;
}
CORE_COLD void retgain_reset() {
  g_want = g_up = g_on = g_asked = g_wd = g_mirror = false;
  g_tries = 0, g_sent_ms = 0, detail::g_out_scale = 1.0f;
  g_dk = kDkIdle, g_dk_zero = false;
  duck_word(true);
  detail::g_quiet = kDuckQuietFrames;
}

}  // namespace mod
}  // namespace core
