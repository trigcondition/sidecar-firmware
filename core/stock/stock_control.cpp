// core/stock/stock_control.cpp - see stock_control.h.
#include "stock/stock_control.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "pool/pool.h"
#include "voices.h"

namespace core {

int ram_key(int slot, int* smp);   // voices.cpp: the sample RAM's key of a pool slot

namespace stock {

// Each voice's pins: its note's sample (pin_*), and a retrig's old sample (old_*) kept until the voice has played the
// old note's fade block (Voice::reads says no), so nothing evicts or refills frames a render core still reads
static int pin_f[kVoices] = {-1, -1, -1, -1, -1, -1, -1, -1}, pin_s[kVoices];
static int old_f[kVoices] = {-1, -1, -1, -1, -1, -1, -1, -1}, old_s[kVoices];
static const int16_t* pin_pcm[kVoices];
static const int16_t* old_pcm[kVoices];

static void unpin(int vi) {
  if (pin_f[vi] != -1 && psram) psram->unpin(pin_f[vi], pin_s[vi]);
  pin_f[vi] = -1, pin_pcm[vi] = nullptr;
}
static void unpin_old(int vi) {
  if (old_f[vi] != -1 && psram) psram->unpin(old_f[vi], old_s[vi]);
  old_f[vi] = -1, old_pcm[vi] = nullptr;
}
// A new trig on vi (another sample): the note's pin retires while the voice may still read its frames (a fade block to
// play), else goes. An old pin still read means the note's pin is a trig not started yet (its fade block comes first)
static void retire(int vi) {
  if (pin_f[vi] == -1) return;
  if (sv[vi].reads(pin_pcm[vi]) && old_f[vi] == -1) {
    old_f[vi] = pin_f[vi], old_s[vi] = pin_s[vi], old_pcm[vi] = pin_pcm[vi];
    pin_f[vi] = -1, pin_pcm[vi] = nullptr;
  } else {
    unpin(vi);   // (a second trig before the fade block: the first one's note never started, the old pin stays)
  }
}

CORE_COLD bool trig_row(int vi, int row, const Words& w, int note) {
  if (vi < 0 || vi >= kVoices || !psram) return false;
  int smp, f = ram_key(row, &smp);
  if (f == -1) return false;
  const int16_t* pcm = nullptr;
  uint32_t frames = 0;
  float rate = 48000.0f;
  bool cut = false;
  int ch = 1;
  if (!psram->get(f, smp, &pcm, &frames, &rate, &cut, &ch) || cut || ch != 1 || !frames) {
    psram->want(f, smp, false);   // (not resident yet: loaded between passes)
    return false;
  }
  if (old_f[vi] != -1 && !sv[vi].reads(old_pcm[vi])) unpin_old(vi);   // (an old pin whose fade block has played)
  if (pin_f[vi] != f || pin_s[vi] != smp) {   // the same sample again: the note's pin carries on (no second entry)
    psram->pin(f, smp);   // the new note's, before the old one's goes
    retire(vi);
    pin_f[vi] = f, pin_s[vi] = smp, pin_pcm[vi] = pcm;
  }
  Sample s;
  s.pcm = pcm, s.frames = frames, s.step = step_word((uint32_t)(rate + 0.5f));
  sv[vi].clear_done();
  sv[vi].trig(s, w, note);
  return true;
}

CORE_COLD void release(int vi) {
  if (vi >= 0 && vi < kVoices) sv[vi].release();
}

CORE_COLD void silence_all() {
  for (Voice& v : sv) v.silence();
}

void control_pass() {
  for (int vi = 0; vi < kVoices; ++vi) {
    if (old_f[vi] != -1 && !sv[vi].reads(old_pcm[vi])) unpin_old(vi);
    if (pin_f[vi] != -1 && sv[vi].done() && sv[vi].idle()) unpin(vi), sv[vi].clear_done();
  }
}

CORE_COLD bool command(const char* p, char* out, int cap) {
  if (strncmp(p, "stock", 5) || (p[5] && p[5] != '=')) return false;
  if (!p[5]) {
    int n = sniprintf(out, cap, CORE_STR("stock: voices"));
    for (int vi = 0; vi < kVoices && n < cap; ++vi)
      n += sniprintf(out + n, cap - n, CORE_STR(" %c"), sv[vi].idle() ? '-' : sv[vi].sounding() ? 'P' : 'f');
    if (n < cap) n += sniprintf(out + n, cap - n, CORE_STR(", %u clamps"), (unsigned)clamps());
    if (n < cap && psram) sniprintf(out + n, cap - n, CORE_STR(", %u pins refused"), (unsigned)psram->pin_full());
    return true;
  }
  const char* a = p + 6;
  if (!strcmp(a, "silence")) {
    silence_all();
    sniprintf(out, cap, CORE_STR("stock: silence"));
    return true;
  }
  if (!strncmp(a, "release:", 8)) {
    int vi = atoi(a + 8);
    release(vi);
    sniprintf(out, cap, CORE_STR("stock: release %d"), vi);
    return true;
  }
  if (!strncmp(a, "trig:", 5)) {
    int v[10] = {-1, -1, 64, 64, 0, 0, 120, 0, 100, 36};   // V ROW TUN FIN BR STA END LOP LEV NOTE
    int n = 0;
    for (const char* q = a + 5; *q && n < 10;) {
      v[n++] = atoi(q);
      q = strchr(q, ':');
      if (!q) break;
      ++q;
    }
    if (n < 2 || v[0] < 0 || v[0] >= kVoices) {
      sniprintf(out, cap, CORE_STR("stock: trig:V:ROW[:TUN:FIN:BR:STA:END:LOP:LEV[:NOTE]]"));
      return true;
    }
    auto w8 = [](int x) { return (uint16_t)((x < 0 ? 0 : x > 127 ? 127 : x) << 8); };
    Words w;
    w.tun = w8(v[2]), w.fin = w8(v[3]), w.br = w8(v[4]), w.sta = w8(v[5]), w.end = w8(v[6]), w.lop = w8(v[7]), w.lev = w8(v[8]);
    w.smp = w8(v[1]);
    bool ok = trig_row(v[0], v[1], w, v[9] < 12 || v[9] > 59 ? 36 : v[9]);
    sniprintf(out, cap, ok ? CORE_STR("stock: trig voice %d row %d") : CORE_STR("stock: row %d of voice %d not in RAM yet (asked for: try again)"), ok ? v[0] : v[1],
             ok ? v[1] : v[0]);
    return true;
  }
  sniprintf(out, cap, CORE_STR("stock: unknown: %s"), a);
  return true;
}

}  // namespace stock
}  // namespace core
