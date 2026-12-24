// core/tests/test_rytm_slotwire.cpp - the slot read's replies as the Rytm sends them (core/mod/rytm_slotwire.h's
// enc_info_rep2 / enc_pull_rep2 / dec_reply2): bytes a Rytm build with the slot read answered in its emulator, the
// SysEx frame (F0 7D 52 54 2D 01 ... F7) taken off, decoded field by field and encoded back byte for byte.
#include <cstdio>
#include <cstring>
#include <vector>

#include "check.h"
#include "mod/rytm_slotwire.h"

using namespace core::slotwire;

static std::vector<uint8_t> unhex(const char* s) {
  std::vector<uint8_t> v;
  for (; s[0] && s[1]; s += 2) {
    unsigned b;
    sscanf(s, "%2x", &b);
    v.push_back((uint8_t)b);
  }
  return v;
}
// a message the Rytm sent, its frame off (op first)
static std::vector<uint8_t> body(const char* hex) {
  std::vector<uint8_t> v = unhex(hex);
  CHECK(v.size() > 7 && v[0] == 0xf0 && v[4] == 0x2d && v[5] == 1 && v.back() == 0xf7);
  return std::vector<uint8_t>(v.begin() + 6, v.end() - 1);
}

int main() {
  uint8_t out[kMsgMax];

  // slot info, slots 1..2 of the emulator's base project (two waves), id 7: gen 1, not busy
  std::vector<uint8_t> m = body(
      "f07d52542d0166000701020100000000000006000000312b46650e0000000000000000000000080000001f4054000e00000000000000000000f7");
  Reply2 r;
  CHECK(dec_reply2(m.data(), (int)m.size(), &r));
  CHECK(r.op == kOpInfo && r.status == kOk && r.id == 7 && r.first == 1 && r.count == 2 && r.gen == 1 && r.flags == 0);
  CHECK(r.s[0].frames == 768 && r.s[1].frames == 1024 && r.s[0].hash == 0 && r.s[0].size == 0);
  CHECK((int)m.size() == kInfoHead + 2 * kInfoSlot);
  CHECK(enc_info_rep2(out, r.id, r.first, r.count, r.gen, r.flags, r.s) == (int)m.size());
  CHECK(!memcmp(out, m.data(), m.size()));

  // the same layout with every field filled (built, beside the captured ones): busy, no fingerprints, a stock row
  Slot2 s[2] = {{60000, 0, 0x89abcdefu, 120080}, {14400, 0, 0x01020304u, 28880}};
  int n = enc_info_rep2(out, 127, 126, 2, 0xfedcba98u, kBusy | kNoFp, s);
  CHECK(n == kInfoHead + 2 * kInfoSlot);
  CHECK(dec_reply2(out, n, &r) && r.gen == 0xfedcba98u && r.flags == (kBusy | kNoFp) && r.first == 126);
  CHECK(r.s[0] == s[0] && r.s[1] == s[1]);
  CHECK(!dec_reply2(out, n - 1, &r) && !dec_reply2(out, n + 1, &r));

  // a pull of slot 1, 9 frames from 0, id 8
  m = body("f07d52542d0167000801000000000009001961792308010000000000516323482618174b3b3d05036a48395b3001003608f7");
  CHECK(dec_reply2(m.data(), (int)m.size(), &r));
  CHECK(r.op == kOpPull && r.status == kOk && r.id == 8 && r.slot == 1 && r.off == 0 && r.frames == 9);
  CHECK(r.gen == 1 && r.flags == 0 && r.nraw == 18 && r.crc_ok);
  CHECK(enc_pull_rep2(out, r.id, r.slot, r.off, r.raw, r.frames, r.gen, r.flags) == (int)m.size());
  CHECK(!memcmp(out, m.data(), m.size()));
  m[kPullHead] ^= 1;   // a sample's bit flipped: the chunk's CRC says so
  CHECK(dec_reply2(m.data(), (int)m.size(), &r) && !r.crc_ok);

  // refusals: a pull past the end (3, with its slot); an info whose slots changed while it was read (4)
  m = body("f07d52542d0167030a01f7");
  CHECK(dec_reply2(m.data(), (int)m.size(), &r) && r.status == kNackRange && r.id == 10 && r.slot == 1);
  m = body("f07d52542d0166043ff7");   // the info that ran across a load by the stock browser
  CHECK(dec_reply2(m.data(), (int)m.size(), &r) && r.op == kOpInfo && r.status == kNackBusy && r.id == 63);
  n = enc_nack(out, kOpInfo, 63, kNackBusy, 0);
  CHECK(n == (int)m.size() && !memcmp(out, m.data(), m.size()));
  out[1] = kNackBusy + 1;
  CHECK(!dec_reply2(out, n, &r));

  // the requests as the Rytm takes them
  CHECK(enc_info_req(out, 7, 1, 2) == 4 && !memcmp(out, "\x66\x07\x01\x02", 4));
  CHECK(enc_pull_req(out, 8, 1, 0, 9) == 10 && !memcmp(out, "\x67\x08\x01\x00\x00\x00\x00\x00\x09\x00", 10));

  printf("rytm slotwire: the Rytm's info and pull replies decode and encode back byte for byte\n");
  return 0;
}
