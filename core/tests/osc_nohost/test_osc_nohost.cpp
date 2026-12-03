// core/tests/osc_nohost/test_osc_nohost.cpp - the Pi build of core/osc: SIDECAR_OSC_HOST_TRUST is not defined, so loopback is
// not a trusted peer however the session is configured; only the USB-C cable's peer is, and anyone else needs the code.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osc/session.h"

using namespace core::osc;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

#ifdef SIDECAR_OSC_HOST_TRUST
#error "this test is the build without SIDECAR_OSC_HOST_TRUST"
#endif

static int g_checks = 0;
static bool no_code(void*, uint32_t, const char*) { ++g_checks; return false; }
static int nd(void*) { return 0; }
static bool nodev(void*, int, DevView*) { return false; }
static bool noglobal(void*, GlobalView*) { return false; }
static int g_sent = 0;
static void snd(void*, uint32_t, uint16_t, const uint8_t*, int) { ++g_sent; }

int main() {
  CHECK(trusted_peer(Peer::kUsbC));
  CHECK(!trusted_peer(Peer::kLoopback));
  CHECK(!trusted_peer(Peer::kOther));
  Source src = {nullptr, nd, nodev, noglobal, no_code};
  Session s(snd, nullptr, src, "t");
  s.set_on(true);
  uint8_t b[64];
  Arg a[] = {Arg::I(9000)};
  int n = encode_message(b, sizeof b, kHello, a, 1);
  s.rx(0x7F000001, 5000, Peer::kLoopback, b, n, 1000000);
  CHECK(!s.active() && g_sent == 0 && g_checks == 1);   // loopback went to the code check like anybody
  s.rx(0xAC1F4D02, 5000, Peer::kUsbC, b, n, 3000000);
  CHECK(s.active() && g_checks == 1);
  puts("test_osc_nohost: ok");
  return 0;
}
