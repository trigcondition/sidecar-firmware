// core/stock/stock_laws.h - the stock sample player's laws, as measured from the outside (black box: the player's
// record and its output read while it played test samples; no code of the player was read). Pure functions, no state:
// the stock-layer voice (stock_voice.h) uses them every stock block, the tests (tests/test_stock_laws.cpp) check them
// against the measurements.
//
// Words are the Rytm's effective sample words: value << 8 with the fine part in the low byte (0..32767; 120 << 8 =
// 30720 is STA / END's whole length). Units: a rate word is 5.27 (0x08000000 = one sample frame an output frame, so
// it is half a frame's advance in 2^-28 frame: the voice reads twice a frame); a gain word 2.30; a step (the file's
// rate / 48000) 2.30; a position 2^-28 frame.
#pragma once
#include <math.h>
#include <stdint.h>

namespace core {
namespace stock {

constexpr int kStockBlock = 32;          // frames a stock block: the words are re-read and the gain ramps once a block
constexpr uint16_t kWholeWord = 30720;   // STA / END 120: the sample's length
constexpr int kMinRegion = 141;          // a region (loop or one-shot) shorter than this plays this many frames
constexpr int kEndFade = 139;            // a one-shot fades from the block that starts this close to its far end
constexpr int kBackOffset = 14;          // backwards the read point sits this many frames below the position
constexpr uint32_t kUnityRate = 0x08000000u, kMaxRate = 0x1fffffffu;
constexpr uint32_t kStep48k = 0x40000000u;   // a 48 kHz file

// The step of a file rate (2.30 = rate / 48000), rounded to nearest: 0x40000000 at 48 kHz, 0x3acccccd at 44.1 kHz.
inline uint32_t step_word(uint32_t file_rate) {
  return (uint32_t)(((uint64_t)file_rate << 30) / 48000u + ((((uint64_t)file_rate << 30) % 48000u) * 2 >= 48000u ? 1u : 0u));
}

// floor(a / b) for b > 0 (C's division truncates toward zero)
inline int64_t floor_div(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// The pitch in 1/2048 octave: (TUN, FIN and the note in semitones x 16384) / 96, floored, clamped to +-2 octaves. The
// note is 12..59 (36 = unpitched); TUN 0..40 and 88..127 are flat at the clamp because the note is added before it.
inline int32_t pitch_k(uint16_t tun, uint16_t fin, int note) {
  int64_t a = ((int64_t)tun - 16384) * 64 + ((int64_t)fin - 16384) + ((int64_t)note - 36) * 16384;
  int64_t k = floor_div(a, 96);
  return (int32_t)(k < -4096 ? -4096 : k > 4096 ? 4096 : k);
}

// The rate word (5.27): 0x08000000 x step x 2^(k / 2048), at most 0x1fffffff; negative backwards. The stock's own 2^x is
// not known exactly: this one meets the measured words to +-1 LSB (one LSB = 2^-27 of the rate: inaudible).
inline int32_t rate_word(uint16_t tun, uint16_t fin, int note, uint32_t step, bool backwards) {
  const int32_t k = pitch_k(tun, fin, note);
  double r = (double)step * (1.0 / 8.0) * exp2((double)k / 2048.0);   // step / 2^30 x 2^27
  uint32_t w = r >= (double)kMaxRate ? kMaxRate : (uint32_t)floor(r);
  return backwards ? -(int32_t)w : (int32_t)w;
}

// The gain word (2.30): 2 LEVw^2 (LEV 100 = 0x4e200000, LEV 127 = 0x7e020000). Velocity has no part.
inline uint32_t gain_word(uint16_t lev) { return 2u * (uint32_t)lev * (uint32_t)lev; }

// The frame of a STA / END word: floor(word x length / 30720); a word past 120 counts as 120.
inline uint32_t frame_of(uint16_t word, uint32_t length) {
  if (word > kWholeWord) word = kWholeWord;
  return (uint32_t)(((uint64_t)word * length) / kWholeWord);
}

// LOP: a word of 256 or more loops (every value 1..127 is on); a gliding word of 1..255 does not: measured in a glide,
// where the loop held at 317 and the note ended at 4 (nothing measured in between)
inline bool loop_on(uint16_t lop) { return lop >= 256; }

// STA >= END (as words) plays backwards from STA down to END; STA = END counts as backwards
inline bool backwards(uint16_t sta, uint16_t end) { return sta >= end; }

// The region the voice plays (a loop's ring, a one-shot's ends): lo .. hi = the STA and END frames in order, at least
// kMinRegion frames (hi = lo + 141), and inside the sample (past its end: the last 141 frames).
struct Region {
  int64_t lo, hi;
};
inline Region region(uint32_t sta_frame, uint32_t end_frame, uint32_t length) {
  int64_t lo = sta_frame < end_frame ? sta_frame : end_frame, hi = sta_frame < end_frame ? end_frame : sta_frame;
  if (hi - lo < kMinRegion) {
    hi = lo + kMinRegion;
    if (hi > (int64_t)length) {
      lo = (int64_t)length - kMinRegion;
      if (lo < 0) lo = 0;
      hi = lo + kMinRegion;
    }
  }
  return {lo, hi};
}

// BR: 0 = off; else a floor quantiser on the finished output (after the pole and the clamp, before the gain), M levels
// a half scale and a step of 2^30 / Mf (16-bit full scale = 2^30). The exponent is taken in 1/2048 octave and rounded up
// by one: K = floor((32512 - BRw) x 74 / 127) + 1, Mf = 2^(K / 2048), M = floor(Mf). The low byte counts.
struct Bits {
  double m, step;   // levels a half scale; the step in units of 2^-30 full scale
};
inline Bits bits_of(uint16_t br) {
  const int64_t k = floor_div(((int64_t)32512 - br) * 74, 127) + 1;
  const double mf = exp2((double)k / 2048.0);
  return {floor(mf), 1073741824.0 / mf};
}
inline double bits_apply(double s, const Bits& b) { return b.step * floor(s * b.m * (1.0 / 1073741824.0)); }

// A one-shot is ending (its gain target a quarter of the last, every block) at a block that starts with the far end of
// its region kEndFade frames away or closer; it stops at the first block that starts past it.
inline bool one_shot_ending(bool back, int64_t pos_frame, const Region& r) {
  return back ? pos_frame - r.lo <= kEndFade : r.hi - pos_frame <= kEndFade;
}
inline bool one_shot_past(bool back, int64_t pos_frame, const Region& r) { return back ? pos_frame < r.lo : pos_frame > r.hi; }

// A sample frame read by the player: one LSB smaller in magnitude above 16384 (measured on every rate)
inline int32_t read_law(int16_t x) { return x > 16384 ? x - 1 : x < -16384 ? x + 1 : x; }

}  // namespace stock
}  // namespace core
