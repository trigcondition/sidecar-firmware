// core/fx/stock_fx.cpp - see stock_fx.h.
#include "fx/stock_fx.h"

#include <string.h>

namespace core {
namespace fx {
namespace sfx {

void StockFx::Init() {
  del_.Init();
  rev_.Init();
  tw_ = (float)(23 << 8), tim_ = tnow_ = 23 << 8, wph_ = 0;
  Set(StockWords());
}

void StockFx::Set(const StockWords& w, int comp, int ramp) {
  DelayWords d = w.del;
  tim_ = d.tim256, bpm120_ = w.bpm120, presm_ = w.tim_presmoothed, d.tim256 = tnow_;   // (the TIM word arrives in Process)
  del_.Set120(d, w.bpm120, ramp);
  if (rev_.Core() != (w.core ? 1 : 0)) rev_.SetCore(w.core);
  rev_.Set(w.rev, comp);
  for (int s = 0; s < 8; ++s) {
    float l, r;
    pan_gains(w.pan[s], &l, &r);
    const float d = send_gain(w.del_send[s]), v = send_gain(w.rev_send[s]);
    gt_[2 * s] = d * l, gt_[2 * s + 1] = d * r, gt_[16 + 2 * s] = v * l, gt_[16 + 2 * s + 1] = v * r;
  }
  // the shared stems: their tracks' gains too; the target is the owner's while it is known
  pairs_ = w.pairs;
  for (int p = 0; p < 4; ++p) {
    for (int t = 0; t < 2; ++t) {
      float l, r;
      pan_gains(w.pair[p][t].pan, &l, &r);
      const float d = send_gain(w.pair[p][t].del), v = send_gain(w.pair[p][t].rev);
      gp_[p][t][0] = d * l, gp_[p][t][1] = d * r, gp_[p][t][2] = v * l, gp_[p][t][3] = v * r;
    }
    for (int j = 0; j < 4; ++j) gp_[p][2][j] = gt_[Gain(p, j)];
    Aim(p);
  }
  gt_[kGDret] = delay_return(w.dvol, w.lev), gt_[kGRret] = kRevLevel * reverb_return(w.rvol, w.lev), gt_[kGDrev] = drev_gain(w.drev);
  if (ramp > 0) {
    for (int j = 0; j < kGains; ++j) gs_[j] = (gt_[j] - g_[j]) / (float)ramp;
    rn_ = ramp;
    for (int p = 0; p < 4; ++p)   // a switch under way: it goes on to the new words within its own ramp
      if (sn_[p])
        for (int j = 0; j < 4; ++j) ss_[p][j] = (gt_[Gain(p, j)] - sy_[p][j]) / (float)sn_[p], gs_[Gain(p, j)] = 0.0f;
  } else {
    memcpy(g_, gt_, sizeof g_), rn_ = 0, sn_[0] = sn_[1] = sn_[2] = sn_[3] = 0;
  }
  post_ = w.post, rpost_ = w.rev_route < 0 ? w.post : w.rev_route != 0, k_ = return_k(!w.post), comp_ = comp;
}

void StockFx::Snap() {
  tw_ = (float)tim_, tnow_ = tim_;
  del_.SetTime120(tnow_, bpm120_);
  del_.Snap(false);
  del_.OpenGate();   // a pair that takes over mid-sound copies a stock whose input gate is open (it shuts after 28 quiet blocks)
  memcpy(g_, gt_, sizeof g_), rn_ = 0, sn_[0] = sn_[1] = sn_[2] = sn_[3] = 0;
}

// another owner: from one track to the other of a pair in vo::kRampFrames; from or to "not known" as any change of the
// words (a report's ramp)
void StockFx::Owner(uint8_t own) {
  const uint8_t was = own_;
  own_ = own;
  for (int p = 0; p < 4 && pairs_; ++p) {
    const int a = vo::which(was, vo_stem(p)), b = vo::which(own, vo_stem(p));
    if (a == b) continue;
    Aim(p);
    if (a >= 0 && b >= 0) {
      sn_[p] = vo::kRampFrames;
      for (int j = 0; j < 4; ++j) {
        const int g = Gain(p, j);
        sy_[p][j] = g_[g], ss_[p][j] = (gt_[g] - g_[g]) / (float)vo::kRampFrames, gs_[g] = 0.0f;
      }
    } else {   // (a switch under way ends where it is; every gain's ramp starts again from where it is: one count for all of them)
      sn_[p] = 0;
      for (int j = 0; j < kGains; ++j) gs_[j] = (gt_[j] - g_[j]) / (float)kReportRampFrames;
      rn_ = kReportRampFrames;
      for (int q = 0; q < 4; ++q)   // (not a pair still in its switch: that ramp is its own, as in Set)
        for (int j = 0; j < 4 && sn_[q]; ++j) gs_[Gain(q, j)] = 0.0f;
    }
  }
}

template <class Emit>
void StockFx::Run(const float (*stems)[8], int n, const uint8_t* own, Emit&& emit) {
  float bd[kChunk][2], br[kChunk][2], yd[kChunk][2], yr[kChunk][2], dt[kChunk], dv[kChunk], rv[kChunk], dr[kChunk];
  int base = 0;
  if (snap_) snap_ = false, memcpy(g_, gt_, sizeof g_), rn_ = 0, sn_[0] = sn_[1] = sn_[2] = sn_[3] = 0;
  if (!own && own_ != vo::kNone) Owner(vo::kNone);
  while (n > 0) {
    const int m = n < kChunk ? n : kChunk;
    wph_ += m;
    if (wph_ >= 32) {   // the TIM word's step, once a 32-frame period (m <= 32: at most one a pass)
      wph_ -= 32;
      if (tnow_ != tim_) {
        tw_ = presm_ ? (float)tim_ : tim_word_step(tw_, tim_);
        const int t = tim_word(tw_);
        if (t != tnow_) tnow_ = t, del_.SetTime120(t, bpm120_);
      } else {
        tw_ = (float)tim_;
      }
    }
    for (int i = 0; i < m; ++i) {
      if (rn_ > 0) {   // the ramp: every gain a step (the last lands on the target exactly)
        if (--rn_ > 0) {
          for (int j = 0; j < kGains; ++j) g_[j] += gs_[j];
        } else {
          memcpy(g_, gt_, sizeof g_);
        }
      }
      if (own && own[base + i] != own_) Owner(own[base + i]);
      if (sn_[0] | sn_[1] | sn_[2] | sn_[3])   // a switch's ramp, over the report's
        for (int p = 0; p < 4; ++p)
          if (sn_[p]) {
            --sn_[p];
            for (int j = 0; j < 4; ++j) g_[Gain(p, j)] = sn_[p] ? (sy_[p][j] += ss_[p][j]) : gt_[Gain(p, j)];
          }
      float dl = 0, dr_ = 0, rl = 0, rr = 0;
      for (int s = 0; s < 8; ++s) {
        const float x = stems[i][s];
        dl += x * g_[2 * s], dr_ += x * g_[2 * s + 1], rl += x * g_[16 + 2 * s], rr += x * g_[16 + 2 * s + 1];
      }
      bd[i][0] = dl, bd[i][1] = dr_, br[i][0] = rl, br[i][1] = rr;
      dv[i] = g_[kGDret], rv[i] = g_[kGRret], dr[i] = g_[kGDrev];
    }
    del_.Process(bd, yd, dt, m, comp_);
    float pk = 0.0f;   // the send bus before the tap: what STOP STOP's end condition judges
    for (int i = 0; i < m; ++i) pk = fmaxf(pk, fmaxf(fabsf(br[i][0]), fabsf(br[i][1])));
    for (int i = 0; i < m; ++i) br[i][0] += dr[i] * dt[i];   // (the reverb takes L + R: DREV's mono tap on one side)
    rev_.Process(br, yr, m, pk);
    for (int i = 0; i < m; ++i) emit(base + i, yd[i], yr[i], dv[i], rv[i]);
    stems += m, base += m, n -= m;
  }
}

void StockFx::Process(const float (*stems)[8], float (*out)[2], int n) {
  Run(stems, n, nullptr, [&](int i, const float* yd, const float* yr, float dret, float rret) {
    for (int c = 0; c < 2; ++c) out[i][c] = k_ * (dret * yd[c] + rret * yr[c]);
  });
}

void StockFx::Process(const float (*stems)[8], float (*pre)[2], float (*post)[2], int n, const uint8_t* own) {
  Run(stems, n, own, [&](int i, const float* yd, const float* yr, float dret, float rret) {
    for (int c = 0; c < 2; ++c) {
      float p = 0.0f, q = 0.0f;   // the pre and post pair's sample
      if (post_ == rpost_) {
        (post_ ? q : p) = k_ * (dret * yd[c] + rret * yr[c]);
      } else {
        (post_ ? q : p) += k_ * dret * yd[c];
        (rpost_ ? q : p) += k_ * rret * yr[c];
      }
      pre[i][c] = p, post[i][c] = q;
    }
  });
}

}  // namespace sfx
}  // namespace fx
}  // namespace core
