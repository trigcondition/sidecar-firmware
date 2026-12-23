// core/tests/test_stock_tailsout.cpp - STOP STOP on the stock pair (STEP 3 research, 2026-12-11, notes/research/step3-2026-12-11):
// the Rytm's CC 120 silences its voices; its delay plays what is in the line once and no more repeats (the feedback is cut for
// one delay time, restored by about 1.3 s; new input is echoed at once); its reverb holds ~50-125 ms and then falls ~13 dB per
// 100 ms (T60 ~0.45 s). The Pi's pair follows with TailsOut(): the delay's feedback factor 0 for one delay time + 32 frames
// (the shortest safe reading of "returns somewhere between 17000 and 61000 frames"), then back over 32 frames; the reverb's
// decay forced to T60 0.45 s from 2400 frames after the request until new input above 2e-5 or 1 s.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <vector>

#include "check.h"
#include "fx/stock_delay.h"
#include "fx/stock_fx.h"
#include "fx/stock_reverb.h"

using namespace core::fx::sfx;

static std::vector<float> run_delay(StockDelay& d, const std::vector<float>& x, long tails_at) {
  std::vector<float> o(x.size());
  float in[1][2], out[1][2];
  for (size_t i = 0; i < x.size(); ++i) {
    if ((long)i == tails_at) d.TailsOut();
    in[0][0] = in[0][1] = x[i];
    d.Process(in, out, nullptr, 1);
    o[i] = out[0][0];
  }
  return o;
}
static double rms(const std::vector<float>& o, long a, long b) {
  double e = 0;
  for (long i = a; i < b && i < (long)o.size(); ++i) e += (double)o[(size_t)i] * o[(size_t)i];
  return sqrt(e / (double)(b - a));
}
static std::unique_ptr<StockDelay> mk(int tim, int fdb, int* N) {
  DelayWords w;
  w.tim256 = tim << 8, w.dhpf = 0, w.dlpf = 127, w.fdb = fdb;
  std::unique_ptr<StockDelay> d(new StockDelay());
  d->Init(), d->Set(w, 1200), d->Snap(false), d->OpenGate();
  *N = d->ReadFrames();
  return d;
}

// FDB 100 rings; CC 120 between repeat 1 and 2: the repeat already in the line plays, the next is gone (<= -60 dB), a new input
// 3685 frames after the request is echoed at the reference level, and a burst after the cut's end rings again
static void delay_tails_out() {
  int N;
  auto ref = mk(31, 100, &N);
  const long len = 9L * N;
  std::vector<float> x((size_t)len, 0.0f);
  for (int i = 0; i < 400; ++i) x[(size_t)i] = 0.3f * (float)sin(0.07 * i);   // burst A at 0
  const long T = N + N / 2;                                                    // the request: between repeat 1 and 2
  const long B = T + 3685;                                                     // burst B: during the cut
  const long C = T + N + 32 + 4 * N;                                           // burst C: well after the cut
  for (int i = 0; i < 400; ++i) x[(size_t)(B + i)] = 0.3f * (float)sin(0.07 * i), x[(size_t)(C + i)] = 0.3f * (float)sin(0.07 * i);
  std::vector<float> r = run_delay(*ref, x, -1);   // the reference: no CC 120
  auto d = mk(31, 100, &N);
  std::vector<float> o = run_delay(*d, x, T);
  auto win = [&](const std::vector<float>& v, long at) { return rms(v, at, at + 400); };
  // repeat 1 (at N) and 2 (at 2N): the line's content plays once
  CHECK(win(o, N) > 0.01 && fabs(win(o, N) - win(r, N)) < 1e-6);
  CHECK(win(o, 2 * N) > 0.5 * win(r, 2 * N));   // (written before the request: it plays)
  // repeat 3 (at 3N, fed back from 2N inside the cut): gone
  CHECK(win(o, 3 * N) < 0.001 * win(r, 3 * N) + 1e-7);
  // burst B echoed once at B + N at the reference level (the input is not muted)
  CHECK(win(o, B + N) > 0.9 * win(r, B + N));
  // burst C after the cut: echo and its first repeat back
  CHECK(win(o, C + N) > 0.9 * win(r, C + N));
  CHECK(win(o, C + 2 * N) > 0.9 * win(r, C + 2 * N));
  printf("test_stock_tailsout: delay: the line plays once, no repeats for one delay time, input echoed, feedback back after\n");
}

