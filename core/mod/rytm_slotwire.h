// core/mod/rytm_slotwire.h - the wire of the Rytm's two read-only sample ops, `slot info` and `slot pull` (offload plan S2;
// the design: V2 3.1 item 1). The op numbers, the field widths and the chunk size live here and nowhere else (the store,
// core/mod/rytm_store.h, and the test double of the Rytm core/tests/fake_rytm.h both include this header).
//
// THE RYTM NO LONGER SENDS THE LAYOUT DESCRIBED NEXT. The Rytm side (S4) answers in the layout of the `*2` functions further
// down (enc_info_rep2 / enc_pull_rep2 / dec_reply2): no full CRC or ready field, the stock row always there, a load generation
// and flags in both replies, info answered while playing. The replies below (enc_info_rep, enc_pull_rep, enc_changed,
// dec_reply) and the store and fake_rytm.h built on them are kept only until S5 moves the store onto the `*2` functions: do
// not wire the store to a live Rytm before then. The requests (enc_info_req, enc_pull_req) and enc_nack are the same in both.
//
//   Every request carries an id (1..127, a new one for each request, also for one sent again); the reply echoes it right after its
//   status, and the Pi takes a reply only for the request it waits for (a late reply to an earlier one is dropped).
//   Pi -> Rytm  info request   kOpInfo, id, first slot (1..127), count (1..kInfoMax)
//               pull request   kOpPull, id, slot, offset (frames, 5 x 7 bits), frames (2 x 7 bits, 1..kChunkFrames)
//   Rytm -> Pi  info reply     kOpInfo, status, id, first, count, then per slot: length in frames (5 x 7 bits; 0 = empty slot),
//                              fingerprint CRC (5 x 7 bits), the CRC-32 of the whole sample (5 x 7 bits), ready (0 / 1: the Rytm
//                              computes the full CRC sliced in its UI task; 0 = not yet, the Pi asks again later)
//               pull reply     kOpPull, status, id, slot, offset (5), frames (2), CRC-32 of the raw bytes (5), the raw 16-bit
//                              little-endian samples 7-bit packed (pack7)
//               a status other than kOk is a NACK: the message ends after the id (info) or after the slot (pull)
//               changed        kOpChanged, slot (0: all): the Rytm saw the entry of a slot it reported change (LOAD TO PROJ,
//                              a replace, its own sampling, RELOAD ALL): the Pi asks again
//   Both ops are read-only, run only while the transport is stopped (kNackPlaying otherwise) and say kNackNoSlot for an
//   empty or unknown slot, kNackRange for an offset past the end. The reply to a request is the next message the Pi reads.
//
// The identity of a sample (decided 2026-12-06 night): its length in frames, the fingerprint CRC-32 over the first 4 KB, the last
// 4 KB and 64 windows of 64 bytes spread evenly (about 12 KB), AND the CRC-32 of every byte (`full`). The Pi names the stored file by
// all three and holds a slot only when the full CRC is known and the bytes it has match it; never on the fingerprint alone.
//
// Header only, portable, no allocation: used on the control core (cold) and by the Rytm-side port.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "../lib/sha256.h"

