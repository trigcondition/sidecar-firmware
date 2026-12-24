// pi/engine/tests/test_tcp_closewait.cpp - Circle's TCP close handling (lib/net/tcpconnection.cpp, the real file, patched by
// pi/circle/circle-tcp-closewait.patch, circle-tcp-finretx.patch and circle-tcp-timeouts.patch):
//  - a peer FIN that arrives between our Close () and the sending of our own FIN (closewait patch);
//  - a retransmission of our FIN must not set the state again (finretx patch);
//  - TIME-WAIT and FIN-WAIT-2 end after 10 s, not before (timeouts patch, our own tuning).
// The peer is played by the test (segments built here, checksums by Circle's own calculator); the connection's output is read
// back from the stubbed network layer (shim_tcp/tcp_stubs.cpp), the clock and the timers are driven by the test.
// Without the closewait patch the first scenario ends in FIN-WAIT-1 (not LAST-ACK); with it alone the retransmission scenarios
// R1-R3 end in FIN-WAIT-2 (a TCB that waits for a FIN it has already seen); without the timeouts patch the two timeout
// scenarios find the connection still there after 10 s. The Makefile runs the test against every tree with one patch left out.
#include <circle/net/tcpconnection.h>
#include <circle/net/networklayer.h>
#include <circle/net/netconfig.h>
#include <circle/net/netbuffer.h>
#include <circle/net/ipaddress.h>
#include <circle/net/checksumcalculator.h>
#include <circle/net/in.h>
#include <circle/net/socket.h>
#include <circle/util.h>

#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "shim_tcp/tcp_host.h"

namespace {
const unsigned kFIN = 1 << 8, kSYN = 1 << 9, kRST = 1 << 10, kACK = 1 << 12;
const u16 kPeerPort = 51234, kOwnPort = 80;

struct Hdr {
  u16 sport, dport;
  u32 seq, ack;
  u16 off_flags;
  u16 window, checksum, urgent;
} __attribute__((packed));

struct Seg { unsigned flags; u32 seq, ack; size_t len; };

u16 swap16(u16 v) { return (u16)((v << 8) | (v >> 8)); }
u32 swap32(u32 v) { return __builtin_bswap32(v); }

struct Peer {
  CIPAddress peer_ip{(u32) 0xC0A84D01}, own_ip{(u32) 0xC0A84D02};
  CNetConfig* cfg = (CNetConfig*)this;   // never dereferenced: only GetIPAddress () is called, and it is stubbed
  CNetworkLayer* nl = (CNetworkLayer*)this;
  CTCPConnection* c = nullptr;
  u32 peer_seq = 1000, iss = 0;
  size_t seen = 0;                        // segments of tcphost::sent already read

  Peer() { tcphost::reset(); c = new CTCPConnection(cfg, nl, kOwnPort); }
  // a connection that ends in TIME-WAIT is closed by its timer, as in the kernel, before Circle's destructor checks the state
  ~Peer() { if (state() != "CLOSED") tcphost::fire_timers(); delete c; }

  void to_server(unsigned flags, u32 seq, u32 ack, size_t len = 0) {
    std::vector<unsigned char> b(sizeof(Hdr) + len, 'x');
    Hdr h{};
    h.sport = swap16(kPeerPort); h.dport = swap16(kOwnPort);
    h.seq = swap32(seq); h.ack = swap32(flags & kACK ? ack : 0);
    h.off_flags = (u16)((5 << 4) | flags);
    h.window = swap16(8192);
    std::memcpy(b.data(), &h, sizeof h);
    CChecksumCalculator sum(peer_ip, own_ip, IPPROTO_TCP);
    h.checksum = sum.Calculate(b.data(), (unsigned)b.size());
    std::memcpy(b.data(), &h, sizeof h);
    CNetBuffer* nb = new CNetBuffer(CNetBuffer::Receive, b.size(), b.data());
    CIPAddress s(peer_ip), r(own_ip);
    CHECK(c->PacketReceived(nb, s, r, IPPROTO_TCP) == 1);
  }
  // the next segment the connection sent since the last call
  Seg from_server() {
    CHECK(seen < tcphost::sent.size());
    const auto& v = tcphost::sent[seen++].bytes;
    Hdr h;
    std::memcpy(&h, v.data(), sizeof h);
    return Seg{h.off_flags & 0x1F00u, swap32(h.seq), swap32(h.ack), v.size() - ((h.off_flags >> 4) & 0xF) * 4};
  }
  bool quiet() const { return seen == tcphost::sent.size(); }
  std::string state() const { return c->GetStateName(); }

