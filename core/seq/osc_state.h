// core/seq/osc_state.h - the Rytm's state as OSC OUT reads it (pi/engine/osc_pi.cpp, tools/sidecar_emu.cpp): plain reads of the control core's variables
// (the sequencer's transport, tempo, pattern, mutes and clock, the Rytm's scene, the MORPH fader, the QUICK PERF knob), drawing-grade, from any core.
#pragma once
#include <stdint.h>

namespace core {
namespace seq {

struct OscRead {
  int transport;            // 0 stop, 1 play, 2 pause
  float bpm;
  int pattern, queued, at_bar;   // 0..127 / -1 ; at_bar -1 unknown (from the PATTERN scale's length: a bar is 16 steps)
  uint16_t silenced;
  int scene;                // 0 none, 1..12
  float morph;
  int morph_a, morph_b;     // 0 none, 1..12
  float macro;              // the QUICK PERF knob 0..1, -1 none
  bool pos_valid;           // the sequencer's clock runs
  int bar, beat, step;      // 1-based, from the steps since PLAY (1/16ths)
  int64_t step_abs;
  // the Rytm's MIDI CONFIG (core/song/song.h, read when config_ask asked for it): the channel each track sends its notes on, 1..16, 0 OFF
  bool ch_known;            // read from the Rytm; false: its defaults (1..12)
  bool usb_out;             // OUTPUT TO has USB (true while not known)
  uint8_t track_ch[12];
  uint8_t auto_ch;
};
void osc_read(OscRead* r);

}  // namespace seq
}  // namespace core
