// core/mod/rytm_icl.cpp - see rytm_icl.h. Control side only, cold. Integer printf only (sniprintf, tenths).
#include "mod/rytm_icl.h"

#if CORE_POLY
#include <string.h>

#include "hooks.h"
#include "mod/rytm_load.h"
#include "mod/rytm_out.h"
#include "mod/rytm_param.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

IclAns g_ans;
bool g_known = false, g_refused = false;
int g_asked = -1;   // the last command sent (-1: none)

CORE_COLD uint32_t word(const uint8_t* p) {
  return (uint32_t)(p[0] & 0x0F) << 28 | (uint32_t)p[1] << 21 | (uint32_t)p[2] << 14 | (uint32_t)p[3] << 7 | p[4];
}
// table >= 0: the lock's table byte (0 table 0, 1 table 1: a firmware with the switch, caps bit 3); -1: none, the form
// every firmware knows
CORE_COLD void send_cmd(int cmd, int table = -1) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpIcl, (uint8_t)cmd, (uint8_t)table, 0xF7};
  if (table < 0) {
    uint8_t o[9];
    memcpy(o, m, 8), o[8] = 0xF7;
    to_rytm(o, 9);
  } else {
    to_rytm(m, (int)sizeof m);
  }
  g_asked = cmd;
}
// counts of the Rytm's bus clock (132 MHz) in tenths of a us
CORE_COLD uint32_t us10(uint32_t c) { return (uint32_t)(((uint64_t)c * 10u + 66u) / 132u); }

}  // namespace

CORE_COLD bool icl_decode(const uint8_t* b, int n, IclAns* out) {
  if (n != 2 + 5 * kIclWords || b[0] != kIclVer || b[1] != kIclWords) return false;
  uint32_t w[kIclWords];
  for (int i = 0; i < kIclWords; ++i) w[i] = word(b + 2 + 5 * i);
  IclAns& o = *out;
  o.seq = w[0], o.caps = w[1], o.state = w[2], o.applies = w[3], o.offs = w[4], o.tab_os = w[5], o.tab_n = w[6];
  o.cmd = w[7], o.res = w[8], o.t_apply = w[9], o.p_res = w[10], o.p_sram = w[11], o.p_ddr = w[12], o.spa = w[13];
  return true;
}

CORE_COLD void icl_answer(const uint8_t* b, int n) {
  IclAns a;
  if (!icl_decode(b, n, &a)) {
    log(CORE_STR("icl: a malformed 2D 01 64 (%d bytes)"), n);
    return;
  }
  g_ans = a, g_known = true, g_refused = false;
  char l[160];
  icl_line(l, sizeof l);
  log(CORE_STR("%s"), l);
}

CORE_COLD void icl_ack(int status) {
  if (!status) return;
  g_refused = true;
  log(CORE_STR("icl: the Rytm refused icl %d (%d): its firmware has no I-cache lock, or not this command"), g_asked,
      status);
}

