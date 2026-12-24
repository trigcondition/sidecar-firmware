// pi/engine/tests/test_stackwatch.cpp - the control core's FIFO refill bound and the stack watch (stackwatch.h).
// The rc2 hang (2026-12-16, 20:51): core 3's refill loop read the FIFO's level through two pointers kept in its stack
// frame; overwritten, they read "0" while the real FIFO stayed full, and the loop rendered blocks for ever (fifo 2048,
// 26x the block rate, no pass, MIDI lost). Here the same state: a full ring, a level read through two aliased pointers.
#include <stdint.h>
#include <string.h>

#include "check.h"
#include "spsc.h"
#include "stackwatch.h"

int main() {
  // 1. the hang's state: the ring is full, the loop's view of it says empty
  static Spsc<int, 2048> fifo;
  while (fifo.push(0)) {}
  CHECK(fifo.size() == 2048);
  uint32_t wr = 123456, rd = 123456 - 2048;
  const volatile uint32_t* pw = &wr;
  const volatile uint32_t* pr = &wr;   // the overwritten spill slot: both point at one word
  (void)rd;
  unsigned blocks = 0;
  bool runaway = false;
  unsigned n = stackwatch::fill([&] { return (unsigned)(*pw - *pr); },
                                [&] { ++blocks; fifo.push(0); },   // a full ring refuses the block, as Output::Push
                                96, 12, stackwatch::kMaxFill, &runaway);
  CHECK(runaway);                                  // the old while loop never returned here
  CHECK(n == stackwatch::kMaxFill && blocks == n);
  CHECK(stackwatch::kMaxFill * 12 > 2048);         // more frames than the whole FIFO holds: never a real refill
  CHECK(stackwatch::kMaxFill < 200);

  // 2. a real refill: stops at the target, no runaway
  static Spsc<int, 2048> f2;
  blocks = 0, runaway = true;
  n = stackwatch::fill([&] { return (unsigned)f2.size(); }, [&] { for (int i = 0; i < 12; ++i) f2.push(0); ++blocks; }, 96,
                       12, stackwatch::kMaxFill, &runaway);
  CHECK(!runaway && n == 8 && f2.size() == 96);
  n = stackwatch::fill([&] { return (unsigned)f2.size(); }, [&] { ++blocks; }, 96, 12, stackwatch::kMaxFill, &runaway);
  CHECK(!runaway && n == 0);                       // full enough: nothing rendered

  // 3. the watch: two regions snapshotted, a foreign write found with its place and values
  uint64_t frame[2] = {0x10ffd50, 0xa2324}, top[16];
  for (int i = 0; i < 16; ++i) top[i] = 0x1000 + i;
  stackwatch::Watch w;
  w.arm(frame, 2, top, 16);
  stackwatch::Hit h;
  CHECK(!w.check(&h));
  top[5] = 0xdeadbeef;
  CHECK(w.check(&h));
  CHECK(h.region == 1 && h.index == 5 && h.was == 0x1005 && h.now == 0xdeadbeef && h.addr == (uintptr_t)&top[5]);
  CHECK(w.check(&h));                              // still changed until re-armed
  w.rearm();
  CHECK(!w.check(&h));
  frame[0] = 0;
  CHECK(w.check(&h) && h.region == 0 && h.index == 0 && h.was == 0x10ffd50 && h.now == 0);
  stackwatch::Watch off;                           // never armed: never a hit
  CHECK(!off.check(&h));

  // 4. the IRQ stack's paint and its high-water mark (bytes used, counted from the top down)
  uint64_t st[64];
  stackwatch::paint(st, 64);
  CHECK(stackwatch::used_bytes(st, 64) == 0);
  for (int i = 60; i < 64; ++i) st[i] = 1;         // 4 words at the top used
  CHECK(stackwatch::used_bytes(st, 64) == 32);
  st[10] = 7;                                       // a deep one, the words between kept their paint (a sparse frame)
  CHECK(stackwatch::used_bytes(st, 64) == (64 - 10) * 8);
  st[0] = 7;                                        // the bottom word: it ran off the end (into core 3's stack)
  CHECK(stackwatch::used_bytes(st, 64) == 64 * 8);

  // 5. the dump's lines: an address, then up to 4 words; bounded and terminated
  uint64_t d[6] = {1, 2, 0x10ffd50, 0, 0xffffffffffffffffull, 6};
  char line[160];
  unsigned k = stackwatch::fmt_words(line, sizeof line, 0x10ffd40, d, 4);
  CHECK(strcmp(line, "0x010ffd40: 0000000000000001 0000000000000002 00000000010ffd50 0000000000000000") == 0);
  CHECK(k == strlen(line));
  k = stackwatch::fmt_words(line, 20, 0x10ffd40, d, 4);
  CHECK(k < 20 && strlen(line) == k);
  k = stackwatch::fmt_words(line, sizeof line, 0x10ffd60, d + 4, 2);
  CHECK(strcmp(line, "0x010ffd60: ffffffffffffffff 0000000000000006") == 0);
  // 6. the loop's own level read (through its frame) against a fresh one: only the consumer moves between the two (down,
  // a few pulls of 7 frames); the rc2 hang's 0 against a full 2048, or a view that ran ahead, is a mismatch
  CHECK(stackwatch::level_mismatch(0, 2048));
  CHECK(!stackwatch::level_mismatch(96, 89));
  CHECK(!stackwatch::level_mismatch(96, 96));
  CHECK(!stackwatch::level_mismatch(96, 96 - stackwatch::kLevelSlack));
  CHECK(stackwatch::level_mismatch(96, 96 - stackwatch::kLevelSlack - 1));
  CHECK(stackwatch::level_mismatch(5, 6));        // fresh above the loop's: nothing pushes between the reads
  printf("test_stackwatch: PASS\n");
  return 0;
}
