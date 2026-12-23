// core/fx/voice_owner.h - which track a shared voice plays, at which frame of the stems. RS/CP, MT/HT, CH/OH and CY/CB
// each share a voice of the Rytm, and so one Overbridge stem; each track has its own sends and pan (send_fx.h, stock_fx.h).
// A Rytm with rytm-mods 0025 "The owner of a shared voice" tells, once this side asked (core/mod/rytm_owner.h):
//   F0 7D 52 54 2D 01 1A <owners> <block hi7> <block lo7> F7
//   owners: bit 0 RS/CP, 1 MT/HT, 2 CH/OH, 3 CY/CB, set = the pair's second track plays. All four every time.
//   40h clear: a change, taken in that block of the Rytm's audio (32 frames each, the counter's low 14 bits), sent
//   from the audio interrupt two blocks later or more (5, seldom more). 40h set: a state, read by a task just before it was
//   sent: the owners after that block (the answer to the ask, the repeats of a change, a hello).
//
// The frame clock. The stems and the block counter run from one crystal, so a block's first stem frame is
//   off + 32 x block + lag:
// off is learned: a message takes a while to arrive, never less than nothing, so the smallest (frames taken when it arrived - 32 x the
// block it was sent in) seen is the closest; the smallest of the last 64 to 128 messages (a counter that jumped is forgotten). lag:
// how much later the stem comes than a message sent in the same block, less the ramp and the clock's jitter: a constant of the
// device and this engine. kLag is provisional, until a unit is measured (`voiceown=measure`). On a unit a note-on reached the Pi 3.26 ms,
// 156 frames, before its drum's onset in MAIN (docs/pi-engine.md, 2026-10-15), and a stem runs level with MAIN: 156, less the ramp's 32 and
// 16 for the jitter. (Not the 289 frames of loop_frames: that is the way out and back.) A little early only touches the end of the hit that
// the new one cuts, late loses the attack. The Rytm's PERF messages can use the same clock (Frame).
//
// Order: a change is always taken; a state only when it was read 8 blocks or more after the last change's block, since a change's
// message holds the owners up to its own sending and the two are sent by two parts of the Rytm. A message that comes too late for its
// frame is taken at once. No stems coming: the owners are taken as they come. Nothing known (an older Rytm, a new link):
// kNone, and send_fx.h stem_tracks decides.
//
// Header-only and portable. One thread (the Pi: core 0's USB interrupt, which has both the MIDI and the stems).
#pragma once
#include <stdint.h>

namespace core {
namespace fx {
namespace vo {

constexpr uint8_t kNone = 0xFF;       // the owners are not known; bit 4 + p alone: pair p's is not (Unknown)
constexpr uint8_t Unknown(int pair) { return (uint8_t)(16 << pair); }
constexpr uint8_t kState = 0x40;      // in the message's owners: a state, not a change
constexpr int kBlock = 32;            // stem frames a Rytm audio block
constexpr int kLead = 48;             // the switch starts this long before the hit: the ramp's 32 and 16 for the jitter
constexpr int kLag = 156 - kLead;     // 108 frames (2.3 ms), provisional: above
constexpr int kRampFrames = 32;       // the sends' and pan's ramp at a switch (0.7 ms)
// the pair's bit in the owners for stem v (IN 2..9: BD SD RS/CP BT LT MT/HT CH/OH CY/CB), -1: one track's stem
constexpr int8_t kStemBit[8] = {-1, -1, 0, -1, -1, 1, 2, 3};
// which of stem v's two tracks plays (0 / 1), -1 not known or a stem with one track
constexpr int which(uint8_t owners, int v) { return kStemBit[v] < 0 || (owners >> (4 + kStemBit[v]) & 1) ? -1 : owners >> kStemBit[v] & 1; }

// late: changes that arrived after their hit's first frame (by lag + kLead; one that comes within kLead of it is taken at once, and is no fault:
// a wait of 4 blocks); late_max: frames after it at most; margin_min: frames before it at least
struct Stats { uint32_t changes, states, old, late; int32_t late_max, margin_min; };

class Owners {
 public:
  void Forget() { const uint32_t f = f_; const int lag = lag_; const Stats s = st_; *this = Owners(); f_ = f, lag_ = lag, st_ = s; }   // a new link
  void NewStream() { own_ = Now(), clk_ = false, run_ = false, seen_ = false, n_ = 0; }   // the stems start over: the clock too, the owners stay
  void SetLag(int frames) { lag_ = frames < 0 ? 0 : frames > 2400 ? 2400 : frames; }
  int Lag() const { return lag_; }
  uint8_t Now() const { return n_ ? q_[n_ - 1].own : own_; }   // as last told
  const Stats& stats() const { return st_; }

