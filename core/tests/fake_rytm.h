// core/tests/fake_rytm.h - a host-side test double of the Rytm's `slot info` / `slot pull` ops (core/mod/rytm_slotwire.h): a sample
// table in memory, read-only, chunked, answering only while stopped (a NACK when playing), a link that can be cut after a chosen
// chunk, and slot changes (with the Rytm's event or without). It speaks the wire bytes only: what the store sends is decoded
// here, what it reads is encoded here.
#pragma once
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

#include "mod/rytm_slotwire.h"

struct FakeRytm : core::slotwire::Link {
  std::vector<int16_t> slot[128];   // slot 0 is the OFF sample: never read
  bool playing = false;             // the transport: requests are answered with a NACK
  bool up = true;                   // the link: down, send() fails and nothing is read
  int cut_after_chunks = -1;        // after this many pull replies the link goes down (-1: never)
  uint32_t infos = 0, pulls = 0;    // requests answered (kOk) ...
  uint32_t nacks = 0;               // ... and refused
  uint32_t writes = 0;              // what the Rytm's memory saw written: nothing, ever (the ops are read-only)
  uint32_t requests = 0;            // every request received
  uint32_t pull_frames[128] = {};   // frames served per slot
  std::deque<std::vector<uint8_t>> out;
  // faults
  int full_not_ready = 0;           // the next N info replies say the full CRC is not ready (per slot reported)
  uint32_t lie_crc = 0, lie_full = 0;   // xor onto the reported fingerprint CRC / full CRC (a port slip)
  bool corrupt = false;             // every pull reply's bytes are damaged after its CRC was made
  bool silent_pull = false;         // pull requests are never answered (an op the Rytm ignores) ...
  bool busy_pull = false;           // ... or always answered "busy" ...
  int bad_slot = 0;                 // ... for this slot only (0: every slot)
  bool refuse_pull = false;         // every pull is NACKed "no such slot" while info still reports it
  bool dup_all = false;             // every reply arrives twice (a request sent twice, both answered)
  int drop_replies = 0;             // the next N replies are lost (the link stays up)

  void set(int s, std::vector<int16_t> pcm) { slot[s] = std::move(pcm); }
  // The Rytm's own change of a slot: LOAD TO PROJ, a replace ... With the event the Pi is told; without, only a new info shows it.
  void change(int s, std::vector<int16_t> pcm, bool event = true) {
    slot[s] = std::move(pcm);
    if (event && up) {
      uint8_t m[8];
      out.emplace_back(m, m + core::slotwire::enc_changed(m, s));
    }
  }
  void cut() { up = false, out.clear(); }
  void restore() { up = true; }

  bool send(const uint8_t* m, int n) override {
    using namespace core::slotwire;
    if (!up) return false;
    ++requests;
    Msg r;
    uint8_t o[kMsgMax];
    if (!dec_request(m, n, &r)) return true;   // not ours: ignored (the Pi sent something malformed)
    const bool mine = bad_slot == 0 || r.slot == bad_slot;
    if (r.op == kOpPull && silent_pull && mine) return true;
    if (r.op == kOpPull && busy_pull && mine) {
      ++nacks;
      push(o, enc_nack(o, kOpPull, r.id, kNackBusy, r.slot));
      return true;
    }
    if (playing) {
      ++nacks;
      push(o, enc_nack(o, r.op, r.id, kNackPlaying, r.slot));
      return true;
    }
    if (r.op == kOpInfo) {
      if (r.first < 1 || r.count < 1 || r.count > kInfoMax || r.first + r.count > kSlots + 1) {
        ++nacks;
        push(o, enc_nack(o, kOpInfo, r.id, kNackRange, 0));
        return true;
      }
      Fp fp[kInfoMax];
      bool ready[kInfoMax];
      for (int i = 0; i < r.count; ++i) {
        fp[i] = identity(slot[r.first + i].data(), (uint32_t)slot[r.first + i].size());
        ready[i] = true;
        if (fp[i].frames) {
          if (full_not_ready > 0) ready[i] = false, --full_not_ready;
          fp[i].crc ^= lie_crc, fp[i].full ^= lie_full;
        }
      }
      ++infos;
      push(o, enc_info_rep(o, r.id, r.first, r.count, fp, ready));
      return true;
    }
    if (r.slot < 1 || r.slot > kSlots || slot[r.slot].empty() || refuse_pull) {
      ++nacks;
      push(o, enc_nack(o, kOpPull, r.id, kNackNoSlot, r.slot));
      return true;
    }
    const std::vector<int16_t>& s = slot[r.slot];
    if (r.off >= s.size() || r.frames < 1 || r.frames > kChunkFrames) {
      ++nacks;
      push(o, enc_nack(o, kOpPull, r.id, kNackRange, r.slot));
      return true;
    }
    uint32_t n2 = (uint32_t)s.size() - r.off < r.frames ? (uint32_t)s.size() - r.off : r.frames;
    uint8_t raw[kChunkFrames * 2];
    for (uint32_t i = 0; i < n2; ++i) raw[2 * i] = (uint8_t)((uint16_t)s[r.off + i] & 0xff), raw[2 * i + 1] = (uint8_t)((uint16_t)s[r.off + i] >> 8);
    ++pulls;
    pull_frames[r.slot] += n2;
    const int len = enc_pull_rep(o, r.id, r.slot, r.off, raw, n2);
    if (corrupt) o[21] ^= 1;   // a septet of the packed bytes
    push(o, len);
    if (cut_after_chunks >= 0 && (int)pulls >= cut_after_chunks) cut_after_chunks = -1, cut();   // the reply is lost with the link
    return true;
  }
  int recv(uint8_t* m, int cap) override {
    if (!up || out.empty()) return 0;
    const std::vector<uint8_t>& f = out.front();
    int n = (int)f.size() < cap ? (int)f.size() : cap;
    memcpy(m, f.data(), (size_t)n);
    out.pop_front();
    return n;
  }
  void push(const uint8_t* o, int n) {
    if (drop_replies > 0) return (void)--drop_replies;
    out.emplace_back(o, o + n);
    if (dup_all) out.emplace_back(o, o + n);
  }
};
