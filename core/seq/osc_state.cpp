// core/seq/osc_state.cpp - see osc_state.h.
#include "seq/osc_state.h"

#include "mod/scene.h"
#include "platform.h"
#include "seq/seq.h"

namespace core {
namespace seq {

void osc_read(OscRead* r) {
  r->transport = transport_now();
  r->bpm = (float)tempo();
  r->pattern = pattern_now();
  r->silenced = silenced();
  int sc = scene::rytm_scene();
  r->scene = sc < 0 ? 0 : sc;
  r->morph = (float)scene::fader_played() / 16383.0f;
  const scene::State& st = scene::state();
  r->morph_a = st.a >= 0 ? st.a + 1 : 0;
  r->morph_b = st.b >= 0 ? st.b + 1 : 0;
  scene::QpView qv = scene::qperf_view();
  r->macro = qv.pos >= 0 ? (float)qv.pos / 255.0f : -1.0f;
  // the position: 1/16ths since PLAY from the sequencer's clock (beat_map), a bar as 16 of them
  double origin = 0, per16 = 0;
  int lat = 0;
  r->pos_valid = false;
  r->bar = 1, r->beat = 1, r->step = 1;
  r->step_abs = -1;
  int64_t p = -1;
  if (beat_map(&origin, &per16, &lat) && per16 > 0) {
    double x = ((double)frames() - origin) / per16;
    if (x >= 0) {
      p = (int64_t)x;
      r->pos_valid = true;
      r->step_abs = p;
      r->bar = (int)(p / 16) + 1;
      r->beat = (int)(p % 16) / 4 + 1;
      r->step = (int)(p % 4) + 1;
    }
  }
  // the queued pattern and where it lands: from the pattern's length (the view is read at 20 Hz: a copy of the SEQ page's)
  static uint32_t last_ms = 0;
  static int queued = -1, length = 0;
  uint32_t now = now_ms();
  if (now - last_ms >= 50) {
    last_ms = now;
    View v = view();
    queued = v.queued;
    length = v.length;
  }
  r->queued = queued;
  r->at_bar = -1;
  if (queued >= 0 && length > 0 && p >= 0) r->at_bar = (int)(((p / length + 1) * length) / 16) + 1;
}

}  // namespace seq
}  // namespace core
