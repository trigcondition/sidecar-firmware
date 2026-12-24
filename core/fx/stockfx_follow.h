// core/fx/stockfx_follow.h - the stock pair following the Rytm's FX report (mod/rytm_fxrep.h): the words the Rytm's own
// delay and reverb read, as the stock pair's words (stock_fx.h). Pure and header-only: the Pi's control core calls it
// with each valid report (pi/engine/sendfx_pi.cpp), the host tests with a made one.
//
// What a report gives: the 18 words of the FX track (the knob value is w >> 8; TIM keeps its low bits, the delay time's
// fine steps), the tempo (1/120 BPM, kept as it is), the FX level, and 12 tracks' DEL, REV and PAN.
// What is not taken: the three levels. DVOL, RVOL and the FX level stay as the caller has them (the Pi's console: dvol,
// rvol, lev), so the Rytm's own effects can be turned down (their VOLs to 0) without silencing the Pi's. The reverb's core
// stays the caller's too.
//
// The track -> stem table (the 12 tracks onto the 8 stems, the Overbridge's IN 2..9) is kStemTracks of core/fx/send_fx.h,
// the one the send FX use (tracks numbered from 1 here, from 0 in the table):
//   stem 0 BD       <- track 1          stem 4 LT       <- track 6
//   stem 1 SD       <- track 2          stem 5 MT / HT  <- tracks 7, 8   (shared)
//   stem 2 RS / CP  <- tracks 3, 4 (shared)   stem 6 CH / OH  <- tracks 9, 10  (shared)
//   stem 3 BT       <- track 5          stem 7 CY / CB  <- tracks 11, 12 (shared)
// A shared stem takes the sends AND the pan of one of its two tracks (send_fx.h stem_tracks): the heard one while the
// other is muted or not soloed, else the LOUDER: the one whose larger send (DEL or REV) is greater, the first of the two
// on a tie. That is the rule while the Rytm does not tell which track the voice plays; when it does (voice_owner.h) the pair takes that
// track's sends and pan at the hit (StockWords::pair). The tests pin the table.
#pragma once
#include <stdint.h>

#include "fx/send_fx.h"
#include "fx/stock_fx.h"
#include "mod/rytm_fxrep.h"

namespace core {
namespace fx {
namespace sfx {

inline int follow_knob(uint16_t w) { return (w >> 8) & 127; }

// the louder of a stem's tracks that count (an index into the report's tracks)
inline int follow_track(const mod::FxReport& r, int stem, uint16_t silenced) {
  const StemTracks st = stem_tracks(stem, silenced);
  const int a = st.a, b = st.b;
  if (b < 0) return a;
  auto loud = [&](int t) {
    const int d = follow_knob(r.tr[t].del), v = follow_knob(r.tr[t].rev);
    return d > v ? d : v;
  };
  return loud(b) > loud(a) ? b : a;
}

// The report into *w. Replaced: the delay and reverb words, DREV, the tempo, both routes (DROUTE is w->post, RROUTE
// w->rev_route) and the 8 stems' sends and pans. Kept: dvol, rvol, lev, core. silenced: the Rytm tracks not heard now.
inline void words_from_report(const mod::FxReport& r, StockWords* w, uint16_t silenced = control.silenced) {
  const uint16_t* f = r.fx;
  int tim = f[0];
  if (tim > (127 << 8)) tim = 127 << 8;
  w->del.tim256 = tim;
  w->del.x = follow_knob(f[1]), w->del.wid = follow_knob(f[2]), w->del.fdb = follow_knob(f[3]);
  w->del.dhpf = follow_knob(f[4]), w->del.dlpf = follow_knob(f[5]);
  w->drev = follow_knob(f[6]);
  w->del.dov = follow_knob(f[8]);
  w->post = follow_knob(f[9]) != 0;
  w->rev.pre = follow_knob(f[10]), w->rev.rdec = follow_knob(f[11]), w->rev.frq = follow_knob(f[12]);
  w->rev.gai = follow_knob(f[13]), w->rev.rhpf = follow_knob(f[14]), w->rev.rlpf = follow_knob(f[15]);
  w->rev_route = follow_knob(f[17]) != 0 ? 1 : 0;
  w->bpm120 = r.tempo < 3600 ? 3600 : r.tempo > 36000 ? 36000 : (int)r.tempo;   // 1/120 BPM as it is (the model holds 30..300 BPM)
  // while the transport plays or is paused the report reads the modulated word, one that already glided: UNPROVEN until
  // replay case T (x4-plan 2.2 "TIM twice"); the flag is the one line to take out
  w->tim_presmoothed = (r.flags & 1) != 0;
  for (int s = 0; s < 8; ++s) {
    const int t = follow_track(r, s, silenced);
    w->del_send[s] = (uint8_t)follow_knob(r.tr[t].del);
    w->rev_send[s] = (uint8_t)follow_knob(r.tr[t].rev);
    w->pan[s] = (uint8_t)follow_knob(r.tr[t].pan);
    if (vo::kStemBit[s] < 0) continue;
    for (int k = 0; k < 2; ++k) {   // both tracks of a shared stem, for while the voice's owner is known (voice_owner.h)
      const mod::FxSends& x = r.tr[kStemTracks[s][k]];
      w->pair[vo::kStemBit[s]][k] = {(uint8_t)follow_knob(x.del), (uint8_t)follow_knob(x.rev), (uint8_t)follow_knob(x.pan)};
    }
  }
  w->pairs = true;
}

}  // namespace sfx
}  // namespace fx
}  // namespace core
