// plugins/ufx_pingpong/pingpong.c - PINGPONG: a tempo-synced stereo ping-pong delay, the example Plugin API 3 user
// effect (sdk/rmp/rmp_api3.h; docs/plugin-api-3-plan.md). API 3 only (an effect: an older host must not load it as a
// machine), RMP3_KIND_EFFECT on a send slot (UFX1..UFX4 as a send FX TYPE): mono in, stereo wet out.
//   P1 TIME   the echo's time in the Rytm's tempo (the block's transport): 1/16, 1/8T, 1/8, 1/4T, 1/8D, 1/4, 1/2, 1 BAR
//   P2 FDBK   feedback 0..0.9
//   P3 TONE   a low-pass in the feedback path, dark .. open
//   P4 WIDTH  the echoes' stereo width, mono .. full ping-pong
// The Rytm's SEND FX pages 2 and 3 (P5..P13, RMP3_CAP_FX_P16): every one is 0 at its default and 0 is today's sound, bit for bit
// (a host without the capability hands 0 there; the guard is test_pingpong.cpp's render hashes). Each is smoothed per block.
//   P5  HP    a high-pass in the feedback path: the repeats thin out, the first echo does not
//   P6  SPRD  the input also into the R line (0: L only, as before): the first echo moves from L to both, the sum stays
//   P7  SAT   a soft clip in the feedback path: loud repeats compress and warm, small ones stay
//   P8  MOD   the delay time wobbles (up to 2 ms)
//   P9  RATE  the wobble's speed (0.1 .. 6 Hz); nothing without MOD
//   P10 OFFS  the R line's time is longer than the L line's (up to +50 %): the echoes stagger
//   P11 MIX   the dry input into the return (0: wet only, as before)
//   P12 DUCK  the wet gives way while the input plays, and comes back after it
//   P13 ATTN  the output level down (0: unity .. about -24 dB)
// What it shows of API 3: the slot arena (the delay lines: up to 4 s a side, sized from what the host granted, so the
// same package uses more on a bigger board), the transport (TIME follows the tempo; a time change glides), the knobs
// from the block (b->p), stereo out with a mono route's mix, no allocation, no host call in render.
// MIT, Copyright 2026 trigcondition and contributors (LICENSE next to this file).
#include "rmp/rmp_api3.h"

typedef struct {
  float *buf;          /* the arena part: frames x 2 (L, R interleaved) */
  uint32_t frames;     /* the delay line's length a side */
  uint32_t w;          /* the write position */
  float d;             /* the delay now, in frames (glides to the target) */
  float lp[2];         /* the feedback path's low-pass state */
  float p[16];         /* P1..P16 as params() gave them (a host without b->p) */
  float hpz[2];        /* the feedback high-pass's low-pass state */
  float lfo;           /* the wobble's phase 0..1 */
  float env;           /* the input's envelope (DUCK) */
  float sm[9];         /* P5..P13 smoothed a block at a time, 0..1 */
  float ex, gm, gi, ga; /* per sample: the R line's extra delay (frames), the wobble's depth (frames), its phase step, the output's attenuation (1 - gain) */
  float exv;           /* the extra delay's speed (frames a sample), itself smoothed */
} pp;

static const float k_ticks[8] = {6.0f, 8.0f, 12.0f, 16.0f, 18.0f, 24.0f, 48.0f, 96.0f};   /* 24 ppqn */

static int32_t pp_init(const rmp_host *h) { return h->sample_rate == 48000.0f ? 0 : 1; }
static void pp_voice_init(void *st) {
  pp *s = st;
  s->p[0] = 36.0f, s->p[1] = 64.0f, s->p[2] = 96.0f, s->p[3] = 127.0f;   /* P5..P16: 0, off */
}
static void pp_params(void *st, const float *p) {
  pp *s = st;
  for (int k = 0; k < 16; ++k) s->p[k] = p[k];
}
static void pp_attach(void *st, const rmp3_voice *v) {
  pp *s = st;
  s->buf = (float *)v->arena;
  s->frames = v->arena ? v->arena_bytes / (2u * sizeof(float)) : 0u;
  s->w = 0;
  s->d = 0.0f;
}
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
/* channel c of the line, d frames behind the write position (linear between frames) */
static inline float tap(const pp *s, int c, float d) {
  float pos = (float)s->w - d;
  while (pos < 0.0f) pos += (float)s->frames;
  uint32_t i = (uint32_t)pos;
  float f = pos - (float)i;
  uint32_t j = i + 1u < s->frames ? i + 1u : 0u;
  return s->buf[2u * i + (uint32_t)c] * (1.0f - f) + s->buf[2u * j + (uint32_t)c] * f;
}
static inline float absf(float x) { return x < 0.0f ? -x : x; }
/* a value that has decayed into the denormals is 0: the extended path's states and lines only (the basic path is as it was) */
static inline float flush(float x) { return absf(x) < 1e-20f && x != 0.0f ? 0.0f : x; }   /* (a 0 keeps its sign) */