  // handshake: SYN, SYN+ACK, ACK
  void establish() {
    to_server(kSYN, peer_seq, 0);
    Seg sa = from_server();
    CHECK((sa.flags & (kSYN | kACK)) == (kSYN | kACK) && sa.ack == peer_seq + 1);
    iss = sa.seq;
    peer_seq++;
    to_server(kACK, peer_seq, iss + 1);
    CHECK(state() == "ESTABLISHED");
  }
  // the server answers with n bytes and closes at once (as the HTTP daemon does); returns after the data left
  void respond_and_close(size_t n) {
    std::vector<unsigned char> body(n, 'r');
    CHECK(c->Send(new CNetBuffer(CNetBuffer::TCPSend, n, body.data()), 0) == (int)n);
    CHECK(c->Close() == 0);
    CHECK(state() == "ESTABLISHED");        // the FIN is queued, the state is unchanged until it is sent
    for (int i = 0; i < 4; i++) c->Process();
    Seg d = from_server();
    CHECK(d.len == n && d.seq == iss + 1 && !(d.flags & kFIN));
    CHECK(quiet());                         // no FIN while the data is unacknowledged
  }
  void process() { for (int i = 0; i < 4; i++) c->Process(); }
};
}  // namespace

// A client that closes at Content-Length (curl): its FIN|ACK reaches us before our FIN is sent.
static void client_fin_before_our_fin() {
  Peer p;
  p.establish();
  p.respond_and_close(100);
  p.to_server(kFIN | kACK, p.peer_seq, p.iss + 1 + 100);
  CHECK(p.state() == "CLOSE-WAIT");
  Seg a = p.from_server();
  CHECK(a.flags == kACK && a.ack == p.peer_seq + 1);   // the FIN is acknowledged
  p.process();
  Seg f = p.from_server();
  CHECK((f.flags & kFIN) && f.seq == p.iss + 1 + 100);
  CHECK(p.state() == "LAST-ACK");                       // not FIN-WAIT-1: the peer's FIN is already in (RFC 793)
  p.to_server(kACK, p.peer_seq + 1, p.iss + 1 + 100 + 1);
  CHECK(p.state() == "CLOSED");                         // one ACK frees the connection: no FIN-WAIT-2, no 60 s wait
}

// The same, with the FIN and the ACK of the response in separate segments (ACK first, then FIN after our FIN has left):
// the order that was always right.
static void client_waits_for_our_fin() {
  Peer p;
  p.establish();
  p.respond_and_close(100);
  p.to_server(kACK, p.peer_seq, p.iss + 1 + 100);
  CHECK(p.state() == "ESTABLISHED");
  p.process();
  Seg f = p.from_server();
  CHECK((f.flags & kFIN));
  CHECK(p.state() == "FIN-WAIT-1");
  p.to_server(kACK, p.peer_seq, p.iss + 1 + 100 + 1);
  CHECK(p.state() == "FIN-WAIT-2");
  p.to_server(kFIN | kACK, p.peer_seq, p.iss + 1 + 100 + 1);
  CHECK(p.state() == "TIME-WAIT");
  Seg a = p.from_server();
  CHECK(a.flags == kACK);
  CHECK(p.quiet());
}

