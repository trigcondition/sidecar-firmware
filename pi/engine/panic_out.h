// pi/engine/panic_out.h - the exception dump's own serial lines (rc2 tester report, 2026-12-16).
// Why: Circle's serial driver is interrupt-driven here (CKernel's m_Serial has the interrupt system): a line goes into a
// 2 KB ring and only the UART's FIFO's worth leaves at once; the rest waits for the TX interrupt. An exception runs with
// interrupts masked and ends in a panic that halts the cores, so the dump stopped after about one FIFO: "except:
// stack[1] is 0x4C27A0" and nothing after it (the PC, ESR, FAR, LR line never left the ring). guard.cpp's exception
// handler now writes the line that matters first, polled, with no allocation (summary, then the stack's code
// addresses), and switches the logger's serial copy to the same polled writer for the rest (CLogTee::Write).
// Portable and header-only: tests/test_panic_out.cpp runs the formatting and the writer on the Mac.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace panic_out {

// A fixed buffer, always 0-terminated, cut at its end (never past it)
struct Buf {
  char* p;
  size_t cap, n;
  Buf(char* out, size_t c) : p(out), cap(c), n(0) { if (cap) p[0] = 0; }
  void ch(char c) {
    if (n + 1 < cap) p[n++] = c, p[n] = 0;
  }
  void str(const char* s) {
    while (s && *s) ch(*s++);
  }
  void hex(uint64_t v) {
    char d[16];
    int k = 0;
    do d[k++] = "0123456789ABCDEF"[v & 15], v >>= 4; while (v);
    str("0x");
    while (k) ch(d[--k]);
  }
  void dec(unsigned v) {
    char d[10];
    int k = 0;
    do d[k++] = (char)('0' + v % 10), v /= 10; while (v);
    while (k) ch(d[--k]);
  }
};

// The first line: core, kind, PC (ELR), ESR with its EC and ISS, FAR, SP, LR, SPSR. Returns its length.
inline size_t summary(char* out, size_t cap, unsigned core, const char* what, uint64_t esr, uint64_t elr, uint64_t far,
                      uint64_t sp, uint64_t lr, uint64_t spsr) {
  Buf b(out, cap);
  b.str("except: core "), b.dec(core), b.str(": "), b.str(what ? what : "?");
  b.str(" PC "), b.hex(elr);
  b.str(" ESR "), b.hex(esr), b.str(" (EC "), b.hex((esr >> 26) & 0x3F), b.str(" ISS "), b.hex(esr & 0x1FFFFFF), b.ch(')');
  b.str(" FAR "), b.hex(far), b.str(" SP "), b.hex(sp), b.str(" LR "), b.hex(lr), b.str(" SPSR "), b.hex(spsr);
  b.ch('\n');
  return b.n;
}

// The stack's code addresses, as Circle's DebugStackTrace picks them (a word in [lo, hi), 4-aligned) among the n words
// from sp, kPerLine to a line: "except: stack 1:0x4C27A0 5:0x..." (the word's index, as "stack[1]"). put(line, length)
// gets each line. Returns how many it found.
// Whether n words from sp may be read: sp 8-aligned and [sp, sp + 8n) inside [lo, hi). A bad SP (a smashed stack, a
// corrupted frame) would fault again in the dump and re-enter the exception handler.
inline bool stack_readable(uint64_t sp, unsigned n, uint64_t lo, uint64_t hi) {
  if (sp & 7 || sp < lo || hi < lo) return false;
  const uint64_t bytes = (uint64_t)n * 8;
  return hi - lo >= bytes && sp <= hi - bytes;
}

template <class Put>
unsigned stack_lines(const uint64_t* sp, unsigned n, uint64_t lo, uint64_t hi, Put put) {
  static const unsigned kPerLine = 6;
  char line[160];
  Buf b(line, sizeof line);
  unsigned found = 0, on_line = 0;
  for (unsigned i = 0; i < n; i++) {
    const uint64_t w = sp[i];
    if (w < lo || w >= hi || (w & 3)) continue;
    if (on_line == 0) b = Buf(line, sizeof line), b.str("except: stack");
    b.ch(' '), b.dec(i), b.ch(':'), b.hex(w);
    found++;
    if (++on_line == kPerLine) b.ch('\n'), put(line, b.n), on_line = 0;
  }
  if (on_line) b.ch('\n'), put(line, b.n);
  if (!found) {
    b = Buf(line, sizeof line), b.str("except: stack: no code address in "), b.dec(n), b.str(" words\n");
    put(line, b.n);
  }
  return found;
}

// Polled out through a PL011-style UART: u.txff() true while its FIFO is full, u.put(c) one character. '\n' goes out as
// "\r\n" (as the driver's ONLCR). Each character waits at most spin polls; on the first one that times out the UART is
// taken as wedged (u.dead set) and nothing more is tried, so a dead port cannot hang the dump. Returns the characters
// of s written.
template <class Uart>
size_t write(Uart& u, const char* s, size_t n, unsigned spin) {
  size_t k = 0;
  for (; k < n && !u.dead; k++) {
    const char c = s[k];
    for (int pass = c == '\n' ? 2 : 1; pass > 0 && !u.dead; pass--) {
      unsigned t = 0;
      while (u.txff() && ++t < spin) {}
      if (t >= spin) {
        u.dead = true;
        break;
      }
      u.put(pass == 2 ? '\r' : c);
    }
  }
  return u.dead ? (k ? k - 1 : 0) : k;
}

}  // namespace panic_out
