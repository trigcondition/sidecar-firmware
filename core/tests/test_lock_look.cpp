// core/tests/test_lock_look.cpp - stock lock look on the Pi-drawn pages, Stage 1 (notes: stock-lock-look design): a
// locked parameter (Source::locks) drawn as stock draws a p-lock while a trig is held [measured, the stock captures S2
// S3 S4 S5 C1e]: a knob, a level, a pan or a list cell gets its control box filled white (19 x 15 px, column x 7..25,
// rows 1..15 of the cell) with the control black, and its label becomes the value as plain text; a graphic that shares
// several parameters (filter, envelope, wave, LFO, sample, a code-drawn cell) keeps its picture and the locked
// parameter's LABEL becomes a white value box (27 x 7 px, column x 3..29, the label row and one above) with black
// text. The title bar can show the long name of a parameter (long_name). Then the same look through the remote UI:
// the SRC view of a Sidecar track and a voice page while a morph scene side is held (PAGE + T15 / T16), from the host's
// scene state. PNGs to $RUI_OUT (default build/rui_lock).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "core.h"
#include "core_port.h"
#include "engine.h"
#include "machines.h"
#include "mod/scene.h"
#include "mod/target.h"
#include "screens_util.h"
#include "ui/extra.h"
#include "ui/page.h"
#include "ui/remote.h"
#include "voices.h"

using namespace core;
using namespace core::ui;