// The peer's FIN while our FIN is out and not yet acknowledged (simultaneous close): CLOSING, then TIME-WAIT.
static void simultaneous_close() {
  Peer p;
  p.establish();
  p.respond_and_close(100);
  p.to_server(kACK, p.peer_seq, p.iss + 1 + 100);
  p.process();
  CHECK((p.from_server().flags & kFIN));
  CHECK(p.state() == "FIN-WAIT-1");
  p.to_server(kFIN | kACK, p.peer_seq, p.iss + 1 + 100);       // its FIN, our FIN not acknowledged
  CHECK(p.state() == "CLOSING");
  p.to_server(kACK, p.peer_seq + 1, p.iss + 1 + 100 + 1);
  CHECK(p.state() == "TIME-WAIT");
}

// The peer closes first and we close afterwards (Close () in CLOSE-WAIT chose LAST-ACK already): unchanged.
static void close_after_peer_fin() {
  Peer p;
  p.establish();
  p.to_server(kFIN | kACK, p.peer_seq, p.iss + 1);
  CHECK(p.state() == "CLOSE-WAIT");
  CHECK(p.from_server().flags == kACK);
  CHECK(p.c->Close() == 0);
  CHECK(p.state() == "CLOSE-WAIT");
  p.process();
  CHECK((p.from_server().flags & kFIN));
  CHECK(p.state() == "LAST-ACK");
  p.to_server(kACK, p.peer_seq + 1, p.iss + 2);
  CHECK(p.state() == "CLOSED");
}

// A peer FIN with no Close () of ours queued: the state after our later FIN must still come from that Close ().
static void peer_fin_then_late_close() {
  Peer p;
  p.establish();
  p.to_server(kFIN | kACK, p.peer_seq, p.iss + 1);
  CHECK(p.state() == "CLOSE-WAIT");
  p.process();
  CHECK(p.state() == "CLOSE-WAIT");        // nothing queued: no FIN is sent by itself
  CHECK(p.from_server().flags == kACK && p.quiet());
  CHECK(p.c->Close() == 0);
  p.process();
  CHECK(p.state() == "LAST-ACK");
  CHECK((p.from_server().flags & kFIN));
  p.to_server(kACK, p.peer_seq + 1, p.iss + 2);
  CHECK(p.state() == "CLOSED");
}

static const unsigned kRetx = 1, kTW = 2;   // TTCPTimer: TCPTimerRetransmission, TCPTimerTimeWait

// common start of the retransmission scenarios: the response is acknowledged by a separate pure ACK (as a browser's or curl's
// kernel does), our FIN goes out: FIN-WAIT-1
static void to_finwait1(Peer& p) {
  p.establish();
  p.respond_and_close(100);
  p.to_server(kACK, p.peer_seq, p.iss + 1 + 100);
  p.process();
  Seg f = p.from_server();
  CHECK((f.flags & kFIN) && f.seq == p.iss + 1 + 100);
  CHECK(p.state() == "FIN-WAIT-1");
}

// R1: crossing close (the peer's FIN overtakes our ACK of nothing: its ACK covers the data only). Its ACK of our FIN does not
// reach us within the RTO, so our FIN is sent again: the state must stay CLOSING and the late ACK must end in TIME-WAIT.
// Without the finretx patch the resend puts CLOSING back to FIN-WAIT-1 and the ACK then gives FIN-WAIT-2 (60 s).
static void r1_retransmit_in_closing() {
  Peer p; to_finwait1(p);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  p.to_server(kFIN | kACK, S, F);
  CHECK(p.state() == "CLOSING");
  Seg a = p.from_server();
  CHECK(a.flags == kACK && a.ack == S + 1);              // its FIN is acknowledged: the peer reaches TIME_WAIT
  tcphost::fire_timer(kRetx);                            // the RTO: no ACK of our FIN yet
  p.process();
  Seg f2 = p.from_server();
  CHECK((f2.flags & kFIN) && f2.seq == F);               // the same FIN again
  CHECK(p.state() == "CLOSING");
  p.to_server(kACK, S + 1, F + 1);                       // the peer (in TIME_WAIT) acknowledges it
  CHECK(p.state() == "TIME-WAIT");
  p.to_server(kFIN | kACK, S, F + 1);                    // a repeated peer FIN (seq = RCV.NXT-1) is only acknowledged
  CHECK(p.state() == "TIME-WAIT");
}

