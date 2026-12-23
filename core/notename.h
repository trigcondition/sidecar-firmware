// core/notename.h - the note names every page shows, the Rytm's way: MIDI 0 = C0, 12 = C1, 60 = C5, 127 = G10 (the
// octave is note / 12). Sharps only ("C#5", no flats, no space). Header-only and plain C, so the touch screen's C files
// (pi/ui) include it as the C++ pages do; web-next/src/lib/notename.ts is its twin.
//
// The SFZ files keep the SFZ standard (C4 = 60, msamp/sfz.cpp note_value): what is written to a file is numeric; only
// what a person reads, and the names of the files the auto-sampler makes, follow this header.
#pragma once

// The name of note (clamped to 0..127) in out (cap bytes, 6 hold the longest, "G#10"); returns out.
static inline const char* sc_note_name(int note, char* out, int cap) {
  static const char* const kPc[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  if (note < 0) note = 0;
  if (note > 127) note = 127;
  int k = 0, o = note / 12;
  const char* p = kPc[note % 12];
  if (cap < 1) return out;
  while (*p && k < cap - 1) out[k++] = *p++;
  if (o >= 10 && k < cap - 1) out[k++] = '1', o -= 10;
  if (k < cap - 1) out[k++] = (char)('0' + o);
  out[k] = 0;
  return out;
}

// A note typed as a name ("c5", "C#3", "db3", "g10": a letter A..G in either case, # or b, the octave 0..10) or as a
// number 0..127; the note, or -1 when it is none (an octave below 0 ("c-1"), above G10, nothing after the letter).
static inline int sc_note_parse(const char* s) {
  if (!s || !*s) return -1;
  if (*s >= '0' && *s <= '9') {
    int v = 0;
    for (; *s >= '0' && *s <= '9'; ++s) {
      v = v * 10 + (*s - '0');
      if (v > 127) return -1;
    }
    return *s ? -1 : v;
  }
  static const signed char kBase[7] = {9, 11, 0, 2, 4, 5, 7};   // A B C D E F G
  int c = *s | 0x20;
  if (c < 'a' || c > 'g') return -1;
  int pc = kBase[c - 'a'];
  ++s;
  if (*s == '#') ++pc, ++s;
  else if ((*s | 0x20) == 'b') --pc, ++s;
  if (*s < '0' || *s > '9') return -1;
  int o = *s++ - '0';
  if (*s >= '0' && *s <= '9') o = o * 10 + (*s++ - '0');
  if (*s) return -1;
  int v = o * 12 + pc;
  return v < 0 || v > 127 ? -1 : v;
}
