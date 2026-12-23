// core/tests/rytm_model.h - a model of the Rytm's side of FX OFFLOAD for the host tests (test_rytm_fxrep, test_fx_switch),
// built from the wire (docs/HELLO-OPS.md "The FX report", "The FX gate"; rytm-mods 0026 "fxo" and "fxg"):
// - requests F0 7D 52 54 5A 01 6D <mode> F7, mode 0 off, 1 on (the Rytm's own FX stopped), 2 report only, 4 the state.
//   The UI task takes them on its tick (kRytmTickMs): with `fold`, of the FX requests that arrived since the last tick only
//   the last is taken (one command slot), as two requests in one tick fold into the later. Only 5A 01 6D folds: the Pi's
//   other messages (the hello's 5B, 4A, 3C and the rest) are other kinds and never take an FX request's place.
// - 1, and 2 from mode 0, are refused while the transport plays or is paused (2D 01 10 6D 02, the mode unchanged); 0,
//   and 2 from mode 1, are taken in any transport state. A mode byte that is none (3, 5 ..) is malformed (2D 01 10 6D 01).
// - an accepted 0 / 1 / 2 is answered unasked with the state, 4 with the state: 2D 01 6D <st> <mode> <gate> {counters}.
//   The answer of the tick that takes a 1 still shows the gate as it was; from the next tick it reads 1 (closed). Mode 0
//   (or 2) from mode 1: the gate flushes (2) for `flush_ms`, then reads 0. A 0 or 2 on an open or flushing Rytm changes
//   nothing (the flush is not started again).
// - the self-clear (gate builds): in mode 1, kRytmSelfClearMs / kRytmTickMs ticks without a well-formed 5A 6D request
//   (any mode, a refused one too; a malformed one, the UI keepalive 3C, 5B and other kinds do not count), port up or down:
//   mode 0, the flush, and (port up) an unasked answer. Each well-formed request is counted on its arrival (the MIDI
//   task's fxl.req++), also one the fold then drops; the tick compares the count with the one it last read.
// - a build without the gate (caps3 bit 4 clear) takes 1 as report only, calls 2 malformed (2D 01 10 6D 01) and answers
//   with the six counters only (29 bytes, the gate byte reserved 0).
// - answers and requests travel `lat_ms` each way, answers `ans_late_ms` more (a slow Rytm: they keep their order); the
//   port can be down (both directions lost); answers can be dropped (`deaf`), requests dropped (`drop_requests`).
// "stock_out" is when the Rytm's own FX would reach its outputs: the gate open (0). "closed" is mode 1 with gate 1.
// This is a reading of the wire text and the gate's design; a test that rests on it holds as far as the model does.
#pragma once
#include <stdint.h>

#include <deque>
#include <vector>

#include "mod/fx_switch.h"

struct RytmModel {
  using Msg = std::vector<uint8_t>;
  // parameters
  uint32_t lat_ms = 0;          // each way
  uint32_t ans_late_ms = 0;     // answers this much later again
  uint32_t flush_ms = core::mod::kRytmFlushMinMs;
  bool fold = true;
  bool gate_build = true;       // caps3 bit 4: the gate and the self-clear
  bool deaf = false;            // its answers never reach the Pi
  int drop_requests = 0;        // the next n requests are lost on the way
  bool port = true;
  // state
  int mode = 0, gate = 0;
  bool playing = false;
  uint32_t ticks_quiet = 0;     // UI ticks since the last well-formed 5A 6D request
  uint32_t req = 0, reqn = 0;   // well-formed 5A 6D requests arrived (counted on arrival); the count the last tick read
  uint32_t t_flush_end = 0, t_close = 0;
  bool closing = false;
  uint32_t taken = 0, refused = 0, malformed = 0, self_clears = 0, flush_starts = 0, closes = 0;
  uint32_t next_tick = 0;
  struct Due { uint32_t at; Msg m; };
  std::deque<Due> in, out;      // requests on their way in, answers on their way out
  std::vector<Msg> slot;        // the requests that arrived since the last tick

