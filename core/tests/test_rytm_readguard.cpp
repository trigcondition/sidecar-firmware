// core/tests/test_rytm_readguard.cpp - keeping a read of a Rytm slot from the slot read's replies (core/mod/rytm_slotwire.h
// ReadGuard, info_fp): an info opens it, pulls carry the bytes, a closing info keeps them only with the same gen, not busy,
// the same slot and a fingerprint read; a hello from the Rytm drops it (the Rytm's gen restarts at 1 on every boot); a reply
// read while the transport ran (kNoFp) has no fingerprint, never one of 0. The replies are built with enc_*_rep2 and read
// back with dec_reply2, as the store will read them.
#include <cstdio>
#include <cstring>

#include "check.h"
#include "mod/rytm_slotwire.h"

using namespace core::slotwire;

static const Slot2 kSlot = {14400, 0x1234abcdu, 0x89abcdefu, 28880};

static Reply2 info(uint32_t gen, uint8_t flags, Slot2 s = kSlot, int first = 3) {
  uint8_t o[kMsgMax];
  if (flags & kNoFp) s.fp = 0;   // as the Rytm sends it
  Reply2 r;
  CHECK(dec_reply2(o, enc_info_rep2(o, 9, first, 1, gen, flags, &s), &r));
  return r;
}
static Reply2 pull(uint32_t gen, uint8_t flags, int slot = 3, uint32_t off = 0) {
  uint8_t o[kMsgMax], raw[64];
  for (int i = 0; i < 64; ++i) raw[i] = (uint8_t)(i * 7 + off);
  Reply2 r;
  CHECK(dec_reply2(o, enc_pull_rep2(o, 10, slot, off, raw, 32, gen, flags), &r) && r.crc_ok);
  return r;
}
static Reply2 nack(uint8_t op, int status) {
  uint8_t o[8];
  Reply2 r;
  CHECK(dec_reply2(o, enc_nack(o, op, 11, status, 3), &r));
  return r;
}

int main() {
  // a whole read: open, pulls, close with the same gen: kept
  ReadGuard g;
  CHECK(g.open(info(5, 0), 0) && g.st == ReadGuard::kOpen && g.slot == 3 && g.gen == 5);
  CHECK(g.pull(pull(5, 0, 3, 0)) && g.pull(pull(5, 0, 3, 32)));
  CHECK(g.close(info(5, 0), 0) && g.st == ReadGuard::kKept);
  CHECK(!g.pull(pull(5, 0)));   // nothing taken after the verdict

  // a hello in the middle drops it: after a reboot the Rytm's gen is 1 again, so "gen 1" before and after looks the same
  CHECK(g.open(info(1, 0), 0));
  CHECK(g.pull(pull(1, 0)));
  g.hello();
  CHECK(g.st == ReadGuard::kDropped && g.why == ReadGuard::kWhyHello);
  CHECK(!g.pull(pull(1, 0)) && !g.close(info(1, 0), 0) && g.st == ReadGuard::kDropped);
  g.hello();   // a hello with no read open changes nothing
  CHECK(g.st == ReadGuard::kDropped && g.why == ReadGuard::kWhyHello);
  // a hello before the read opens does not hold it back
  ReadGuard h;
  h.hello();
  CHECK(h.st == ReadGuard::kIdle && h.open(info(1, 0), 0) && h.pull(pull(1, 0)) && h.close(info(1, 0), 0));

  // another gen on a pull: the slots changed under it
  CHECK(g.open(info(5, 0), 0) && g.pull(pull(5, 0)));
  CHECK(!g.pull(pull(6, 0)) && g.st == ReadGuard::kDropped && g.why == ReadGuard::kWhyGen);
  // busy on a pull, a pull of another slot, a NACK
  CHECK(g.open(info(5, 0), 0) && !g.pull(pull(5, kBusy)) && g.why == ReadGuard::kWhyBusy);
  CHECK(g.open(info(5, 0), 0) && !g.pull(pull(5, 0, 4)) && g.why == ReadGuard::kWhySlot);
  CHECK(g.open(info(5, 0), 0) && !g.pull(nack(kOpPull, kNackPlaying)) && g.why == ReadGuard::kWhyNack);
  // not opened by a busy info or a NACK
  CHECK(!g.open(info(5, kBusy), 0) && g.st == ReadGuard::kIdle && g.why == ReadGuard::kWhyBusy);
  CHECK(!g.open(nack(kOpInfo, kNackBusy), 0) && g.st == ReadGuard::kIdle);

  // the closing info decides: another gen, busy, another slot, the slot changed: dropped
  CHECK(g.open(info(5, 0), 0) && g.pull(pull(5, 0)) && !g.close(info(6, 0), 0) && g.why == ReadGuard::kWhyGen);
  CHECK(g.open(info(5, 0), 0) && g.pull(pull(5, 0)) && !g.close(info(5, kBusy), 0) && g.why == ReadGuard::kWhyBusy);
  CHECK(g.open(info(5, 0), 0) && g.pull(pull(5, 0)) && !g.close(info(5, 0, kSlot, 4), 0) && g.why == ReadGuard::kWhySlot);
  Slot2 other = kSlot;
  other.fp ^= 1;
  CHECK(g.open(info(5, 0), 0) && g.pull(pull(5, 0)) && !g.close(info(5, 0, other), 0) && g.why == ReadGuard::kWhyChanged);
  other = kSlot;
  other.hash ^= 1;
  CHECK(g.open(info(5, 0), 0) && !g.close(info(5, 0, other), 0) && g.why == ReadGuard::kWhyChanged);
  // no verdict yet: a busy NACK to the closing info, or a closing info without fingerprints (playing): close again later
  CHECK(g.open(info(5, 0), 0) && g.pull(pull(5, 0)));
  CHECK(!g.close(nack(kOpInfo, kNackBusy), 0) && g.st == ReadGuard::kOpen);
  CHECK(!g.close(info(5, kNoFp), 0) && g.st == ReadGuard::kOpen);
  CHECK(g.close(info(5, 0), 0) && g.st == ReadGuard::kKept);

  // kNoFp: never a fingerprint of 0
  uint32_t fp = 77;
  Reply2 r = info(5, kNoFp);
  CHECK(r.s[0].fp == 0 && !info_fp(r, 0, &fp) && fp == 77);
  Slot2 zero = kSlot;
  zero.fp = 0;   // a real fingerprint that happens to be 0 is one
  CHECK(info_fp(info(5, 0, zero), 0, &fp) && fp == 0);
  CHECK(info_fp(info(5, 0), 0, &fp) && fp == kSlot.fp && !info_fp(info(5, 0), 1, &fp));
  CHECK(!info_fp(pull(5, 0), 0, &fp) && !info_fp(nack(kOpInfo, kNackBusy), 0, &fp));
  // a read opened while playing (no fingerprint) is kept on frames, hash and size once a closing info has one
  CHECK(g.open(info(5, kNoFp), 0) && !g.has_fp && g.pull(pull(5, 0)) && g.close(info(5, 0), 0));

  printf("rytm readguard: a read is kept only on one gen, not busy, closed by an info of the same slot; a hello drops it; "
         "no fingerprint is never 0\n");
  return 0;
}
