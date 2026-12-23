#pragma once
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <circle/types.h>
class CString {
 public:
  CString (void) {}
  CString (const char *p) : s (p) {}
  CString (const CString &r) : s (r.s) {}
  operator const char * (void) const { return s.c_str (); }
  const char *c_str (void) const { return s.c_str (); }
  CString &operator= (const char *p) { s = p; return *this; }
  CString &operator= (const CString &r) { s = r.s; return *this; }
  size_t GetLength (void) const { return s.size (); }
  void Append (const char *p) { s += p; }
  int Compare (const char *p) const { return strcmp (s.c_str (), p); }
  void TrimRight (void) { while (!s.empty () && s.back () == ' ') s.pop_back (); }
  void Format (const char *f, ...) {
    char b[256];
    va_list a;
    va_start (a, f);
    vsnprintf (b, sizeof b, f, a);
    va_end (a);
    s = b;
  }
 private:
  std::string s;
};