CORE_COLD int icl_line(char* b, int cap) {
  if (!g_known)   // lockable: the meter's last window says this firmware has the lock (rytm_load.h kLoadIclCaps)
    return sniprintf(b, cap, "icl: unknown%s%s%s", load_windows() && load_last().flags & kLoadIclCaps ? " lockable" : "",
                     g_refused ? " refused" : "", !rp_on() ? " nolink" : "");
  const IclAns& a = g_ans;
  uint32_t t = us10(a.t_apply);
  // " tbl 0|1": the lock's table, on a Rytm that has the switch (caps bit 3) and while the lock is on (state 1 table 0, 2 table 1)
  char tb[12] = "";
  if (a.caps & kIclCapTable && a.state) sniprintf(tb, sizeof tb, " tbl %u", a.state >= 2 ? 1u : 0u);
  int n = sniprintf(b, cap, "icl: %s applies %u offs %u table %u/%u apply %u.%uus caps %u%s%s",
                    a.state ? "on" : "off", (unsigned)a.applies, (unsigned)a.offs, (unsigned)a.tab_os, (unsigned)a.tab_n,
                    (unsigned)(t / 10), (unsigned)(t % 10), (unsigned)a.caps, tb, g_refused ? " refused" : "");
  uint32_t r = a.p_res & 0xFF;
  if (r && n < cap) {   // the last SRAM fetch probe: "probe sram 9.0us ddr 9.0us", "probe no (vector 2) ddr 9.0us"
    uint32_t s = us10(a.p_sram), d = us10(a.p_ddr);
    if (r == 1)
      n += sniprintf(b + n, cap - n, " probe sram %u.%uus ddr %u.%uus", (unsigned)(s / 10), (unsigned)(s % 10),
                     (unsigned)(d / 10), (unsigned)(d % 10));
    else if (r == 4)
      n += sniprintf(b + n, cap - n, " probe no (vector %u) ddr %u.%uus", (unsigned)(a.p_res >> 8 & 0xFF),
                     (unsigned)(d / 10), (unsigned)(d % 10));
    else
      n += sniprintf(b + n, cap - n, " probe failed %u (vector %u)", (unsigned)r, (unsigned)(a.p_res >> 8 & 0xFF));
  }
  uint32_t s = a.spa;
  if (s && n < cap) {   // the last cache-push check: A (by set and way) 2 = reached memory, B (by address) 3 = reached
    if (s >> 16 == 2) {
      n += sniprintf(b + n, cap - n, " push not run (the lock on)");
    } else {
      // read from A: B runs after A, so once A's push put 2 in memory B reads 2 or 3 under either reading (a
      // set-and-way CPUSHL takes B's address as way 0 of the same set: 3 when the line sat there). A 2: by set and way
      // (or the line never stayed dirty in the data cache, as without a cache model: then the check cannot tell);
      // A 1 and B 3: by address; A 1 and B 1: neither push reached memory; A 1 and B 2: not a result the check makes
      unsigned sw = s & 0xFF, ad = s >> 8 & 0xFF;
      const char* k = sw == 2 ? "by set and way" : sw == 1 && ad == 3 ? "by address" : sw == 1 && ad == 1 ? "neither"
                    : "unexpected";
      n += sniprintf(b + n, cap - n, " push %s (set and way %u, address %u)", k, sw, ad);
    }
  }
  return n;
}

CORE_COLD bool icl_command(const char* p, char* out, int cap) {
  if (strncmp(p, "icl", 3) != 0 || (p[3] && p[3] != '=')) return false;
  if (cap <= 0) return true;
  out[0] = 0;
  const char* a = p[3] ? p + 4 : "";
  int table = -1;   // icl=on:0 / icl=on:1: the table byte; icl=on sends none
  if (!strcmp(a, "on:0")) a = "on", table = 0;
  else if (!strcmp(a, "on:1")) a = "on", table = 1;
  int cmd = !*a ? -1 : !strcmp(a, "on") ? kIclOn : !strcmp(a, "off") ? kIclOff : !strcmp(a, "state") ? kIclState
          : !strcmp(a, "probe") ? kIclProbe : !strcmp(a, "spa") ? kIclSpa : -2;
  if (cmd == -2) {
    sniprintf(out, cap, "icl | icl=on[:0|1] | icl=off | icl=state | icl=probe | icl=spa");
    return true;
  }
  if (table >= 0 && g_known && !(g_ans.caps & kIclCapTable)) {   // (no answer yet: sent, a test build's)
    sniprintf(out, cap, "icl: the Rytm has no table switch (icl=on)");
    return true;
  }
  if (cmd >= 0) {
    if (!rp_on()) {
      sniprintf(out, cap, "icl: no Rytm link");
      return true;
    }
    send_cmd(cmd, table);
    sniprintf(out, cap, "icl: asked (%s%s); the Rytm's answer comes as an icl: line", a, table == 0 ? ":0" : table == 1 ? ":1" : "");
    return true;
  }
  icl_line(out, cap);
  return true;
}

CORE_COLD bool icl_known() { return g_known; }
CORE_COLD bool icl_refused() { return g_refused; }
CORE_COLD const IclAns& icl_last() { return g_ans; }
CORE_COLD void icl_reset() {
  g_ans = IclAns();
  g_known = g_refused = false;
  g_asked = -1;
}

}  // namespace mod
}  // namespace core
#endif