namespace {

struct LockSource : Source {
  int p[16] = {};
  uint16_t mask = 0;
  int param(int k) const override { return p[k & 15]; }
  int voice() const override { return 0; }
  uint16_t locks() const override { return mask; }
};

void shot(const char* name, const Canvas& c) {
  static const std::string dir = rui_png_dir("RUI_OUT", "build/rui_lock");
  uint8_t fb[kBytes];
  preview(c, fb);
  rui_png(dir, name, fb);
}

// every pixel of r inverted in `b` against `a`
bool inverted(const Canvas& a, const Canvas& b, int x0, int y0, int w, int h) {
  for (int y = y0; y < y0 + h; ++y)
    for (int x = x0; x < x0 + w; ++x)
      if (a.get(x, y) == b.get(x, y)) return false;
  return true;
}
bool same(const Canvas& a, const Canvas& b, int x0, int y0, int w, int h) {
  for (int y = y0; y < y0 + h; ++y)
    for (int x = x0; x < x0 + w; ++x)
      if (a.get(x, y) != b.get(x, y)) return false;
  return true;
}
bool all_on(const Canvas& c, int x0, int y0, int w, int h) {
  for (int y = y0; y < y0 + h; ++y)
    for (int x = x0; x < x0 + w; ++x)
      if (!c.get(x, y)) return false;
  return true;
}
// the lock box of grid column col, row row (stock: column x 7..25, the cell's rows 1..15)
int box_x(int col) { return col * kCellW + 7; }
int box_y(int row) { return kGridY + row * kCellH + 1; }
// the value box of a label (stock's envelope ATK: column x 3..29, rows 25..31 / 47..53)
int lab_x(int col) { return col * kCellW + 3; }
int lab_y(int row) { return row ? 47 : 25; }

const TextItem& slot(const Canvas& c, int i) { return c.txt[i]; }

// PLAITS: ENG (list) HRM TIM MOR (knobs) / DEC (AD envelope) LPG (knob) TUN (bipolar) LEV (level)
void plaits_values(LockSource& s) {
  const int v[8] = {20, 90, 30, 50, 60, 70, 70, 100};
  for (int k = 0; k < 8; ++k) s.p[k] = v[k];
}

void box_kinds_invert_and_show_the_value() {
  const Page* pg = page_for_machine(kPlaits);
  CHECK(pg && !strcmp(pg->title, "PLAITS"));
  LockSource s;
  plaits_values(s);
  Canvas a, b;
  PageView va, vb;
  va.draw(a, *pg, s, "BD", 0, 0);
  s.mask = 1u << 0 | 1u << 1 | 1u << 6 | 1u << 7;   // ENG HRM TUN LEV
  vb.draw(b, *pg, s, "BD", 0, 0);
  shot("plaits_unlocked.png", a);
  shot("plaits_eng_hrm_tun_lev_locked.png", b);
  // HRM (a knob, col 1 row 0): its box inverted, nothing else in the cell's picture; the label its value, plain
  CHECK(inverted(a, b, box_x(1), box_y(0), 19, 15));
  CHECK(same(a, b, 32, 9, 7, 17) && same(a, b, box_x(1) + 19, 9, 32 - 26, 17));
  CHECK(!strcmp(slot(b, kSlotLabels + 1).s, "90") && !(slot(b, kSlotLabels + 1).flags & kTextInvert));
  CHECK(slot(b, kSlotLabels + 1).x == 48 && slot(b, kSlotLabels + 1).y == 26);
  // LEV (a level, col 3 row 1) and TUN (bipolar, col 2 row 1): boxes inverted, the value (TUN signed) as the label
  CHECK(inverted(a, b, box_x(3), box_y(1), 19, 15) && inverted(a, b, box_x(2), box_y(1), 19, 15));
  CHECK(!strcmp(slot(b, kSlotLabels + 7).s, "100") && !strcmp(slot(b, kSlotLabels + 6).s, "+6"));
  CHECK(!(slot(b, kSlotLabels + 7).flags & kTextInvert) && !(slot(b, kSlotLabels + 6).flags & kTextInvert));
  // ENG (a list, col 0 row 0): its box inverted and its name drawn black in it; the label the name too (stock's TYP:
  // the icon boxed, "HP1" under it); a name longer than the box holds is cut to 6 characters (the box 31 px wide)
  const Cell* eng = &pg->cells[0];
  CHECK(eng->kind == kList);
  char nm[8];
  snprintf(nm, sizeof nm, "%.6s", list_name(eng->names, eng_zone(20.0f, list_count(eng->names))));
  CHECK(!strcmp(slot(b, kSlotCells + 0).s, nm) && (slot(b, kSlotCells + 0).flags & kTextInvert));
  CHECK(!strcmp(slot(b, kSlotLabels + 0).s, nm) && !(slot(b, kSlotLabels + 0).flags & kTextInvert));
  const int lw = strlen(nm) > 3 ? 31 : 19;
  CHECK(inverted(a, b, 16 - lw / 2, box_y(0), lw, 15));
  // the cells not locked: as they were, pixels and labels
  CHECK(same(a, b, 64, 9, 64, 22) && same(a, b, 0, 31, 64, 24));
  for (int e : {2, 3, 4, 5}) CHECK(!strcmp(slot(b, kSlotLabels + e).s, pg->label[e]) && !(slot(b, kSlotLabels + e).flags & kTextInvert));
  printf("  box_kinds_invert_and_show_the_value: knob, level, bipolar, list boxed; labels the values\n");
}

void graphic_kinds_label_becomes_a_value_box() {
  const Page* pg = page_for_machine(kPlaits);
  LockSource s;
  plaits_values(s);
  Canvas a, b;
  PageView va, vb;
  va.draw(a, *pg, s, "BD", 0, 0);
  s.mask = 1u << 4;   // DEC: the AD envelope's decay (kEnv, col 0 row 1)
  vb.draw(b, *pg, s, "BD", 0, 0);
  shot("plaits_dec_locked.png", b);
  CHECK(all_on(b, lab_x(0), lab_y(1), 27, 7));                  // the label's white box
  CHECK(!b.get(lab_x(0) - 1, lab_y(1) + 3) && !b.get(lab_x(0) + 27, lab_y(1) + 3));
  CHECK(!strcmp(slot(b, kSlotLabels + 4).s, "60") && (slot(b, kSlotLabels + 4).flags & kTextInvert));
  CHECK(slot(b, kSlotLabels + 4).x == 16 && slot(b, kSlotLabels + 4).y == 48);
  CHECK(same(a, b, 0, 31, 32, 16));                             // the envelope itself unchanged
  CHECK(same(a, b, 32, 9, 96, 46));                             // the rest of the page too
  printf("  graphic_kinds_label_becomes_a_value_box: the envelope kept, DEC's label a white value box\n");
}

void redraw_follows_the_lock() {
  const Page* pg = page_for_machine(kPlaits);
  LockSource s;
  plaits_values(s);
  Canvas a, c;
  PageView va, v;
  va.draw(a, *pg, s, "BD", 0, 0);
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) > 0);
  s.mask = 1u << 1 | 1u << 4;
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) > 0);    // (a label box reaches into the cell below: the page redrawn whole)
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) == 0);   // nothing changed: nothing drawn (the inversion is not applied twice)
  CHECK(inverted(a, c, box_x(1), box_y(0), 19, 15));
  s.p[1] = 91;                                  // the locked value moves: that cell again, still boxed
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) > 0 && !strcmp(slot(c, kSlotLabels + 1).s, "91"));
  CHECK(inverted(a, c, box_x(1), box_y(0), 19, 15) && all_on(c, lab_x(0), lab_y(1), 27, 7));
  s.p[1] = 90;
  s.mask = 0;                                   // the side let go: the page as it was, pixels and text
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) > 0);
  CHECK(!memcmp(a.fb, c.fb, sizeof a.fb));
  for (int i = 0; i < kTextSlots; ++i) CHECK(!strcmp(a.txt[i].s, c.txt[i].s) && a.txt[i].flags == c.txt[i].flags);
  // a lock on a parameter of no cell and no knob of the page (P9..P16 here): nothing drawn
  s.mask = 1u << 12;
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) == 0);
  s.mask = 0;
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) == 0);
  printf("  redraw_follows_the_lock: a lock (or its value) redraws its cell once; unlocked: the page as before\n");
}

