// pi/engine/tests/test_conns.cpp - the console's `conns` summary (conns.h): Circle's ListConnections text, written in any
// chunking, counted by protocol and state; the first lines kept for the log.
#include <cstring>
#include <string>

#include "check.h"
#include "conns.h"

static const char kTable[] =
    "PROT LOCAL ADDRESS         FOREIGN ADDRESS       STATE\n"
    "tcp  192.168.77.2:80       0.0.0.0:0             LISTEN\n"
    "tcp  192.168.77.2:7330     0.0.0.0:0             LISTEN\n"
    "tcp  192.168.77.2:80       192.168.77.1:51234    ESTABLISHED\n"
    "tcp  192.168.77.2:80       192.168.77.1:51235    TIME-WAIT\n"
    "tcp  192.168.77.2:80       192.168.77.1:51236    TIME-WAIT\n"
    "tcp  192.168.77.2:80       192.168.77.1:51237    FIN-WAIT-1\n"
    "tcp  192.168.77.2:80       192.168.77.1:51238    SYN-RECEIVED\n"
    "tcp  192.168.77.2:7330     192.168.77.1:51239    SYN-SENT\n"
    "tcp  192.168.77.2:7330     192.168.77.1:51240    FIN-WAIT-2\n"
    "tcp  192.168.77.2:80       192.168.77.1:51241    CLOSE-WAIT\n"
    "tcp  192.168.77.2:80       192.168.77.1:51242    CLOSING\n"
    "tcp  192.168.77.2:7330     192.168.77.1:51243    LAST-ACK\n"
    "udp  192.168.77.2:5353     0.0.0.0:0             \n"
    "udp  192.168.77.2:9000     192.168.77.1:9001     \n";

static unsigned named(const conns::Tally& t, const char* text) {
  for (unsigned i = 0; i < conns::kStates; ++i)
    if (!strcmp(conns::kStateText[i], text)) return t.state(i);
  return 9999;
}
static unsigned on80(const conns::Tally& t, const char* text) {
  for (unsigned i = 0; i < conns::kStates; ++i)
    if (!strcmp(conns::kStateText[i], text)) return t.port_state(i);
  return 9999;
}

static void counts() {
  conns::Tally t;
  t.feed(kTable, strlen(kTable));
  t.finish();
  CHECK(t.total() == 14 && t.tcp() == 12 && t.udp() == 2);
  CHECK(named(t, "LISTEN") == 2 && named(t, "SYN-SENT") == 1 && named(t, "SYN-RECEIVED") == 1);
  CHECK(named(t, "ESTABLISHED") == 1 && named(t, "FIN-WAIT-1") == 1 && named(t, "FIN-WAIT-2") == 1);
  CHECK(named(t, "CLOSE-WAIT") == 1 && named(t, "CLOSING") == 1 && named(t, "LAST-ACK") == 1 && named(t, "TIME-WAIT") == 2);
  CHECK(t.unnamed() == 0 && t.malformed() == 0);
  CHECK(t.port_total() == 8);   // (the local port 80: the listener, established, 2 time-wait, fin-wait-1, syn-received, close-wait, closing)
  CHECK(on80(t, "LISTEN") == 1 && on80(t, "TIME-WAIT") == 2 && on80(t, "SYN-SENT") == 0 && on80(t, "CLOSING") == 1);
  CHECK(t.kept() == 14);
  CHECK(std::string(t.line(0)) == "tcp 192.168.77.2:80 0.0.0.0:0 LISTEN");
  CHECK(std::string(t.line(12)) == "udp 192.168.77.2:5353 0.0.0.0:0");   // (no state: none shown)
  CHECK(std::string(t.line(14)) == "");
  char b[256];
  t.format(b, sizeof b);
  CHECK(std::string(b) == "conns: 14 in use (tcp 12, udp 2; Circle's cap: 1000 TCP, closed ones not listed)");
  t.format_states(b, sizeof b);
  CHECK(std::string(b) == "conns: tcp: listen 2, syn-sent 1, syn-received 1, established 1, fin-wait-1 1, fin-wait-2 1, "
                          "close-wait 1, closing 1, last-ack 1, time-wait 2");
  t.format_port(b, sizeof b);
  CHECK(std::string(b) == "conns: port 80: 8 (listen 1, syn-received 1, established 1, fin-wait-1 1, close-wait 1, closing 1, "
                          "time-wait 2)");
}

static void chunking() {   // the device's Write is called with any piece of the text: byte by byte gives the same count
  conns::Tally a, b;
  a.feed(kTable, strlen(kTable));
  for (size_t i = 0; kTable[i]; ++i) b.feed(kTable + i, 1);
  CHECK(a.total() == b.total() && a.tcp() == b.tcp() && named(a, "TIME-WAIT") == named(b, "TIME-WAIT") && a.port_total() == b.port_total());
  // a last line with no newline is counted by finish()
  conns::Tally c;
  const char* one = "tcp  1.2.3.4:80  5.6.7.8:9  ESTABLISHED";
  c.feed(one, strlen(one));
  CHECK(c.total() == 0);
  c.finish();
  CHECK(c.total() == 1 && named(c, "ESTABLISHED") == 1 && c.port_total() == 1);
}

