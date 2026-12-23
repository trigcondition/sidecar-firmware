// core/tests/gate_known.h - the unit-figure gate tests' (test_stock_reverb_unit.cpp, test_stock_reverb_tails.cpp) list of
// known-failing gates. A gate on the list that fails is printed as KNOWN and does not fail the run; run with KNOWN=1 and it
// does (they are the model's open differences from the unit). A gate that is not on the list fails the run as usual, and a
// gate on the list that passes fails it too (it says so: take it off the list). Gates are never loosened or skipped.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct GateLog {
  const char* test;
  const char* const* known;   // the keys: the gate's name, " at <value>" when it has one
  int nknown;
  int fail = 0, known_fail = 0, stale = 0, total = 0;
  bool strict = getenv("KNOWN") != nullptr;
  bool hit[128] = {};
  GateLog(const char* t, const char* const* k, int n) : test(t), known(k), nknown(n) {}
  // one gate: ok, its key, and the line to print when it fails
  void gate(bool ok, const char* key, const char* detail) {
    ++total;
    int k = -1;
    for (int i = 0; i < nknown; ++i)
      if (!strcmp(known[i], key) && !hit[i]) {
        k = i;
        break;
      }
    if (k >= 0) hit[k] = true;
    if (ok && k >= 0) ++stale, printf("%s: STALE known-failing gate now passes (take it off the list): %s\n", test, key);
    else if (!ok && k >= 0) ++known_fail, printf("%s: KNOWN %s\n", test, detail);
    else if (!ok) ++fail, printf("%s: FAIL %s\n", test, detail);
  }
  int finish() {
    printf("%s: %d gates, %d failing, %d known-failing (KNOWN=1 counts those too), %d stale\n", test, total, fail, known_fail, stale);
    const int bad = fail + stale + (strict ? known_fail : 0);
    printf(bad ? "%s: %d gates failed\n" : "%s: ok\n", test, bad);
    return bad ? 1 : 0;
  }
};