// the reverb at RDEC 126 rings; TailsOut: equal for 2400 frames, then ~-13 dB per 100 ms (+-4), and new input ends it
static void reverb_tails_out() {
  ReverbWords w;
  w.rdec = 126;
  std::vector<float> in(48000 * 4, 0.0f);
  for (int i = 0; i < 2400; ++i) in[(size_t)i] = 0.2f * (float)sin(0.11 * i) * (i < 1200 ? 1.0f : 0.0f);
  auto run = [&](bool tails, std::vector<float>* o) {
    std::unique_ptr<StockReverb> rv(new StockReverb());
    rv->Init(), rv->Set(w);
    o->assign(in.size(), 0.0f);
    float xi[1][2], xo[1][2];
    for (size_t i = 0; i < in.size(); ++i) {
      if (tails && i == 24000) rv->TailsOut();
      xi[0][0] = in[i], xi[0][1] = 0.0f;
      rv->Process(xi, xo, 1);
      (*o)[i] = xo[0][0] + xo[0][1];
    }
  };
  std::vector<float> a, b;
  run(false, &a), run(true, &b);
  const long T = 24000;
  CHECK(rms(a, T - 4800, T) > 1e-4);   // it rings
  // the first 2400 frames: the same
  CHECK(fabs(rms(b, T, T + 2400) - rms(a, T, T + 2400)) < 0.05 * rms(a, T, T + 2400));
  // then the average slope over the next 400 ms: -13 dB per 100 ms (T60 0.45 s), +-4 (the tank's own damping and its modulation
  // make single 100 ms steps swing between about -10 and -19)
  const double first = rms(b, T + 2400, T + 2400 + 4800), last = rms(b, T + 2400 + 4 * 4800, T + 2400 + 5 * 4800);
  const double per100 = 20.0 * log10(last / first) / 4.0;
  CHECK(per100 < -9.0 && per100 > -17.0);
  const long s = T + 2400;
  CHECK(20.0 * log10(rms(a, s + 14400, s + 19200) / rms(a, s, s + 4800)) > -6.0);   // (control: RDEC 126 holds)
  printf("test_stock_tailsout: reverb: held 2400 frames, then ~-13 dB per 100 ms\n");
}

static void stockfx_wires_it() {
  std::unique_ptr<StockFx> fx(new StockFx());
  fx->Init();
  fx->TailsOut();   // a flag each: Process takes it (nothing to assert beyond not crashing and staying finite)
  float st[32][8] = {}, pre[32][2], post[32][2];
  for (int k = 0; k < 20; ++k) fx->Process(st, pre, post, 32);
  CHECK(isfinite(pre[0][0]) && isfinite(post[0][0]));
  printf("test_stock_tailsout: StockFx::TailsOut passes\n");
}

// a pair that takes over mid-sound (StockFx::Snap) copies a stock whose gate is open: no 0-start rise; in silence it shuts again
static void snap_opens_gate() {
  std::unique_ptr<StockFx> fx(new StockFx());
  fx->Init();
  fx->Snap();
  CHECK(fx->Delay().GateGain() == 1.0f);
  float st[32][8] = {}, pre[32][2], post[32][2];
  for (int k = 0; k < 2000; ++k) fx->Process(st, pre, post, 32);   // 64000 quiet frames
  CHECK(fx->Delay().GateGain() == 0.0f);
  printf("test_stock_tailsout: Snap opens the gate, silence shuts it\n");
}

// the reverb's end condition looks at the send bus BEFORE the DREV tap (the delay's own repeats fed in): with DREV up and the
// reverb fed only through the tap, the short decay still runs while the line plays its last repeat
static void drev_does_not_cancel_tails() {
  std::unique_ptr<StockFx> fx(new StockFx());
  fx->Init();
  StockWords w;
  w.del.tim256 = 24 << 8, w.del.dlpf = 127, w.del.fdb = 100, w.rev.rdec = 126, w.drev = 127, w.dvol = 0, w.rvol = 127;
  w.del_send[0] = 127, w.rev_send[0] = 0;
  fx->Set(w, 0), fx->Snap();
  const int N = fx->Delay().ReadFrames();
  const long T = 3L * N + N / 2;
  const long len = T + N + 2400 + 6L * 4800 + N;
  std::vector<float> o((size_t)len);
  float st[32][8], pre[32][2], post[32][2];
  for (long b = 0; b * 32 < len; ++b) {
    if (b * 32 <= T && T < (b + 1) * 32) fx->TailsOut();
    memset(st, 0, sizeof st);
    for (int i = 0; i < 32; ++i) st[i][0] = (b * 32 + i < 400) ? 0.3f * (float)sin(0.07 * (b * 32 + i)) : 0.0f;
    fx->Process(st, pre, post, 32);
    for (int i = 0; i < 32 && b * 32 + i < len; ++i) o[(size_t)(b * 32 + i)] = pre[i][0] + pre[i][1] + post[i][0] + post[i][1];
  }
  const long s = T + N + 4800;   // the tap is over; the slope of the next 400 ms
  const double first = rms(o, s, s + 4800), last = rms(o, s + 4 * 4800, s + 5 * 4800);
  CHECK(first > 1e-7);
  const double per100 = 20.0 * log10(last / first) / 4.0;
  CHECK(per100 < -9.0);
  printf("test_stock_tailsout: StockFx with DREV: the short decay runs (%.1f dB / 100 ms)\n", per100);
}

