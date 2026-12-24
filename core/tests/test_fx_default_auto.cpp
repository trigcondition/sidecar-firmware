// core/tests/test_fx_default_auto.cpp - rc2 review LOW: a default change that makes a project follow while its FX ask is
// only "auto" (a file without an FXOFFLOAD line, the built-in default, a Rytm that cannot take FX yet: no notice shown)
// answers the ask too, and the answer is written into the project's file (scmode.cpp set_default).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "fmt/fmt.h"
#include "mod/fx_switch.h"
#include "mod/mod.h"
#include "mod/rytm_fxrep.h"
#include "mod/scmode.h"
#include "msamp/cardq.h"
#include "seq/seq.h"
#include "bundle/rename.h"
#include "store/store.h"

using namespace core;

static std::string g_card;
static uint64_t g_us = 1000000;
static void at(uint64_t us) { g_us = us, host_fake_time(true, g_us); }
static std::string rd(const std::string& p) {
  std::string s;
  FILE* f = fopen((g_card + p).c_str(), "rb");
  if (!f) return "<none>";
  char b[1024];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
static void wr(const std::string& p, const std::string& s) {
  CHECK(system(("mkdir -p \"$(dirname '" + g_card + p + "')\"").c_str()) == 0);
  FILE* f = fopen((g_card + p).c_str(), "wb");
  CHECK(f);
  fwrite(s.data(), 1, s.size(), f);
  fclose(f);
}
static void card_core_turn() {
  host_card_core(0);
  while (cardq::service()) {
  }
  host_card_core(3);
}
static void flush() {
  at(g_us + 1100000);
  for (int i = 0; i < 64; ++i) idle_save(), card_core_turn();
  for (int i = 0; i < 4000 && fmt::post_busy(); ++i) idle_save(), card_core_turn();
  CHECK(!fmt::post_busy());
}
static void rx(std::vector<uint8_t> body) {
  std::vector<uint8_t> f = {0xF0, 0x7D, 0x52, 0x54};
  f.insert(f.end(), body.begin(), body.end());
  f.push_back(0xF7);
  engine_sysex(f.data(), (int)f.size());
}
static void to_project(const char* name) {
  std::vector<uint8_t> m = {0x10};
  for (const char* c = name; *c; ++c) m.push_back((uint8_t)*c);
  rx(m);
  for (int i = 0; i < 400 && strcmp(core::project, name); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(false);
    at(g_us + 20000), idle_save(), card_core_turn();
  }
  for (int i = 0; i < 100000 && project_loading(); ++i) idle_save(), card_core_turn();
  CHECK(!project_loading() && !strcmp(core::project, name));
}
static void transport(int s) { rx({0x2D, 1, seq::kTransport, (uint8_t)s, 0, 0, 0, 0}); }
// the Rytm's hello: caps3 24 = the FX report and the gate (it can take FX OFFLOAD); 8 = the report only
static void hello(int caps3) { rx({0x35, 1, 0, 40, 123, 63, 2, (uint8_t)caps3}); }   // (caps without bit 2: no project slots)


int main() {
  char tmpl[] = "/tmp/core_fxdefault_auto_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  cardq::set_worker(true);
  mod::reset();
  scmode::load_default();   // no /.rytm/offload.txt: the built-in default

  hello(8);   // the FX report but no gate: the Rytm cannot take FX OFFLOAD yet
  CHECK(mod::fx_switch_refusal() != nullptr);
  wr("/.rytm/mode/ZA.txt", "#sidecar mode 2\nSAMPLES 1\nTRACKS 0x000\n");   // saved before an answer: no FXOFFLOAD line
  to_project("ZA");
  CHECK(scmode::bits() == scmode::kSamples && !scmode::notice());   // (auto, no notice: the Rytm cannot)
  char o[300];
  CHECK(scmode::command("scmode=default:samples", o, sizeof o) && scmode::bits() == scmode::kSamples);
  flush();
  CHECK(rd("/.rytm/mode/ZA.txt") == "#sidecar mode 2\nSAMPLES 1\nFXOFFLOAD 0\nTRACKS 0x000\n");
  to_project("ZB");
  to_project("ZA");
  CHECK(scmode::bits() == scmode::kSamples && !scmode::notice());
  printf("fx_default_auto: a default change answers an auto ask and the file says so\n");
  return 0;
}