void title_override() {
  const Page* pg = page_for_machine(kPlaits);
  LockSource s;
  plaits_values(s);
  Canvas c;
  PageView v;
  v.draw(c, *pg, s, "BD", 0, 0);
  CHECK(!strcmp(slot(c, kSlotTitle).s, "PLAITS"));
  CHECK(v.draw(c, *pg, s, "BD", 0, 0, "HARMONICS") == 1 && !strcmp(slot(c, kSlotTitle).s, "HARMONICS"));
  CHECK(v.draw(c, *pg, s, "BD", 0, 0) == 1 && !strcmp(slot(c, kSlotTitle).s, "PLAITS"));
  printf("  title_override: PageView draws a title of the caller's (the long name), and the page's again\n");
}

void long_names() {
  const Page* pl = page_for_machine(kPlaits);
  const char* want[8] = {"ENGINE", "HARMONICS", "TIMBRE", "MORPH", "DECAY", "LPG COLOUR", "TUNE", "LEVEL"};
  for (int e = 0; e < 8; ++e) CHECK(!strcmp(long_name(*pl, e), want[e]));
  const Page* fm = page_for_machine(kFm);
  CHECK(fm && !strcmp(long_name(*fm, 0), "VOICE") && !strcmp(long_name(*fm, 7), "GATE"));
  const Page* jn = page_for_machine(kJuno);
  CHECK(jn && !strcmp(long_name(*jn, 0), "PATCH") && !strcmp(long_name(*jn, 3), "ENV AMOUNT") && !strcmp(long_name(*jn, 7), "GATE"));
  const Page* gr = page_for_machine(kGranMachine);
  CHECK(gr && !strcmp(long_name(*gr, 0), "SOURCE") && !strcmp(long_name(*gr, 5), "PITCH RAND"));
  CHECK(!strcmp(long_name(kChopSrcPage, 0), "SAMPLE") && !strcmp(long_name(kChopSrcPage, 5), "NEIGHBOUR CHANCE"));
  const Page* sm = code_page_for_machine(kSmplMachine);
  CHECK(sm && !strcmp(long_name(*sm, 2), "SAMPLE END"));
  static const Cell kNoCells[1] = {{kKnob, 0, 0, 1, 1, {0, kNone, kNone, kNone}, 0, nullptr}};
  static const Page kOdd = {"ODD", kNone, 1, kNoCells, {0, kNone, kNone, kNone, kNone, kNone, kNone, kNone},
                            {"QZX", "", "", "", "", "", "", ""}};
  CHECK(!strcmp(long_name(kOdd, 0), "QZX"));   // a label with no long name: itself
  CHECK(!strcmp(long_name(kOdd, 1), ""));
  printf("  long_names: the Rytm's long names of the Sidecar machines' knobs (else the label)\n");
}