// the delay time glides longer during the cut: the old repeats (in the part of the line the longer time reaches) do not return
static void glide_longer_in_cut() {
  int N0;
  DelayWords w;
  w.tim256 = 60 << 8, w.dhpf = 0, w.dlpf = 127, w.fdb = 100;
  auto run = [&](bool tails, int* n1) {
    auto d = mk(20, 100, &N0);
    std::vector<float> o(40L * N0);
    const long T = N0 + N0 / 2;
    float in[1][2], out[1][2];
    for (size_t i = 0; i < o.size(); ++i) {
      if ((long)i == T && tails) d->TailsOut();
      if ((long)i == T + 1) d->Set(w, 1200);
      in[0][0] = in[0][1] = i < 400 ? 0.3f * (float)sin(0.07 * (double)i) : 0.0f;
      d->Process(in, out, nullptr, 1);
      o[i] = out[0][0];
    }
    *n1 = d->ReadFrames();
    return o;
  };
  int n1, n1b;
  const std::vector<float> cut = run(true, &n1), ref = run(false, &n1b);
  const long T = N0 + N0 / 2;
  CHECK(n1 > 2 * N0);
  // from the cut's end on (one longer time after the request, one more for the fade): the cut run holds next to nothing of what
  // the uncut run keeps repeating; a cut by the old time's frame count let the old repeats back into the longer line
  const double a = rms(cut, T + 2L * n1, T + 8L * n1), b = rms(ref, T + 2L * n1, T + 8L * n1);
  CHECK(a < 0.002 * b);
  printf("test_stock_tailsout: delay: a longer time during the cut brings no old repeat back (%.1f dB under the uncut)\n", 20.0 * log10(a / b));
}

// Kill after STOP STOP: the gate is shut (the stock's cold start) and the line plays on cleanly afterwards (the cut's state is
// reset with it in Process; its effect on the feedback is not observable here once the cut's length has passed)
static void kill_resets() {
  int N;
  auto d = mk(31, 100, &N);
  d->TailsOut();
  float in[32][2] = {}, out[32][2];
  d->Process(in, out, nullptr, 32);
  CHECK(d->GateGain() > 0.0f);
  d->Kill();
  for (int k = 0; k < 200; ++k) d->Process(in, out, nullptr, 32);
  CHECK(d->GateGain() == 0.0f);
  d->OpenGate();
  std::vector<float> x(6L * N, 0.0f);
  for (int i = 0; i < 400; ++i) x[(size_t)i] = 0.3f * (float)sin(0.07 * i);
  std::vector<float> o = run_delay(*d, x, -1);
  CHECK(rms(o, 2L * N, 2L * N + 400) > 0.01);
  printf("test_stock_tailsout: Kill shuts the gate; the line rings normally after it\n");
}

// the plate core: the same hold and short decay
static void plate_tails_out() {
  ReverbWords w;
  w.rdec = 126;
  std::vector<float> in(48000 * 4, 0.0f);
  for (int i = 0; i < 1200; ++i) in[(size_t)i] = 0.2f * (float)sin(0.11 * i);
  auto run = [&](bool tails) {
    std::unique_ptr<StockReverb> rv(new StockReverb());
    rv->Init(), rv->SetCore(1), rv->Set(w);
    std::vector<float> o(in.size());
    float xi[1][2], xo[1][2];
    for (size_t i = 0; i < in.size(); ++i) {
      if (tails && i == 24000) rv->TailsOut();
      xi[0][0] = in[i], xi[0][1] = 0.0f;
      rv->Process(xi, xo, 1);
      o[i] = xo[0][0] + xo[0][1];
    }
    return o;
  };
  std::vector<float> a = run(false), b = run(true);
  const long s = 24000 + 2400;
  const double per100 = 20.0 * log10(rms(b, s + 4 * 4800, s + 5 * 4800) / rms(b, s, s + 4800)) / 4.0;
  CHECK(rms(a, 20000, 24000) > 1e-4);
  CHECK(per100 < -9.0 && per100 > -17.0);
  CHECK(20.0 * log10(rms(a, s + 14400, s + 19200) / rms(a, s, s + 4800)) > -6.0);
  printf("test_stock_tailsout: plate: short decay %.1f dB / 100 ms\n", per100);
}

