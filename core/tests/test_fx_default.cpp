// core/tests/test_fx_default.cpp - 0.6.1 (owner 2026-12-19): FX OFFLOAD on by default (core/mod/scmode.h). A project
// with no mode file opens with FX OFFLOAD on when the Rytm says it can take it (mod::fx_switch_refusal() none: its hello's
// gate bit, the Pi's stock pair, its usb mode), else as before (off). A project whose file says FXOFFLOAD 0 keeps stock FX
// and is not asked; an explicit global default (/.rytm/offload.txt) still wins. A project that got FX OFFLOAD through the
// built-in default asks once (the PROJECT page opens with the notice): YES keeps it, NO switches the project to stock FX
// (only while stopped, as every FX OFFLOAD change); either answer is saved into the project's file, so it never asks again.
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
#include "ui/extra.h"
#include "ui/remote.h"
#include "ui/ui.h"

using namespace core;
namespace ui = core::ui;

static std::string g_card;
static uint64_t g_us = 1000000;
static std::vector<std::vector<uint8_t>> g_tx;
static void out(const uint8_t* m, int n) { g_tx.emplace_back(m, m + n); }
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

static const ui::ExtraPage* g_page = nullptr;
static ui::Canvas g_c;
static std::string screen() {
  g_page->draw(g_c, 13, 14, 1000);
  std::string s;
  for (int i = 0; i < ui::kTextSlots; ++i)
    if (g_c.txt[i].s[0]) s += std::string(g_c.txt[i].s) + "\n";
  return s;
}
static bool has(const std::string& s, const char* t) {
  if (s.find(t) != std::string::npos) return true;
  fprintf(stderr, "screen without \"%s\":\n%s\n", t, s.c_str());
  return false;
}
static bool opened_page() {   // a 3A 0 1 (the host opens the page) went to the Rytm since the last clear
  for (auto& m : g_tx)
    if (m.size() >= 8 && m[4] == 0x3A && m[6] == 0 && m[7] == 1) return true;
  return false;
}
static void ui_tick() { ui::remote_tick(now_ms()); }