  static bool is_fx_request(const Msg& m) {
    return m.size() == 9 && m[0] == 0xF0 && m[1] == 0x7D && m[2] == 0x52 && m[3] == 0x54 && m[4] == 0x5A && m[5] == 1 &&
           m[6] == 0x6D && m[8] == 0xF7;
  }
  static bool well_formed(const Msg& m) { return is_fx_request(m) && (m[7] <= 2 || m[7] == 4); }
  bool closed() const { return mode == 1 && gate == 1; }
  bool stock_out() const { return gate == 0; }

  // a message from the Pi at `now` (any kind: only 5A 01 6D is the gate's)
  void from_pi(const Msg& m, uint32_t now) {
    if (!port || !is_fx_request(m)) return;   // the other kinds are not the FX machine's: they neither fold nor feed
    if (drop_requests > 0) {
      --drop_requests;
      return;
    }
    in.push_back({now + lat_ms, m});
  }
  Msg state_msg() const {
    Msg a = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x6D, 0, (uint8_t)mode, (uint8_t)(gate_build ? gate : 0)};
    for (int i = 0; i < (gate_build ? 12 : 6); ++i) a.push_back(0), a.push_back(0), a.push_back((uint8_t)(i < 2 ? (i ? 0 : taken & 0x7F) : 0));
    a.push_back(0xF7);
    return a;
  }
  void answer(const Msg& a, uint32_t now) {
    if (port && !deaf) out.push_back({now + lat_ms + ans_late_ms, a});
  }
  void take(const Msg& m, uint32_t now) {
    if (!well_formed(m) || (!gate_build && m[7] == 2)) {
      ++malformed, answer({0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x10, 0x6D, 1, 0xF7}, now);
      return;
    }
    const int r = m[7];
    if (r == 4) return answer(state_msg(), now);
    const bool opening = mode == 1 && r != 1;
    if ((r == 1 || (r == 2 && mode == 0)) && playing) {
      ++refused;
      return answer({0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x10, 0x6D, 2, 0xF7}, now);
    }
    ++taken;
    if (r == 1 && mode != 1) closing = true, t_close = now, ++closes;
    if (opening && gate_build) gate = 2, t_flush_end = now + flush_ms, ++flush_starts, closing = false;
    mode = r;
    answer(state_msg(), now);
  }
  // run the model up to `now`: the messages that reach the Pi by then are returned
  std::vector<Msg> run(uint32_t now) {
    std::vector<Msg> to_pi;
    for (;;) {
      // the next thing to happen: a request arriving, an answer arriving, a tick
      uint32_t t = next_tick;
      if (!in.empty() && in.front().at < t) t = in.front().at;
      if (!out.empty() && out.front().at < t) t = out.front().at;
      if (t > now) break;
      if (!in.empty() && in.front().at == t) {
        if (well_formed(in.front().m)) ++req;
        slot.push_back(in.front().m), in.pop_front();
        continue;
      }
      if (!out.empty() && out.front().at == t) {
        to_pi.push_back(out.front().m), out.pop_front();
        continue;
      }
      // a UI tick
      next_tick += core::mod::kRytmTickMs;
      if (gate == 2 && t >= t_flush_end) gate = 0;
      if (closing && t > t_close) gate = 1, closing = false;
      if (fold && slot.size() > 1) slot.erase(slot.begin(), slot.end() - 1);
      std::vector<Msg> s;
      s.swap(slot);
      for (auto& m : s) take(m, t);
      if (req != reqn) reqn = req, ticks_quiet = 0;
      else ++ticks_quiet;
      if (gate_build && mode == 1 && ticks_quiet >= core::mod::kRytmSelfClearMs / core::mod::kRytmTickMs) {
        mode = 0, gate = 2, t_flush_end = t + flush_ms, closing = false, ++self_clears, ++flush_starts, ticks_quiet = 0;
        answer(state_msg(), t);
      }
    }
    return to_pi;
  }
};