// new input ends the short decay (the RDEC decay again)
static void reverb_input_ends_it() {
  ReverbWords w;
  w.rdec = 126;
  std::unique_ptr<StockReverb> rv(new StockReverb());
  rv->Init(), rv->Set(w);
  const long T = 24000;
  std::vector<float> o(48000 * 4);
  float xi[1][2], xo[1][2];
  for (size_t i = 0; i < o.size(); ++i) {
    if ((long)i == T) rv->TailsOut();
    const bool burst = (long)i < 1200 || ((long)i >= T + 9600 && (long)i < T + 10800);   // a second burst 200 ms after the request
    xi[0][0] = burst ? 0.2f * (float)sin(0.11 * (double)i) : 0.0f, xi[0][1] = 0.0f;
    rv->Process(xi, xo, 1);
    o[i] = xo[0][0] + xo[0][1];
  }
  const long s = T + 10800 + 4800;   // after the burst the tank rings long again
  CHECK(20.0 * log10(rms(o, s + 14400, s + 19200) / rms(o, s, s + 4800)) > -6.0);
  printf("test_stock_tailsout: reverb: new input ends the short decay\n");
}

// Round 2 (step3 2026-12-12 Q1/Q2): the stock ends the cut at the next note-on or PLAY (<= 200 frames); EndTails() is that signal.
// TIM 23, FDB 100: a burst whose echo 1 is written into the line at T + 7500 (inside the cut, which would run to T + N).
static std::vector<float> run_end(long end_at, const std::vector<float>& x, long T, int* N) {
  auto d = mk(23, 100, N);
  std::vector<float> o(x.size());
  float in[1][2], out[1][2];
  for (size_t i = 0; i < x.size(); ++i) {
    if ((long)i == T) d->TailsOut();
    if ((long)i == end_at) d->EndTails();
    in[0][0] = in[0][1] = x[i];
    d->Process(in, out, nullptr, 1);
    o[i] = out[0][0];
  }
  return o;
}
static void delay_end_tails_note() {
  int N;
  mk(23, 100, &N);
  const long T = N, A = 7500, len = 4L * N;   // A: echo 1 at T + 7500 + ... (write time 7500 after the request)
  std::vector<float> x((size_t)len, 0.0f);
  for (int i = 0; i < 400; ++i) x[(size_t)(A + i)] = 0.3f * (float)sin(0.07 * i);
  const std::vector<float> ref = run_end(-1, x, -1, &N);          // no CC 120 at all
  const std::vector<float> cut = run_end(-1, x, T, &N);           // CC 120, no note: the repeat is gone
  const std::vector<float> end = run_end(T + 1500, x, T, &N);     // a note 1500 frames after it: the feedback is back
  const long e2 = A + 2L * N;
  CHECK(rms(ref, e2, e2 + 400) > 0.01);
  CHECK(rms(cut, e2, e2 + 400) < 0.001 * rms(ref, e2, e2 + 400) + 1e-7);   // (today's behaviour, kept without a note)
  const double g = rms(end, e2, e2 + 400) / rms(end, A + N, A + N + 400);
  CHECK(g > 1.45 && g < 1.62);   // echo 2 / echo 1 = G * FDB / 127 = 1.54
  // a note at +8600 into a longer sound (2400 frames: write times 7500..9900): the repeat starts where the feedback is back
  std::vector<float> y((size_t)len, 0.0f);
  for (int i = 0; i < 4300; ++i) y[(size_t)(A + i)] = 0.3f * (float)sin(0.07 * i);
  const std::vector<float> ry = run_end(-1, y, -1, &N), ey = run_end(T + 8600, y, T, &N), cy = run_end(-1, y, T, &N);
  const long b = A + 2L * N;   // echo 2 of A's first frame
  CHECK(rms(ey, b, b + 800) < 0.05 * rms(ry, b, b + 800) + 1e-7);               // before the note's write time: cut
  CHECK(rms(ey, b + 1500, b + 3500) > 0.9 * rms(ry, b + 1500, b + 3500));     // after it: back
  CHECK(rms(cy, b + 1500, b + 3500) < 0.05 * rms(ry, b + 1500, b + 3500) + 1e-7);   // (control: no note, still cut)
  printf("test_stock_tailsout: delay: EndTails restores the feedback within 200 frames (g %.2f); without it the cut stays\n", g);
}

