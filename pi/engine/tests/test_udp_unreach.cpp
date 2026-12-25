// pi/engine/tests/test_udp_unreach.cpp - a UDP datagram that cannot be sent, in Circle's own code (socket, transport, UDP, network, ICMP, ARP and link
// layer, the real files, patched by pi/circle/circle-udp-unreach.patch; the device, the timer and the log are shim_tcp/udp_stubs.cpp), with ASAN:
//   noroute    a target off the subnet and no gateway: the buffer was deleted twice (CICMPHandler::DestinationUnreachable, then CSocket::SendTo) and
//              the assertion in ~CNetBuffer stopped core 0: the watchdog's reboot, at every boot with such a target saved for OSC out
//   connected  the same with Connect () and Send ()
//   readdress  the own address changes (a DHCP lease) while datagrams wait for ARP: an assertion stopped core 0 when ARP gave up
//   log        a host without the program answers every datagram (ICMP port unreachable), or is gone: one line a minute, not one each
//   works      on the subnet, and off it once there is a gateway: the datagrams go out (passes with and without the patch)
// The Makefile runs each on the patched tree (must pass) and on the unpatched one (all but "works" must fail).
#include <circle/net/arphandler.h>
#include <circle/net/checksumcalculator.h>
#include <circle/net/in.h>
#include <circle/net/linklayer.h>
#include <circle/net/networklayer.h>
#include <circle/net/socket.h>
#include <circle/net/transportlayer.h>
#include <circle/timer.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <cstring>

#include "check.h"
#include "shim_tcp/udp_host.h"

using namespace udphost;
typedef std::vector<unsigned char> Bytes;

static u32 ip (unsigned a, unsigned b, unsigned c, unsigned d) { return a | b << 8 | c << 16 | d << 24; }   // (as CIPAddress takes it)
alignas (64) static char dev[64], sub[64];

struct Net {
  CNetConfig cfg;
  CLinkLayer link{&cfg, (CNetDeviceLayer *) dev};
  CNetworkLayer net{&cfg, &link};
  CTransportLayer tr{&cfg, &net};
  Net () {
    config = &cfg; transport = &tr;
    cfg.SetIPAddress (ip (172, 31, 77, 1));
    cfg.SetNetMask (ip (255, 255, 255, 0));
    CHECK (link.Initialize () && net.Initialize () && tr.Initialize ());
    link.AttachLayer (&net);
  }
  void pass () { link.Process (); net.Process (); tr.Process (); }
};
static int recv_err (CSocket &s) {
  char b[FRAME_BUFFER_SIZE];
  CIPAddress a; u16 p;
  return s.ReceiveFrom (b, sizeof b, MSG_DONTWAIT, &a, &p);
}
static int send_to (CSocket &s, u32 to) { return s.SendTo ("hello", 5, MSG_DONTWAIT, CIPAddress (to), 9000); }
static void arp_reply (const unsigned char *from_ip) {
  Bytes f (60);
  const unsigned char us[6] = {2, 0, 0, 0, 0, 1}, them[6] = {2, 0, 0, 0, 0, 9};
  memcpy (&f[0], us, 6); memcpy (&f[6], them, 6); f[12] = 8; f[13] = 6;
  const unsigned char h[8] = {0, 1, 8, 0, 6, 4, 0, 2};
  memcpy (&f[14], h, 8); memcpy (&f[22], them, 6); memcpy (&f[28], from_ip, 4); memcpy (&f[32], us, 6);
  const unsigned char own[4] = {172, 31, 77, 1};
  memcpy (&f[38], own, 4);
  in.push_back (f);
}
static unsigned udp_frames () { unsigned n = 0; for (auto &f : out) n += f.size () > 23 && f[12] == 8 && f[13] == 0 && f[23] == 17; return n; }
static void port_unreachable (const Bytes &sent) {   // the answer of a host with nothing at the port
  Bytes f (14 + 20 + 8 + 28);
  memcpy (&f[0], &sent[6], 6); memcpy (&f[6], &sent[0], 6); f[12] = 8; f[13] = 0;
  unsigned char *i = &f[14], *c = i + 20;
  i[0] = 0x45; i[3] = 20 + 8 + 28; i[8] = 64; i[9] = 1;
  memcpy (i + 12, &sent[14 + 16], 4); memcpy (i + 16, &sent[14 + 12], 4);
  u16 s = CChecksumCalculator::SimpleCalculate (i, 20); memcpy (i + 10, &s, 2);
  c[0] = 3; c[1] = 3; memcpy (c + 8, &sent[14], 28);
  s = CChecksumCalculator::SimpleCalculate (c, 36); memcpy (c + 2, &s, 2);
  in.push_back (f);
}