void whole_screen_pages_too() {   // SAMPLER's page is drawn whole by code (voice_screen): the same look after it
  const Page* pg = code_page_for_machine(kSmplMachine);
  CHECK(pg && !strcmp(pg->title, "SAMPLER"));
  LockSource s;
  s.p[10] = 12, s.p[11] = 35, s.p[12] = 6, s.p[13] = 98, s.p[8] = 75, s.p[9] = 64, s.p[14] = 52, s.p[15] = 100;
  Canvas a, b;
  PageView va, vb;
  int drawn = 0;
  CHECK(voice_screen(a, va, *pg, s, "BD", 0, 0, -1, true, &drawn));
  s.mask = 1u << 8 | 1u << 12;   // TUNE (a bipolar dial, E) and STRT (in the waveform's picture, B)
  CHECK(voice_screen(b, vb, *pg, s, "BD", 0, 0, 4, true, &drawn) && drawn > 0);
  shot("sampler_tune_strt_locked.png", b);
  CHECK(!strcmp(slot(b, kSlotTitle).s, "TUNE"));
  CHECK(inverted(a, b, box_x(0), box_y(1), 19, 15));
  CHECK(!strcmp(slot(b, kSlotLabels + 4).s, "+11") && !(slot(b, kSlotLabels + 4).flags & kTextInvert));
  for (int x = lab_x(0); x < lab_x(0) + 27; ++x) CHECK(!b.get(x, lab_y(1)) && !b.get(x, lab_y(1) + 6));   // (TUNE's turned-label box gone)
  CHECK(all_on(b, lab_x(1), lab_y(0), 27, 7));
  CHECK(!strcmp(slot(b, kSlotLabels + 1).s, "6") && (slot(b, kSlotLabels + 1).flags & kTextInvert));
  CHECK(!strcmp(slot(b, kSlotLabels + 2).s, "END") && !(slot(b, kSlotLabels + 2).flags & kTextInvert));
  // unchanged: not drawn again (no double inversion); the lock let go: drawn again, as before
  CHECK(voice_screen(b, vb, *pg, s, "BD", 0, 0, 4, true, &drawn) && drawn == 0);
  CHECK(inverted(a, b, box_x(0), box_y(1), 19, 15));
  s.mask = 0;
  CHECK(voice_screen(b, vb, *pg, s, "BD", 0, 0, -1, true, &drawn) && drawn > 0);
  CHECK(!memcmp(a.fb, b.fb, sizeof a.fb));
  printf("  whole_screen_pages_too: SAMPLER's TUNE boxed, STRT's label a value box\n");
}

// LockedSource (the remote's held-side source, only drawn): a locked P from the lock values, every other read and the
// rest of the Source passed to the base; the base is never asked for a locked P (a recording double)
struct RecSource : Source {
  int p[16] = {};
  mutable uint16_t asked = 0;
  mutable int codes = 0, texts = 0, peaks_n = 0;
  int param(int k) const override { asked |= (uint16_t)(1u << (k & 15)); return p[k & 15]; }
  int voice() const override { return 3; }
  int code(int k) const override { ++codes; return 1000 + k; }
  const char* text(int) const override { ++texts; return "T"; }
  int peaks(int, const int8_t**, const uint8_t**, int*) const override { ++peaks_n; return 7; }
};
void locked_source_reads() {
  RecSource b;
  for (int k = 0; k < 16; ++k) b.p[k] = 10 + k;
  uint8_t vals[16] = {};
  vals[1] = 95, vals[4] = 50;
  const LockedSource ls(b, 1u << 1 | 1u << 4, vals);
  CHECK(ls.locks() == (1u << 1 | 1u << 4));
  CHECK(ls.param(1) == 95 && ls.param(4) == 50 && ls.param(2) == 12 && ls.param(17) == 95);
  CHECK(!(b.asked & (1u << 1 | 1u << 4)) && (b.asked & 1u << 2));
  CHECK(ls.voice() == 3 && ls.code(5) == 1005 && !strcmp(ls.text(0), "T") && ls.peaks(0, nullptr, nullptr, nullptr) == 7);
  CHECK(b.codes == 1 && b.texts == 1 && b.peaks_n == 1);
  const LockedSource none(b, 0, vals);
  CHECK(none.locks() == 0 && none.param(1) == 11);
  printf("  locked_source_reads: locked Ps from the lock values, the base never asked for them; the rest passed through\n");
}

