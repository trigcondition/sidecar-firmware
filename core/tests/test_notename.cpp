// core/tests/test_notename.cpp - the note names every page shows (core/notename.h): the Rytm's, MIDI 0 = C0, 60 = C5;
// the SFZ reader keeps the SFZ standard (C4 = 60); the engine's sites and the helper agree for every note.
#include <cstdio>
#include <cstring>

#include "check.h"
#include "msamp/sfz.h"
#include "notename.h"
#include "samp/dsp.h"

using namespace core;

static const char* nm(int n) {
  static char b[8];
  return sc_note_name(n, b, sizeof b);
}

static void test_names() {
  CHECK(!strcmp(nm(0), "C0") && !strcmp(nm(1), "C#0") && !strcmp(nm(12), "C1") && !strcmp(nm(36), "C3"));
  CHECK(!strcmp(nm(59), "B4") && !strcmp(nm(60), "C5") && !strcmp(nm(61), "C#5") && !strcmp(nm(127), "G10"));
  CHECK(!strcmp(nm(120), "C10") && !strcmp(nm(126), "F#10") && !strcmp(nm(119), "B9"));
  CHECK(!strcmp(nm(-5), "C0") && !strcmp(nm(200), "G10"));   // clamped, never past the table
  char b[4];   // a short buffer: cut, always ended
  CHECK(!strcmp(sc_note_name(126, b, sizeof b), "F#1") && !strcmp(sc_note_name(60, b, 1), ""));
  // every site that names a note says the same: the auto-sampler's (labels, take file names, the AUTO page's cells)
  for (int n = 0; n < 128; ++n) {
    char s[8];
    samp::note_name(n, s);
    CHECK(!strcmp(s, nm(n)));
    CHECK(sc_note_parse(nm(n)) == n);   // what is shown can be typed back
  }
  printf("test_notename: names (0 = C0, 60 = C5, 127 = G10), one table for every site PASS\n");
}

static void test_parse() {
  CHECK(sc_note_parse("c5") == 60 && sc_note_parse("C0") == 0 && sc_note_parse("g10") == 127 && sc_note_parse("c#3") == 37);
  CHECK(sc_note_parse("db3") == 37 && sc_note_parse("Bb4") == 58 && sc_note_parse("b4") == 59 && sc_note_parse("e#2") == 29);
  CHECK(sc_note_parse("60") == 60 && sc_note_parse("0") == 0 && sc_note_parse("127") == 127);
  CHECK(sc_note_parse("c-1") == -1 && sc_note_parse("g#10") == -1 && sc_note_parse("c") == -1 && sc_note_parse("") == -1);
  CHECK(sc_note_parse("128") == -1 && sc_note_parse("x4") == -1 && sc_note_parse("c4x") == -1 && sc_note_parse("cb0") == -1);
  CHECK(sc_note_parse(nullptr) == -1);
  printf("test_notename: typed names (c5, db3, 60; c-1 and g#10 refused) PASS\n");
}

// The SFZ reader keeps the SFZ standard, C4 = 60: a file says "lokey=c4", not what the Rytm calls it
static void test_sfz_unchanged() {
  CHECK(msamp::note_value("c4") == 60 && msamp::note_value("c-1") == 0 && msamp::note_value("g9") == 127);
  printf("test_notename: the SFZ reader still reads C4 = 60 PASS\n");
}

int main() {
  test_names();
  test_parse();
  test_sfz_unchanged();
  printf("test_notename: PASS\n");
  return 0;
}
