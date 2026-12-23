// core/mod/rytm_store.cpp - see rytm_store.h. Control side only, cold: nothing here runs in the audio path; every card operation
// is a card-queue request, so core 0 does it; one request to the Rytm is outstanding at a time.
#include "mod/rytm_store.h"

#include <stdlib.h>
#include <string.h>

#include "core.h"
#include "fmt/fmt.h"
#include "lib/library.h"
#include "mod/scmode.h"
#include "msamp/cardq.h"
#include "platform.h"
#include "pool/pcache.h"
#include "seq/seq.h"

namespace core {
namespace rstore {

namespace {

using slotwire::Fp;

enum St : uint8_t {
  kEmpty,     // no sample in the slot
  kAsk,       // fingerprint known (or the slot's entry in doubt), not looked up yet
  kNeedPull,  // not in the library: to be pulled
  kHave,      // stored (a WAV in the library), not in the pool RAM yet
  kLoading,   // asked of the pool RAM
  kHeld,      // resident, pinned, bit set
  kLong,      // over the pool RAM's cut: stays on the Rytm
  kBad,       // failed kMaxFails times (a pull, a write or the check of the bytes): shown, not held, until the sample changes
  kNoRoom,    // stored, the pool RAM has no room: not held (retried)
  kVerify     // resident and pinned, its full CRC is being checked a slice a tick: not held yet
};
struct Slot {
  St st;
  Fp fp;
  bool has_sha, force;     // force: the stored file was refused: pull it again
  bool wait_full;          // the Rytm has not computed the full CRC yet: asked again later
  uint8_t fails;           // failed pulls / writes / checks of this sample; cleared only when the sample's identity changes
  uint8_t sha[32];
  int e, blk;              // the pool RAM entry and the block pinned (kVerify, kHeld)
  uint32_t retry_ms;
  uint32_t vpos, vcrc;     // the full CRC check of the resident bytes: done so far
};
struct Known {             // pulled or found since the start: a fingerprint's sha256 (the library's snapshot may lag a write)
  Fp fp;
  uint8_t sha[32];
};
// A pull is streamed: the chunks fill one 32 KB piece, the piece is appended to <name>.part by the card core, the next chunk is asked
// when it is on the card. No buffer bigger than the piece (the Pi's heap never takes back a big block); the sha256, the CRC of the file
// and the CRC of the samples run as the bytes go by.
enum Phase : uint8_t { kPull, kDiscard, kRemove, kRename, kTouch };
struct Job {
  bool on, writing;        // writing: the piece is on its way to the card (nothing is asked meanwhile)
  Phase ph;
  int slot;
  Fp fp;
  uint32_t fill, next, wr; // bytes in the piece; the next frame to ask; bytes of the WAV on the card
  lib::Sha256 sha;
  uint32_t crc_file, crc_data;
  uint8_t out[32];
  uint8_t tries;
  char path[lib::kPath], part[lib::kPath + 8];
};

constexpr uint32_t kWavHeader = 44;
constexpr uint32_t kPiece = 32768;
constexpr uint8_t kMaxFails = 3;
constexpr uint32_t kReplyTimeoutMs = 2000, kNackWaitMs = 500, kRetryMs = 5000, kNoRoomMs = 2000;
constexpr int kKnown = 64;
constexpr uint8_t kResends = 3;
constexpr uint32_t kMapMax = 16384;
constexpr uint32_t kVerifySlice = 65536;   // bytes of a resident sample checked a tick

slotwire::Link* g_link = nullptr;
Slot S[slotwire::kSlots + 1];
Known K[kKnown];
int g_nk = 0;
Job J;
cardq::Req g_rq;                        // the pull's card work
bool g_rq_busy = false;   // posted and not collected: nothing it reads from may change, nothing else may use it
uint8_t g_piece[kPiece];
uint8_t g_resend = 0;
uint32_t g_ask_at = 0;                  // when the slots whose full CRC was not ready are asked again
uint32_t g_ask[4];                      // slots to ask `slot info` of (bit s of word s / 32)
uint32_t g_held[4];                     // the bits
bool g_active = false, g_down = false;
bool g_wait = false;                    // a request is out
uint8_t g_wait_op = 0, g_wait_id = 0, g_id = 0;
uint8_t g_busy_n = 0;                   // answers "busy" in a row
constexpr uint8_t kBusyMax = 50;          // (10 s at one every 200 ms): counted against the sample
uint32_t g_wait_ms = 0, g_hold_until = 0, g_nack_until = 0;
bool g_nack = false;
bool g_have_info = false;
uint32_t g_late = 0, g_pulled = 0, g_chunks = 0, g_sent = 0;
uint8_t g_rr = 1;                       // the residency step's turn
// the project's map
char g_proj[24] = "";
bool g_dirty = false;
uint32_t g_dirty_ms = 0;
char g_txt[kMapMax];
Progress g_force = {};
bool g_forced = false;   // the tests' progress

inline bool bit(const uint32_t* m, int s) { return m[s >> 5] >> (s & 31) & 1; }
inline void set_bit(uint32_t* m, int s, bool on) {
  if (on) m[s >> 5] |= 1u << (s & 31);
  else m[s >> 5] &= ~(1u << (s & 31));
}
inline uint32_t wav_size(uint32_t frames) { return kWavHeader + 2 * frames; }
bool transport_playing() {
#if CORE_POLY
  return seq::transport_now() == seq::kPlay;   // PAUSE counts as stopped (as FX OFFLOAD's rule): the Rytm's NACK is the last word
#else
  return false;
#endif
}
CORE_COLD void mark_dirty() { g_dirty = true, g_dirty_ms = now_ms(); }

CORE_COLD const Known* find_known(const Fp& fp) {
  for (int i = 0; i < g_nk && i < kKnown; ++i)
    if (K[i].fp == fp) return &K[i];
  return nullptr;
}
CORE_COLD void add_known(const Fp& fp, const uint8_t* sha) {
  for (int i = 0; i < g_nk && i < kKnown; ++i)
    if (K[i].fp == fp) return (void)memcpy(K[i].sha, sha, 32);
  Known& k = K[g_nk++ % kKnown];
  k.fp = fp;
  memcpy(k.sha, sha, 32);
}
CORE_COLD void forget_known(const Fp& fp) {
  for (int i = 0; i < g_nk && i < kKnown; ++i)
    if (K[i].fp == fp) K[i].fp = Fp{0, 0, 0};
}
CORE_COLD void make_ref(const Slot& s, lib::Ref* r) {
  memset(r, 0, sizeof *r);
  r->has_sha = s.has_sha;
  if (s.has_sha) memcpy(r->sha, s.sha, 32);
  r->size = wav_size(s.fp.frames);
  sample_path(s.fp, r->hint, sizeof r->hint);
}

// a slot's bit and pin let go (the sample may stay in the pool RAM, unpinned: the LRU's)
CORE_COLD void release(int s) {
  Slot& x = S[s];
  set_bit(g_held, s, false);   // the bit first, then the pin
  if (x.st == kHeld || x.st == kVerify) pcache::unpin(x.blk);
  x.blk = -1, x.e = -1;
}
CORE_COLD void drop(int s) {   // the slot's entry is in doubt or gone: its bit now, the new fingerprint is asked
  release(s);
  S[s].st = kAsk;
}
CORE_COLD void job_free() {   // a card request of the job may still be out: tick() collects it before anything uses g_rq again
  J.on = false, J.writing = false;
}
CORE_COLD void job_abort() {
  job_free();
}
// a sample that failed (a pull, a write, the check of its bytes): a bounded number of tries with a growing wait, then shown as failed
CORE_COLD void slot_failed(int s, bool force) {
  Slot& x = S[s];
  if (++x.fails >= kMaxFails) {
    x.st = kBad, x.force = false;
  } else {
    x.st = kNeedPull, x.force = force;
    x.retry_ms = now_ms() + (kRetryMs << (x.fails - 1));
  }
  mark_dirty();
}
CORE_COLD void ask_slot(int s) {
  if (s <= 0)
    for (int i = 1; i <= slotwire::kSlots; ++i) set_bit(g_ask, i, true);
  else if (s <= slotwire::kSlots)
    set_bit(g_ask, s, true);
}

// the slot's sample on the Pi, or not: from the fingerprint to kHave / kNeedPull / kLong
CORE_COLD void resolve(int s) {
  Slot& x = S[s];
  x.has_sha = false;
  if (x.fp.frames > kMaxFrames) return (void)(x.st = kLong);
  if (x.wait_full) return (void)(x.st = kAsk);   // never on the fingerprint alone
  if (x.fails >= kMaxFails) return (void)(x.st = kBad);
  if (x.force) return (void)(x.st = kNeedPull);
  if (const Known* k = find_known(x.fp)) {
    x.has_sha = true;
    memcpy(x.sha, k->sha, 32);
    return (void)(x.st = kHave);
  }
  char path[lib::kPath];
  lib::Ref r;
  sample_path(x.fp, path, sizeof path);
  if (lib::ref_for_path(path, &r) && r.size == wav_size(x.fp.frames)) {   // the library's snapshot (RAM only)
    if (r.has_sha) {
      x.has_sha = true;
      memcpy(x.sha, r.sha, 32);
    }
    return (void)(x.st = kHave);
  }
  x.st = kNeedPull;
}

CORE_COLD void info_apply(int s, const Fp& fp, bool ready) {
  Slot& x = S[s];
  if (fp.frames == 0) {
    if (x.st != kEmpty) release(s), mark_dirty();
    if (J.on && J.slot == s) job_abort();
    x = Slot{};
    x.st = kEmpty, x.e = x.blk = -1;
    return;
  }
  if (!ready) {   // the Rytm has not the full CRC yet: the slot is not looked up, pulled or held; asked again soon
    release(s);
    if (J.on && J.slot == s) job_abort();
    x.fp = fp, x.fp.full = 0, x.wait_full = true, x.st = kAsk, x.has_sha = false, x.fails = 0, x.force = false;
    g_ask_at = now_ms() + 1000;
    return;
  }
  if (x.st != kAsk && x.st != kEmpty && x.fp == fp) return;   // unchanged
  const bool same = x.fp == fp;
  release(s);
  if (J.on && J.slot == s && J.fp != fp) job_abort();
  x.fp = fp, x.wait_full = false, x.has_sha = false, x.e = x.blk = -1;
  if (!same) x.fails = 0, x.force = false;
  resolve(s);
  mark_dirty();
}

CORE_COLD void touch_fn(cardq::Req* r) {   // the card core: the library learns the new file
  lib::touched(r->path, r->buf, (uint32_t)r->off);
  r->got = 1;
}

CORE_COLD void job_start(int s) {
  Slot& x = S[s];
  J = Job{};
  J.on = true, J.ph = kPull, J.slot = s, J.fp = x.fp;
  uint8_t* b = g_piece;
  const uint32_t n = x.fp.frames * 2;
  auto w32 = [&](int o, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[o + i] = (uint8_t)(v >> (8 * i));
  };
  memcpy(b, "RIFF", 4), w32(4, 36 + n), memcpy(b + 8, "WAVEfmt ", 8), w32(16, 16);
  b[20] = 1, b[21] = 0, b[22] = 1, b[23] = 0;   // PCM, mono
  w32(24, slotwire::kRate), w32(28, slotwire::kRate * 2);
  b[32] = 2, b[33] = 0, b[34] = 16, b[35] = 0;
  memcpy(b + 36, "data", 4), w32(40, n);
  J.fill = kWavHeader;
  J.sha.init();
  J.sha.update(b, kWavHeader);
  J.crc_file = lib::crc32(0, b, kWavHeader);
  sample_path(J.fp, J.path, sizeof J.path);
  sniprintf(J.part, sizeof J.part, "%s.part", J.path);
}
CORE_COLD void job_fail() {   // a failure of this sample: counted, its wait grows, shown after kMaxFails
  const int s = J.slot;
  job_free();
  slot_failed(s, false);
}
CORE_COLD void pull_chunk(const slotwire::Msg& r) {
  const uint32_t want = J.fp.frames - J.next < slotwire::kChunkFrames ? J.fp.frames - J.next : slotwire::kChunkFrames;
  if (r.slot != J.slot || r.off != J.next || r.frames != want || !r.crc_ok) {   // not the chunk asked for, or damaged: ask again
    if (++J.tries > 3) job_fail();
    return;
  }
  J.tries = 0;
  uint8_t* d = g_piece + J.fill;
  memcpy(d, r.raw, (size_t)r.nraw);
  J.sha.update(d, (size_t)r.nraw);
  J.crc_file = lib::crc32(J.crc_file, d, (size_t)r.nraw);
  J.crc_data = lib::crc32(J.crc_data, d, (size_t)r.nraw);
  J.fill += (uint32_t)r.nraw;
  J.next += want;
  ++g_chunks;
  if (J.next == J.fp.frames) {
    if (J.crc_data != J.fp.full) J.ph = kDiscard;   // not the bytes the Rytm named: never a file (the part written so far goes)
    else J.sha.final(J.out), J.writing = true;
  } else if (J.fill + slotwire::kChunkFrames * 2 > kPiece) {
    J.writing = true;
  }
}

CORE_COLD void on_msg(const uint8_t* m, int n) {
  slotwire::Msg r;
  if (!slotwire::dec_reply(m, n, &r)) return;
  if (r.op == slotwire::kOpChanged) {   // the Rytm: a slot's entry changed: its bit goes now, the new fingerprint is asked
    if (r.slot == 0) {
      for (int s = 1; s <= slotwire::kSlots; ++s)
        if (S[s].st != kEmpty) drop(s);
    } else if (r.slot <= slotwire::kSlots && S[r.slot].st != kEmpty) {
      drop(r.slot);
    }
    ask_slot(r.slot);
    return;
  }
  if (!g_wait || r.op != g_wait_op || r.id != g_wait_id) return;   // a stray, or the late reply of an earlier request
  g_wait = false;
  g_resend = 0;   // (any answer, a NACK too, is proof of life)
  if (r.status != slotwire::kOk) {
    if (r.status == slotwire::kNackPlaying) {
      g_nack = true, g_nack_until = now_ms() + kNackWaitMs;   // it plays: wait, keep what is staged, ask again
    } else if (r.status == slotwire::kNackBusy) {
      g_hold_until = now_ms() + 200;
      if (++g_busy_n >= kBusyMax) {   // busy for good: counted against the sample, the next slot gets its turn
        g_busy_n = 0;
        if (J.on) job_fail();
      }
    } else if (r.op == slotwire::kOpPull) {   // no such slot / past its end: it changed under the pull
      const int s = J.on ? J.slot : r.slot;
      if (J.on) job_fail();
      if (s >= 1 && s <= slotwire::kSlots) ask_slot(s);
    } else {
      g_hold_until = now_ms() + kRetryMs;
    }
    return;
  }
  g_nack = false;
  g_busy_n = 0;
  if (r.op == slotwire::kOpInfo) {
    for (int i = 0; i < r.count; ++i) {
      const int s = r.first + i;
      if (s < 1 || s > slotwire::kSlots) continue;
      set_bit(g_ask, s, false);
      info_apply(s, r.fp[i], r.ready[i]);
    }
    bool more = false;
    for (int i = 0; i < 4; ++i) more |= g_ask[i] != 0;
    if (!more) g_have_info = true;
  } else if (J.on && J.ph == kPull && !J.writing) {
    pull_chunk(r);
  }
}

CORE_COLD uint8_t next_id() { return g_id = (uint8_t)(g_id % 127 + 1); }   // 1..127: every request, one sent again too, has its own
CORE_COLD bool send(const uint8_t* m, int n, uint8_t op, uint8_t id) {
  if (!g_link->send(m, n)) return (g_hold_until = now_ms() + 200, false);
  ++g_sent;
  g_wait = true, g_wait_op = op, g_wait_id = id, g_wait_ms = now_ms();
  return true;
}
CORE_COLD void send_next() {   // one request: `slot info` first, else the pull's next chunk, else a pull starts
  uint8_t m[slotwire::kMsgMax];
  int first = 0;
  for (int s = 1; s <= slotwire::kSlots && !first; ++s)
    if (bit(g_ask, s)) first = s;
  if (first) {
    int cnt = 1;
    while (cnt < slotwire::kInfoMax && first + cnt <= slotwire::kSlots && bit(g_ask, first + cnt)) ++cnt;
    const uint8_t id = next_id();
    send(m, slotwire::enc_info_req(m, id, first, cnt), slotwire::kOpInfo, id);
    return;
  }
  if (!J.on && !g_rq_busy) {
    const uint32_t t = now_ms();
    for (int s = 1; s <= slotwire::kSlots; ++s)
      if (S[s].st == kNeedPull && (int32_t)(t - S[s].retry_ms) >= 0) {
        job_start(s);
        break;
      }
  }
  if (J.on && J.ph == kPull && !J.writing) {
    const uint32_t n = J.fp.frames - J.next < slotwire::kChunkFrames ? J.fp.frames - J.next : slotwire::kChunkFrames;
    const uint8_t id = next_id();
    send(m, slotwire::enc_pull_req(m, id, J.slot, J.next, n), slotwire::kOpPull, id);
  }
}

// One card-queue request at a time (g_rq); never a wait. A request posted stays ours until it is collected (g_rq_busy).
CORE_COLD bool cq(cardq::Kind k, const char* path, uint64_t off, uint8_t* buf, uint32_t len) {
  g_rq_busy = true;
  if (!cardq::async(&g_rq, k, nullptr, path, off, buf, len)) return false;
  g_rq_busy = false;
  return true;
}
CORE_COLD void job_card() {   // the pull's card work: the pieces, then the name and the library
  switch (J.ph) {
    case kPull: {   // J.writing: the piece
      if (!cq(cardq::kAppendReq, J.part, J.wr ? 1 : 0, g_piece, J.fill)) return;
      if ((uint32_t)g_rq.got != J.fill) return job_fail();
      J.wr += J.fill, J.fill = 0, J.writing = false;
      if (J.next == J.fp.frames) J.ph = kRemove;
      return;
    }
    case kDiscard:
      if (!cq(cardq::kRemoveReq, J.part, 0, nullptr, 0)) return;
      return job_fail();
    case kRemove:   // a file of that name, refused earlier or not ours: gone first (the rename never writes over)
      if (!cq(cardq::kRemoveReq, J.path, 0, nullptr, 0)) return;
      if (g_rq.got != 1) return job_fail();
      J.ph = kRename;
      return;
    case kRename:
      if (!cq(cardq::kRenameReq, J.part, 0, (uint8_t*)J.path, 0)) return;
      if (g_rq.got != 1) return job_fail();
      J.ph = kTouch;
      return;
    default:
      g_rq.fn = touch_fn;
      if (!cq(cardq::kFnReq, J.path, J.crc_file, J.out, 32)) return;
      break;
  }
  // stored whole, the bytes the Rytm named: the library knows it, every slot with this identity finds it
  const Fp fp = J.fp;
  uint8_t sha[32];
  memcpy(sha, J.out, 32);
  job_free();
  add_known(fp, sha);
  ++g_pulled;
  for (int s = 1; s <= slotwire::kSlots; ++s)
    if (S[s].st == kNeedPull && S[s].fp == fp) S[s].force = false, resolve(s);
  mark_dirty();
}

// the pool RAM: a stored sample is asked for, and held (pinned, bit set) only when it is there, mono, whole and the Rytm's
CORE_COLD void bad_file(int s) {
  Slot& x = S[s];
  lib::Ref r;
  make_ref(x, &r);
  pcache::forget(r);
  x.e = x.blk = -1;
  forget_known(x.fp);
  slot_failed(s, true);   // pulled again (bounded), the refused file replaced
}
CORE_COLD void residency(int s) {
  Slot& x = S[s];
  const uint32_t t = now_ms();
  if (x.st == kNoRoom) {
    if ((int32_t)(t - x.retry_ms) >= 0) x.st = kHave;
    return;
  }
  lib::Ref r;
  make_ref(x, &r);
  if (x.st == kHave) {
    const int e = pcache::want(r, r.hint);
    if (e < 0) return (void)(x.st = kNoRoom, x.retry_ms = t + kNoRoomMs);
    x.e = e, x.st = kLoading;
    return;
  }
  if (x.st != kLoading) return;
  if (!pcache::is(x.e, r)) return (void)(x.st = kHave);
  const pcache::State ps = pcache::state(x.e);
  if (ps == pcache::kLoading) return;
  if (ps == pcache::kFailed) {
    if (pcache::no_room(x.e)) return (void)(x.st = kNoRoom, x.retry_ms = t + kNoRoomMs);
    return bad_file(s);
  }
  pcache::Info in;
  if (ps != pcache::kReady || !pcache::get(x.e, &in)) return;
  // mono, whole, not cut, as long as the Rytm said, the fingerprint equal: pinned now, then every byte checked against the full CRC
  // a slice a tick; only then the bit (the fch of a stereo file is never reached: its size is another and its frames are fewer)
  slotwire::Fp f = slotwire::fingerprint(in.pcm, in.frames);
  f.full = x.fp.full;
  if (!in.whole || in.cut || in.ch != 1 || in.frames != x.fp.frames || f != x.fp) return bad_file(s);
  pcache::pin(in.blk);
  x.blk = in.blk, x.st = kVerify, x.vpos = x.vcrc = 0;
}
CORE_COLD void verify(int s) {   // the resident bytes against the full CRC, kVerifySlice a tick
  Slot& x = S[s];
  lib::Ref r;
  make_ref(x, &r);
  pcache::Info in;
  if (!pcache::is(x.e, r) || pcache::state(x.e) != pcache::kReady || !pcache::get(x.e, &in) || in.blk != x.blk) {   // gone: again
    pcache::unpin(x.blk);
    x.blk = x.e = -1, x.st = kHave;
    return;
  }
  const uint32_t bytes = x.fp.frames * 2;
  const uint32_t n = bytes - x.vpos < kVerifySlice ? bytes - x.vpos : kVerifySlice;
  x.vcrc = lib::crc32(x.vcrc, (const uint8_t*)in.pcm + x.vpos, n);   // (the int16 image is little-endian: the Pi and the Mac)
  x.vpos += n;
  if (x.vpos < bytes) return;
  if (x.vcrc != x.fp.full) {   // not the bytes the Rytm named: never held
    pcache::unpin(x.blk);
    x.blk = -1;
    return bad_file(s);
  }
  x.st = kHeld;
  set_bit(g_held, s, true);
}

CORE_COLD void deactivate() {
  for (int s = 1; s <= slotwire::kSlots; ++s) {
    release(s);
    S[s] = Slot{};
    S[s].e = S[s].blk = -1;
  }
  job_free();
  for (int i = 0; i < 4; ++i) g_ask[i] = 0xFFFFFFFFu, g_held[i] = 0;
  g_ask[0] &= ~1u;   // (slot 0 is the OFF sample)
  g_have_info = false, g_wait = false, g_nack = false, g_active = false;
}

CORE_COLD bool is_playing() { return transport_playing() || (g_nack && (int32_t)(now_ms() - g_nack_until) < 0); }

// the project's map, a record of what the project's slots hold (written, not read back: the file names carry the identity):
// "#sidecar rytmmap 1", then "S <slot> <frames> <fingerprint crc hex> <full crc hex> <sha256 hex>"
CORE_COLD void map_path(const char* proj, char* fn, int cap) {
  if (cap > 0) fn[0] = 0;
  fmt::path("rytmmap", proj, -1, fn, cap);
}
CORE_COLD int map_text() {
  int n = sniprintf(g_txt, sizeof g_txt, "#sidecar rytmmap 1\n");
  for (int s = 1; s <= slotwire::kSlots; ++s) {
    const Slot& x = S[s];
    if (!x.has_sha || x.st == kEmpty || x.st == kAsk || x.st == kNeedPull || x.st == kLong || x.st == kBad) continue;
    char h[65];
    lib::hex(x.sha, 32, h);
    if (n + 100 > (int)sizeof g_txt) break;
    n += sniprintf(g_txt + n, sizeof g_txt - (size_t)n, "S %d %u %08x %08x %s\n", s, (unsigned)x.fp.frames, (unsigned)x.fp.crc, (unsigned)x.fp.full, h);
  }
  return n;
}
CORE_COLD void map_write() {
  if (!g_proj[0]) return;
  char fn[96];
  map_path(g_proj, fn, sizeof fn);
  if (!fn[0]) return;
  const int n = map_text();
  if (!fmt::post_queue(fn, g_txt, (uint32_t)n)) log(CORE_STR("rstore: %s not written to the card (refused or out of memory)"), fn);
}

}  // namespace

CORE_COLD void set_link(slotwire::Link* l) {
  g_link = l;
  g_wait = false;
}
CORE_COLD void link_event(bool up) {
  g_down = !up;
  g_wait = false, g_nack = false, g_resend = 0;
  job_free();   // a pull in progress starts again from its first chunk (nothing of it was a file)
  g_hold_until = 0;
  if (up) {   // the Rytm's state is gone with its link: no bit survives a hello (holding again needs no pull)
    for (int s = 1; s <= slotwire::kSlots; ++s)
      if (S[s].st != kEmpty) drop(s);
    ask_slot(0), g_have_info = false;
  }
}
CORE_COLD void project_changed() {
  if (g_dirty && g_active) map_write();   // the old project's map, before it is forgotten
  g_dirty = false;
  deactivate();
  sniprintf(g_proj, sizeof g_proj, "%s", project);
}
CORE_COLD void reset() {
  deactivate();
  g_link = nullptr;
  g_nk = 0;
  memset(K, 0, sizeof K);
  g_late = g_pulled = g_chunks = g_sent = 0;
  g_hold_until = g_nack_until = 0;
  g_down = false;
  g_proj[0] = 0;
  g_dirty = false;
  g_resend = 0, g_ask_at = 0;
  for (int s = 0; s <= slotwire::kSlots; ++s) S[s].e = S[s].blk = -1;
}

CORE_COLD void tick() {
  // a card request of an aborted job is collected before anything else uses g_rq (its result belongs to nobody now)
  if (g_rq_busy && !J.on) {
    if (!cardq::idle(&g_rq)) return;
    g_rq.state = cardq::kFree, g_rq_busy = false;
  }
  if (!g_link) return;
  const bool want = (scmode::bits() & scmode::kSamples) && !scmode::changing() && g_proj[0] && !strcmp(g_proj, project);
  if (!want) {
    if (g_active) deactivate();
    return;
  }
  if (!g_active) {
    deactivate();   // (a clean start: every slot asked)
    g_active = true;
    pcache::begin(pool_ram_budget());   // (a call after the first changes nothing)
  }
  const uint32_t t = now_ms();
  uint8_t m[slotwire::kMsgMax];
  for (int i = 0; i < 2 && !g_down; ++i) {   // what the Rytm says
    const int n = g_link->recv(m, (int)sizeof m);
    if (n <= 0) break;
    on_msg(m, n);
  }
  if (g_wait && (int32_t)(t - g_wait_ms) > (int32_t)kReplyTimeoutMs) {   // no answer: the same request again; only after
    g_wait = false;                                                      // kResends of them is the link as good as cut
    if (++g_resend > kResends) {
      g_resend = 0;
      if (J.on) job_fail();   // a Rytm that never answers a pull: counted against the sample (waits, then failed), the next slot goes on
      job_free();
      ask_slot(0);
      g_hold_until = t + 1000;
    }
  }
  if (g_ask_at && (int32_t)(t - g_ask_at) >= 0) {   // the slots whose full CRC the Rytm had not ready
    g_ask_at = 0;
    for (int s = 1; s <= slotwire::kSlots; ++s)
      if (S[s].wait_full) ask_slot(s);
  }
  if (is_playing()) return;   // no request and no card traffic of ours while it plays; a pull's piece stays staged
  if (J.on && (J.writing || J.ph != kPull)) return job_card();   // the card work of the pull: one request, no wait
  if (!g_down && !g_wait && (int32_t)(t - g_hold_until) >= 0) send_next();
  // the pool RAM: one slot a tick, round robin; its loading goes on through the card core
  for (int k = 0; k < slotwire::kSlots; ++k) {
    const int s = 1 + (g_rr - 1 + k) % slotwire::kSlots;
    if (S[s].st == kHave || S[s].st == kLoading || S[s].st == kNoRoom || S[s].st == kVerify) {
      if (S[s].st == kVerify) verify(s);
      else residency(s);
      g_rr = (uint8_t)(1 + s % slotwire::kSlots);
      break;
    }
  }
  for (int s = 1; s <= slotwire::kSlots; ++s)
    if (S[s].st == kLoading) {
      pcache::step();
      break;
    }
}

CORE_COLD bool save() {
  if (!g_dirty || now_ms() - g_dirty_ms < 1000) return false;
  g_dirty = false;
  if (!g_active || !g_proj[0]) return true;
  map_write();
  return true;
}
CORE_COLD void save_due() {
  if (g_dirty) g_dirty_ms = now_ms() - 1000;
}

CORE_COLD bool held(int slot) { return slot >= 1 && slot <= slotwire::kSlots && bit(g_held, slot); }
CORE_COLD void held_map(uint32_t out[4]) { memcpy(out, g_held, sizeof g_held); }
CORE_COLD bool trig(int slot) {
  if (!held(slot)) return false;
  Slot& x = S[slot];
  lib::Ref r;
  make_ref(x, &r);
  if (x.st == kHeld && pcache::is(x.e, r) && pcache::state(x.e) == pcache::kReady && pcache::pins(x.blk) > 0) return true;
  ++g_late;   // the bit was set and the sample is not there: a late start (it must never happen)
  release(slot);
  x.st = kHave;
  return false;
}
CORE_COLD uint32_t late_starts() { return g_late; }

CORE_COLD void force_progress(const Progress* p) {
  g_forced = p != nullptr;
  if (p) g_force = *p;
}
CORE_COLD Progress progress() {
  if (g_forced) return g_force;
  Progress p = {};
  p.active = g_active;
  p.why = "";
  if (!g_active) return p;
  for (int s = 1; s <= slotwire::kSlots; ++s) {
    switch (S[s].st) {
      case kAsk: case kNeedPull: ++p.total; break;
      case kBad: ++p.total, ++p.failed; break;
      case kHave: case kLoading: case kNoRoom: case kVerify: ++p.total, ++p.done; break;
      case kHeld: ++p.total, ++p.done, ++p.held; break;
      case kLong: ++p.toolong; break;
      default: break;
    }
  }
  p.pulling = J.on;
  const uint32_t part = J.on ? (J.ph == kPull ? J.next * 100 / (J.fp.frames ? J.fp.frames : 1) : 100) : 0;
  p.pct = p.total ? (int)(((uint32_t)p.done * 100 + part) / (uint32_t)p.total) : (g_have_info ? 100 : 0);
  if (p.pct > 100) p.pct = 100;
  p.paused = is_playing();
  if (p.paused) p.why = "PLAYING";
  return p;
}
CORE_COLD int line(char* o, int cap) {
  const Progress p = progress();
  if (!o || cap <= 0) return 0;
  o[0] = 0;
  if (!p.active) return 0;
  return sniprintf(o, (size_t)cap, CORE_STR("RYTM SAMPLES %d / %d"), p.done, p.total);
}
CORE_COLD int bar(char* o, int cap) {
  if (!o || cap <= 0) return 0;
  o[0] = 0;
  const Progress p = progress();
  if (!p.pulling || cap < 13) return 0;
  int n = 0;
  o[n++] = '[';
  for (int i = 0; i < 10; ++i) o[n++] = i < p.pct / 10 ? '#' : '-';
  o[n++] = ']', o[n] = 0;
  return n;
}
CORE_COLD int json(char* o, int cap) {
  const Progress p = progress();
  return sniprintf(o, (size_t)cap,
                   CORE_STR("{\"active\":%s,\"done\":%d,\"total\":%d,\"held\":%d,\"toolong\":%d,\"failed\":%d,\"pct\":%d,\"pulling\":%s,\"paused\":%s,\"why\":\"%s\"}"),
                   p.active ? "true" : "false", p.done, p.total, p.held, p.toolong, p.failed, p.pct, p.pulling ? "true" : "false",
                   p.paused ? "true" : "false", p.why);
}

CORE_COLD int sample_path(const slotwire::Fp& fp, char* out, int cap) {
  return sniprintf(out, (size_t)cap, "/Samples/Rytm/R%08x-%08x-%08x.wav", (unsigned)fp.frames, (unsigned)fp.crc, (unsigned)fp.full);
}
CORE_COLD bool writing() { return g_rq_busy; }
CORE_COLD uint8_t request_id() { return g_wait_id; }
CORE_COLD uint32_t pulled_samples() { return g_pulled; }
CORE_COLD uint32_t pulled_chunks() { return g_chunks; }
CORE_COLD uint32_t requests_sent() { return g_sent; }

}  // namespace rstore
}  // namespace core