  uint32_t Count() const { return f_; }                      // the next stem frame's number (Frame's count)
  // frames the Rytm sent that never came
  void Lost(uint32_t n) { f_ += n; }
  // the owners at each of the next n stem frames
  void Frames(uint8_t* own, int n) {
    run_ = true;
    for (int i = 0; i < n; ++i, ++f_) {
      while (n_ && (int32_t)(q_[0].f - f_) <= 0) Pop();
      own[i] = own_;
    }
  }
  // the first stem frame of the Rytm's block (its 14-bit counter), false while the clock is not known
  bool Frame(uint16_t block14, uint32_t* f) const {
    if (!clk_) return false;
    *f = Off() + kBlock * Near(block14) + (uint32_t)lag_;
    return true;
  }

  void Message(uint8_t owners, uint16_t block14) {
    const bool state = owners & kState;
    const uint8_t own = owners & 15;
    if (!run_) {   // no stems: nothing to be on time for
      n_ = 0, own_ = own, seen_ = false;
      ++(state ? st_.states : st_.changes);
      return;
    }
    const uint32_t b = clk_ ? Near(block14) : block14;
    Learn(f_ - kBlock * (b + (state ? 1u : 2u)));
    if (state) {
      if (seen_ && Diff(b, last_) < 8 && Diff(b, last_) > -1000) { ++st_.old; return; }
      ++st_.states;
      if (own == Now()) return;
    } else {
      ++st_.changes;
      seen_ = true, last_ = b;
    }
    uint32_t f = state ? f_ : Off() + kBlock * b + (uint32_t)lag_;   // (a state that differs: a change was lost, that hit is here already)
    const int32_t m = (int32_t)(f - f_);
    if (!state && own != Now()) {
      const int32_t hit = m + kLead;
      if (hit < st_.margin_min) st_.margin_min = hit;
      if (hit < 0) ++st_.late, st_.late_max = -hit > st_.late_max ? -hit : st_.late_max;
    }
    if (m < 0) f = f_;
    if (n_ && (int32_t)(f - q_[n_ - 1].f) < 0) f = q_[n_ - 1].f;   // (the clock moved: never before the one ahead of it)
    if (n_ == kQueue) Pop();
    q_[n_++] = {f, own};
  }

 private:
  static constexpr int kQueue = 8;
  struct Ev { uint32_t f; uint8_t own; };
  // block numbers count on from the 14 bits, modulo 2^27 (32 x them is a frame count modulo 2^32)
  static int32_t Diff(uint32_t a, uint32_t b) { return (int32_t)((a - b) << 5) >> 5; }
  uint32_t Near(uint16_t block14) const {   // the block with these 14 bits nearest to now
    const uint32_t now = (f_ - Off()) / kBlock;
    int32_t d = (int32_t)((block14 - now) & 0x3FFF);
    if (d >= 0x2000) d -= 0x4000;
    return now + (uint32_t)d;
  }
  uint32_t Off() const { return ref_ + (uint32_t)(min_[0] < min_[1] ? min_[0] : min_[1]); }
  void Learn(uint32_t c) {
    int32_t d = clk_ ? (int32_t)(c - Off()) : 0;
    if (!clk_ || d > 4800 || d < -4800) {   // the first, or not this clock any more (100 ms off)
      ref_ = c, min_[0] = min_[1] = 0, k_ = 0, clk_ = true, seen_ = false;
      return;
    }
    d = (int32_t)(c - ref_);
    if (++k_ > 64) min_[1] = min_[0], min_[0] = d, k_ = 1;
    else if (d < min_[0]) min_[0] = d;
  }
  void Pop() {
    own_ = q_[0].own;
    for (int i = 1; i < n_; ++i) q_[i - 1] = q_[i];
    --n_;
  }
  uint32_t f_ = 0;                    // stem frames so far, the lost ones too
  uint32_t ref_ = 0, last_ = 0;       // last_: the last change's block
  int32_t min_[2] = {0, 0};
  int k_ = 0, n_ = 0, lag_ = kLag;
  bool clk_ = false, run_ = false, seen_ = false;
  uint8_t own_ = kNone;
  Ev q_[kQueue] = {};
  Stats st_ = {0, 0, 0, 0, 0, 1 << 20};
};

// The message out of the Rytm's MIDI bytes as they arrive (realtime bytes may stand inside it): every other byte passes by
class Scan {
 public:
  bool Feed(uint8_t b) {   // true: a whole message: owners(), block()
    if (b >= 0xF8) return false;
    static constexpr uint8_t kHead[7] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 0x01, 0x1A};
    if (b == 0xF0) { n_ = 1; return false; }
    if (!n_) return false;
    if (n_ < 7) { n_ = b == kHead[n_] ? n_ + 1 : 0; return false; }
    if (n_ < 10) {
      if (b & 0x80) { n_ = 0; return false; }
      d_[n_++ - 7] = b;
      return false;
    }
    if (b < 0x80) return false;       // (a later field: passed by)
    n_ = 0;
    return b == 0xF7;
  }
  uint8_t owners() const { return d_[0]; }
  uint16_t block() const { return (uint16_t)(d_[1] << 7 | d_[2]); }

 private:
  int n_ = 0;
  uint8_t d_[3] = {0, 0, 0};
};

}  // namespace vo
}  // namespace fx
}  // namespace core
