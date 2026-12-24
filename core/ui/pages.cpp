// core/ui/pages.cpp - see page.h: PageView, and the built-in machine table's pages (PLAITS; SIDECAR status; the widget
// gallery). Cold.
#include <string.h>

#include "lib/srclib.h"
#include "machines.h"
#include "ui/extra.h"
#include "ui/page.h"
#include "voices.h"

namespace core {
namespace ui {

CORE_COLD int Source::peaks(int, const int8_t**, const uint8_t**, int*) const { return 0; }
CORE_COLD const char* Source::text(int) const { return ""; }
CORE_COLD int Source::voice() const { return -1; }
CORE_COLD uint16_t Source::locks() const { return 0; }
CORE_COLD int Source::code(int k) const {
  int vi = voice();
  if (vi < 0) return param(k);
  return srclib::code_of(v[vi & 7].p[k & 15]);
}

static inline uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static CORE_COLD uint32_t mix_str(uint32_t h, const char* s) {
  for (; s && *s; ++s) h = mix(h, (uint8_t)*s);
  return mix(h, 0);
}

static CORE_COLD int in_val(const Source& s, uint8_t k, int dflt) { return k == kNone ? dflt : s.param(k); }
static inline bool locked(uint16_t m, uint8_t k) { return k != kNone && (m >> (k & 15) & 1); }
// a cell kind stock draws as one control in a box (its lock inverts the box); the others are pictures of several
// parameters (a lock turns the parameter's label into a white value box)
static inline bool box_kind(int kind) { return kind == kKnob || kind == kKnobBi || kind == kBar || kind == kPan || kind == kList; }
// a cell drawn with no labels (its rows hold a list or a keyboard): no lock look either
static inline bool no_labels(const Cell& c) {
  return c.kind == kText || (c.kind == kDraw && (c.arg == kDrawChord || c.arg == kDrawGrList || c.arg == kDrawWtList ||
                                                 c.arg == kDrawMsList || c.arg == kDrawBankList));
}

CORE_COLD uint32_t PageView::key(const Page& p, const Cell& c, const Source& s) const {
  uint32_t h = mix(2166136261u, c.kind);
  h = mix(h, c.arg);
  switch (c.kind) {
    case kList: h = mix(h, (uint32_t)eng_zone((float)in_val(s, c.in[0], 0), list_count(c.names))); break;
    case kText:
      for (int i = 0; i < c.rows * kCellH / 6; ++i) h = mix_str(h, s.text(c.arg + i));
      break;
    case kSample: {
      const int8_t* pk = nullptr;
      const uint8_t* sl = nullptr;
      int ns = 0, n = s.peaks(c.arg, &pk, &sl, &ns);
      h = mix(h, (uint32_t)n);
      for (int i = 0; i < 2 * n; ++i) h = mix(h, (uint8_t)pk[i]);
      for (int i = 0; i < ns; ++i) h = mix(h, sl[i]);
      for (int i = 0; i < 2; ++i) h = mix(h, (uint32_t)in_val(s, c.in[i], 0x100));   // start / end
      break;
    }
    case kDraw:
      h = mix(h, draw_key(c, s));
      for (int i = 0; i < 4; ++i) h = mix(h, (uint32_t)in_val(s, c.in[i], 0x100));
      break;
    default:
      for (int i = 0; i < 4; ++i) h = mix(h, (uint32_t)in_val(s, c.in[i], 0x100));
  }
  const uint16_t lm = s.locks();
  for (int i = 0; i < 4; ++i) h = mix(h, locked(lm, c.in[i]));   // 0.6.1: the lock look (its box)
  for (int i = 0; i < c.cols; ++i) {   // its labels (a locked parameter's: its value)
    int e = (c.row + c.rows - 1) * 4 + c.col + i;
    h = mix_str(h, e < 8 ? p.label[e] : "");
    if (e < 8 && locked(lm, p.enc[e])) h = mix(mix(h, 0x10C4u), (uint32_t)s.param(p.enc[e]));
  }
  return h;
}

static CORE_COLD void draw_cell(Canvas& cv, const Page& p, int ci, const Source& s) {
  const Cell& c = p.cells[ci];
  Rect r = cell(c.col, c.row, c.cols, c.rows);
  int v0 = in_val(s, c.in[0], 0);
  switch (c.kind) {
    case kKnob: knob(cv, r, v0); break;
    case kKnobBi: knob(cv, r, v0, true); break;
    case kBar: bar(cv, r, v0); break;
    case kPan: bar(cv, r, v0, true); break;
    case kList: list(cv, r, c.names, eng_zone((float)v0, list_count(c.names)), kSlotCells + ci); break;
    case kFilter:
      filter(cv, r, c.in[2] == kNone ? c.arg : eng_zone((float)s.param(c.in[2]), kFilterTypes), v0,
             in_val(s, c.in[1], 0));
      break;
    case kEnv:
      if (c.arg == kAhd)
        envelope(cv, r, kAhd, v0, in_val(s, c.in[2], 0), 0, 0, in_val(s, c.in[1], 0));
      else
        envelope(cv, r, c.arg, v0, in_val(s, c.in[1], 0), in_val(s, c.in[2], 0), in_val(s, c.in[3], 0));
      break;
    case kWave: wave(cv, r, c.in[0] == kNone ? c.arg : eng_zone((float)v0, kWaves), in_val(s, c.in[1], 64)); break;
    case kLfo: lfo(cv, r, c.in[0] == kNone ? c.arg : eng_zone((float)v0, kLfoShapes), in_val(s, c.in[1], 127)); break;
    case kSample: {
      const int8_t* pk = nullptr;
      const uint8_t* sl = nullptr;
      int ns = 0, n = s.peaks(c.arg, &pk, &sl, &ns);
      sample(cv, r, pk, n, sl, ns, in_val(s, c.in[0], 0), in_val(s, c.in[1], 127));
      break;
    }
    case kText: {   // a line every 6 rows (the Rytm's small font and a row), slots kSlotFree + arg + line
      cv.unclip();
      cv.fill(r, kOff);
      for (int i = 0; i < r.h / 6; ++i)
        cv.put_text(kSlotFree + c.arg + i, kRSmall, r.x + 2, r.y + 1 + 6 * i, s.text(c.arg + i));
      return;   // no labels
    }
    case kDraw:
      draw_custom(cv, r, c, s, kSlotCells + ci);
      if (c.arg == kDrawChord) return;   // the chord's keyboard takes the labels' rows (a turn: the bottom bar names it)
      if (c.arg == kDrawGrList || c.arg == kDrawWtList || c.arg == kDrawMsList || c.arg == kDrawBankList) return;   // the list's rows: no labels
      break;
    default: return;
  }
  const char* l[4];
  int n = c.cols > 4 ? 4 : c.cols;
  for (int i = 0; i < n; ++i) {
    int e = (c.row + c.rows - 1) * 4 + c.col + i;
    l[i] = e < 8 ? p.label[e] : "";
  }
  labels(cv, r, l, n, (c.row + c.rows - 1) * 4 + c.col);
  lock_cell(cv, p, ci, s);
}

// 0.6.1 lock look: the value as the label shows it - a box kind's own parameter as its control shows it (a list's name,
// cut to 6 characters: the box holds no more; bipolar signed; a pan L / R), any other the number
static CORE_COLD void lock_text(const Cell& c, uint8_t k, int v, char* b, int cap) {
  if (box_kind(c.kind) && c.in[0] == k) {
    if (c.kind == kList) {
      sniprintf(b, cap, "%.6s", list_name(c.names, eng_zone((float)v, list_count(c.names))));
      return;
    }
    if (c.kind == kKnobBi) {
      if (v == 64) sniprintf(b, cap, "0");
      else sniprintf(b, cap, "%c%d", v < 64 ? '-' : '+', v < 64 ? 64 - v : v - 64);
      return;
    }
    if (c.kind == kPan) {
      if (v == 64) sniprintf(b, cap, "C");
      else sniprintf(b, cap, "%c%d", v < 64 ? 'L' : 'R', v < 64 ? 64 - v : v - 64);
      return;
    }
  }
  sniprintf(b, cap, "%d", v);
}

CORE_COLD void lock_cell(Canvas& cv, const Page& p, int ci, const Source& s) {
  const uint16_t lm = s.locks();
  if (!lm || ci < 0 || ci >= p.ncells) return;
  const Cell& c = p.cells[ci];
  if (no_labels(c)) return;
  char b[12];
  const bool boxed = box_kind(c.kind) && locked(lm, c.in[0]);
  if (boxed) {
    lock_text(c, c.in[0], s.param(c.in[0]), b, sizeof b);
    int w = kLockBoxW;
    if (c.kind == kList) {   // the name in the box drawn black (31 px wide for a name longer than 3 characters)
      if (strlen(b) > 3) w = kCellW - 1;
      const TextItem& t = cv.txt[kSlotCells + ci];
      // centred in the box (list() moved a longer name in from the screen's edge: this one fits the column)
      const int tw = (int)strlen(b) * kRSmall.advance - 1, lo = tw / 2 + 1, hi = kW - 1 - tw + tw / 2;
      int tx = c.col * kCellW + c.cols * kCellW / 2;
      tx = tx < lo ? lo : tx > hi ? hi : tx;
      if (t.s[0]) cv.put_text(kSlotCells + ci, kRSmall, tx, t.y, b, (uint8_t)(kAlignCentre | kTextInvert));
    }
    lock_box(cv, c.col, c.row, w, c.cols);
  }
  const int row = c.row + c.rows - 1;
  for (int i = 0; i < c.cols && i < 4; ++i) {
    const int e = row * 4 + c.col + i;
    if (e > 7 || !locked(lm, p.enc[e])) continue;
    if (boxed && p.enc[e] == c.in[0]) {
      lock_label(cv, c.col + i, row, b, false);
    } else {
      char t[12];
      sniprintf(t, sizeof t, "%d", s.param(p.enc[e]));
      lock_label(cv, c.col + i, row, t, true);
    }
  }
}

// ---- long names (0.6.1 lock look's title; the 0.5.0 screens' turned knob): the Rytm's own names of the Sidecar
// machines' knobs (rytm-mods 0021 / 0026 tables), upper case as stock's title bar
namespace {
struct LongName {
  const char* label;
  const char* full;
};
UI_ROM const LongName kLongNames[] = {
    {"ENG", "ENGINE"},     {"HRM", "HARMONICS"},     {"TIM", "TIMBRE"},        {"MOR", "MORPH"},     {"MRPH", "MORPH"},
    {"DEC", "DECAY"},      {"LPG", "LPG COLOUR"},    {"TUN", "TUNE"},          {"TUNE", "TUNE"},     {"LEV", "LEVEL"},
    {"INPT", "INPUT"},     {"GAIN", "GAIN"},         {"GATE", "GATE"},         {"HOLD", "HOLD"},     {"MON", "MONITOR"},
    {"ATK", "ATTACK"},     {"SUS", "SUSTAIN"},       {"REL", "RELEASE"},       {"PAT", "PATCH"},     {"CUT", "CUTOFF"},
    {"RES", "RESONANCE"},  {"ENV", "ENV AMOUNT"},    {"LEN", "GATE"},          {"INST", "INSTRUMENT"},
    {"VEL", "VELOCITY"},   {"RTRG", "RELEASE TRIG"}, {"FIN", "FINE TUNE"},     {"FINE", "FINE TUNE"},
    {"MOD", "MODE"},       {"STA", "START"},         {"STRT", "START"},        {"END", "END"},       {"LOP", "LOOP"},
    {"LOOP", "LOOP"},      {"POS", "POSITION"},      {"SIZE", "GRAIN SIZE"},   {"DENS", "DENSITY"},  {"SMP", "SAMPLE"},
    {"SPRY", "SPRAY"},     {"STR", "STRUCTURE"},     {"BRI", "BRIGHTNESS"},    {"DMP", "DAMPING"},   {"MIX", "MIX"},
    {"SEED", "SEED"},      {"FB", "FEEDBACK"},       {"TBL", "TABLE"},         {"WARP", "WARP"},     {"AMT", "AMOUNT"},
    {"UNI", "UNISON"},     {"SUB", "SUB OSC"},       {"SRC", "SOURCE"},        {"PRND", "PITCH RAND"},
    {"REV", "REVERSE"},    {"WIN", "WINDOW"},        {"SLC", "SLICE"},         {"NBR", "NEIGHBOUR"}, {"TBLB", "TABLE B"},
    {"POSB", "POSITION B"}, {"PLAY", "PLAY MODE"},
};
// pages whose knobs have names of their own (the 0.5.0 screens' tables, 6-OP FM's VOICE)
UI_ROM const char* const kFullSmpl[8] = {"SAMPLE", "SAMPLE START", "SAMPLE END", "PLAY MODE", "TUNE", "FINE TUNE", "LOOP POINT", "LEVEL"};
UI_ROM const char* const kFullGrain[8] = {"SAMPLE", "GRAIN POSITION", "GRAIN SIZE", "PLAY MODE", "TUNE", "FINE TUNE", "GRAIN DENSITY", "LEVEL"};
UI_ROM const char* const kFullChop[8] = {"SAMPLE", "SLICE", "TUNE", "MORPH", "SEED", "NEIGHBOUR CHANCE", "VELOCITY", "LEVEL"};
UI_ROM const char* const kFullFm[8] = {"VOICE", "TIMBRE", "MORPH", "DECAY", "LPG COLOUR", "TUNE", "LEVEL", "GATE"};
}  // namespace

CORE_COLD const char* long_name(const Page& p, int e) {
  if (e < 0 || e > 7) return "";
  if (p.machine == kSmplMachine) return (strcmp(p.title, "GRAIN") ? kFullSmpl : kFullGrain)[e];
  if (p.machine == kChopMachine && p.ncells > 1) return kFullChop[e];
  if (p.machine == kFm && p.ncells > 1) return kFullFm[e];
  const char* l = p.label[e];
  for (const LongName& n : kLongNames)
    if (!strcmp(n.label, l)) return n.full;
  return l;
}

CORE_COLD int PageView::draw(Canvas& c, const Page& p, const Source& s, const char* right, int page, int npages,
                             const char* title) {
  if (page_ != &p) valid_ = false, page_ = &p;
  if (!title) title = p.title;
  uint32_t k[kMaxCells];
  const int n = p.ncells < kMaxCells ? p.ncells : kMaxCells;
  bool changed = false;
  for (int i = 0; i < n; ++i) k[i] = key(p, p.cells[i], s), changed |= k[i] != keys_[i];
  // 0.6.1: a locked label's box reaches a row into the cell below (and below the grid): with a lock look on the page now
  // or at the last draw, a change redraws the whole page
  const bool lock_now = s.locks() != 0;
  if (valid_ && changed && (lock_now || locked_)) valid_ = false;
  if (!valid_) c.clear();
  int drawn = 0;
  uint32_t hk = mix(mix(mix_str(mix_str(2166136261u, title), right), (uint32_t)page), (uint32_t)npages);
  if (!valid_ || hk != head_) {
    header(c, title, page, npages, right);
    head_ = hk;
    ++drawn;
  }
  for (int i = 0; i < n; ++i) {
    if (valid_ && k[i] == keys_[i]) continue;
    draw_cell(c, p, i, s);
    keys_[i] = k[i];
    ++drawn;
  }
  valid_ = true;
  locked_ = lock_now;
  return drawn;
}

CORE_COLD bool is_list(const Page& p, int param) {
  for (int i = 0; i < p.ncells; ++i)
    if (p.cells[i].kind == kList && p.cells[i].in[0] == param) return true;
  return false;
}

namespace {
struct Detent {
  const void* key = nullptr;   // the parameter holding the centre (null: none)
  int scope = 0;               // ... of which voice (detent_scope)
  int acc = 0;                 // the counts pushed into the detent since it caught, signed as the turns
  uint32_t ms = 0;             // the last turn into it
};
Detent detents[9];   // A..H, DATA
int g_scope = 0;
constexpr uint32_t kDetentIdleMs = 1500;   // left alone this long, the detent holds again from its centre
}  // namespace

CORE_COLD void detent_scope(int scope) { g_scope = scope; }
CORE_COLD void detent_reset() {
  for (Detent& d : detents) d = Detent();
}

CORE_COLD int detent_step(int e, const void* key, int v, int step, int neutral, bool coarse) {
  Detent& d = detents[e < 0 || e > 8 ? 8 : e];
  if (!step) return v;
  if (v == neutral) {   // held on the centre (landed there, or found there): the turns push into the detent
    const uint32_t now = now_ms();
    if (d.key != key || d.scope != g_scope || now - d.ms >= kDetentIdleMs) d.key = key, d.scope = g_scope, d.acc = 0;
    d.ms = now;
    if (coarse) {   // FUNC: a coarse step leaves the centre whole (a tune's octave stays one)
      d.key = nullptr, d.acc = 0;
      return neutral + step;
    }
    d.acc += step;
    // F7 (0.6.1): with the dials divided (dial_turn) the steps are units of kDialCounts counts: the hold is counted in
    // them, so leaving the centre takes about the counts it took at 1:1 (kDetentCounts + 1), not kDialCounts times more
    const int hold = dial_scaled() ? (kDetentCounts / kDialCounts > 0 ? kDetentCounts / kDialCounts : 1) : kDetentCounts;
    if (d.acc >= -hold && d.acc <= hold) return neutral;
    const int out = d.acc > 0 ? neutral + d.acc - hold : neutral + d.acc + hold;
    d.key = nullptr, d.acc = 0;
    return out;
  }
  const int nv = v + step;
  if ((v < neutral && nv >= neutral) || (v > neutral && nv <= neutral)) {   // crosses or lands: stops
    d.key = key, d.scope = g_scope, d.acc = 0, d.ms = now_ms();
    return neutral;
  }
  if (d.key == key) d.key = nullptr;
  return nv;
}

CORE_COLD int list_size(const Page& p, int param) {
  for (int i = 0; i < p.ncells; ++i)
    if (p.cells[i].kind == kList && p.cells[i].in[0] == param) return list_count(p.cells[i].names);
  return 0;
}

CORE_COLD int step_value(const Page& p, int param, int v, int delta, bool func) {
  for (int i = 0; i < p.ncells; ++i) {
    const Cell& c = p.cells[i];
    if (c.kind != kList || c.in[0] != param) continue;
    int n = list_count(c.names);
    int z = eng_zone((float)v, n) + (delta > 0) - (delta < 0);
    z = z < 0 ? 0 : z >= n ? n - 1 : z;
    return (z * 128 + 64) / n;   // the zone's centre: eng_zone() of it is z
  }
  const Cell* centred = nullptr;   // a bipolar cell: 64 is its neutral value
  for (int i = 0; i < p.ncells; ++i) {
    const Cell& c = p.cells[i];
    if (((c.kind == kKnobBi || c.kind == kPan) && c.in[0] == param) || (c.kind == kLfo && c.in[1] == param)) centred = &c;
  }
  int e = 8;
  for (int i = 0; i < 8; ++i)
    if (p.enc[i] != kNone && (p.enc[i] & 15) == param) {
      e = i;
      break;
    }
  // FUNC: a coarse step, 1/16 of the range; a tune (the encoder labelled TUN, in semitones) an octave
  const int step = delta * (!func ? 1 : e < 8 && !strcmp(p.label[e], "TUN") ? kOctaveStep : kCoarseStep);
  v = centred ? detent_step(e, centred, v, step, 64, func) : v + step;
  return v < 0 ? 0 : v > 127 ? 127 : v;
}

namespace {
struct ListKnob {
  uint32_t turn_ms = 0, step_ms = 0;   // the last report, the last step
  int acc = 0;                         // the counts since the last step, signed as the turn
};
ListKnob list_knobs[9];   // A..H, DATA
bool list_paced = true;
}  // namespace

CORE_COLD void list_pacing(bool on) { list_paced = on; }

CORE_COLD int list_turn(int e, int delta, int n) {
  if (!delta || !list_paced) return delta;
  const int dir = delta > 0 ? 1 : -1;
  if (e < 0 || e > 8) return dir;
  ListKnob& k = list_knobs[e];
  const uint32_t ms = now_ms();
  const bool rest = ms - k.turn_ms >= kListRestMs;
  k.turn_ms = ms;
  if (rest || (k.acc > 0) != (delta > 0)) k.acc = 0;
  k.acc += delta;
  const bool at_once = rest && !(n > 0 && n <= kListSmall);   // (a small list: a touch after a rest is no step)
  if (!at_once && ((k.acc < 0 ? -k.acc : k.acc) < kListCounts || ms - k.step_ms < kListGapMs)) return 0;
  k.acc = 0, k.step_ms = ms;
  return dir;
}

namespace {
struct DialKnob {
  uint32_t turn_ms = 0;   // the last report
  int acc = 0;            // the counts not yet a unit, signed as the turn
  const void* key = nullptr;   // F8: the parameter the counts are of (null: none given)
  uintptr_t scope = 0;         // ... on which page (dial_scope)
};
DialKnob dial_knobs[9];   // A..H, DATA
uintptr_t g_dial_scope = 0;
}  // namespace

CORE_COLD void dial_scope(const void* page, int sub) { g_dial_scope = (uintptr_t)page ^ ((uintptr_t)(unsigned)sub << 1); }

CORE_COLD bool dial_scaled() { return list_paced && kDialCounts > 1; }

CORE_COLD int dial_turn(int e, int delta, const void* key) {
  if (!delta || !dial_scaled() || e < 0 || e > 8) return delta;
  DialKnob& k = dial_knobs[e];
  const uint32_t ms = now_ms();
  const bool other = k.scope != g_dial_scope || (key && key != k.key);   // F8: another page or parameter
  if (other) k.scope = g_dial_scope;
  if (key) k.key = key;
  // F3: a rest (or another parameter) starts a turn: its first count moves a unit at once, as a single detent should; then
  // a unit every kDialCounts counts. A reversal starts the count over (no unit at once: a jittering knob does not bounce)
  if (ms - k.turn_ms >= kListRestMs || other) k.acc = delta > 0 ? kDialCounts - 1 : -(kDialCounts - 1);
  else if (k.acc && (k.acc > 0) != (delta > 0)) k.acc = 0;
  k.turn_ms = ms;
  k.acc += delta;
  const int units = k.acc / kDialCounts;   // (towards 0: the remainder keeps the turn's sign)
  k.acc -= units * kDialCounts;
  return units;
}

CORE_COLD int list_turn_long(int e, int delta) {
  return list_turn(e, delta) * (list_paced && (delta < 0 ? -delta : delta) >= kListFastCounts ? kListFast : 1);
}

// ---- the built-in machine table's pages

// PLAITS (machines.h kPlaits; sim/protocol.py: P1..P8 ENG HRM TIM MOR DEC LPG TUN LEV): the curated model list
// (kPlaitsModels' 17 zones, the names of Plaits' own models), HARMONICS / TIMBRE / MORPH, the low-pass gate's decay
// as its AD shape (Plaits has no filter of its own: the LPG is its VCF + VCA), the LPG's colour, TUNE and LEVEL.
static UI_ROM const char kPlaitsNames[] =
    "VA VCF\0PHASEDST\0WAVETERR\0STR MACH\0CHIPTUNE\0VA\0WAVESHAP\0"
    "2-OP FM\0GRANULAR\0HARMONIC\0WAVETABL\0CHORDS\0SPEECH\0SWARM\0PARTICLE\0STRING\0MODAL\0";
static UI_ROM const Cell kPlaitsCells[] = {
    {kList, 0, 0, 1, 1, {0, kNone, kNone, kNone}, 0, kPlaitsNames},
    {kKnob, 1, 0, 1, 1, {1, kNone, kNone, kNone}, 0, nullptr},
    {kKnob, 2, 0, 1, 1, {2, kNone, kNone, kNone}, 0, nullptr},
    {kKnob, 3, 0, 1, 1, {3, kNone, kNone, kNone}, 0, nullptr},
    {kEnv, 0, 1, 1, 1, {kNone, 4, kNone, kNone}, kAd, nullptr},
    {kKnob, 1, 1, 1, 1, {5, kNone, kNone, kNone}, 0, nullptr},
    {kKnobBi, 2, 1, 1, 1, {6, kNone, kNone, kNone}, 0, nullptr},
    {kBar, 3, 1, 1, 1, {7, kNone, kNone, kNone}, 0, nullptr},
};
static UI_ROM const Page kPlaitsPage = {
    "PLAITS", kPlaits, sizeof kPlaitsCells / sizeof kPlaitsCells[0], kPlaitsCells,
    {0, 1, 2, 3, 4, 5, 6, 7},
    {"ENG", "HRM", "TIM", "MOR", "DEC", "LPG", "TUN", "LEV"},
};

// LIVE IN (machines.h kLiveMachine, core/livein/livein.h: P1..P9 INPT GAIN GATE HOLD MON ATK DEC SUS REL): the input
// as a list, GAIN bipolar around 0 dB, GATE's threshold as a level (fully down OFF), the gate's HOLD; MON, then MON
// TRIG's envelope (ATK DEC SUS on E..H, REL from P9 drawn in it).
static UI_ROM const char kLiveInNames[] = "L\0R\0L+R\0STR\0";
static UI_ROM const char kLiveMonNames[] = "ALW\0TRIG\0";
static UI_ROM const Cell kLiveCells[] = {
    {kList, 0, 0, 1, 1, {0, kNone, kNone, kNone}, 0, kLiveInNames},
    {kKnobBi, 1, 0, 1, 1, {1, kNone, kNone, kNone}, 0, nullptr},
    {kBar, 2, 0, 1, 1, {2, kNone, kNone, kNone}, 0, nullptr},
    {kKnob, 3, 0, 1, 1, {3, kNone, kNone, kNone}, 0, nullptr},
    {kList, 0, 1, 1, 1, {4, kNone, kNone, kNone}, 0, kLiveMonNames},
    {kEnv, 1, 1, 3, 1, {5, 6, 7, 8}, kAdsr, nullptr},
};
static UI_ROM const Page kLivePage = {
    "LIVE IN", kLiveMachine, sizeof kLiveCells / sizeof kLiveCells[0], kLiveCells,
    {0, 1, 2, 3, 4, 5, 6, 7},
    {"INPT", "GAIN", "GATE", "HOLD", "MON", "ATK", "DEC", "SUS"},
};

// SIDECAR: text lines from the remote host's status source (remote.cpp): 0..1 the 8 voices' machines, 4..7 FX1 / FX2
// TYPE and ROUTE, 8..11 Overbridge, underruns, CPU.
static UI_ROM const Cell kSidecarCells[] = {
    {kText, 0, 0, 4, 1, {kNone, kNone, kNone, kNone}, 0, nullptr},
    {kText, 0, 1, 2, 1, {kNone, kNone, kNone, kNone}, 4, nullptr},
    {kText, 2, 1, 2, 1, {kNone, kNone, kNone, kNone}, 8, nullptr},
};
UI_ROM const Page kSidecarPage = {
    "SIDECAR", kNone, sizeof kSidecarCells / sizeof kSidecarCells[0], kSidecarCells,
    {kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone},
    {"", "", "", "", "", "", "", ""},
};

// The widget gallery: every kind on two pages (renderer and tests; not in the machine table).
static UI_ROM const char kDemoNames[] = "SINE\0TRI\0SAW\0SQUARE\0PULSE\0NOISE\0";
static UI_ROM const Cell kDemo0Cells[] = {
    {kFilter, 0, 0, 2, 1, {0, 1, 2, kNone}, 0, nullptr},
    {kEnv, 2, 0, 2, 1, {3, 4, 5, 6}, kAdsr, nullptr},
    {kWave, 0, 1, 1, 1, {8, 9, kNone, kNone}, 0, nullptr},
    {kLfo, 1, 1, 1, 1, {10, 11, kNone, kNone}, 0, nullptr},
    {kSample, 2, 1, 2, 1, {12, 13, kNone, kNone}, 0, nullptr},
};
static UI_ROM const Cell kDemo1Cells[] = {
    {kList, 0, 0, 1, 1, {0, kNone, kNone, kNone}, 0, kDemoNames},
    {kKnob, 1, 0, 1, 1, {1, kNone, kNone, kNone}, 0, nullptr},
    {kKnobBi, 2, 0, 1, 1, {2, kNone, kNone, kNone}, 0, nullptr},
    {kPan, 3, 0, 1, 1, {3, kNone, kNone, kNone}, 0, nullptr},
    {kEnv, 0, 1, 1, 1, {4, 5, kNone, kNone}, kAd, nullptr},
    {kEnv, 1, 1, 1, 1, {6, 7, 8, kNone}, kAhd, nullptr},
    {kFilter, 2, 1, 1, 1, {9, 10, kNone, kNone}, kHp, nullptr},
    {kBar, 3, 1, 1, 1, {11, kNone, kNone, kNone}, 0, nullptr},
};
UI_ROM const Page kDemoPages[2] = {
    {"FILTER ENV", kNone, sizeof kDemo0Cells / sizeof kDemo0Cells[0], kDemo0Cells,
     {0, 1, 3, 4, 8, 10, 12, 13},
     {"FREQ", "RESO", "ATK", "DEC", "WAVE", "LFO", "STA", "END"}},
    {"WIDGETS", kNone, sizeof kDemo1Cells / sizeof kDemo1Cells[0], kDemo1Cells,
     {0, 1, 2, 3, 5, 7, 9, 11},
     {"WAVE", "KNOB", "BIPO", "PAN", "AD", "AHD", "HP", "LEV"}},
};

struct MachinePage {
  uint8_t machine;
  const Page* page;
};
static UI_ROM const MachinePage kTable[] = {
    {kPlaits, &kPlaitsPage},
    {kLiveMachine, &kLivePage},
#if CORE_POLY && CORE_MSAMP
    {kChopMachine, &kChopSrcPage},   // CHOP (page_chop.cpp)
#endif
};

CORE_COLD const Page* page_for_machine(int machine) {
  for (const MachinePage& m : kTable)
    if (m.machine == machine) return m.page;
  return code_page_for_machine(machine);
}

}  // namespace ui
}  // namespace core