namespace core {
namespace slotwire {

constexpr uint8_t kOpInfo = 0x66, kOpPull = 0x67, kOpChanged = 0x68;   // 0x66 / 0x67 as the Rytm built them (S4); 0x68 reserved
constexpr int kSlots = 127;                // slots 1..127 (0 is the OFF sample)
constexpr int kInfoMax = 16;               // slots in one info reply
constexpr uint32_t kChunkFrames = 256;     // frames in one pull reply (512 bytes, 586 packed)
constexpr uint32_t kRate = 48000;          // the sample rate of the WAV the Pi stores
constexpr int kMsgMax = 1024;              // the longest message
enum Status : uint8_t { kOk = 0, kNackPlaying = 1, kNackNoSlot = 2, kNackRange = 3, kNackBusy = 4 };

struct Fp {
  uint32_t frames, crc, full;   // full: 0 while not known (fingerprint() leaves it; identity() fills it)
  bool operator==(const Fp& o) const { return frames == o.frames && crc == o.crc && full == o.full; }
  bool operator!=(const Fp& o) const { return !(*this == o); }
};

// The fingerprint of pcm[0..frames) (16-bit samples, the byte image little-endian). Empty: {0, 0}.
inline Fp fingerprint(const int16_t* pcm, uint32_t frames) {
  Fp f = {frames, 0, 0};
  if (!frames) return f;
  const uint32_t bytes = frames * 2;
  auto byte_at = [&](uint32_t i) -> uint8_t { return (uint8_t)((uint16_t)pcm[i >> 1] >> ((i & 1) * 8)); };
  uint32_t crc = 0;
  uint8_t b[64];
  auto span = [&](uint32_t off, uint32_t n) {   // [off, off + n) in pieces of 64
    for (uint32_t k = 0; k < n; k += 64) {
      const uint32_t m = n - k < 64 ? n - k : 64;
      for (uint32_t j = 0; j < m; ++j) b[j] = byte_at(off + k + j);
      crc = lib::crc32(crc, b, m);
    }
  };
  const uint32_t edge = bytes < 4096 ? bytes : 4096;
  span(0, edge);
  span(bytes - edge, edge);
  const uint32_t win = bytes < 64 ? bytes : 64;
  for (uint32_t k = 0; k < 64; ++k) span((uint32_t)((uint64_t)(bytes - win) * k / 63), win);
  f.crc = crc;
  return f;
}

// The CRC-32 of every byte of pcm[0..frames) (little-endian image), and all three together
inline uint32_t full_crc(const int16_t* pcm, uint32_t frames) {
  uint32_t crc = 0;
  uint8_t b[256];
  for (uint32_t i = 0; i < frames; i += 128) {
    const uint32_t m = frames - i < 128 ? frames - i : 128;
    for (uint32_t j = 0; j < m; ++j) b[2 * j] = (uint8_t)((uint16_t)pcm[i + j] & 0xff), b[2 * j + 1] = (uint8_t)((uint16_t)pcm[i + j] >> 8);
    crc = lib::crc32(crc, b, m * 2);
  }
  return crc;
}
inline Fp identity(const int16_t* pcm, uint32_t frames) {
  Fp f = fingerprint(pcm, frames);
  f.full = full_crc(pcm, frames);
  return f;
}

// 7-bit packing: each group of up to 7 bytes becomes that many septets (the low 7 bits) and one septet of their top bits.
inline int packed_size(int n) { return n + (n + 6) / 7; }
inline int pack7(const uint8_t* in, int n, uint8_t* out) {
  int o = 0;
  for (int i = 0; i < n; i += 7) {
    const int m = n - i < 7 ? n - i : 7;
    uint8_t top = 0;
    for (int j = 0; j < m; ++j) out[o++] = in[i + j] & 0x7f, top |= (uint8_t)((in[i + j] >> 7) << j);
    out[o++] = top;
  }
  return o;
}
// The bytes of n packed septets into out (cap bytes): their count, -1 when a septet is over 0x7f, the group is cut, or cap is short.
inline int unpack7(const uint8_t* in, int n, uint8_t* out, int cap) {
  int o = 0;
  for (int i = 0; i < n; i += 8) {
    const int m = n - i < 8 ? n - i : 8;
    if (m < 2) return -1;
    const uint8_t top = in[i + m - 1];
    if (top > 0x7f || o + m - 1 > cap) return -1;
    for (int j = 0; j < m - 1; ++j) {
      if (in[i + j] > 0x7f) return -1;
      out[o++] = (uint8_t)(in[i + j] | ((top >> j & 1) << 7));
    }
  }
  return o;
}
inline void put35(uint8_t* o, uint32_t v) {
  for (int i = 0; i < 5; ++i) o[i] = (uint8_t)(v >> (7 * i) & 0x7f);
}
inline uint32_t get35(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 0; i < 5; ++i) v |= (uint32_t)(p[i] & 0x7f) << (7 * i);
  return v;
}

// ---- the messages
inline int enc_info_req(uint8_t* o, int id, int first, int count) {
  o[0] = kOpInfo, o[1] = (uint8_t)id, o[2] = (uint8_t)first, o[3] = (uint8_t)count;
  return 4;
}
inline int enc_pull_req(uint8_t* o, int id, int slot, uint32_t off, uint32_t frames) {
  o[0] = kOpPull, o[1] = (uint8_t)id, o[2] = (uint8_t)slot;
  put35(o + 3, off);
  o[8] = (uint8_t)(frames & 0x7f), o[9] = (uint8_t)(frames >> 7 & 0x7f);
  return 10;
}
inline int enc_nack(uint8_t* o, uint8_t op, int id, int status, int slot) {
  o[0] = op, o[1] = (uint8_t)status, o[2] = (uint8_t)id;
  if (op != kOpPull) return 3;
  o[3] = (uint8_t)slot;
  return 4;
}
// until S5: the old reply layout (the Rytm no longer sends it)
inline int enc_info_rep(uint8_t* o, int id, int first, int count, const Fp* fp, const bool* ready) {
  o[0] = kOpInfo, o[1] = kOk, o[2] = (uint8_t)id, o[3] = (uint8_t)first, o[4] = (uint8_t)count;
  int n = 5;
  for (int i = 0; i < count; ++i)
    put35(o + n, fp[i].frames), put35(o + n + 5, fp[i].crc), put35(o + n + 10, fp[i].full), o[n + 15] = ready[i] ? 1 : 0, n += 16;
  return n;
}
// until S5: the old reply layout (the Rytm no longer sends it)
inline int enc_pull_rep(uint8_t* o, int id, int slot, uint32_t off, const uint8_t* raw, uint32_t frames) {
  o[0] = kOpPull, o[1] = kOk, o[2] = (uint8_t)id, o[3] = (uint8_t)slot;
  put35(o + 4, off);
  o[9] = (uint8_t)(frames & 0x7f), o[10] = (uint8_t)(frames >> 7 & 0x7f);
  put35(o + 11, lib::crc32(0, raw, frames * 2));
  return 16 + pack7(raw, (int)frames * 2, o + 16);
}
// until S5: the Rytm does not build 0x68
inline int enc_changed(uint8_t* o, int slot) {
  o[0] = kOpChanged, o[1] = (uint8_t)slot;
  return 2;
}

struct Msg {
  uint8_t op, status;      // status only in a reply
  uint8_t id;              // the request's id (7 bits), echoed in its reply: a late reply is never taken for a newer request
  int slot, first, count;  // slot: pull / changed; first / count: info
  uint32_t off, frames;    // pull
  Fp fp[kInfoMax];         // info reply (full valid where ready)
  bool ready[kInfoMax];
  uint8_t raw[kChunkFrames * 2];   // pull reply, unpacked
  int nraw;
  bool crc_ok;             // pull reply: the CRC matched the bytes
};
// A message from the Rytm (a reply or an event). false: not a message of this protocol, or malformed.
// until S5: decodes the old reply layout only; a live Rytm's replies need dec_reply2
inline bool dec_reply(const uint8_t* m, int n, Msg* r) {
  if (n < 2) return false;
  *r = Msg{};
  r->op = m[0];
  if (m[0] == kOpChanged) return n == 2 && m[1] < 128 ? (r->slot = m[1], r->status = kOk, true) : false;
  if (m[0] != kOpInfo && m[0] != kOpPull) return false;
  if (n < 3) return false;
  r->status = m[1], r->id = m[2];
  if (r->status != kOk) {
    if (r->status > kNackBusy) return false;
    if (m[0] == kOpPull) {
      if (n != 4) return false;
      r->slot = m[3];
    } else if (n != 3) {
      return false;
    }
    return true;
  }
  if (m[0] == kOpInfo) {
    if (n < 5) return false;
    r->first = m[3], r->count = m[4];
    if (r->count < 1 || r->count > kInfoMax || n != 5 + 16 * r->count) return false;
    for (int i = 0; i < r->count; ++i) {
      const uint8_t* q = m + 5 + 16 * i;
      r->fp[i].frames = get35(q), r->fp[i].crc = get35(q + 5), r->ready[i] = q[15] == 1;
      r->fp[i].full = r->ready[i] ? get35(q + 10) : 0;
    }
    return true;
  }
  if (n < 16) return false;
  r->slot = m[3], r->off = get35(m + 4), r->frames = (uint32_t)m[9] | (uint32_t)m[10] << 7;
  const uint32_t crc = get35(m + 11);
  if (r->frames < 1 || r->frames > kChunkFrames) return false;
  r->nraw = unpack7(m + 16, n - 16, r->raw, (int)sizeof r->raw);
  if (r->nraw != (int)r->frames * 2) return false;
  r->crc_ok = lib::crc32(0, r->raw, (size_t)r->nraw) == crc;
  return true;
}
// A request from the Pi (the Rytm side, and the fake's).
inline bool dec_request(const uint8_t* m, int n, Msg* r) {
  *r = Msg{};
  if (n == 4 && m[0] == kOpInfo) {
    r->op = kOpInfo, r->id = m[1], r->first = m[2], r->count = m[3];
    return true;
  }
  if (n == 10 && m[0] == kOpPull) {
    r->op = kOpPull, r->id = m[1], r->slot = m[2], r->off = get35(m + 3), r->frames = (uint32_t)m[8] | (uint32_t)m[9] << 7;
    return true;
  }
  return false;
}

// ---- the wire as the Rytm builds it (the mods' 0026 `sw`, offload S4; their docs/HELLO-OPS.md). The replies above (16 bytes a slot
// with the full CRC and ready, kOpChanged) are the store's provisional wire until S5 moves the store onto these and removes them: the
// full CRC is computed here over the pulled bytes (decided 2026-12-06), so the Rytm sends none, and 0x68 is not built (the Pi polls
// `slot info`, which is answered while playing too).
//   Pi -> Rytm  info request   as enc_info_req (a fifth byte is reserved: the Rytm ignores it); pull request as enc_pull_req
//   Rytm -> Pi  info reply     kOpInfo, kOk, id, first, count, gen (5), flags, then per slot: length in frames, fingerprint CRC, the
//                              stock hash and the stock size in bytes of the slot's +Drive file (5 x 7 bits each)
//               pull reply     kOpPull, kOk, id, slot, offset (5), frames (2), CRC-32 of the raw bytes (5), gen (5), flags, the raw
//                              16-bit little-endian samples 7-bit packed
//               a NACK         as before: kNackPlaying (a pull while playing or paused: info is answered in every state), kNackNoSlot,
//                              kNackRange, kNackBusy (an info: the slots changed while it was read; ask again)
//   gen: the load generation: it moves whenever the Rytm's sample table (pointers, lengths) or its slot rows (hash, size) changed
//   since the Rytm last looked (a load, a recording, a project change). A read (an info and the pulls after it) holds only while
//   every reply carries the info's gen and an info after the last pull says the same (ReadGuard, below); another gen means the
//   slots changed under it: ask again. A hello from the Rytm ends every read (its gen restarts at 1 when it boots). flags: kBusy (such a change in
//   the last 0.5 s: wait and ask again), kNoFp (info: the transport ran, no fingerprint was read, every one is 0); the other bits
//   are reserved (0). The fingerprint covers the audio data only (the Rytm's table points at the first sample; the stored file's
//   64-byte header and 16-byte tail are not in RAM): the 16-bit samples as the +Drive file holds them.
constexpr int kInfoHead = 11, kInfoSlot = 20, kPullHead = 22;   // a reply's bytes (op first) before its slots / its samples
constexpr uint8_t kBusy = 1, kNoFp = 2;
struct Slot2 {
  uint32_t frames, fp, hash, size;
  bool operator==(const Slot2& o) const { return frames == o.frames && fp == o.fp && hash == o.hash && size == o.size; }
};
struct Reply2 {
  uint8_t op, status, id, flags;
  int slot, first, count;        // slot: pull; first / count: info
  uint32_t off, frames, gen;     // off / frames: pull
  Slot2 s[kInfoMax];             // info
  uint8_t raw[kChunkFrames * 2];   // pull, unpacked
  int nraw;
  bool crc_ok;
};
inline int enc_info_rep2(uint8_t* o, int id, int first, int count, uint32_t gen, uint8_t flags, const Slot2* s) {
  o[0] = kOpInfo, o[1] = kOk, o[2] = (uint8_t)id, o[3] = (uint8_t)first, o[4] = (uint8_t)count;
  put35(o + 5, gen), o[10] = flags;
  int n = kInfoHead;
  for (int i = 0; i < count; ++i, n += kInfoSlot)
    put35(o + n, s[i].frames), put35(o + n + 5, s[i].fp), put35(o + n + 10, s[i].hash), put35(o + n + 15, s[i].size);
  return n;
}
inline int enc_pull_rep2(uint8_t* o, int id, int slot, uint32_t off, const uint8_t* raw, uint32_t frames, uint32_t gen, uint8_t flags) {
  o[0] = kOpPull, o[1] = kOk, o[2] = (uint8_t)id, o[3] = (uint8_t)slot;
  put35(o + 4, off);
  o[9] = (uint8_t)(frames & 0x7f), o[10] = (uint8_t)(frames >> 7 & 0x7f);
  put35(o + 11, lib::crc32(0, raw, frames * 2));
  put35(o + 16, gen), o[21] = flags;
  return kPullHead + pack7(raw, (int)frames * 2, o + kPullHead);
}
// A reply from the Rytm in this wire. false: not one, or malformed.
inline bool dec_reply2(const uint8_t* m, int n, Reply2* r) {
  if (n < 3 || (m[0] != kOpInfo && m[0] != kOpPull)) return false;
  *r = Reply2{};
  r->op = m[0], r->status = m[1], r->id = m[2];
  if (r->status != kOk) {
    if (r->status > kNackBusy) return false;
    if (m[0] == kOpPull) return n == 4 ? (r->slot = m[3], true) : false;
    return n == 3;
  }
  if (m[0] == kOpInfo) {
    if (n < kInfoHead) return false;
    r->first = m[3], r->count = m[4], r->gen = get35(m + 5), r->flags = m[10];
    if (r->count < 1 || r->count > kInfoMax || n != kInfoHead + kInfoSlot * r->count) return false;
    for (int i = 0; i < r->count; ++i) {
      const uint8_t* q = m + kInfoHead + kInfoSlot * i;
      r->s[i] = Slot2{get35(q), get35(q + 5), get35(q + 10), get35(q + 15)};
    }
    return true;
  }
  if (n < kPullHead) return false;
  r->slot = m[3], r->off = get35(m + 4), r->frames = (uint32_t)m[9] | (uint32_t)m[10] << 7;
  const uint32_t crc = get35(m + 11);
  r->gen = get35(m + 16), r->flags = m[21];
  if (r->frames < 1 || r->frames > kChunkFrames) return false;
  r->nraw = unpack7(m + kPullHead, n - kPullHead, r->raw, (int)sizeof r->raw);
  if (r->nraw != (int)r->frames * 2) return false;
  r->crc_ok = lib::crc32(0, r->raw, (size_t)r->nraw) == crc;
  return true;
}

// An info reply's fingerprint of its slot i: false (not known) when the reply says kNoFp (every fp field is 0 then), so a
// reply read while the transport ran is never taken as a fingerprint of 0.
inline bool info_fp(const Reply2& r, int i, uint32_t* fp) {
  if (r.op != kOpInfo || r.status != kOk || i < 0 || i >= r.count || (r.flags & kNoFp)) return false;
  *fp = r.s[i].fp;
  return true;
}

// Keeping a read of one slot from the `*2` replies: an info of the slot opens it, its pulls carry the bytes, an info of the
// slot after the last pull closes it. The bytes are kept only when every reply carried the opening info's gen, none said busy,
// and the closing info says the same slot (frames, the stock hash and size, and the fingerprint when both infos have one) with
// a fingerprint read (no kNoFp). A hello from the Rytm drops the read: the Rytm's gen restarts at 1 on every boot, so a read
// that spans a reboot could otherwise see "the same gen" and be completed. (The store is not on it yet: S5 moves it onto the
// `*2` replies and this.) The caller still matches ids and offsets and checks each chunk's CRC.
struct ReadGuard {
  enum State : uint8_t { kIdle, kOpen, kKept, kDropped };
  enum Why : uint8_t { kWhyNone, kWhyHello, kWhyGen, kWhyBusy, kWhyNack, kWhySlot, kWhyChanged };
  State st = kIdle;
  Why why = kWhyNone;
  int slot = 0;
  uint32_t gen = 0;
  Slot2 at{};                 // the slot as the opening info gave it
  bool has_fp = false;        // the opening info had a fingerprint (no kNoFp)