/* the extended path: P5..P13 in play (sm[k] in 0..1; at least one is not 0) */
static void pp_render_ext(pp *s, const rmp3_block *b, float target, float fb, float a, float wid) {
  float *l = b->out[0], *r = b->out[1];
  const float hp = s->sm[0], sprd = s->sm[1], sat = s->sm[2], mod = s->sm[3], rate = s->sm[4], offs = s->sm[5], mix = s->sm[6],
        duck = s->sm[7], atn = s->sm[8];
  const float hpc = hp > 0.0f ? 0.0026f + hp * hp * 0.1274f : 0.0f;   /* about 20 Hz .. 1 kHz */
  const float drive = sat * 4.0f, inc_t = mod > 0.0f ? (0.1f + rate * rate * 5.9f) / 48000.0f : 0.0f, depth_t = mod * 96.0f;   /* 2 ms */
  const float att_t = atn > 0.0f ? 1.0f - 1.0f / (1.0f + 15.0f * atn) : 0.0f;   /* the gain 1 .. 1/16 (-24 dB) as 1 - gain */
  const float dmax = (float)(s->frames - 2u);
  for (int32_t i = 0; i < b->n; ++i) {
    s->d += (target - s->d) * 0.0005f;
    float dl = s->d;
    /* the wobble's depth and speed, the R line's extra delay and the output level glide per sample, as TIME does: a block-wise step
       was a click (the delay's own controls move what is read, a jump of the read position is a step in the sound); the extra
       delay moves at most 0.4 frame a sample (the repeats' pitch changes by at most 40 % while it moves) */
    s->gm += (depth_t - s->gm) * 0.002f, s->gi += (inc_t - s->gi) * 0.002f, s->ga += (att_t - s->ga) * 0.002f;
    if (absf(depth_t - s->gm) < 1e-3f) s->gm = depth_t;
    if (absf(inc_t - s->gi) < 1e-9f) s->gi = inc_t;
    if (absf(att_t - s->ga) < 1e-5f) s->ga = att_t;
    if (s->gm > 0.0f) {
      s->lfo += s->gi;
      if (s->lfo >= 1.0f) s->lfo -= 1.0f;
      float tri = 4.0f * absf(s->lfo - 0.5f) - 1.0f;   /* -1..1 */
      dl = clampf(dl + s->gm * tri * (1.5f - 0.5f * tri * tri), 1.0f, dmax);
    }
    /* the extra delay follows its target through a speed that is itself smoothed (the Rytm sends a few big steps a second: a speed
       that starts and stops at once is a kink in the sound, a click); the speed is at most 0.4 frame a sample (the repeats' pitch
       changes by at most 40 % while it moves) and toward the target in proportion to the distance, so it slows into it */
    float extra_t = offs > 0.0f ? s->d * 0.5f * offs : 0.0f, de = extra_t - s->ex;
    float vt = clampf(de * 0.0002f, -0.4f, 0.4f);
    /* the last stretch (under 50 frames) keeps a speed of 0.01 frame a sample: a smaller step is lost in the position's float (half an
       ulp is 0.004 at 48000 frames) and the delay stopped short of the target; it ends in a snap of under 0.02 frame */
    if (absf(vt) < 0.01f) vt = de < 0.0f ? -0.01f : 0.01f;
    s->exv += (vt - s->exv) * 0.001f;
    if (absf(de) < 0.02f) s->ex = extra_t, s->exv = 0.0f;
    else s->ex += s->exv;
    float dr = s->ex != 0.0f ? clampf(dl + s->ex, 1.0f, dmax) : dl;
    float x = b->in[0] ? b->in[0][i] : 0.0f;
    if (b->in[1]) x = 0.5f * (x + b->in[1][i]);
    float yl = tap(s, 0, dl), yr = tap(s, 1, dr);
    s->lp[0] += a * (yr - s->lp[0]);
    s->lp[1] += a * (yl - s->lp[1]);
    float fl = s->lp[0], fr = s->lp[1];
    if (hpc > 0.0f) {
      s->hpz[0] += hpc * (fl - s->hpz[0]);
      s->hpz[1] += hpc * (fr - s->hpz[1]);
      fl -= s->hpz[0], fr -= s->hpz[1];
    }
    if (sat > 0.0f) fl = fl / (1.0f + drive * absf(fl)), fr = fr / (1.0f + drive * absf(fr));
    float xl = x, xr = 0.0f;
    if (sprd > 0.0f) xl = x * (1.0f - 0.5f * sprd), xr = x * 0.5f * sprd;   /* L + R of the input stays x */
    s->buf[2u * s->w] = flush(xl + fb * fl);
    s->buf[2u * s->w + 1u] = flush(sprd > 0.0f ? xr + fb * fr : fb * fr);   /* (without SPRD no + 0: a -0 stays -0) */
    s->lp[0] = flush(s->lp[0]), s->lp[1] = flush(s->lp[1]), s->hpz[0] = flush(s->hpz[0]), s->hpz[1] = flush(s->hpz[1]);
    if (++s->w == s->frames) s->w = 0;
    float m = 0.5f * (yl + yr), sd = 0.5f * (yl - yr) * wid;
    float ol = m + sd, orr = m - sd, g = 1.0f;
    if (duck > 0.0f) {
      float ax = absf(x);
      s->env += (ax > s->env ? 0.02f : 0.00015f) * (ax - s->env);
      s->env = flush(s->env);
      g = 1.0f - duck * clampf(s->env * 4.0f, 0.0f, 1.0f);
      ol *= g, orr *= g, m *= g;
    }
    if (mix > 0.0f) ol += mix * x, orr += mix * x, m += mix * x;
    if (s->ga != 0.0f) {
      float go = 1.0f - s->ga;
      ol *= go, orr *= go, m *= go;
    }
    if (r) l[i] = ol, r[i] = orr;
    else l[i] = m;   /* a mono route: the mix */
  }
}

