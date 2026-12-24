// pi/engine/specview_pi.cpp - see specview_pi.h.
#include "specview_pi.h"

#include "fx/out.h"
#include "platform.h"
#include "scope_pi.h"
#include "specview.h"
#include "ui/remote.h"

namespace specview_pi {

volatile bool g_On = false;

namespace {
constexpr uint32_t kLostMs = 500;   // the IN stream silent for this long: gone (as the scope's)
constexpr int kOff = -1;
specview::Feed s_Feed;
volatile int s_Src = kOff;          // the audio side's: 0..10 from IN, SSP_MIX from OUT
volatile uint32_t s_nIn = 0;        // IN blocks seen
struct State {
  specview::Trace trace;
  float x[specview::kN], db[specview::kBands];
  uint32_t in_seen, in_ms, w_seen, w_ms, ms;   // when the IN stream, the shown source and the picture last moved
  bool have;                                   // db holds this source's
  int src;
  unsigned clears, gen, runs;
} g;

void Source(int src) {   // the writers are interrupts on this core: off, the new run's start, on
  s_Src = kOff;
  __asm__ volatile("" ::: "memory");
  s_Feed.restart();
  __asm__ volatile("" ::: "memory");
  s_Src = g.src = src;
  g.w_seen = s_Feed.written(), g.w_ms = core::now_ms();
  g.have = false;
  g.trace.reset();
  ++g.gen;
}
short Tenths(float db) { return (short)(db * 10.0f - 0.5f); }
}  // namespace

void Leave() {
  g_On = false;
  s_Src = kOff;
}

void Fill(sidecar_spectrum_view_t* o, const sidecar_spectrum_set_t* s, bool frozen, unsigned clears) {
  static specview::Analyser s_An;   // ~100 KB of the kernel's own memory (no allocation to fail), its tables made on the first visit
  const uint32_t now = core::now_ms();
  if (!g_On) {
    g.in_seen = s_nIn, g.in_ms = g.ms = now;   // (the stream has half a second to show itself)
    g_On = true;
  }
  if (s_nIn != g.in_seen) g.in_seen = s_nIn, g.in_ms = now;
  const float dt = (float)(now - g.ms) * 0.001f;
  g.ms = now;
  if (clears != g.clears) g.clears = clears, g.trace.clear(), ++g.gen;
  if (!frozen) {
    const int track = core::ui::remote_selected_track(nullptr);
    int src = s->src >= 0 && s->src < SSC_SOURCES ? s->src : track >= 0 ? scope_pi::SourceOfTrack(track) : 1;
    if (now - g.in_ms >= kLostMs) src = SSP_MIX;
    if (src != s_Src) Source(src);   // (Leave turned it off: a new visit starts over)
    const uint32_t w = s_Feed.written();
    if (w != g.w_seen) {
      g.w_seen = w, g.w_ms = now;
      if (s_Feed.window(g.x)) s_An.run(g.x, g.db), g.have = true, ++g.runs;
    }   // (a run still too short after a gap: the last analysis stands, for as long as sound keeps coming)
    if (g.trace.step(g.have && now - g.w_ms < kLostMs ? g.db : nullptr, dt, s->peak)) ++g.gen;
    o->valid = now - g.w_ms < kLostMs;
  }
  o->src = g.src;
  for (int b = 0; b < SSP_BANDS; ++b) o->level[b] = Tenths(g.trace.level[b]), o->peak[b] = Tenths(g.trace.peak[b]);
  o->gen = g.gen;
}

unsigned Runs() { return g.runs; }

bool InChannels(int* a, int* b) {
  const int s = s_Src;
  if (s < 0 || s > 10) return false;
  *a = s == 0 ? 0 : s + 1;
  *b = s == 0 ? 1 : s + 1;
  return true;
}

void FromIn(const int32_t (*ab)[2], unsigned n, bool gap) {
  s_nIn = s_nIn + 1;
  if (!ab) return;
  if (gap) s_Feed.restart();
  float m[16];
  if (n > 16) n = 16;
  for (unsigned i = 0; i < n; ++i) m[i] = 0.5f / 2147483648.0f * ((float)ab[i][0] + (float)ab[i][1]);
  s_Feed.write(m, n);
}

void FromOut(const int32_t (*out)[12], unsigned n) {
  if (s_Src != SSP_MIX) return;
  const uint8_t* post = core::out::device().post;   // MAIN L / R
  float m[16];
  if (n > 16) n = 16;
  for (unsigned i = 0; i < n; ++i) m[i] = 0.5f / 2147483648.0f * ((float)out[i][post[0]] + (float)out[i][post[1]]);
  s_Feed.write(m, n);
}

}  // namespace specview_pi