  // an info reply whose slot i is the slot to read; false: not opened (a NACK, busy: ask again later)
  bool open(const Reply2& r, int i) {
    st = kIdle, why = kWhyNone;
    if (r.op != kOpInfo || r.status != kOk || i < 0 || i >= r.count) return why = kWhyNack, false;
    if (r.flags & kBusy) return why = kWhyBusy, false;
    slot = r.first + i, gen = r.gen, at = r.s[i], has_fp = !(r.flags & kNoFp);
    st = kOpen;
    return true;
  }
  // a pull reply of the read: true = take its bytes; false = not (and the read is dropped: why says why)
  bool pull(const Reply2& r) {
    if (st != kOpen) return false;
    if (r.op != kOpPull || r.status != kOk) return drop(kWhyNack);
    if (r.slot != slot) return drop(kWhySlot);
    if (r.gen != gen) return drop(kWhyGen);
    if (r.flags & kBusy) return drop(kWhyBusy);
    return true;
  }
  // the closing info, slot i of it the read's slot: true = keep the bytes (st kKept). false with st still kOpen: no verdict
  // yet (busy NACK or no fingerprint read: close again later); false with kDropped: start over
  bool close(const Reply2& r, int i) {
    if (st != kOpen) return false;
    if (r.op == kOpInfo && r.status == kNackBusy) return false;
    if (r.op != kOpInfo || r.status != kOk || i < 0 || i >= r.count) return drop(kWhyNack);
    if (r.first + i != slot) return drop(kWhySlot);
    if (r.gen != gen) return drop(kWhyGen);
    if (r.flags & kBusy) return drop(kWhyBusy);
    if (r.flags & kNoFp) return false;
    const Slot2& q = r.s[i];
    if (q.frames != at.frames || q.hash != at.hash || q.size != at.size || (has_fp && q.fp != at.fp)) return drop(kWhyChanged);
    st = kKept;
    return true;
  }
  // a hello from the Rytm (a port-up, a re-hello or a reboot): any read in progress is dropped
  void hello() {
    if (st == kOpen) drop(kWhyHello);
  }

 private:
  bool drop(Why w) {
    st = kDropped, why = w;
    return false;
  }
};

// What carries the bytes (S4: the SysEx to the Rytm; the tests: core/tests/fake_rytm.h). Both calls return at once.
struct Link {
  virtual ~Link() {}
  virtual bool send(const uint8_t* msg, int n) = 0;   // false: cannot now (no link, queue full): the caller tries again later
  virtual int recv(uint8_t* msg, int cap) = 0;        // the next message from the Rytm (a reply or an event); 0: none
};

}  // namespace slotwire
}  // namespace core
