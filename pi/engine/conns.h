// pi/engine/conns.h - the network connection table's summary for the console's `conns` (portable, header only, no
// allocation: tests/test_conns.cpp). Circle's CTransportLayer::ListConnections writes one text line a connection
// ("PROT LOCAL ADDRESS         FOREIGN ADDRESS       STATE", then "tcp  192.168.77.2:80  192.168.77.1:51234  ESTABLISHED";
// a UDP connection's state is empty) to a device; Tally reads that text as it is written and counts it.
// Every TCP state is counted by name (Circle's own: CTCPConnection::s_pStateName), and the connections on the local
// port kPort (the web server's) apart. The lines kept for the log are the first ones, at most kKeep: the counts always
// cover every connection, however many lines are kept. What it can not see: ListConnections leaves out a TCP connection that is CLOSED, and Circle's cap of 1000 (tcpconnection.cpp
// TCP_MAX_CONNECTIONS, a private count of every CTCPConnection object, a closed one too until the transport layer deletes
// it) is not readable from outside. So "in use" is the connections that are not closed; a refusal at a lower count means
// closed ones are being held.
#pragma once
#include <stddef.h>
#include <string.h>

#if __has_include(<circle/memorymap.h>)   // the kernel: no snprintf, platform_pi.cpp's subset (%u %02u %s)
extern "C" int core_snprintf(char* out, size_t n, const char* fmt, ...);
#define CONNS_FMT core_snprintf
#else
#include <stdio.h>
#define CONNS_FMT snprintf
#endif

namespace conns {

constexpr unsigned kCap = 1000;     // Circle's TCP_MAX_CONNECTIONS (a start over it is answered with a reset)
constexpr unsigned kKeep = 100;     // the first connections' lines kept for the log (the most `conns` can list), the rest only counted
constexpr unsigned kShow = 60;      // lines a plain `conns` lists
constexpr unsigned kLine = 96;      // a line as read (the longest is "tcp  255.255.255.255:65535 255.255.255.255:65535 SYN-RECEIVED")
constexpr unsigned kKept = 64;      // a kept line, the fields one space apart (the longest: 60 characters)
constexpr unsigned kPort = 80;      // the local port counted apart (the web server)

// TTCPState without CLOSED (never listed), in Circle's order: the text it prints, and the lower case the summary shows
constexpr unsigned kStates = 10;
constexpr const char* kStateText[kStates] = {"LISTEN", "SYN-SENT", "SYN-RECEIVED", "ESTABLISHED", "FIN-WAIT-1",
                                             "FIN-WAIT-2", "CLOSE-WAIT", "CLOSING", "LAST-ACK", "TIME-WAIT"};
constexpr const char* kStateShown[kStates] = {"listen", "syn-sent", "syn-received", "established", "fin-wait-1",
                                              "fin-wait-2", "close-wait", "closing", "last-ack", "time-wait"};

// The lines `conns` asks for: "conns" (kShow), "conns all" (kKeep), "conns N" (N lines, 1..kKeep); anything else: false
inline bool parse_limit(const char* cmd, unsigned* n) {
  if (strncmp(cmd, "conns", 5) != 0) return false;
  const char* a = cmd + 5;
  if (*a == 0) return *n = kShow, true;
  if (*a != ' ' && *a != '=') return false;
  ++a;
  while (*a == ' ') ++a;
  if (*a == 0) return *n = kShow, true;
  if (!strcmp(a, "all")) return *n = kKeep, true;
  unsigned v = 0;
  for (const char* d = a; *d; ++d) {
    if (*d < '0' || *d > '9') return false;
    if (v <= kKeep) v = v * 10 + (unsigned)(*d - '0');   // (more digits than that: over the most, clamped below)
  }
  if (v == 0) return false;
  return *n = v > kKeep ? kKeep : v, true;
}

class Tally {
 public:
  // The text ListConnections wrote, in any chunking (a Write is not a line).
  void feed(const char* text, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      char c = text[i];
      if (c == '\n') end_line();
      else if (len_ < kLine - 1) cur_[len_++] = c;
      // (a line longer than kLine: its first kLine - 1 characters are read)
    }
  }
  void finish() { if (len_) end_line(); }   // a last line with no newline

  unsigned total() const { return tcp_ + udp_; }
  unsigned tcp() const { return tcp_; }
  unsigned udp() const { return udp_; }
  unsigned state(unsigned i) const { return i < kStates ? st_[i] : 0; }        // TCP connections in kStateText[i]
  unsigned port_state(unsigned i) const { return i < kStates ? pst_[i] : 0; }   // ... of those on local port kPort
  unsigned port_total() const { return ptot_; }                                 // every TCP connection on it
  unsigned unnamed() const { return tcp_ - named_; }   // a state text that is not one of kStateText (or none)
  unsigned kept() const { return nkept_ < kKeep ? nkept_ : kKeep; }
  const char* line(unsigned i) const { return i < kept() ? kept_[i] : ""; }
  unsigned malformed() const { return bad_; }   // text that was neither the header nor a connection line