// R2: our first FIN never arrives; the peer's FIN does (CLOSING), our ACK of it reaches the peer; the RTO resends our FIN
// and the ACK of that one comes back.
static void r2_first_fin_lost() {
  Peer p; to_finwait1(p);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  p.to_server(kFIN | kACK, S, F);
  CHECK(p.state() == "CLOSING");
  p.from_server();
  tcphost::fire_timer(kRetx);
  p.process();
  CHECK((p.from_server().flags & kFIN));
  CHECK(p.state() == "CLOSING");
  p.to_server(kACK, S + 1, F + 1);
  CHECK(p.state() == "TIME-WAIT");
}

// R3: the RTO fires in FIN-WAIT-1 (our FIN is queued again) and the peer's FIN arrives before the net task sends it:
// CLOSING; the resend must keep it there.
static void r3_rto_then_peer_fin() {
  Peer p; to_finwait1(p);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  tcphost::fire_timer(kRetx);
  p.to_server(kFIN | kACK, S, F);
  CHECK(p.state() == "CLOSING");
  p.from_server();
  p.process();
  CHECK((p.from_server().flags & kFIN));
  CHECK(p.state() == "CLOSING");
  p.to_server(kACK, S + 1, F + 1);
  CHECK(p.state() == "TIME-WAIT");
}

// C1: the RTO fires in FIN-WAIT-1 and the peer has not sent its FIN: the resend stays FIN-WAIT-1, then the normal path.
static void c1_retransmit_in_finwait1() {
  Peer p; to_finwait1(p);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  tcphost::fire_timer(kRetx);
  p.process();
  CHECK((p.from_server().flags & kFIN) && p.state() == "FIN-WAIT-1");
  p.to_server(kACK, S, F + 1);
  CHECK(p.state() == "FIN-WAIT-2");
  p.to_server(kFIN | kACK, S, F + 1);
  CHECK(p.state() == "TIME-WAIT");
}

// Regression guards for the closewait patch: the cases next to the one it changes.

// our FIN in LAST-ACK is retransmitted (the final ACK was lost): same state, same sequence number; a retransmitted peer FIN in
// LAST-ACK is only acknowledged
static void last_ack_retransmission() {
  Peer p; p.establish(); p.respond_and_close(100);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  p.to_server(kFIN | kACK, S, F);
  p.from_server();
  p.process();
  CHECK((p.from_server().flags & kFIN) && p.state() == "LAST-ACK");
  tcphost::fire_timer(kRetx);
  p.process();
  Seg f2 = p.from_server();
  CHECK((f2.flags & kFIN) && f2.seq == F && p.state() == "LAST-ACK");
  p.to_server(kFIN | kACK, S, F);                        // the peer's FIN again (seq = RCV.NXT-1)
  CHECK(p.state() == "LAST-ACK");
  CHECK(p.from_server().flags == kACK);
  p.to_server(kACK, S + 1, F + 1);
  CHECK(p.state() == "CLOSED");
}

// the peer's FIN arrives while response data is still unacknowledged: CLOSE-WAIT, no FIN while the data is in flight, the data is
// resent by the RTO, and our FIN follows its ACK as LAST-ACK
static void unacked_data_then_peer_fin() {
  Peer p; p.establish(); p.respond_and_close(100);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  p.to_server(kFIN | kACK, S, p.iss + 1);                // FIN, but it does not acknowledge the data
  CHECK(p.state() == "CLOSE-WAIT");
  CHECK(p.from_server().flags == kACK);
  p.process();
  CHECK(p.quiet());                                      // no FIN: the TX queue is not empty
  tcphost::fire_timer(kRetx);
  p.process();
  Seg d = p.from_server();
  CHECK(d.len == 100 && d.seq == p.iss + 1 && !(d.flags & kFIN));
  p.to_server(kACK, S + 1, F);                           // now the data is acknowledged
  p.process();
  CHECK((p.from_server().flags & kFIN));
  CHECK(p.state() == "LAST-ACK");
  p.to_server(kACK, S + 1, F + 1);
  CHECK(p.state() == "CLOSED");
}