// a note with no cut running is no end of a later one: EndTails before the request, then TailsOut mid-ring cuts as before
static void delay_end_without_cut() {
  int N;
  auto d = mk(23, 100, &N);
  std::vector<float> x(4L * N, 0.0f);
  for (int i = 0; i < 400; ++i) x[(size_t)i] = 0.3f * (float)sin(0.07 * i);
  const long T = N / 2;   // echo 1 is written at N: inside the cut that runs to T + N
  std::vector<float> o(x.size());
  float in[1][2], out[1][2];
  for (size_t i = 0; i < x.size(); ++i) {
    if ((long)i == 100) d->EndTails();   // no cut yet
    if ((long)i == T) d->TailsOut();
    in[0][0] = in[0][1] = x[i];
    d->Process(in, out, nullptr, 1);
    o[i] = out[0][0];
  }
  CHECK(rms(o, N, N + 400) > 0.01);
  CHECK(rms(o, 2L * N, 2L * N + 400) < 1e-4);   // echo 2 absent: the earlier note did not end this cut
  printf("test_stock_tailsout: delay: EndTails with no cut running ends no later one\n");
}

// the reverb: a note (EndTails) 4800 frames into the short decay: the level over the next 500 ms is the RDEC decay's again
static void reverb_end_tails() {
  ReverbWords w;
  w.rdec = 126;
  std::vector<float> in(48000 * 4, 0.0f);
  for (int i = 0; i < 1200; ++i) in[(size_t)i] = 0.2f * (float)sin(0.11 * i);
  auto run = [&](int mode) {   // 0: no STOP STOP; 1: STOP STOP; 2: STOP STOP + a note 4800 frames later
    std::unique_ptr<StockReverb> rv(new StockReverb());
    rv->Init(), rv->Set(w);
    std::vector<float> o(in.size());
    float xi[1][2], xo[1][2];
    for (size_t i = 0; i < in.size(); ++i) {
      if (mode && i == 24000) rv->TailsOut();
      if (mode == 2 && i == 24000 + 4800) rv->EndTails();
      xi[0][0] = in[i], xi[0][1] = 0.0f;
      rv->Process(xi, xo, 1);
      o[i] = xo[0][0] + xo[0][1];
    }
    return o;
  };
  const std::vector<float> a = run(0), b = run(1), c = run(2);
  const long s = 24000 + 4800 + 400, e = s + 24000;   // 500 ms
  CHECK(rms(a, s, e) > 1e-5);
  const double dc = 20.0 * log10(rms(c, s, e) / rms(a, s, e)), db = 20.0 * log10(rms(b, s, e) / rms(a, s, e));
  CHECK(dc > -4.0);   // back on the RDEC decay (the 4800 frames of short decay before it are a fixed offset of a few dB)
  CHECK(db < -10.0);  // (control: without the note the level is far under)
  printf("test_stock_tailsout: reverb: EndTails returns to the RDEC decay (%.1f dB re no STOP STOP; %.1f without the note)\n", dc, db);
}

static void stockfx_end_wires_it() {
  std::unique_ptr<StockFx> fx(new StockFx());
  fx->Init();
  fx->TailsOut(), fx->EndTails();   // a flag each: nothing to assert beyond finite output
  float st[32][8] = {}, pre[32][2], post[32][2];
  for (int k = 0; k < 20; ++k) fx->Process(st, pre, post, 32);
  CHECK(isfinite(pre[0][0]) && isfinite(post[0][0]));
}

int main() {
  delay_end_tails_note();
  delay_end_without_cut();
  reverb_end_tails();
  stockfx_end_wires_it();
  snap_opens_gate();
  drev_does_not_cancel_tails();
  glide_longer_in_cut();
  kill_resets();
  plate_tails_out();
  reverb_input_ends_it();
  delay_tails_out();
  reverb_tails_out();
  stockfx_wires_it();
  printf("test_stock_tailsout: OK\n");
  return 0;
}
