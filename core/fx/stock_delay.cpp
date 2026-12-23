// core/fx/stock_delay.cpp - see stock_delay.h.
#include "fx/stock_delay.h"

#include <string.h>

namespace core {
namespace fx {
namespace sfx {

static inline float flush0(float x) { return (x > -1e-20f && x < 1e-20f) ? 0.0f : x; }
static inline float clip1(float x) { return x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x; }

void StockDelay::Init() {
  // the table holds the gain y / u (u 0 .. 2 in kTab steps; at 0 the small-signal gain): a table of y itself would
  // read the first step's compressed slope for every level under it, some 2.5 % low at DOV 127
  for (int d = 0; d < 128; ++d) {
    tab_[d][0] = dov_gain(d);
    for (int i = 1; i <= kTab; ++i) {
      const float u = 2.0f * (float)i / (float)kTab;
      tab_[d][i] = dov_curve(d, u) / u;
    }
  }
  memset(line_, 0, sizeof line_);
  w_ = 0;
  hx_[0] = hx_[1] = hy_[0] = hy_[1] = lp_[0] = lp_[1] = 0.0f;
  kill_req_ = 0, tails_req_ = 0, end_req_ = 0, tails_on_ = false, fbm_ = 1.0f, clearing_ = false, faults_ = 0;
  gate_ = 0.0f, gquiet_ = 1 << 20, gph_ = 0;
  Set120(DelayWords(), 14400);
  Snap(true);
}

void StockDelay::Set120(const DelayWords& w, int bpm120, int ramp) {
  t16_ = time_t16_120(w.tim256, bpm120);
  xon_ = w.x != 0;
  fbk_to_ = feedback(w.fdb) * (clamp_v(w.dov) ? 1.0f : kZeroLoopTrim);
  if (ramp > 0 && fbk_to_ != fbk_) fbk_n_ = ramp, fbk_step_ = (fbk_to_ - fbk_) / (float)ramp;
  else fbk_ = fbk_to_, fbk_n_ = 0;
  tab_row_ = tab_[clamp_v(w.dov)];
  hc_ = 1.0f - coef(w.dhpf), hg_ = (1.0f + hc_) * 0.5f;
  lpon_ = lp_on(w.dhpf, w.dlpf);
  la_ = lpon_ ? coef(lp_index(w.dhpf, w.dlpf)) : 1.0f;
  m_ = matrix(xon_, w.wid);
}

void StockDelay::Snap(bool from_below) {
  fbk_ = fbk_to_, fbk_n_ = 0;
  d16_ = d16_reached(t16_, from_below);
  from_ = to_ = settled_frames(d16_);
  pos_ = (float)to_;
  phase_ = 0;
}

float StockDelay::Sat(float v) const {
  const float a = (v < 0 ? -v : v) * (float)(kTab / 2);
  if (a >= (float)kTab) return v < 0 ? -tab_row_[kTab] * 2.0f : tab_row_[kTab] * 2.0f;   // (the curve's level at |u| 2)
  const int i = (int)a;
  const float f = a - (float)i;
  return v * (tab_row_[i] + f * (tab_row_[i + 1] - tab_row_[i]));
}

// the line's sample k frames ago (k >= 1)
int32_t StockDelay::tails_far_() const {
  int32_t f = to_ > from_ ? to_ : from_;
  const int32_t t = settled_frames(t16_);
  return t > f ? t : f;
}

float StockDelay::Read(int ch, int32_t k) const { return line_[ch][(w_ - (uint32_t)k) & kMask]; }

void StockDelay::Process(const float (*in)[2], float (*out)[2], float* drev, int n, int comp) {
  if (kill_req_) {
    kill_req_ = 0, tails_req_ = 0, end_req_ = 0, tails_on_ = false, fbm_ = 1.0f;
    gate_ = 0.0f, gquiet_ = 1 << 20, gph_ = 0;
    fbk_ = fbk_to_, fbk_n_ = 0;
    clearing_ = true, clear_pos_ = 0;
    hx_[0] = hx_[1] = hy_[0] = hy_[1] = lp_[0] = lp_[1] = 0.0f;
  }
  if (clearing_) {   // a piece of each line a call; silent meanwhile (the frames still pass, so the time moves on)
    memset(&line_[0][clear_pos_], 0, kClearChunk * sizeof(float));
    memset(&line_[1][clear_pos_], 0, kClearChunk * sizeof(float));
    clear_pos_ += kClearChunk;
    if (clear_pos_ >= kN) clearing_ = false;
    for (int i = 0; i < n; ++i) {
      out[i][0] = out[i][1] = 0.0f;
      if (drev) drev[i] = 0.0f;
    }
    w_ += (uint32_t)n;
    return;
  }
  if (end_req_) {   // a note-on / PLAY: the cut ends now (before a request of this block: that note came first)
    end_req_ = 0;
    if (tails_on_) tails_on_ = false, fbm_ = 1.0f / 32.0f;   // back over 32 frames
  }
  if (tails_req_) {   // STOP STOP: the feedback cut until the read pointer has passed the write position now (what the line holds plays once)
    tails_req_ = 0;
    tails_w0_ = w_, tails_on_ = true, fbm_ = 0.0f;
  }
  for (int i = 0; i < n; ++i) {
    if (tails_on_) {   // by position, not by a count: the time may glide longer meanwhile (the longest tap decides)
      if ((int32_t)(w_ - tails_w0_) > tails_far_()) tails_on_ = false, fbm_ = 1.0f / 32.0f;   // back over 32 frames
    } else if (fbm_ < 1.0f) {
      fbm_ += 1.0f / 32.0f;
      if (fbm_ > 1.0f) fbm_ = 1.0f;
    }
    if (phase_ == 0) {   // the smoother, once a 32-frame period
      const int32_t nd = smoother_step(d16_, t16_);
      const bool moving = nd != d16_;
      d16_ = nd;
      from_ = to_;
      to_ = moving ? d16_ >> 4 : settled_frames(d16_);   // (moving: a whole frame count; at rest a whole even one)
    }
    // no fractional read: the period's whole-frame position, cross-faded linearly inside the period from the last's
    const float t = stepped_ ? 1.0f : (float)(phase_ + 1) * (1.0f / 32.0f);
    phase_ = (phase_ + 1) & 31;
    pos_ = (float)from_ + (float)(to_ - from_) * t;
    const int32_t cmp = comp > 0 ? comp_frames(from_ < to_ ? from_ : to_, comp) : 0;
    float xl = in[i][0], xr = in[i][1];
    xl = InClamp(xl, &faults_), xr = InClamp(xr, &faults_);
    {   // the stock's input gate on the summed send bus (STEP 3): shut after 28 quiet 32-frame blocks (x7/8 a block), reopening
        // from 0 as 1 - (7/8)^(n/32); the gain applied before its update; the feedback is not gated
      const bool loud = fabsf(xl) > kGateThr || fabsf(xr) > kGateThr;
      if (loud) gquiet_ = 0;
      else if (++gph_ >= 32) gph_ = 0, gquiet_ += gquiet_ < (1 << 20);
      const float gi = gate_;
      gate_ = flush0(gate_ + kGateA * ((gquiet_ < kGateHold ? 1.0f : 0.0f) - gate_));
      xl *= gi, xr *= gi;
    }
    float f0 = Read(0, to_), f1 = Read(1, to_);
    float e0 = cmp ? Read(0, to_ - cmp) : f0, e1 = cmp ? Read(1, to_ - cmp) : f1;
    if (from_ != to_ && !stepped_) {
      const float a0 = Read(0, from_), a1 = Read(1, from_);
      const float b0 = cmp ? Read(0, from_ - cmp) : a0, b1 = cmp ? Read(1, from_ - cmp) : a1;
      f0 = a0 + t * (f0 - a0), f1 = a1 + t * (f1 - a1), e0 = b0 + t * (e0 - b0), e1 = b1 + t * (e1 - b1);
    }
    // the input matrix and the feedback's routing where the lines are written (X on: each line from the other)
    const float v[2] = {m_.ll * xl + m_.lr * xr + fbk_ * fbm_ * (xon_ ? f1 : f0), m_.rl * xl + m_.rr * xr + fbk_ * fbm_ * (xon_ ? f0 : f1)};
    for (int c = 0; c < 2; ++c) {   // the stage, then the high-pass, the low-pass and the clip (see the header)
      const float sv = Sat(v[c]);
      float y = hc_ * hy_[c] + hg_ * (sv - hx_[c]);
      hx_[c] = sv, hy_[c] = y = flush0(y);
      if (lpon_) lp_[c] = y = flush0(lp_[c] + la_ * (y - lp_[c]));
      line_[c][w_ & kMask] = flush0(clip1(y));
    }
    if (fbk_n_ > 0) fbk_ = --fbk_n_ ? fbk_ + fbk_step_ : fbk_to_;   // (the feedback's ramp: the last step lands on the target)
    ++w_;
    out[i][0] = clip1(e0);
    out[i][1] = clip1(e1);
    if (drev) drev[i] = f0 + f1;   // (L + R before the return's clip, with or without comp)
  }
}

}  // namespace sfx
}  // namespace fx
}  // namespace core
