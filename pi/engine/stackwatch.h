// pi/engine/stackwatch.h - the control core's FIFO refill, bounded, and a watch on the stack memory around it (portable:
// pi/engine/tests/test_stackwatch.cpp). Why (rc2 hang, 2026-12-16 20:51, notes/reports/rc2-hang-2051.md): core 3's
// refill loop (cores.cpp Control) read the FIFO's level through two pointers the compiler had spilled into its stack
// frame. Something overwrote them: they then read "0" while the real FIFO stayed full, so the loop rendered blocks for
// ever (the log: fifo 2048, 26x the block rate, pass max 0, MIDI lost) until the Pi was reset. Two things here:
//   - fill(): the refill with a bound no real refill reaches (more blocks than the whole FIFO holds), so a wrong view
//     of the FIFO costs one pass, not the engine; the caller logs the first runaway. level_mismatch(): the loop's own
//     level read against a fresh one.
//   - Watch: words that never change once the control loop runs (its own frame record, and its callers' frames up to
//     the stack's top) snapshotted and checked after each section of the pass: a change names the section that ran and
//     the word, so the next hang says who wrote there. paint() / used_bytes(): core 0's IRQ stack, painted at boot, its
//     deepest use since (its bottom borders core 3's stack top: Circle's memorymap64.h).
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace stackwatch {

// more blocks of 12 than the FIFO (2048 frames) holds, plus one: a refill never renders that many in one pass
constexpr unsigned kMaxFill = 2048 / 12 + 2;

// Renders while level() + block <= target, at most max blocks. *runaway: the bound ended it (the view is wrong).
template <class Level, class Render>
inline unsigned fill(Level level, Render render, unsigned target, unsigned block, unsigned max, bool* runaway) {
  unsigned n = 0;
  *runaway = false;
  while (level() + block <= target) {
    if (n >= max) {
      *runaway = true;
      break;
    }
    render();
    ++n;
  }
  return n;
}

// The control loop's level read (through addresses its frame keeps) against a fresh one made just after, before any
// push: only the consumer (core 0's USB OUT, 7 frames a pull) moves the FIFO between them, and only down. Fresh above
// the loop's view, or far below it, = the loop's view is wrong (rc2: 0 read for a full 2048).
constexpr unsigned kLevelSlack = 64;
inline bool level_mismatch(unsigned loop_view, unsigned fresh) {
  return fresh > loop_view || loop_view - fresh > kLevelSlack;
}

struct Hit {
  unsigned region;   // 0: the first region (the loop's frame record), 1: the second (its callers' frames)
  unsigned index;    // the word in that region
  uintptr_t addr;
  uint64_t was, now;
};

class Watch {
 public:
  static const unsigned kMax = 48;   // words a region (the copy is kept here)
  void arm(const volatile uint64_t* a, unsigned na, const volatile uint64_t* b, unsigned nb) {
    r_[0] = a, n_[0] = na < kMax ? na : kMax;
    r_[1] = b, n_[1] = nb < kMax ? nb : kMax;
    rearm();
  }
  void rearm() {
    for (unsigned k = 0; k < 2; ++k)
      for (unsigned i = 0; i < n_[k]; ++i) copy_[k][i] = r_[k][i];
    armed_ = true;
  }
  bool armed() const { return armed_; }
  // the first word that differs from the snapshot
  bool check(Hit* h) const {
    if (!armed_) return false;
    for (unsigned k = 0; k < 2; ++k)
      for (unsigned i = 0; i < n_[k]; ++i) {
        const uint64_t v = r_[k][i];
        if (v != copy_[k][i]) {
          *h = Hit{k, i, (uintptr_t)&r_[k][i], copy_[k][i], v};
          return true;
        }
      }
    return false;
  }

 private:
  const volatile uint64_t* r_[2] = {nullptr, nullptr};
  unsigned n_[2] = {0, 0};
  uint64_t copy_[2][kMax] = {};
  bool armed_ = false;
};

constexpr uint64_t kPaint = 0x57AC57AC57AC57ACull;
inline void paint(volatile uint64_t* p, unsigned n) {
  for (unsigned i = 0; i < n; ++i) p[i] = kPaint;
}
// a stack growing down from p[n]: bytes from the top down to the lowest word not holding the paint
inline unsigned used_bytes(const volatile uint64_t* p, unsigned n) {
  for (unsigned i = 0; i < n; ++i)
    if (p[i] != kPaint) return (n - i) * 8;
  return 0;
}

// "0x010ffd40: w0 w1 ..." (up to 4 words, 16 hex digits each); returns the length, always terminated
inline unsigned fmt_words(char* out, unsigned cap, uint64_t addr, const volatile uint64_t* p, unsigned n) {
  if (cap == 0) return 0;
  static const char hex[] = "0123456789abcdef";
  unsigned k = 0;
  auto put = [&](char c) {
    if (k + 1 < cap) out[k++] = c;
  };
  auto num = [&](uint64_t v, int digits) {
    for (int d = digits - 1; d >= 0; --d) put(hex[(v >> (4 * d)) & 15]);
  };
  put('0'), put('x');
  num(addr, addr >> 32 ? 16 : 8);
  put(':');
  for (unsigned i = 0; i < n && i < 4; ++i) put(' '), num(p[i], 16);
  out[k] = 0;
  return k;
}

}  // namespace stackwatch
