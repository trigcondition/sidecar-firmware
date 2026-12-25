// core/seq/osc_state.cpp - see osc_state.h.
#include "seq/osc_state.h"

#include "mod/scene.h"
#include "platform.h"
#include "seq/seq.h"
#include "song/song.h"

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
  // the queued pattern and where it lands: from the PATTERN scale's length when it is known (a bar is 16 steps); plain reads, none before the sequencer exists
  r->queued = queued_now();
  int length = pattern_len_now();
  r->at_bar = -1;
  if (r->queued >= 0 && length > 0 && p >= 0) r->at_bar = (int)(((p / length + 1) * length) / 16) + 1;
  // the Rytm's MIDI CONFIG: its defaults until it was read
  r->ch_known = false, r->usb_out = true, r->auto_ch = 14;
  for (int t = 0; t < 12; ++t) r->track_ch[t] = (uint8_t)(t + 1);
#if CORE_POLY
  song::MidiConfig c;
  if (song::config_now(&c) && c.valid) {
    r->ch_known = true, r->usb_out = c.out_to >= 2, r->auto_ch = c.auto_ch;
    for (int t = 0; t < 12; ++t) r->track_ch[t] = c.track_ch[t];
  }
#endif
}

}  // namespace seq
}  // namespace core
