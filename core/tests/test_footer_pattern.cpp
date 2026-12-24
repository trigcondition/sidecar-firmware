// core/tests/test_footer_pattern.cpp - 0.6.1 (tester feedback, notes knobs-patternno B): the Pi's bottom bar (ui/widgets.h
// footer) carries the Rytm's active pattern ("A01" from seq::pattern_now(), 0 = A01) right-aligned in its own text slot
// (kSlotFoot + 3), so a Pi page no longer hides stock's pattern number. A level box gives way: it shrinks to x 88..107. No
// pattern known yet (-1): no text, the box as before. It follows a pattern change. PNGs (an LFO page, a machine page) to
// $RUI_OUT (default build/rui_pattern).
#include <cstdio>
#include <cstring>
#include <string>

#include <unistd.h>

#include "check.h"
#include "core.h"
#include "core_port.h"
#include "device/device.h"
#include "engine.h"
#include "rui_png.h"
#include "seq/seq.h"
#include "ui/extra.h"
#include "ui/remote.h"
#include "ui/widgets.h"

using namespace core;
using namespace core::ui;

static void sink(const uint8_t*, int) {}
static void shot(const char* name, const Canvas& c) {
  static const std::string dir = rui_png_dir("RUI_OUT", "build/rui_pattern");
  uint8_t fb[kBytes];
  preview(c, fb);
  CHECK(rui_png(dir, name, fb));
}
static const TextItem& pat(const Canvas& c) { return c.txt[kSlotFoot + 3]; }
static void to_pattern(int p) {
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, seq::kStateCmd, 1, seq::kPattern, (uint8_t)p, seq::kNone, 0xF7};
  CHECK(seq::sysex(m, (int)sizeof m));
  for (int i = 0; i < 64 && seq::pattern_now() != p; ++i) idle_save();
  CHECK(seq::pattern_now() == p);
}

int main() {
  // no pattern known yet: no text, the level box whole (its outline to x 125)
  {
    Canvas c;
    CHECK(seq::pattern_now() == -1);
    footer(c, "BD LEV:100", 100);
    CHECK(!pat(c).s[0]);
    CHECK(!c.get(125, kFooterY + 4) && !c.get(88, kFooterY + 4));   // (the box's outline: clear in the white bar)
  }
  char tmpl[] = "/tmp/core_footpat_XXXXXX";
  CHECK(mkdtemp(tmpl));
  CHECK(system((std::string("mkdir -p '") + tmpl + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  hooks.to_rytm = sink;
  host_fake_time(true, 1000000000);
  CHECK(engine_begin());
  const uint8_t proj[] = {0xF0, 0x7D, 0x52, 0x54, 0x10, 'F', 'P', 0xF7};
  engine_sysex(proj, sizeof proj);
  for (int i = 0; i < 200000 && core::project_loading(); ++i) core::idle_save();
  CHECK(!core::project_loading());

  // A01 (pattern 0), right-aligned at the bar's end, in the bar's inverted text; the level box shrinks clear of it
  CHECK(seq::pattern_now() == 0);
  {
    Canvas c;
    footer(c, "BD LEV:100", 100);
    CHECK(!strcmp(pat(c).s, "A01") && pat(c).x == 126 && pat(c).y == kFooterY + 2);
    CHECK((pat(c).flags & kTextInvert) && (pat(c).flags & kAlignRight));
    CHECK(!c.get(88, kFooterY + 4) && !c.get(107, kFooterY + 4) && c.get(108, kFooterY + 4) && c.get(125, kFooterY + 4));
    footer(c, "NO LEVEL");   // without a level box: the pattern all the same
    CHECK(!strcmp(pat(c).s, "A01"));
  }
  // a pattern change: B02 (17), H16 (127)
  to_pattern(17);
  {
    Canvas c;
    footer(c, "X");
    CHECK(!strcmp(pat(c).s, "B02"));
  }
  to_pattern(127);
  {
    Canvas c;
    footer(c, "X");
    CHECK(!strcmp(pat(c).s, "H16"));
  }
  to_pattern(4);   // A05
  // another box in use without the Rytm's pattern dumps (the A4): the Pi's own pattern is not the box's, so no text and the
  // level box whole; the Rytm back: A05 again
  {
    static device::Profile box = device::rytm();
    box.id = 0x3F00, box.features = device::kRemoteUi;
    Canvas c;
    device::g_link.box = &box;
    footer(c, "BD LEV:100", 100);
    CHECK(!pat(c).s[0]);
    CHECK(!c.get(125, kFooterY + 4) && !c.get(88, kFooterY + 4));
    device::g_link.box = nullptr;
    footer(c, "BD LEV:100", 100);
    CHECK(!strcmp(pat(c).s, "A05"));
  }

  // the pictures: an LFO page and a machine page (PLAITS on voice 0) as the remote UI draws them
  {
    Canvas c;
    CHECK(remote_render(6, 0, nullptr, c));   // the first page drawn by code: LFO
    CHECK(!strcmp(pat(c).s, "A05"));
    shot("lfo_page_pattern.png", c);
  }
  {
    uint8_t vals[16] = {20, 90, 30, 50, 60, 70, 70, 100};
    Canvas c;
    CHECK(remote_render(1, 0, vals, c));
    CHECK(!strcmp(pat(c).s, "A05"));
    shot("machine_page_pattern.png", c);
  }
  printf("footer pattern: A01.. right-aligned in the bottom bar, the level box gives way, follows a change\n");
  return 0;
}