void two_column_box_centred() {   // a plugin page may declare a 2-column knob (README "at": [1, 0, 2, 1])
  static const Cell kCells[] = {{kKnob, 1, 0, 2, 1, {0, kNone, kNone, kNone}, 0, nullptr}};
  static const Page kWide = {"WIDE", kNone, 1, kCells, {kNone, 0, kNone, kNone, kNone, kNone, kNone, kNone},
                             {"", "BIG", "", "", "", "", "", ""}};
  LockSource s;
  s.p[0] = 70;
  Canvas a, b;
  PageView va, vb;
  va.draw(a, kWide, s, "BD", 0, 0);
  s.mask = 1;
  vb.draw(b, kWide, s, "BD", 0, 0);
  CHECK(inverted(a, b, 64 - 9, box_y(0), 19, 15));                 // centred on the cell (x 32..95), not its first column
  CHECK(same(a, b, 32, 9, 64 - 9 - 32, 17) && same(a, b, 64 + 10, 9, 96 - 74, 17));
  printf("  two_column_box_centred: a 2-column cell's box in the middle of the cell\n");
}

// ---- through the remote UI: the SRC view of a PLAITS track while PAGE + T15 is held on the Rytm (2D 01 13 / 12)
std::vector<std::vector<uint8_t>> g_out;
void out(const uint8_t* m, int n) { g_out.emplace_back(m, m + n); }
uint32_t g_ms = 1000;
void tick(int n = 3) {
  for (int i = 0; i < n; ++i) remote_tick(g_ms += 60);
}
void src_vals(int tr, const std::vector<int>& p) {
  std::vector<uint8_t> m = {0xF0, 0x7D, 0x52, 0x54, 0x2A, 1, (uint8_t)tr, 0, 16};
  for (int k = 0; k < 16; ++k) m.push_back((uint8_t)p[k]), m.push_back(0);
  m.push_back(0xF7);
  engine_sysex(m.data(), (int)m.size());
}
void src_view(int tr, int on) {
  const uint8_t m[9] = {0xF0, 0x7D, 0x52, 0x54, 0x29, 1, (uint8_t)tr, (uint8_t)on, 0xF7};
  engine_sysex(m, 9);
}
void clr20(int side, int t, int w) {   // 2D 01 14: a knob press under the side (the lock removed)
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x14, (uint8_t)side, (uint8_t)t, (uint8_t)w, 0xF7};
  engine_sysex(m, (int)sizeof m);
}
void edit19(int ev, int side, int n) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x13, (uint8_t)ev, (uint8_t)side, (uint8_t)n, 0xF7};
  engine_sysex(m, (int)sizeof m);
}
void cap18(int side, int t, int w, int d, int base) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, 0x12, (uint8_t)side, (uint8_t)t, (uint8_t)w, (uint8_t)(d & 0x7F),
                       0, (uint8_t)(base >> 7 & 0x7F), (uint8_t)(base & 0x7F), 0xF7};
  engine_sysex(m, (int)sizeof m);
}
// the sent text item at a slot's place (sent_texts keeps no slot numbers): the title (x 2, row 2), encoder e's label
// (centred in its column, row 26 / 48); 36 B: x y font flags text
const uint8_t* sent_item(int slot_no) {
  static uint8_t t[36 * kTextSlots];
  static const uint8_t none[36] = {};
  int n = sent_texts(t, kTextSlots), x = 2, y = 2;
  if (slot_no >= kSlotLabels && slot_no < kSlotLabels + 8) {
    int e = slot_no - kSlotLabels;
    x = (e & 3) * kCellW + kCellW / 2, y = e < 4 ? 26 : 48;
  }
  for (int i = 0; i < n; ++i)
    if (t[36 * i] == x && t[36 * i + 1] == y) return t + 36 * i;
  return none;
}
const char* sent_text(int slot_no) { return (const char*)sent_item(slot_no) + 4; }
int sent_flags(int slot_no) { return sent_item(slot_no)[3]; }
int px(int x, int y) { return remote_frame()[(7 - y / 8) + 8 * x] >> (y % 8) & 1; }
void sent_png(const char* name) {
  static const std::string dir = rui_png_dir("RUI_OUT", "build/rui_lock");
  uint8_t fb[kBytes];
  preview_sent(fb);
  rui_png(dir, name, fb);
}
std::vector<int> snap() {
  std::vector<int> r;
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 128; ++x) r.push_back(px(x, y));
  return r;
}
bool box_inverted(const std::vector<int>& before, int col, int row) {
  for (int y = box_y(row); y < box_y(row) + 15; ++y)
    for (int x = box_x(col); x < box_x(col) + 19; ++x)
      if (px(x, y) == before[y * 128 + x]) return false;
  return true;
}

