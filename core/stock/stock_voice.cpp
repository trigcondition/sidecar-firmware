// core/stock/stock_voice.cpp - see stock_voice.h.
#include "stock/stock_voice.h"

#include <string.h>

#include "stock/stock_tables.h"

namespace core {
namespace stock {

Voice sv[kVoices];
const int16_t Voice::kOff[248] = {};

static uint32_t g_clamps[kVoices];   // per voice, monotonic: each render core counts its own voices'

void Voice::trig(const Sample& s, const Words& w, int note, uint32_t frac) {
  pend_smp_ = s;
  pend_w_ = w;
  pend_note_ = note;
  pend_frac_ = frac & ((1u << 28) - 1);
  pend_dirty_ = true;
  pend_trig_ = true;
  pend_release_ = pend_silence_ = false;
}

void Voice::params(const Words& w) {
  pend_w_ = w;
  pend_dirty_ = true;
}

// (a trig not started on an idle voice: dropped, and done at once, so its pin goes at the next control pass)
void Voice::release() {
  if (pend_trig_ && state_ == kIdle) done_ = true;
  pend_trig_ = false;
  pend_release_ = true;
}

void Voice::silence() {
  if (pend_trig_ && state_ == kIdle) done_ = true;
  pend_trig_ = pend_release_ = false;
  pend_silence_ = true;
}

void Voice::start() {
  smp_ = pend_smp_;
  if (!smp_.pcm || !smp_.frames) smp_.pcm = kOff, smp_.frames = sizeof kOff / sizeof kOff[0], smp_.step = kStep48k;
  note_ = pend_note_;
  back_ = backwards(w_.sta, w_.end);
  p_ = ((int64_t)frame_of(w_.sta, smp_.frames) << 28) + pend_frac_;
  memset(y_, 0, sizeof y_);
  pole_ = 0.0;
  first_ = true;
  tail_ = 0;
  state_ = kPlay;
  done_ = false;
}

// One substep's read: the six taps around the read point, the region's rules for taps outside it
double Voice::read(int64_t p, const Region& rg, bool loop, bool glitch) const {
  const int64_t n0 = (p >> 28) - (back_ ? kBackOffset : 0);
  const double* k = kKernel[(p >> 20) & 255];
  const int64_t len = (int64_t)smp_.frames, ring = rg.hi - rg.lo > 1 ? rg.hi - rg.lo : 1;
  double y = 0.0;
  for (int d = 0; d < kTaps; ++d) {
    int64_t t = n0 + d;
    if (loop) {   // a loop reads its region as a ring past its far end (forwards the taps never sit below the position,
                  // backwards never above it: only the far side wraps)
      if (back_ ? t < rg.lo : t >= rg.hi) t = rg.lo + ((t - rg.lo) % ring + ring) % ring;
    } else if (back_ && glitch && t < rg.lo) {   // a backward one-shot's first block (and one that starts on its end)
      t += rg.hi - rg.lo;
    }
    if (t < 0 || t >= len) continue;
    if (!loop && (back_ ? t < rg.lo : t >= rg.hi)) continue;   // a one-shot reads nothing past its region
    y += k[d] * (double)read_law(smp_.pcm[t]);
  }
  return y;
}

// One stock block: the words, the note's state, 64 reads, the filter, the clamp, BR, the gain ramp into buf_
void Voice::block() {
  if (pend_dirty_) w_ = pend_w_, pend_dirty_ = false;
  if (state_ == kFade) state_ = kIdle, done_ = true;   // the fade block is over
  if (pend_release_) {
    pend_release_ = false;
    if (state_ == kPlay) state_ = kFade;
    else if (state_ == kTail) state_ = kIdle, done_ = true;
  }
  if (pend_trig_) {
    if (state_ == kPlay) {
      state_ = kFade;   // the old note runs linearly to 0 over this block; the new one starts in the next
    } else {
      pend_trig_ = false;
      silencing_ = false, sil_n_ = 240;
      start();
    }
  }
  const bool forced = forced_;
  forced_ = false;
  if (state_ == kIdle) {
    memset(buf_, 0, sizeof buf_);
    return;
  }
  const uint32_t len = smp_.frames;
  const int32_t rate_law = rate_word(w_.tun, w_.fin, note_, smp_.step, back_);
  const int32_t rate = forced ? frate_ : rate_law;
  const bool loop = loop_on(w_.lop);
  const Region rg = region(frame_of(w_.sta, len), frame_of(w_.end, len), len);
  bool playing = state_ == kPlay || state_ == kFade;
  if (playing && loop && !first_) {   // a loop wraps at a block's start, once
    if (!back_ && (p_ >> 28) > rg.hi) p_ -= (rg.hi - rg.lo) << 28;
    else if (back_ && p_ < (rg.lo << 28)) p_ += (rg.hi - rg.lo) << 28;
  }
  const int64_t pf = p_ >> 28;
  if (playing && !loop && one_shot_past(back_, pf, rg)) {   // a one-shot past its end: it stops, the filters ring out
    playing = false;
    if (state_ == kPlay) state_ = kTail, tail_ = 0;
  }
  if (state_ == kTail) ++tail_;
  const bool ending = playing && !(back_ && first_) && one_shot_ending(back_, pf, rg);   // (backwards never in the first block)
  const bool glitch = back_ && !loop && (pf == rg.lo || first_);
  // the gain: the full word; quartered every block while a one-shot ends; 0 in a fade block; back to the word after
  // the stop. A note's first block starts from the full word (no ramp from 0)
  const uint32_t full = gain_word(w_.lev);
  uint32_t law;
  if (state_ == kFade) law = 0;
  else if (playing && ending && !loop) law = (first_ ? full : tgt_) >> 2;
  else law = full;
  const uint32_t tgt = forced ? fgain_ : law;
  const double g0 = !first_ ? (double)tgt_ : !forced ? (double)full : (double)tgt * (playing && ending && !loop ? 4.0 : 1.0);
  const double g1 = (double)tgt;
  // 64 reads (two a frame), read then advance
  double* y = y_ + kHist;
  for (int q = 0; q < 2 * kStockBlock; ++q) {
    y[q] = playing ? read(p_, rg, loop, glitch) : 0.0;
    p_ += rate;
  }
  // the filter at twice the rate, decimated; the pole; the clamp at 16-bit full scale; BR; the gain
  const bool br = w_.br != 0;
  const Bits bits = br ? bits_of(w_.br) : Bits{0, 0};
  const bool mute_tail = br && (tail_ > 2 || (tail_ == 2 && tail_small_));   // BR's ring-out click ends here
  double small = 0.0;
  for (int m = 0; m < kStockBlock; ++m) {
    const double* yy = y + 2 * m + 1;
    double v = 0.0;
    for (int k = 0; k < kFiltTaps; ++k) v += kFilt[k] * yy[-k];
    pole_ = v - kPole * pole_;
    double s = pole_ > 1073741823.0 ? 1073741823.0 : pole_ < -1073741824.0 ? -1073741824.0 : pole_;
    if (m >= kStockBlock - 8) small = s > small ? s : -s > small ? -s : small;
    if (br) s = mute_tail ? 0.0 : bits_apply(s, bits);
    buf_[m] = s * (g0 + (g1 - g0) * m * (1.0 / kStockBlock)) * (1.0 / 2147483648.0);
  }
  tail_small_ = small < 8.0;
  memmove(y_, y_ + 2 * kStockBlock, kHist * sizeof y_[0]);
  rec_ = {rate, tgt, law, rate_law, p_ >> 28, playing, ending, back_, loop};
  tgt_ = tgt;
  first_ = false;
  if (state_ == kTail && tail_ >= 2) state_ = kIdle, done_ = true;   // two blocks of ring-out, then silence
}

bool Voice::render(double* out, int n) {
  if (pend_silence_) {   // CC 120 starts its ramp at once, not at the next stock block
    pend_silence_ = false;
    if (state_ != kIdle) silencing_ = true;
  }
  if (idle() && bi_ == kStockBlock) {
    memset(out, 0, sizeof(double) * n);
    return false;
  }
  int i = 0;
  while (i < n) {
    if (bi_ == kStockBlock) {
      if (idle()) {
        memset(out + i, 0, sizeof(double) * (n - i));
        return true;
      }
      block();
      bi_ = 0;
    }
    int k = n - i < kStockBlock - bi_ ? n - i : kStockBlock - bi_;
    if (silencing_) {   // CC 120: 5 ms (240 frames) down, then the voice is idle
      for (int j = 0; j < k; ++j) {
        if (sil_n_ > 0) --sil_n_;
        out[i + j] = buf_[bi_ + j] * (sil_n_ * (1.0 / 240.0));
      }
      if (sil_n_ == 0) {
        state_ = kIdle, done_ = true, silencing_ = false, sil_n_ = 240;
        bi_ = kStockBlock;
        memset(out + i + k, 0, sizeof(double) * (n - i - k));
        return true;
      }
    } else {
      memcpy(out + i, buf_ + bi_, sizeof(double) * k);
    }
    i += k, bi_ += k;
  }
  return true;
}

uint32_t render_plane(int32_t (*plane)[kVoices], int n, int v0, int v1) {
  uint32_t sounded = 0;
  double s[64];
  for (int vi = v0; vi < v1; ++vi) {
    for (int i0 = 0; i0 < n; i0 += 64) {
      const int k = n - i0 < 64 ? n - i0 : 64;
      if (!sv[vi].render(s, k)) {
        for (int i = 0; i < k; ++i) plane[i0 + i][vi] = 0;
        continue;
      }
      sounded |= 1u << vi;
      for (int i = 0; i < k; ++i) {
        double x = 2.0 * s[i];   // the Overbridge input enters the Rytm's mixer at 0.5: twice S
        int32_t q;
        if (x >= 2147483647.0) q = 2147483647, __atomic_fetch_add(&g_clamps[vi], 1u, __ATOMIC_RELAXED);
        else if (x <= -2147483648.0) q = -2147483647 - 1, __atomic_fetch_add(&g_clamps[vi], 1u, __ATOMIC_RELAXED);
        else q = (int32_t)(x < 0 ? x - 0.5 : x + 0.5);
        plane[i0 + i][vi] = q;
      }
    }
  }
  return sounded;
}

uint32_t clamps() {
  uint32_t c = 0;
  for (const uint32_t& k : g_clamps) c += __atomic_load_n(&k, __ATOMIC_RELAXED);
  return c;
}

}  // namespace stock
}  // namespace core