int main() {
  char tmpl[] = "/tmp/core_fxdefault_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  hooks.to_rytm = ::out;
  cardq::set_worker(true);
  mod::reset();
  ui::project_page_reset();
  for (int k = 0; k < ui::extra_pages(); ++k)
    if (!strcmp(ui::extra_page(k).title, "PROJECT")) g_page = &ui::extra_page(k);
  CHECK(g_page);
  scmode::load_default();   // no /.rytm/offload.txt: the built-in default

  // a Rytm without the capability (the FX report, no gate): a project without a file stays as before (off), no notice
  hello(8);
  CHECK(mod::fx_switch_refusal() != nullptr);
  to_project("NA");
  CHECK(scmode::bits() == 0 && !scmode::notice());
  flush();
  CHECK(rd("/.rytm/mode/NA.txt") == "<none>");

  // a Rytm that can take it: an unset project opens with FX OFFLOAD on and the notice; nothing written until answered
  hello(24);
  CHECK(mod::fx_switch_refusal() == nullptr);
  to_project("NB");
  CHECK(scmode::bits() == scmode::kFx && scmode::notice() && mod::fxr_wanted() == mod::kFxOn);
  // the remote UI opens the PROJECT page for it, once
  g_tx.clear();
  ui_tick();
  CHECK(opened_page());
  g_tx.clear();
  ui_tick();
  CHECK(!opened_page());
  CHECK(g_page->shown());
  std::string s = screen();
  CHECK(has(s, "FX ENGINE: SIDECAR") && has(s, "THE SIDECAR PLAYS THE") && has(s, "NO: THE RYTM PLAYS THEM,") &&
        has(s, "LFO 2 IS OFF THEN") && has(s, "YES: KEEP  NO: RYTM"));   // UX phase 1 item 1: ui/fx_words.h (LFO 2 runs only while FX OFFLOAD closes the Rytm's gate: 0026 HELLO-OPS)
  CHECK(s.find("LFO 2 ON") == std::string::npos);   // the kit has no LFO 2 row on: no line for it
  // rows on in the loaded kit: the notice names their tracks (they run from now on), within the line's 25 characters
  char l2o[256];
  rx({0x3B, 1, 0});   // (the Rytm names its kit, kit 1: 0.6.1 takes no LFO 2 edit while the kit is unknown)
  CHECK(mod::command("lf2=T1:dst:37", l2o, sizeof l2o) && mod::command("lf2=T3:dst:37", l2o, sizeof l2o) && mod::command("lf2=FX:dst:36", l2o, sizeof l2o));
  s = screen();
  CHECK(has(s, "LFO 2 ON: T1 T3 FX\n") && has(s, "LFO 2 IS OFF THEN"));
  CHECK(mod::command("lf2=T1:off", l2o, sizeof l2o) && mod::command("lf2=T3:off", l2o, sizeof l2o) && mod::command("lf2=FX:off", l2o, sizeof l2o));
  CHECK(screen().find("LFO 2 ON") == std::string::npos);
  flush();
  CHECK(rd("/.rytm/mode/NB.txt") == "<none>");   // (not answered yet: nothing saved)

  // NO while the transport plays: refused (FX OFFLOAD changes only stopped), the notice stays
  transport(seq::kPlay);
  g_page->key(0x45);
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());
  CHECK(has(screen(), "FX ENGINE: STOP FIRST"));
  transport(seq::kStop);

  // answer stock: the file says FXOFFLOAD 0, the extras off, no notice again
  g_page->key(0x45);
  CHECK(scmode::bits() == 0 && !scmode::notice() && !scmode::extras() && mod::fxr_wanted() == mod::kFxOff);
  CHECK(has(screen(), "FX ENGINE: RYTM SAVED") && has(screen(), "FX ENGINE: RYTM"));   // (the offload view, its note)
  flush();
  CHECK(rd("/.rytm/mode/NB.txt") == "#sidecar mode 2\nSAMPLES 0\nFXOFFLOAD 0\nTRACKS 0x000\n");
  to_project("NA");
  to_project("NB");   // back: its file, stock FX, no notice
  CHECK(scmode::bits() == 0 && !scmode::notice());

  // another unset project, answered keep: the file says FXOFFLOAD 1, no notice again
  to_project("NC");
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());
  g_page->key(0x44);
  CHECK(scmode::bits() == scmode::kFx && !scmode::notice());
  CHECK(has(screen(), "FX ENGINE: SIDECAR KEPT"));
  flush();
  CHECK(rd("/.rytm/mode/NC.txt") == "#sidecar mode 2\nSAMPLES 0\nFXOFFLOAD 1\nTRACKS 0x000\n");
  to_project("NB");
  to_project("NC");
  CHECK(scmode::bits() == scmode::kFx && !scmode::notice());

  // a project whose file says FXOFFLOAD 0: stock FX, no notice
  wr("/.rytm/mode/ND.txt", "#sidecar mode 2\nSAMPLES 0\nFXOFFLOAD 0\nTRACKS 0x000\n");
  to_project("ND");
  CHECK(scmode::bits() == 0 && !scmode::notice());

  // an FX switch on the page (T2 on OFFLOAD) or the console answers it too: saved, no notice
  to_project("NE");
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());
  CHECK(scmode::set(0) && !scmode::notice());
  flush();
  CHECK(rd("/.rytm/mode/NE.txt") == "#sidecar mode 2\nSAMPLES 0\nFXOFFLOAD 0\nTRACKS 0x000\n");

  // F12 (review 2026-12-19): a SAMPLE OFFLOAD switch is no answer: the notice stays; the file saves the samples, not FX
  to_project("NS");
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());
  CHECK(scmode::set(scmode::kFx | scmode::kSamples) && scmode::notice());
  flush();
  CHECK(rd("/.rytm/mode/NS.txt") == "#sidecar mode 2\nSAMPLES 1\nTRACKS 0x000\n");
  to_project("NA");
  to_project("NS");   // back: its samples, FX OFFLOAD from the built-in default again, still asking
  CHECK(scmode::bits() == (scmode::kFx | scmode::kSamples) && scmode::notice());

  // F1: a TRACKS edit before the answer saves the tracks, never FXOFFLOAD: after a project switch (or a reboot) it asks again
  to_project("NT");
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());
  char o1[300];
  CHECK(scmode::command("scmode=tracks:0x001", o1, sizeof o1) && scmode::notice());
  flush();
  CHECK(rd("/.rytm/mode/NT.txt") == "#sidecar mode 2\nSAMPLES 0\nTRACKS 0x001\n");
  to_project("NA");
  to_project("NT");
  CHECK(scmode::bits() == scmode::kFx && scmode::excl() == 1 && scmode::notice());
  // ... answered now: the file gets its FXOFFLOAD line, the tracks kept
  g_page->key(0x44);
  flush();
  CHECK(rd("/.rytm/mode/NT.txt") == "#sidecar mode 2\nSAMPLES 0\nFXOFFLOAD 1\nTRACKS 0x001\n");
  to_project("NA");
  to_project("NT");
  CHECK(scmode::bits() == scmode::kFx && !scmode::notice());
  // ... a reboot (the module read again with no answer saved) asks again too
  to_project("NU");
  CHECK(scmode::command("scmode=tracks:0x002", o1, sizeof o1));
  flush();
  scmode::load_default(), scmode::load();
  CHECK(scmode::bits() == scmode::kFx && scmode::excl() == 2 && scmode::notice());

  // F4: no notice while a project change fills (the header names the new project): YES then answers nothing; the new
  // project's own notice comes once its file is loaded
  to_project("NV");
  CHECK(scmode::notice());
  rx({0x10, 'N', 'W'});
  for (int i = 0; i < 4000 && !scmode::changing() && strcmp(core::project, "NW"); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(false);
    at(g_us + 1000), idle_save(), card_core_turn();
  }
  CHECK(scmode::changing() && !scmode::notice() && screen().find("THE SIDECAR PLAYS THE") == std::string::npos);
  CHECK(!scmode::notice_answer(true));   // (refused while it fills)
  g_page->key(0x44);
  CHECK(scmode::changing());
  for (int i = 0; i < 100000 && (project_loading() || strcmp(core::project, "NW")); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(false);
    at(g_us + 1000), idle_save(), card_core_turn();
  }
  CHECK(!scmode::changing() && !strcmp(core::project, "NW") && scmode::notice());
  flush();
  CHECK(rd("/.rytm/mode/NV.txt") == "<none>" && rd("/.rytm/mode/NW.txt") == "<none>");

  // F2: /status says the default in force (the built-in: FX OFFLOAD where the Rytm can) and the notice; a web change of the
  // sample default saves what its boxes show (fx kept on), so an unset project still gets FX OFFLOAD
  char js[640];
  CHECK(scmode::json(js, sizeof js) > 0 && strstr(js, "\"default\":{\"samples\":false,\"fx\":true,\"explicit\":false}") &&
        strstr(js, "\"notice\":true"));

  // the hello comes after the project's load (stopped): the default is taken then, with the notice
  hello(8);
  to_project("NF");
  CHECK(scmode::bits() == 0 && !scmode::notice());
  hello(24);
  flush();   // (the idle step looks again)
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());
  // ... but never while the transport plays
  hello(8);
  to_project("NG");
  transport(seq::kPlay);
  hello(24);
  flush();
  CHECK(scmode::bits() == 0 && !scmode::notice());
  transport(seq::kStop);
  flush();
  CHECK(scmode::bits() == scmode::kFx && scmode::notice());

  // a default change that makes a notice-pending project follow answers the notice, and the answer is written (rc2 review LOW):
  // the file gets its FXOFFLOAD line, not a silent loss of the ask
  to_project("NY");
  CHECK(scmode::notice());
  CHECK(scmode::set(scmode::kFx | scmode::kSamples) && scmode::notice());   // (a file now: SAMPLES 1, FX still unanswered)
  flush();
  CHECK(rd("/.rytm/mode/NY.txt") == "#sidecar mode 2\nSAMPLES 1\nTRACKS 0x000\n");
  char od[300];
  CHECK(scmode::command("scmode=default:samples", od, sizeof od) && !scmode::notice() && scmode::bits() == scmode::kSamples);
  flush();
  CHECK(rd("/.rytm/mode/NY.txt") == "#sidecar mode 2\nSAMPLES 1\nFXOFFLOAD 0\nTRACKS 0x000\n");
  to_project("NA");
  to_project("NY");
  CHECK(scmode::bits() == scmode::kSamples && !scmode::notice());

  // an explicit global default wins: offload.txt fx=0 -> an unset project stays stock, no notice; fx=1 -> on, no notice
  wr("/.rytm/offload.txt", "format=offload/1\nsamples=0\nfx=0\n");
  scmode::load_default();
  to_project("NH");
  CHECK(scmode::bits() == 0 && !scmode::notice());
  wr("/.rytm/offload.txt", "format=offload/1\nsamples=0\nfx=1\n");
  scmode::load_default();
  to_project("NI");
  CHECK(scmode::bits() == scmode::kFx && !scmode::notice());
  // and the console's default:... is explicit too
  char o[640];
  CHECK(scmode::command("scmode=default:off", o, sizeof o));
  to_project("NJ");
  CHECK(scmode::bits() == 0 && !scmode::notice());

  CHECK(scmode::json(o, sizeof o) > 0 && strstr(o, "\"default\":{\"samples\":false,\"fx\":false,\"explicit\":true}") &&
        strstr(o, "\"notice\":false"));
  CHECK(scmode::command("scmode=default:on", o, sizeof o));   // (the web's sample box ticked while the fx box shows on)
  to_project("NX");
  CHECK(scmode::bits() == (scmode::kFx | scmode::kSamples) && !scmode::notice());

  printf("fx_default: FX OFFLOAD on by default where the Rytm can take it, the notice once, its answer saved\n");
  return 0;
}