static void noroute () {
  Net n;
  CSocket s ((CNetSubSystem *) sub, IPPROTO_UDP);
  CHECK (s.Bind (9001) == 0);
  for (int k = 0; k < 1000; k++) {
    int r = send_to (s, ip (192, 168, 1, 7));
    CHECK (r == 5);
    n.pass ();
    CHECK (recv_err (s) < 0 && recv_err (s) == 0);   // the failure is told once, by the next call
  }
  CHECK (udp_frames () == 0);
  n.cfg.SetIPAddress (ip (0, 0, 0, 0));            // no address (a lease lost): refused before it is built
  CHECK (send_to (s, ip (192, 168, 1, 7)) < 0);
}
static void connected () {
  Net n;
  CSocket s ((CNetSubSystem *) sub, IPPROTO_UDP);
  CHECK (s.Connect (CIPAddress (ip (192, 168, 1, 7)), 9000) >= 0);
  for (int k = 0; k < 10; k++) { CHECK (s.Send ("hello", 5, MSG_DONTWAIT) == 5); n.pass (); (void) recv_err (s); }
}
static void readdress () {
  Net n;
  CSocket s ((CNetSubSystem *) sub, IPPROTO_UDP);
  CHECK (s.Bind (9001) == 0);
  for (int k = 0; k < 5; k++) CHECK (send_to (s, ip (172, 31, 77, 7)) == 5);   // nobody there: they wait for ARP
  n.pass ();
  n.cfg.SetIPAddress (ip (172, 31, 77, 50));
  for (int k = 0; k < 6; k++) { advance (HZ); n.pass (); }
  CHECK (udp_frames () == 0);
}
static void log_lines () {
  Net n;
  CSocket s ((CNetSubSystem *) sub, IPPROTO_UDP);
  CHECK (s.Bind (9001) == 0);
  for (int k = 0; k < 20; k++) (void) send_to (s, ip (172, 31, 77, 7));        // gone: ARP gives up, each datagram fails
  for (int k = 0; k < 6; k++) { advance (HZ); n.pass (); }
  CHECK (recv_err (s) < 0);
  CHECK (lines == 1);
  const unsigned char mac[4] = {172, 31, 77, 2};
  (void) send_to (s, ip (172, 31, 77, 2)); arp_reply (mac); n.pass (); n.pass ();
  CHECK (udp_frames () == 1);
  const Bytes first = out.back ();
  for (int k = 0; k < 600; k++) { port_unreachable (first); n.pass (); CHECK (recv_err (s) < 0); }
  CHECK (lines == 1);
  advance (61 * HZ);
  port_unreachable (first); n.pass ();
  CHECK (lines == 2);
}
static void works () {
  Net n;
  CSocket s ((CNetSubSystem *) sub, IPPROTO_UDP);
  CHECK (s.Bind (9001) == 0);
  const unsigned char mac[4] = {172, 31, 77, 2}, gw[4] = {172, 31, 77, 254};
  CHECK (send_to (s, ip (172, 31, 77, 2)) == 5);
  arp_reply (mac); n.pass (); n.pass ();
  CHECK (udp_frames () == 1 && send_to (s, ip (172, 31, 77, 2)) == 5 && udp_frames () == 2);
  n.cfg.SetDefaultGateway (ip (172, 31, 77, 254));
  CHECK (send_to (s, ip (192, 168, 1, 7)) == 5);
  arp_reply (gw); n.pass (); n.pass ();
  CHECK (udp_frames () == 3 && recv_err (s) == 0);
  CHECK (send_to (s, ip (172, 31, 77, 255)) < 0 && send_to (s, 0xFFFFFFFF) < 0);   // a broadcast is refused
  char b[FRAME_BUFFER_SIZE];                                                       // the own address: it comes back to us, on our port or on nobody's
  CIPAddress a; u16 p;
  for (u16 port : {9001, 9000}) {
    CHECK (s.SendTo ("hello", 5, MSG_DONTWAIT, CIPAddress (ip (172, 31, 77, 1)), port) == 5);
    for (int k = 0; k < 6; k++) { advance (HZ); n.pass (); }
    CHECK (s.ReceiveFrom (b, sizeof b, MSG_DONTWAIT, &a, &p) == (port == 9001 ? 5 : 0));
  }
}

int main (int argc, char **argv) {
  struct { const char *name; void (*fn) (); } all[] = {{"noroute", noroute}, {"connected", connected}, {"readdress", readdress}, {"log", log_lines}, {"works", works}};
  for (auto &t : all) if (argc > 1 && !strcmp (argv[1], t.name)) { t.fn (); return 0; }
  if (argc > 1) return 2;
  for (auto &t : all) {   // each in a process of its own (Circle's statics)
    std::string c = std::string (argv[0]) + " " + t.name;
    CHECK (system (c.c_str ()) == 0);
  }
  puts ("test_udp_unreach: ok");
  return 0;
}
