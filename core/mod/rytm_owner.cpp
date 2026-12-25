// core/mod/rytm_owner.cpp - see rytm_owner.h. Control side only, cold.
#include "mod/rytm_owner.h"

#include <string.h>

#include "hooks.h"
#include "mod/rytm_out.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

bool g_want = true, g_up = false, g_refused = false, g_told = false;
bool g_answered = false; // the ask of this hello was answered. Messages alone do not say so: a Rytm whose switch is still on sends them unasked, and goes off 4 s
                         // after a hello whose ask it did not get
int g_asks = 0;
uint32_t g_ask_ms = 0;

CORE_COLD void send(uint8_t mode) {
  const uint8_t m[9] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpOwner, mode, 0xF7};
  to_rytm(m, 9);
}
CORE_COLD void ask() { send(1), ++g_asks, g_ask_ms = now_ms(); }
CORE_COLD void forget() {
  if (vo_board) vo_board->forget();
}

}  // namespace

CORE_COLD VoState vo_state() {
  return !g_want ? kVoOff : !g_up ? kVoNoLink : g_refused ? kVoRefused : g_told ? kVoOn : g_asks >= kVoAsks ? kVoSilent : kVoAsking;
}
CORE_COLD void vo_want(bool on) {
  if (on == g_want) return;
  g_want = on, g_told = g_answered = false, g_asks = 0;
  if (vo_board) vo_board->take(on);
  if (!on) forget();
  if (!g_up || g_refused) return;
  if (on) ask();
  else send(0);
}
CORE_COLD void vo_hello(bool host_cmd) {
  g_up = host_cmd, g_refused = g_told = g_answered = false, g_asks = 0;
  if (!host_cmd) forget();   // (a Rytm without the command: nothing will come)
  else if (g_want) ask();
  else send(0);              // (it was unplugged at the off: its switch stays on over that)
}
CORE_COLD void vo_link_lost() { g_up = g_refused = g_told = g_answered = false, g_asks = 0, forget(); }
CORE_COLD void vo_ack(int status) {
  if (!g_up) return;
  g_answered = true;
  if (!status) return;
  if (!g_refused) log(CORE_STR("voiceown: this Rytm does not tell which track a shared voice plays: a pair keeps the louder of its two sends"));
  g_refused = true;
  forget();   // (what another Rytm told before)
}
CORE_COLD void vo_message(const uint8_t* b, int n) {
  if (n < 3 || !g_want) return;
  if (!g_told && g_up) log(CORE_STR("voiceown: the Rytm tells the shared voices' tracks (%02x)"), b[0]);
  g_told = true, g_refused = false;
}
CORE_COLD void vo_tick(uint32_t ms) {
  if (g_want && g_up && !g_answered && !g_refused && ms - g_ask_ms >= (g_asks < kVoAsks ? kVoAskMs : kVoSlowMs)) ask();
}
CORE_COLD void vo_reset() { g_want = true, g_up = g_refused = g_told = g_answered = false, g_asks = 0; }

CORE_COLD bool vo_command(const char* p, char* o, int cap) {
  if (strncmp(p, "voiceown", 8) != 0 || (p[8] && p[8] != '=')) return false;
  if (cap <= 0) return true;
  if (p[8] == '=') {
    const char* a = p + 9;
    int v = 0;
    if (!strcmp(a, "on") || !strcmp(a, "off")) vo_want(a[1] == 'n');
    else if ((!strcmp(a, "measure") || !strcmp(a, "measure:off")) && vo_board) vo_board->measure(!a[7]);
    else if (!strncmp(a, "lag:", 4) && a[4] >= '0' && a[4] <= '9' && vo_board) {
      for (a += 4; *a >= '0' && *a <= '9' && v < 10000; ++a) v = 10 * v + (*a - '0');
      vo_board->lag(v);
    } else {
      sniprintf(o, cap, CORE_STR("voiceown=on|off|measure|measure:off|lag:FRAMES (48 kHz, until a restart)"));
      return true;
    }
  }
  static const char* const kNames[] = {"off", "no link", "asking", "on", "not told by this Rytm", "asked, nothing came"};
  int n = sniprintf(o, cap, CORE_STR("voiceown: %s"), kNames[vo_state()]);
  if (!vo_board || n < 0 || n >= cap) return true;
  const fx::vo::Owners& w = vo_board->owners();
  const fx::vo::Stats& s = w.stats();
  const uint8_t own = w.Now();
  uint32_t k = 0;
  const int32_t on = vo_board->onset(&k);
  static const char* const kT[4][2] = {{"RS", "CP"}, {"MT", "HT"}, {"CH", "OH"}, {"CY", "CB"}};
  for (int i = 0; i < 4 && n < cap; ++i) n += sniprintf(o + n, cap - n, CORE_STR(" %s"), own == fx::vo::kNone ? "?" : kT[i][own >> i & 1]);
  if (n < cap)
    n += sniprintf(o + n, cap - n, CORE_STR(", changes %u states %u old %u, after the hit %u (%d frames at most), before it by %d at least, lag %d"), (unsigned)s.changes,
                   (unsigned)s.states, (unsigned)s.old, (unsigned)s.late, (int)s.late_max, s.margin_min == 1 << 20 ? 0 : (int)s.margin_min, w.Lag());
  if (k && n < cap) sniprintf(o + n, cap - n, CORE_STR(", stem onsets %u, the last at lag %d"), (unsigned)k, (int)on);
  return true;
}

}  // namespace mod
}  // namespace core
