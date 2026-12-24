// core/tests/test_stock_laws.cpp - the stock sample player's laws (core/stock/stock_laws.h) against the values measured
// from the outside: the constants below are measured points; with STOCK_GOLDEN=<dir> (tools/stock/prep_golden.py) also
// every measured rate, gain and BR step in <dir>/laws.txt. Without the folder those are skipped and said so.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "stock/stock_laws.h"

using namespace core::stock;

static uint16_t cc(int v) { return (uint16_t)(v << 8); }

static void rate_tun_fin() {
  // flat at the clamp: TUN 0..40 is -24 semitones, 88..127 +24 (one below 4.0)
  for (int t = 0; t <= 40; ++t) CHECK(rate_word(cc(t), cc(64), 36, kStep48k, false) == 0x02000000);
  for (int t = 88; t <= 127; ++t) CHECK(rate_word(cc(t), cc(64), 36, kStep48k, false) == 0x1fffffff);
  CHECK(rate_word(cc(64), cc(64), 36, kStep48k, false) == 0x08000000);
  CHECK(rate_word(cc(76), cc(64), 36, kStep48k, false) == 0x10000000);   // +12: one octave
  CHECK(rate_word(cc(52), cc(64), 36, kStep48k, false) == 0x04000000);
  CHECK(rate_word(cc(64), cc(64), 36, kStep48k, true) == -0x08000000);   // backwards: the same, negative
  // the pitch is floored to 1/2048 octave: FIN 63 is -1.76 cent, TUN 63 -100.2 (k = -171), TUN 65 +99.6 (k = 170)
  CHECK(pitch_k(cc(63), cc(64), 36) == -171);
  CHECK(pitch_k(cc(65), cc(64), 36) == 170);
  CHECK(pitch_k(cc(64), cc(63), 36) == -3);
  CHECK(pitch_k(cc(64), cc(65), 36) == 2);
}

static void rate_note() {
  CHECK(rate_word(cc(64), cc(64), 48, kStep48k, false) == 0x10000000);   // note 48: +12
  CHECK(rate_word(cc(64), cc(64), 24, kStep48k, false) == 0x04000000);
  // the note is added before the clamp: TUN +12 with note 59 = +24 (clamped); TUN +24 with note 12 = 0
  CHECK(rate_word(cc(76), cc(64), 59, kStep48k, false) == 0x1fffffff);
  CHECK(rate_word(cc(88), cc(64), 12, kStep48k, false) == 0x08000000);
}

static void rate_clamp() {
  for (int t = 0; t < 128; ++t)
    for (int n = 12; n <= 59; n += 47) {
      int32_t r = rate_word(cc(t), cc(127), n, kStep48k, false);
      CHECK(r > 0 && (uint32_t)r <= kMaxRate);
      int32_t k = pitch_k(cc(t), cc(127), n);
      CHECK(k >= -4096 && k <= 4096);
    }
}

static void rate_step() {
  CHECK(step_word(48000) == 0x40000000u);
  CHECK(step_word(44100) == 0x3acccccdu);
  CHECK(rate_word(cc(64), cc(64), 36, 0x3acccccdu, false) == 0x07599999);
}

static void gain_128() {
  CHECK(gain_word(cc(100)) == 0x4e200000u);
  CHECK(gain_word(cc(127)) == 0x7e020000u);
  CHECK(gain_word(0) == 0);
  for (int v = 0; v < 128; ++v) CHECK(gain_word(cc(v)) == 2u * (uint32_t)(v << 8) * (uint32_t)(v << 8));
}

static void frames_sta_end() {
  // the ramp (60000 frames): STA k starts at 500 k; 120 is the end; a word past 120 counts as 120
  for (int k = 0; k <= 120; ++k) CHECK(frame_of(cc(k), 60000) == 500u * (uint32_t)k);
  CHECK(frame_of(cc(127), 60000) == 60000u);
  // a table length of 4791: STA 1, 7, 61 -> 39, 279, 2435; loop ends END 119, 61, 13 -> 4751, 2435, 519
  CHECK(frame_of(cc(1), 4791) == 39 && frame_of(cc(7), 4791) == 279 && frame_of(cc(61), 4791) == 2435);
  CHECK(frame_of(cc(119), 4791) == 4751 && frame_of(cc(13), 4791) == 519);
  // the 44.1 kHz file (22050 frames): 183.75 a step
  CHECK(frame_of(cc(1), 22050) == 183 && frame_of(cc(2), 22050) == 367 && frame_of(cc(3), 22050) == 551);
  // direction: STA >= END backwards (STA = END too)
  CHECK(!backwards(cc(0), cc(120)) && backwards(cc(60), cc(60)) && backwards(cc(120), cc(0)));
  // regions under 141 frames play 141; past the sample's end the last 141
  Region r = region(100, 110, 1200);
  CHECK(r.lo == 100 && r.hi == 241);
  r = region(1190, 1200, 1200);
  CHECK(r.lo == 1059 && r.hi == 1200);
  r = region(0, 60000, 60000);
  CHECK(r.lo == 0 && r.hi == 60000);
  r = region(0, 0, 100);   // a sample shorter than a region: from frame 0
  CHECK(r.lo == 0 && r.hi == 141);
}

