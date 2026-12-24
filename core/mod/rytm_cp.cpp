// core/mod/rytm_cp.cpp - see rytm_cp.h. Control side only, cold.
#include "mod/rytm_cp.h"

#include "hooks.h"
#include "mod/rytm_out.h"
#include "platform.h"

namespace core {
namespace mod {

namespace {

struct Ask {
  uint8_t bits;
  uint16_t excl;
};
constexpr int kInFlight = 8;

uint8_t g_want = 0;
uint16_t g_excl = 0;
bool g_link = false;      // the mod command is there (the hello's caps)
uint8_t g_can = 0;        // what the hello says the Rytm can offload
bool g_refused = false;   // the mod said no since its hello
Ask g_cur = {0, 0};       // the last ask sent since the hello (nothing in force on the Rytm after a hello: 0, 0)
Ask g_acked = {0, 0};
bool g_have_ack = false;
Ask g_q[kInFlight];       // the asks sent and not answered yet, oldest first (the answers come in order)
int g_nq = 0;

CORE_COLD Ask want_now() {   // what the Rytm is to be asked: only what it can; the mask only while something is on
  Ask a;
  a.bits = (uint8_t)(g_want & g_can);
  a.excl = a.bits ? g_excl : 0;
  return a;
}
CORE_COLD void send(const Ask& a) {
  const uint8_t m[11] = {0xF0, 0x7D, 0x52, 0x54, kHostCmd, 1, kOpCp, a.bits, (uint8_t)(a.excl & 0x7F), (uint8_t)((a.excl >> 7) & 0x1F), 0xF7};
  to_rytm(m, 11);
  if (g_nq == kInFlight) {   // answers lost: forget the oldest
    for (int i = 1; i < kInFlight; ++i) g_q[i - 1] = g_q[i];
    --g_nq;
  }
  g_q[g_nq++] = a;
  g_cur = a;
}

}  // namespace

CORE_COLD void cp_set(int bits, int excl) {
  if (bits < 0 || bits > 3 || excl < 0 || excl > kOffTrackMask) return;
  g_want = (uint8_t)bits, g_excl = (uint16_t)excl;
}
CORE_COLD int cp_want() { return g_want; }
CORE_COLD int cp_excl() { return g_excl; }
CORE_COLD int cp_can() { return g_link ? g_can : 0; }
CORE_COLD bool cp_needs(int bit) { return (g_want & bit) && !(cp_can() & bit); }
CORE_COLD int cp_on() { return g_link && !g_refused && g_have_ack ? g_acked.bits : 0; }
CORE_COLD CpState cp_state() {
  if (!g_want) return kCpOff;
  if (!g_link) return kCpNoLink;
  if (g_refused) return kCpRefused;
  if (g_want & ~cp_can()) return kCpNeedsBuild;
  const Ask a = want_now();
  return g_have_ack && g_acked.bits == a.bits && g_acked.excl == a.excl ? kCpOn : kCpAsking;
}
CORE_COLD const char* cp_state_name(CpState s) {
  static const char* const k[] = {"off", "no link", "refused", "needs build", "asking", "on"};
  return k[s <= kCpOn ? s : 0];
}
CORE_COLD void cp_hello(bool host_cmd, int can) {
  g_link = host_cmd, g_can = (uint8_t)(host_cmd ? can & 3 : 0), g_refused = false;
  g_cur = Ask{0, 0}, g_acked = Ask{0, 0}, g_have_ack = false, g_nq = 0;
}
CORE_COLD void cp_ack(int status) {
  if (g_nq == 0) return;   // an answer to nothing we asked since the hello
  const Ask a = g_q[0];
  for (int i = 1; i < g_nq; ++i) g_q[i - 1] = g_q[i];
  --g_nq;
  if (status) {
    if (!g_refused) log(CORE_STR("cp: the Rytm's mod refused 62: not asked again until its next hello"));
    g_refused = true, g_have_ack = false, g_acked = Ask{0, 0}, g_nq = 0;
    return;
  }
  g_acked = a, g_have_ack = true;
}
CORE_COLD void cp_tick() {
  if (!g_link || g_refused) return;
  const Ask a = want_now();
  if (a.bits != g_cur.bits || a.excl != g_cur.excl) send(a);
}
CORE_COLD int cp_json(char* o, int cap) {
  return sniprintf(o, cap, CORE_STR("{\"want\":%d,\"can\":%d,\"excl\":%d,\"on\":%d,\"state\":\"%s\"}"), g_want, cp_can(), g_excl, cp_on(),
                   cp_state_name(cp_state()));
}
CORE_COLD void cp_reset() {
  g_want = 0, g_excl = 0, g_link = false, g_can = 0, g_refused = false, g_cur = Ask{0, 0}, g_acked = Ask{0, 0}, g_have_ack = false, g_nq = 0;
}

}  // namespace mod
}  // namespace core
