// core/stock/stock_voice.h - the stock-layer voice: the Rytm's own sample player as a Pi voice, so a track's sample
// layer can be played here instead of on the Rytm and sound the same. One instance a Rytm voice (core::stock::sv),
// beside the Sidecar's own voices and independent of them; nothing plays through it until a trig reaches it (today only
// the console's test entry: stock_control.h).
//
// The model (measured from the outside; see stock_laws.h for the laws):
//   - a position P (2^-28 frame) read twice an output frame: y = sum_d kKernel[phase][d] x[floor(P) + d] (6 taps,
//     256 phases, the phase = the top 8 bits of the fraction, no interpolation), then P += the rate word;
//     backwards the read point sits 14 frames below P;
//   - a 40-tap filter at twice the rate, decimation by 2, one pole: s = v - kPole s';
//   - the clamp at 16-bit full scale (2^30), BR's quantiser, the gain (a linear ramp inside each 32-frame stock block):
//     S = s x gain / 2^31, full scale 2^31;
//   - each stock block (32 frames, counted from the note's first frame, independent of the caller's block size) re-reads
//     TUN, FIN, BR, STA, END, LOP and LEV: the rate steps, the gain ramps, END and LOP act live, a loop wraps at the
//     block's start and reads its region as a ring inside the block; a one-shot fades (the gain target quartered
//     every block) from 139 frames before its end and stops at the first block that starts past it, then rings out
//     one or two blocks with the gain back at the full word; a trig on a sounding voice first fades the old note to 0
//     over one block. SMP is taken at the trig only.
// S is what the Rytm's mixer gets from its sample layer at weight 1; an Overbridge voice input enters at 0.5, so the
// output stage adds 2 x S (render_plane).
#pragma once
#include <stdint.h>

#include "machines.h"
#include "stock/stock_laws.h"

namespace core {
namespace stock {

// A sample as the voice reads it: 16-bit mono frames, bit for bit the Rytm's, at the file's rate (step 2.30 = rate /
// 48000). The frames stay valid (pinned) until the voice says it is done with them (Voice::done).
struct Sample {
  const int16_t* pcm = nullptr;
  uint32_t frames = 0;
  uint32_t step = kStep48k;
};

// The eight effective sample words (value << 8, the fine part in the low byte)
struct Words {
  uint16_t tun = 16384, fin = 16384, smp = 0, br = 0, sta = 0, end = kWholeWord, lop = 0, lev = 100 << 8;
};

class Voice {
 public:
  // --- the control core (between render blocks; the block handshake keeps the render core out meanwhile) ---
  // A trig: the sample (null pcm or no frames: the silent OFF sample of 248 frames), the words, the note (12..59, 36 =
  // unpitched) and the position's start fraction (2^-28 frame; the stock keeps whatever its counter held: any phase
  // is as stock as another). On an idle voice the note starts at the next frame rendered; on a sounding one the next
  // stock block fades the old note to 0 and the note starts after it.
  void trig(const Sample& s, const Words& w, int note, uint32_t frac = 0);
  void params(const Words& w);   // the words from the next stock block on (SMP is ignored: taken at the trig only)
  void release();                // one stock block linear to 0, then silence (a declined trig, a sample that left)
  void silence();                // CC 120: a 5 ms ramp out (240 frames), then silence
  // The note is over and its sample no longer read (the render core sets it; the control core then unpins it)
  bool done() const { return done_; }
  void clear_done() { done_ = false; }
  const Sample& sample() const { return smp_; }
  // The voice may still read these frames: the sounding (or fading, or ringing-out) note's, or a trig's not started
  // yet. A retrig's old sample stays pinned until this says no (the fade block reads it)
  bool reads(const int16_t* pcm) const {
    return pcm && ((state_ != kIdle && smp_.pcm == pcm) || (pend_trig_ && pend_smp_.pcm == pcm));
  }

  // --- the render core ---
  bool idle() const { return state_ == kIdle && !pend_trig_; }
  // n frames of S (full scale 2^31) into out. An idle voice writes zeros and returns false at once.
  bool render(double* out, int n);

  // --- tests: the golden A/B's forced mode and what each stock block did ---
  void force(int32_t rate, uint32_t gain) { frate_ = rate, fgain_ = gain, forced_ = true; }   // the next block only
  struct Record {
    int32_t rate;        // the rate word used
    uint32_t gain;       // the gain target used
    uint32_t gain_law;   // the gain target the laws give (equal to gain unless forced)
    int32_t rate_law;    // the rate word the laws give
    int64_t pos;         // the position (whole frames) after the block
    bool playing, ending, back, loop;
  };
  const Record& last() const { return rec_; }
  bool sounding() const { return state_ == kPlay; }   // a note reads its sample (not fading for a retrig, not ringing out)

 private:
  enum State : uint8_t { kIdle, kPlay, kFade, kTail };
  void block();
  void start();
  double read(int64_t p, const Region& rg, bool loop, bool glitch) const;

  // pending (control core)
  Sample pend_smp_;
  Words pend_w_;
  int pend_note_ = 36;
  uint32_t pend_frac_ = 0;
  bool pend_trig_ = false, pend_dirty_ = false, pend_release_ = false, pend_silence_ = false;
  // the note
  static const int16_t kOff[248];
  Sample smp_;
  Words w_;
  int note_ = 36;
  State state_ = kIdle;
  bool back_ = false, first_ = false, done_ = false;
  bool silencing_ = false;
  int sil_n_ = 240;         // CC 120's ramp: frames left of 240
  int64_t p_ = 0;           // the position, 2^-28 frame
  uint32_t tgt_ = 0;        // the last block's gain target
  int tail_ = 0;            // blocks rendered since the stop
  bool tail_small_ = false; // the last block's ring-out under the BR click's threshold
  // the filter: the last 38 values of the 2x stream before the block, then the block's 64
  static constexpr int kHist = 38;
  double y_[kHist + 2 * kStockBlock] = {};
  double pole_ = 0.0;
  double buf_[kStockBlock] = {};
  int bi_ = kStockBlock;    // the next frame of buf_ to hand out (kStockBlock: a new block is due)
  // forced mode (tests)
  int32_t frate_ = 0;
  uint32_t fgain_ = 0;
  bool forced_ = false;
  Record rec_ = {};
};

extern Voice sv[kVoices];

// The render core: voices v0..v1-1's n frames into plane rows (column = voice): the Overbridge word of each voice's
// stock layer, saturate(2 x S) (Q31 of the Overbridge full scale). Idle voices write zeros. Returns the voices that
// sounded (a bit each).
uint32_t render_plane(int32_t (*plane)[kVoices], int n, int v0, int v1);
// Plane frames that hit full scale since the start (a guard: the stock clamp keeps 2 x S under 0.984 FS). Monotonic: any
// number of readers, none resets it (relaxed atomics: each voice's count is written by the core that renders it)
uint32_t clamps();

}  // namespace stock
}  // namespace core