static void empty_and_odd() {
  conns::Tally e;   // only the header: nothing in use
  const char* h = "PROT LOCAL ADDRESS         FOREIGN ADDRESS       STATE\n";
  e.feed(h, strlen(h));
  e.finish();
  CHECK(e.total() == 0 && e.malformed() == 0 && e.kept() == 0);
  char b[256];
  e.format(b, sizeof b);
  CHECK(strncmp(b, "conns: 0 in use (tcp 0, udp 0", 29) == 0);
  e.format_states(b, sizeof b);
  CHECK(std::string(b) == "conns: tcp: none");
  e.format_port(b, sizeof b);
  CHECK(std::string(b) == "conns: port 80: 0");
  conns::Tally o;   // text that is not a connection is counted apart, never as one
  const char* x = "hello world\n\ntcp\nudp 1:1 2:2 \n";
  o.feed(x, strlen(x));
  o.finish();
  CHECK(o.total() == 1 && o.udp() == 1 && o.malformed() == 2);
  // a TCP line with a state Circle does not print, or none: counted as TCP, "other" in the summary
  conns::Tally u;
  const char* y = "tcp  1.2.3.4:80  5.6.7.8:9  WEIRD\ntcp  1.2.3.4:80  5.6.7.8:10\ntcp  1.2.3.4:81  5.6.7.8:11  CLOSED\n";
  u.feed(y, strlen(y));
  u.finish();
  char b2[256];
  CHECK(u.tcp() == 3 && u.unnamed() == 3 && u.port_total() == 2);
  u.format_states(b2, sizeof b2);
  CHECK(std::string(b2) == "conns: tcp: other 3");
  u.format_port(b2, sizeof b2);
  CHECK(std::string(b2) == "conns: port 80: 2 (other 2)");
  // a port that only ends in 80, an address with no port
  conns::Tally q;
  const char* z = "tcp  1.2.3.4:8080  5.6.7.8:80  LISTEN\ntcp  1.2.3.4  5.6.7.8:80  LISTEN\n";
  q.feed(z, strlen(z));
  q.finish();
  CHECK(q.tcp() == 2 && q.port_total() == 0);
  // a buffer too small for the line is cut, never overrun
  char tiny[24];
  conns::Tally t;
  t.feed(kTable, strlen(kTable));
  t.format_states(tiny, sizeof tiny);
  CHECK(strlen(tiny) < sizeof tiny);
  t.format_port(tiny, sizeof tiny);
  CHECK(strlen(tiny) < sizeof tiny);
}

static void many() {   // a table of 1200 connections: all counted, the first kKeep lines kept
  conns::Tally t;
  for (int i = 0; i < 1200; ++i) {
    char l[96];
    snprintf(l, sizeof l, "tcp  192.168.77.2:80       192.168.77.1:%d    TIME-WAIT\n", 1000 + i);
    t.feed(l, strlen(l));
  }
  CHECK(t.total() == 1200 && named(t, "TIME-WAIT") == 1200 && t.unnamed() == 0 && t.port_total() == 1200);
  CHECK(t.kept() == conns::kKeep && conns::kKeep > 40);   // (the listing is cut, the counts are not)
  CHECK(std::string(t.line(conns::kKeep - 1)).find(":1099 TIME-WAIT") != std::string::npos);
  char b[256];
  t.format(b, sizeof b);
  CHECK(strncmp(b, "conns: 1200 in use (tcp 1200", 28) == 0);
  t.format_port(b, sizeof b);
  CHECK(std::string(b) == "conns: port 80: 1200 (time-wait 1200)");
  // a line far over the buffer is read by its first part and does not overrun
  conns::Tally l;
  std::string long_line = "tcp  " + std::string(300, 'x') + " y ESTABLISHED\n";
  l.feed(long_line.data(), long_line.size());
  CHECK(l.total() <= 1 && l.malformed() <= 1);
}

static void limits() {   // the command's argument: how many lines to list
  unsigned n = 7;
  CHECK(conns::parse_limit("conns", &n) && n == conns::kShow);
  CHECK(conns::parse_limit("conns all", &n) && n == conns::kKeep);
  CHECK(conns::parse_limit("conns 25", &n) && n == 25);
  CHECK(conns::parse_limit("conns=25", &n) && n == 25);
  CHECK(conns::parse_limit("conns 100000", &n) && n == conns::kKeep);   // (clamped)
  CHECK(conns::parse_limit("conns  ", &n) && n == conns::kShow);
  n = 7;
  CHECK(!conns::parse_limit("conns 0", &n) && !conns::parse_limit("conns x", &n) && !conns::parse_limit("conns -1", &n));
  CHECK(!conns::parse_limit("connsx", &n) && !conns::parse_limit("conns 5x", &n) && !conns::parse_limit("conn", &n));
  CHECK(n == 7);   // (a refusal leaves it alone)
  CHECK(conns::parse_limit("conns 99999999999999999999", &n) && n == conns::kKeep);   // (no overflow)
}

int main() {
  counts();
  chunking();
  empty_and_odd();
  many();
  limits();
  printf("test_conns: PASS\n");
  return 0;
}