bool region_same(const std::vector<int>& before, int x0, int y0, int w, int h) {
  for (int y = y0; y < y0 + h; ++y)
    for (int x = x0; x < x0 + w; ++x)
      if (px(x, y) != before[y * 128 + x]) return false;
  return true;
}
bool box_corners(int col, int row) {   // a box filled white: its corners and edges (a dial's background) set
  const int x0 = box_x(col), y0 = box_y(row);
  for (int x = x0; x < x0 + 19; ++x)
    if (!px(x, y0) || !px(x, y0 + 14)) return false;
  for (int y = y0; y < y0 + 15; ++y)
    if (!px(x0, y) || !px(x0 + 18, y) || px(x0 - 1, y) || px(x0 + 19, y)) return false;
  return true;
}

void src_view_morph_scene_look() {
  remote_reset();
  scene::reset();
  hooks.to_rytm = out;
  const uint8_t m33[] = {0xF0, 0x7D, 0x52, 0x54, 0x33, 1, 0, 1, 40, (uint8_t)kPlaits, 0xF7};   // BD on PLAITS
  engine_sysex(m33, (int)sizeof m33);
  const int vi = remote_track_voice(0);
  CHECK(vi >= 0 && remote_track_machine(0) >= 0 && remote_track_machine(0) != 0x7F);
  std::vector<int> pv = {20, 90, 30, 50, 60, 70, 70, 100, 0, 0, 0, 0, 0, 0, 0, 0};
  src_vals(0, pv);
  src_view(0, 1);
  tick();
  CHECK(remote_stats().page == 4);
  CHECK(!strcmp(sent_text(kSlotTitle), "PLAITS") && !strcmp(sent_text(kSlotLabels + 1), "HRM"));
  const std::vector<int> before = snap();
  sent_png("src_plaits_before.png");
  scene::set_ab(2, 5);
  scene::lock(2, mod::tid(mod::kV, vi, 7), 100 * 128);   // A already locks LEV at 100 (an earlier hold; = the sound's)
  scene::lock(5, mod::tid(mod::kV, vi, 2), 30 * 128);   // B's lock of TIM (= the sound's 30): not drawn while A is held
  // PAGE + T15 held, no turn yet: A's locks drawn (LEV boxed, 100: a lock equal to the sound's shows too), the title the page's
  const int v_hrm = (int)v[vi].p[1];
  edit19(scene::kEditHeld, 0, 0x7F);
  tick();
  CHECK(!strcmp(sent_text(kSlotTitle), "PLAITS"));
  CHECK(!strcmp(sent_text(kSlotLabels + 7), "100") && box_inverted(before, 3, 1));
  CHECK(!strcmp(sent_text(kSlotLabels + 2), "TIM"));
  // a turn of HRM locks it (90 + 5): boxed, the label the scene's value, the title its long name
  cap18(0, 0, 9 + 1, 5, 90 * 128);
  tick();
  sent_png("src_plaits_edit_a_hrm.png");
  CHECK(!strcmp(sent_text(kSlotTitle), "HARMONICS"));
  CHECK(!strcmp(sent_text(kSlotLabels + 1), "95") && !(sent_flags(kSlotLabels + 1) & kTextInvert));
  CHECK(box_corners(1, 0));
  // only drawn: the sequencer's read of the track (remote_track_param, seq.cpp) and the voice's own parameter stay the
  // sound's while the scene's 95 is on the screen
  CHECK(remote_track_param(0, 1) == 90 && remote_track_param(0, 7) == 100);
  CHECK((int)v[vi].p[1] == v_hrm);
  // DEC (the envelope's): its label a white value box
  cap18(0, 0, 9 + 4, -10, 60 * 128);
  tick();
  sent_png("src_plaits_edit_a_dec.png");
  CHECK(!strcmp(sent_text(kSlotTitle), "DECAY"));
  CHECK(!strcmp(sent_text(kSlotLabels + 4), "50") && (sent_flags(kSlotLabels + 4) & kTextInvert));
  for (int x = lab_x(0); x < lab_x(0) + 27; ++x) CHECK(px(x, lab_y(1)) && px(x, lab_y(1) + 6));
  // HRM's lock cleared under the held side (a knob press, 2D 01 14): its box and value go, and the title no longer
  // names it (it named the knob locked last: DEC); then HRM again, and a press of it: the title back to the page's
  clr20(0, 0, 9 + 1);
  tick();
  CHECK(!strcmp(sent_text(kSlotLabels + 1), "HRM") && region_same(before, 32, 9, 32, 22));
  cap18(0, 0, 9 + 1, 5, 90 * 128);
  tick();
  CHECK(!strcmp(sent_text(kSlotTitle), "HARMONICS"));
  clr20(0, 0, 9 + 1);
  tick();
  CHECK(!strcmp(sent_text(kSlotTitle), "PLAITS") && !strcmp(sent_text(kSlotLabels + 1), "HRM"));
  // another scene picked for A while held (T8: scene 8, no locks): nothing boxed, the page's title; scene 3 again: its
  // locks back (LEV, DEC), the title still the page's (a pick is no turn)
  cap18(0, 0, 9 + 1, 5, 90 * 128);
  tick();
  edit19(scene::kEditPicked, 0, 7);
  tick();
  CHECK(scene::side_scene(0) == 7 && !strcmp(sent_text(kSlotTitle), "PLAITS") && !strcmp(sent_text(kSlotLabels + 7), "LEV"));
  CHECK(snap() == before);
  edit19(scene::kEditPicked, 0, 2);
  tick();
  CHECK(!strcmp(sent_text(kSlotTitle), "PLAITS") && !strcmp(sent_text(kSlotLabels + 7), "100") && !strcmp(sent_text(kSlotLabels + 1), "95"));
  // the side let go: the page as before (no mark after the release, as stock)
  edit19(scene::kEditLetGo, 0, 0x7F);
  tick();
  sent_png("src_plaits_after.png");
  CHECK(!strcmp(sent_text(kSlotTitle), "PLAITS") && !strcmp(sent_text(kSlotLabels + 1), "HRM") &&
        !strcmp(sent_text(kSlotLabels + 4), "DEC") && !strcmp(sent_text(kSlotLabels + 7), "LEV"));
  CHECK(snap() == before);
  // B held: B's lock (TIM 30) drawn, A's not
  edit19(scene::kEditHeld, 1, 0x7F);
  tick();
  CHECK(!strcmp(sent_text(kSlotLabels + 2), "30") && box_inverted(before, 2, 0));
  CHECK(!strcmp(sent_text(kSlotLabels + 1), "HRM") && !strcmp(sent_text(kSlotLabels + 7), "LEV"));
  edit19(scene::kEditLetGo, 1, 0x7F);
  tick();
  CHECK(snap() == before);
  // a kit change while held (the Rytm's kit: the held EDIT ends without a let-go): the page as before
  edit19(scene::kEditHeld, 0, 0x7F);
  cap18(0, 0, 9 + 1, 5, 90 * 128);
  tick();
  CHECK(!strcmp(sent_text(kSlotTitle), "HARMONICS"));
  scene::kit_changed(9);
  tick();
  CHECK(!scene::edit() && !strcmp(sent_text(kSlotTitle), "PLAITS") && !strcmp(sent_text(kSlotLabels + 1), "HRM"));
  CHECK(snap() == before);
  src_view(0, 0);
  tick();
  hooks.to_rytm = nullptr;
  printf("  src_view_morph_scene_look: PAGE + T15 on the SRC view: A's locks boxed with the scene's values, the long name\n");
}

}  // namespace

int main() {
  char tmpl[] = "/tmp/core_lock_look_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples' '" + tmpl + "/.rytm'").c_str()) == 0);
  host_set_card(tmpl);
  CHECK(engine_begin() && card_ok);
  box_kinds_invert_and_show_the_value();
  locked_source_reads();
  two_column_box_centred();
  graphic_kinds_label_becomes_a_value_box();
  redraw_follows_the_lock();
  title_override();
  long_names();
  whole_screen_pages_too();
  src_view_morph_scene_look();
  printf("lock look: OK\n");
  return 0;
}