static void pp_render(void *st, const rmp3_block *b) {
  pp *s = st;
  float *l = b->out[0], *r = b->out[1];
  const float *p = b->p ? b->p : s->p;
  if (!s->buf || s->frames < 4u) {
    for (int32_t i = 0; i < b->n; ++i) l[i] = 0.0f;
    if (r) for (int32_t i = 0; i < b->n; ++i) r[i] = 0.0f;
    return;
  }
  int sel = (int)clampf(p[0], 0.0f, 127.0f) * 8 / 128;
  float target = clampf(k_ticks[sel] * b->transport->tick_us * 0.048f, 1.0f, (float)(s->frames - 2u));
  if (s->d < 1.0f) s->d = target;   /* the first block: at once */
  float fb = clampf(p[1], 0.0f, 127.0f) / 127.0f * 0.9f;
  float a = 0.05f + 0.95f * clampf(p[2], 0.0f, 127.0f) / 127.0f;
  float wid = clampf(p[3], 0.0f, 127.0f) / 127.0f;
  int ext = 0;   /* P5..P13: smoothed a block at a time (about 10 ms); all 0 at the defaults, then the loop below is the one it always was */
  for (int k = 0; k < 9; ++k) {
    float t = clampf(p[4 + k], 0.0f, 127.0f) / 127.0f, dd = t - s->sm[k];
    s->sm[k] = absf(dd) < 1e-4f ? t : s->sm[k] + dd * 0.03f;
    ext |= s->sm[k] != 0.0f;
  }
  ext |= s->ex != 0.0f || s->exv != 0.0f || s->gm != 0.0f || s->gi != 0.0f || s->ga != 0.0f;   /* a control just turned back to 0 is still gliding */
  if (ext) {
    pp_render_ext(s, b, target, fb, a, wid);
    return;
  }
  for (int32_t i = 0; i < b->n; ++i) {
    s->d += (target - s->d) * 0.0005f;   /* a time change glides (pitch, no click) */
    float x = b->in[0] ? b->in[0][i] : 0.0f;
    if (b->in[1]) x = 0.5f * (x + b->in[1][i]);
    float yl = tap(s, 0, s->d), yr = tap(s, 1, s->d);
    s->lp[0] += a * (yr - s->lp[0]);   /* R's echo feeds L, L's feeds R: the ping-pong */
    s->lp[1] += a * (yl - s->lp[1]);
    s->buf[2u * s->w] = x + fb * s->lp[0];
    s->buf[2u * s->w + 1u] = fb * s->lp[1];
    if (++s->w == s->frames) s->w = 0;
    float m = 0.5f * (yl + yr), sd = 0.5f * (yl - yr) * wid;
    if (r) l[i] = m + sd, r[i] = m - sd;
    else l[i] = m;   /* a mono route: the mix */
  }
}

static const rmp3_plugin g3 = {
  .magic = RMP3_MAGIC, .size = sizeof(rmp3_plugin), .minor = RMP3_MINOR,
  .kind = RMP3_KIND_EFFECT, .places = RMP3_AT_SEND,
  .needs = RMP3_CAP_ARENA | RMP3_CAP_EFFECT,
  .wants = RMP3_CAP_TRANSPORT | RMP3_CAP_STEREO | RMP3_CAP_BLOCK_P | RMP3_CAP_FX_P16,
  .voice_min = 48000u * 2u * sizeof(float),        /* 1 s a side */
  .voice_want = 2u * 192000u * sizeof(float),      /* 4 s a side: 1 BAR at 60 BPM */
  .in_channels = 1, .out_channels = 2,
  .voice_attach = pp_attach, .render = pp_render,
};

RMP_ENTRY const rmp_plugin rmp_entry = {
  .magic = RMP_PLUGIN_MAGIC,
  .api = 3u,                     /* API 3 only */
  .state_bytes = sizeof(pp), .cpu_permille = 30,
  .init = pp_init, .voice_init = pp_voice_init, .params = pp_params,
  .reserved = { [RMP_P_V3] = RMP_FN(&g3) },
};
