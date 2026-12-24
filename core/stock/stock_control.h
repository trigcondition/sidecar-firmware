// core/stock/stock_control.h - the stock-layer voices' control side (the control core; Pi and Mac, CORE_MSAMP): the trig
// that resolves and pins a sample, the end of a note's pin, the old report form's adapter and the console's test entry.
// Until the Rytm reports handled trigs, the console is the only way in: nothing plays through the stock voices otherwise.
#pragma once
#include <stdint.h>

#include "stock/stock_voice.h"

namespace core {
namespace stock {

// A trig on voice vi with a SAMPLES pool row (1..) as the sample, from the sample RAM: resident, whole and mono, pinned
// until the note is done. False (nothing played) when the row has no such sample yet: its load is asked for.
bool trig_row(int vi, int row, const Words& w, int note);
void release(int vi);    // one stock block to 0, then silence
void silence_all();      // CC 120 on every stock voice
// The control core, every pass: a finished note's sample unpinned
void control_pass();
// The old report form (core/machines.h: value + a fraction in 1/128 steps) as a word: (value << 8) with the low bit 0,
// so a STA / END word from it can be one frame of 30720 x length off; the Rytm's own reports must carry whole words.
inline uint16_t word_of_report(float x) {
  if (x < 0) x = 0;
  if (x > 127.9921875f) x = 127.9921875f;
  return (uint16_t)((int)(x * 128.0f + 0.5f) << 1);
}
// "stock": each voice's state and the clamp count; "stock=trig:V:ROW[:TUN:FIN:BR:STA:END:LOP:LEV[:NOTE]]" (CC values
// 0..127, the note 12..59, 36 unpitched); "stock=release:V"; "stock=silence"
bool command(const char* p, char* out, int cap);

}  // namespace stock
}  // namespace core