static void br_steps() {
  // BR 64 (word 16384): K = 9398, Mf = 24.065, 24 levels a half scale; BR 127: one level, step 32756.9 / 32768 of full scale
  Bits b = bits_of(cc(64));
  CHECK(b.m == 24.0);
  CHECK(b.step / 32768.0 > 1361.64 && b.step / 32768.0 < 1361.65);   // measured 1361.643
  b = bits_of(cc(127));
  CHECK(b.m == 1.0);
  CHECK(b.step / 32768.0 > 32756.8 && b.step / 32768.0 < 32757.0);
  b = bits_of(cc(1));
  CHECK(b.step / 32768.0 > 56.600 && b.step / 32768.0 < 56.602);
  // plain floor: 0 stays 0, a value just below 0 is -1 step
  b = bits_of(cc(96));
  CHECK(bits_apply(0.0, b) == 0.0);
  CHECK(bits_apply(-1.0, b) == -b.step);
  CHECK(bits_apply(b.step * 2.5 / b.m * b.m, b) <= b.step * 2.5);
}

static void fade_rule() {
  // the ramp, END 1 (500 frames) at unity: the trig block is block 0; fade blocks 12..15, stop at 16
  Region r = region(0, frame_of(cc(1), 60000), 60000);
  int first_fade = -1, stop = -1;
  for (int b = 0; b < 40 && stop < 0; ++b) {
    int64_t pos = 32 * b;
    if (one_shot_past(false, pos, r)) stop = b;
    else if (first_fade < 0 && one_shot_ending(false, pos, r)) first_fade = b;
  }
  CHECK(first_fade == 12 && stop == 16);
  // END 120: fade from block 1871, the block that starts at 60000 still plays, stop at 1876
  r = region(0, frame_of(cc(120), 60000), 60000);
  first_fade = stop = -1;
  for (int b = 1800; b < 1900 && stop < 0; ++b) {
    int64_t pos = 32 * b;
    if (one_shot_past(false, pos, r)) stop = b;
    else if (first_fade < 0 && one_shot_ending(false, pos, r)) first_fade = b;
  }
  CHECK(first_fade == 1871 && stop == 1876);
  // the threshold is 139 frames on floor(position)
  r = region(0, 1000, 60000);
  CHECK(one_shot_ending(false, 861, r) && !one_shot_ending(false, 860, r));
  CHECK(one_shot_ending(true, 139, r) && !one_shot_ending(true, 140, r));
}

static void lop_word() {
  CHECK(!loop_on(0) && !loop_on(4) && !loop_on(255));   // a glide's 4 ends the loop
  for (int v = 1; v < 128; ++v) CHECK(loop_on(cc(v)));
  CHECK(loop_on(317));   // and its 317 still loops
}

static void read_quirk() {
  CHECK(read_law(16384) == 16384 && read_law(16385) == 16384 && read_law(32767) == 32766);
  CHECK(read_law(-16384) == -16384 && read_law(-16385) == -16384 && read_law(-32768) == -32767);
  CHECK(read_law(0) == 0 && read_law(-1) == -1);
}

// <STOCK_GOLDEN>/laws.txt: every measured rate within 1 LSB (the stock 2^x is not known exactly), every gain exact,
// every BR step within 1e-6
static void golden_laws() {
  const char* dir = getenv("STOCK_GOLDEN");
  if (!dir || !*dir) {
    printf("test_stock_laws: STOCK_GOLDEN not set: the measured law tables skipped\n");
    return;
  }
  char path[1024];
  snprintf(path, sizeof path, "%s/laws.txt", dir);
  FILE* f = fopen(path, "r");
  CHECK(f);
  char kind[16];
  int nrate = 0, off1 = 0, ngain = 0, nbr = 0;
  while (fscanf(f, "%15s", kind) == 1) {
    if (!strcmp(kind, "rate")) {
      unsigned tun, fin, step;
      int note;
      long long want;
      CHECK(fscanf(f, "%u %u %d %u %lld", &tun, &fin, &note, &step, &want) == 5);
      long long got = rate_word((uint16_t)tun, (uint16_t)fin, note, step, false);
      long long d = got - want;
      if (d < -1 || d > 1) fprintf(stderr, "rate TUN %u FIN %u note %d: %lld, measured %lld\n", tun, fin, note, got, want);
      CHECK(d >= -1 && d <= 1);
      off1 += d != 0;
      ++nrate;
    } else if (!strcmp(kind, "gain")) {
      unsigned lev;
      unsigned long long want;
      CHECK(fscanf(f, "%u %llu", &lev, &want) == 2);
      CHECK(gain_word((uint16_t)lev) == want);
      ++ngain;
    } else if (!strcmp(kind, "brstep")) {
      int br;
      double want;
      CHECK(fscanf(f, "%d %lf", &br, &want) == 2);
      double got = bits_of(cc(br)).step / 32768.0;
      CHECK(got > want * (1 - 1e-6) && got < want * (1 + 1e-6));
      ++nbr;
    } else {
      CHECK(!"laws.txt: unknown line");
    }
  }
  fclose(f);
  printf("test_stock_laws: measured: %d rates within 1 LSB (%d one off), %d gains exact, %d BR steps\n", nrate, off1, ngain, nbr);
  CHECK(nrate > 200 && ngain > 100 && nbr == 127);
}

int main() {
  rate_tun_fin();
  rate_note();
  rate_clamp();
  rate_step();
  gain_128();
  frames_sta_end();
  br_steps();
  fade_rule();
  lop_word();
  read_quirk();
  golden_laws();
  printf("test_stock_laws: OK\n");
  return 0;
}