// a peer RST ends the connection at once, in CLOSE-WAIT with our FIN queued and in LAST-ACK
static void peer_rst() {
  {
    Peer p; p.establish(); p.respond_and_close(100);
    u32 S = p.peer_seq;
    p.to_server(kFIN | kACK, S, p.iss + 1);              // CLOSE-WAIT, our FIN queued behind unacknowledged data
    CHECK(p.state() == "CLOSE-WAIT");
    p.to_server(kRST | kACK, S + 1, p.iss + 1);
    CHECK(p.state() == "CLOSED");
  }
  {
    Peer p; p.establish(); p.respond_and_close(100);
    u32 S = p.peer_seq, F = p.iss + 1 + 100;
    p.to_server(kFIN | kACK, S, F);
    p.process();
    CHECK(p.state() == "LAST-ACK");
    p.to_server(kRST | kACK, S + 1, F + 1);
    CHECK(p.state() == "CLOSED");
  }
}

// Close () before the handshake is complete (SYN-RECEIVED), then the peer's FIN|ACK carrying the handshake ACK
static void syn_received_close() {
  Peer p;
  p.to_server(kSYN, p.peer_seq, 0);
  Seg sa = p.from_server();
  p.iss = sa.seq;
  p.peer_seq++;
  CHECK(p.state() == "SYN-RECEIVED");
  CHECK(p.c->Close() == 0);
  p.to_server(kFIN | kACK, p.peer_seq, p.iss + 1);
  CHECK(p.state() == "CLOSE-WAIT");
  p.process();
  Seg f;
  do { f = p.from_server(); } while (!(f.flags & kFIN) && !p.quiet());
  CHECK((f.flags & kFIN));
  CHECK(p.state() == "LAST-ACK");
  p.to_server(kACK, p.peer_seq + 1, p.iss + 2);
  CHECK(p.state() == "CLOSED");
}

// The timeouts patch: TIME-WAIT and FIN-WAIT-2 end after 10 s, and not a tick before.
static void time_wait_timeout() {
  Peer p; to_finwait1(p);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  p.to_server(kFIN | kACK, S, F);
  p.to_server(kACK, S + 1, F + 1);
  CHECK(p.state() == "TIME-WAIT" && tcphost::live_timers(kTW) == 1);
  tcphost::advance(10 * HZ - 1);
  CHECK(p.state() == "TIME-WAIT");
  tcphost::advance(1);
  CHECK(p.state() == "CLOSED");
}
static void fin_wait_2_timeout() {
  Peer p; to_finwait1(p);
  u32 S = p.peer_seq, F = p.iss + 1 + 100;
  p.to_server(kACK, S, F + 1);
  CHECK(p.state() == "FIN-WAIT-2" && tcphost::live_timers(kTW) == 1);
  tcphost::advance(10 * HZ - 1);
  CHECK(p.state() == "FIN-WAIT-2");
  tcphost::advance(1);
  CHECK(p.state() == "CLOSED");
}

int main() {
  client_fin_before_our_fin();
  client_waits_for_our_fin();
  simultaneous_close();
  close_after_peer_fin();
  peer_fin_then_late_close();
  last_ack_retransmission();
  unacked_data_then_peer_fin();
  peer_rst();
  syn_received_close();
  c1_retransmit_in_finwait1();
  r1_retransmit_in_closing();
  r2_first_fin_lost();
  r3_rto_then_peer_fin();
  time_wait_timeout();
  fin_wait_2_timeout();
  printf("test_tcp_closewait: ok\n");
  return 0;
}