  // "conns: 37 in use (tcp 35, udp 2; Circle's cap: 1000 TCP, closed ones not listed)"
  int format(char* out, size_t n) const {
    return CONNS_FMT(out, n, "conns: %u in use (tcp %u, udp %u; Circle's cap: %u TCP, closed ones not listed)", total(), tcp_,
                     udp_, kCap);
  }
  // "conns: tcp: listen 2, established 3, time-wait 30" (the states that are not zero; "other" for an unknown text)
  int format_states(char* out, size_t n) const { return list(out, n, "conns: tcp:", st_, unnamed()); }
  // "conns: port 80: 33 (listen 1, established 2, time-wait 30)"
  int format_port(char* out, size_t n) const {
    char head[32];
    CONNS_FMT(head, sizeof head, "conns: port %u: %u", kPort, ptot_);
    return list(out, n, head, pst_, ptot_ - pnamed_, true);
  }

 private:
  // head, then the states that are not zero, "other" for the unnamed rest; `paren`: in parentheses, and nothing when all are zero
  static int list(char* out, size_t n, const char* head, const unsigned* st, unsigned other, bool paren = false) {
    size_t k = (size_t)CONNS_FMT(out, n, "%s", head);
    if (k >= n) k = n - 1;
    bool any = false;
    for (unsigned i = 0; i <= kStates; ++i) {
      unsigned v = i < kStates ? st[i] : other;
      if (!v) continue;
      const char* sep = !any ? (paren ? " (" : " ") : ", ";
      int w = CONNS_FMT(out + k, n - k, "%s%s %u", sep, i < kStates ? kStateShown[i] : "other", v);
      if (w < 0) break;
      k = (size_t)w < n - k ? k + (size_t)w : n - 1;
      any = true;
    }
    if (!any && !paren) k = (size_t)CONNS_FMT(out + k, n - k, " none") + k;
    if (any && paren && k + 1 < n) out[k++] = ')', out[k] = 0;
    return (int)k;
  }

  void end_line() {
    cur_[len_] = 0;
    // the fields: protocol, local, foreign, state (a UDP line has no state)
    const char* f[4] = {0, 0, 0, 0};
    char* p = cur_;
    int nf = 0;
    while (*p && nf < 4) {
      while (*p == ' ') ++p;
      if (!*p) break;
      f[nf++] = p;
      while (*p && *p != ' ') ++p;
      if (*p) *p++ = 0;
    }
    if (nf == 0) {   // a blank line
    } else if (!strcmp(f[0], "PROT")) {   // the header
    } else if (nf >= 3 && (!strcmp(f[0], "tcp") || !strcmp(f[0], "udp"))) {
      if (f[0][0] == 't') {
        ++tcp_;
        const char* st = nf == 4 ? f[3] : "";
        bool port = local_port(f[1]) == kPort;
        if (port) ++ptot_;
        for (unsigned i = 0; i < kStates; ++i)
          if (!strcmp(st, kStateText[i])) {
            ++st_[i], ++named_;
            if (port) ++pst_[i], ++pnamed_;
            break;
          }
      } else {
        ++udp_;
      }
      if (nkept_ < kKeep) {
        // the line again, as the fields were: single spaces
        char* o = kept_[nkept_];
        size_t k = 0;
        for (int i = 0; i < nf; ++i) {
          for (const char* s = f[i]; *s && k < kKept - 2; ++s) o[k++] = *s;
          if (i + 1 < nf && k < kKept - 2) o[k++] = ' ';
        }
        o[k] = 0;
      }
      ++nkept_;
    } else {
      ++bad_;
    }
    len_ = 0;
  }

  // "192.168.77.2:80" -> 80 (0 when there is no port)
  static unsigned local_port(const char* addr) {
    const char* c = strrchr(addr, ':');
    if (!c) return 0;
    unsigned v = 0;
    for (++c; *c >= '0' && *c <= '9' && v < 100000; ++c) v = v * 10 + (unsigned)(*c - '0');
    return v;
  }

  char cur_[kLine] = {0};
  size_t len_ = 0;
  unsigned tcp_ = 0, udp_ = 0, named_ = 0, ptot_ = 0, pnamed_ = 0, bad_ = 0, nkept_ = 0;
  unsigned st_[kStates] = {0}, pst_[kStates] = {0};
  char kept_[kKeep][kKept] = {{0}};
};

}  // namespace conns
