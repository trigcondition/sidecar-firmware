// core/tests/test_scmode.cpp - the project's two offload switches (core/mod/scmode.h): SAMPLE OFFLOAD, FX OFFLOAD and the
// excluded tracks, saved with the project (/.rytm/mode/K.txt, version 2: SAMPLES, FXOFFLOAD, TRACKS), the global default for
// a project without the file (/.rytm/offload.txt, both off), followed by the Rytm's ask (rytm_cp.h): off in a project
// without the file, back when the project comes back, a newer file or one with a line this build does not read is taken as
// far as it reads and never written, FX OFFLOAD refused while the transport plays, the extra features offered only when
// both are on and the Rytm confirmed.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <unistd.h>   // mkdtemp

#include "check.h"
#include "core.h"
#include "fmt/fmt.h"
#include "mod/mod.h"
#include "mod/rytm_cp.h"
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
static void run_ms(int ms) {
  for (int i = 0; i < ms * 4; ++i) at(g_us + 250), mod::tick(now_us());
}
static std::string cmd(const char* c) {
  char o[300];
  CHECK(scmode::command(c, o, sizeof o));
  return o;
}
static std::string rd(const std::string& p) {
  std::string s;
  FILE* f = fopen((g_card + p).c_str(), "rb");
  if (!f) return "<none>";
  char b[1024];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
  fclose(f);
  return s;
}
static std::string tree() {   // every file under the card, sorted (to see that nothing was written)
  std::string out;
  FILE* f = popen(("cd '" + g_card + "' && find . -type f | sort").c_str(), "r");
  CHECK(f);
  char b[512];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) out.append(b, n);
  pclose(f);
  return out;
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
static void to_project(const char* name) {
  uint8_t m[40] = {0xF0, 0x7D, 0x52, 0x54, 0x10};
  int k = 5;
  for (const char* c = name; *c; ++c) m[k++] = (uint8_t)*c;
  m[k++] = 0xF7;
  engine_sysex(m, k);
  for (int i = 0; i < 400 && strcmp(core::project, name); ++i) {
    if (rename::state() == rename::kAsk) rename::answer(false);
    at(g_us + 20000), idle_save(), card_core_turn();
  }
  for (int i = 0; i < 100000 && project_loading(); ++i) idle_save(), card_core_turn();
  CHECK(!project_loading() && !strcmp(core::project, name));
}

static void transport(int s) {   // 2D 01 01 <state> <frame>: the Rytm's transport report
  const uint8_t m[] = {0xF0, 0x7D, 0x52, 0x54, 0x2D, 1, seq::kTransport, (uint8_t)s, 0, 0, 0, 0, 0xF7};
  engine_sysex(m, (int)sizeof m);
}

int main() {
  char tmpl[] = "/tmp/core_scmode_XXXXXX";
  CHECK(mkdtemp(tmpl));
  g_card = tmpl;
  CHECK(system(("mkdir -p '" + g_card + "/Samples'").c_str()) == 0);
  host_set_card(tmpl);
  host_fake_time(true, g_us);
  CHECK(engine_begin());
  cardq::set_worker(true);
  mod::reset();

  // FX OFFLOAD is the Pi's own wish, not an ask on op 62 (X4.4): no wish from boot until a switch or a project load speaks (the
  // default's bit is never the wish before the project in force has loaded), and cp_want() carries the sample bit only
  CHECK(mod::fxr_wanted() == -1);
  scmode::load_default();
  CHECK(mod::fxr_wanted() == -1);

  // before the first project report there is no name: a switch works in memory and is never written (no /.rytm/mode/.txt)
  // (any write at all counts, not one path: with no name the path would be stack garbage: the card tree must stay as it was, and
  // nothing may be left in the card queue)
  const std::string tree_before = tree();
  CHECK(scmode::set(3) && scmode::bits() == 3 && scmode::set_excl(1));
  CHECK(mod::fxr_wanted() == mod::kFxOn && mod::cp_want() == 1);
  flush();
  CHECK(rd("/.rytm/mode/.txt") == "<none>");
  CHECK(scmode::set(0) && scmode::set_excl(0));
  CHECK(mod::fxr_wanted() == mod::kFxOff && mod::cp_want() == 0);
  flush();
  CHECK(rd("/.rytm/mode/.txt") == "<none>");
  CHECK(tree() == tree_before && !fmt::post_busy());
  {   // the unguarded code names the file "" (name_of clears it) and puts the text in the store under that name
    const uint8_t* d;
    uint32_t n;
    CHECK(store::get("", &d, &n) == store::kUnknown);
  }

  // the registry knows both files
  const fmt::Format* f = fmt::find("mode");
  CHECK(f && f->cls == fmt::kProject && f->current == 2 && f->oldest == 1 && f->native == 1);   // v1 (the experiment's) reads as it is
  char p[96];
  CHECK(!strcmp(fmt::path("mode", "LIVE", -1, p, sizeof p), "/.rytm/mode/LIVE.txt"));
  const fmt::Format* g = fmt::find("offload");
  CHECK(g && g->cls == fmt::kSetting && !strcmp(fmt::path("offload", "", -1, p, sizeof p), "/.rytm/offload.txt"));

  // a project without the file: both off (the default's default), nothing asked of the Rytm, nothing written
  to_project("MA");
  CHECK(scmode::bits() == 0 && scmode::excl() == 0 && mod::cp_want() == 0 && !scmode::extras());
  CHECK(scmode::def_bits() == 0);
  flush();
  CHECK(rd("/.rytm/mode/MA.txt") == "<none>" && rd("/.rytm/offload.txt") == "<none>");

  // on: saved with the project, the Rytm's ask follows
  CHECK(cmd("scmode=on").find("scmode: sample offload on, fx offload on") == 0);
  CHECK(scmode::bits() == 3 && mod::cp_want() == 1 && mod::fxr_wanted() == mod::kFxOn);   // (no 62 for the FX bit)
  flush();
  CHECK(rd("/.rytm/mode/MA.txt") == "#sidecar mode 2\nSAMPLES 1\nFXOFFLOAD 1\nTRACKS 0x000\n");

  // the extras (X5): only with FX OFFLOAD on and the Rytm closed for it (mod::fx_room); no Rytm here answers, so never
  CHECK(!scmode::extras());
  mod::cp_hello(true, 0);
  run_ms(10);
  CHECK(mod::cp_state() == mod::kCpNeedsBuild && !scmode::extras());
  mod::cp_hello(true, 3);
  run_ms(10);
  mod::cp_ack(0);
  CHECK(mod::cp_on() == 1 && !scmode::extras());   // (the sample bit confirmed; the FX bit is confirmed by a Rytm closed for it, not by op 62)

  // another project: its own switches (none: off); back: on again
  to_project("MB");
  CHECK(scmode::bits() == 0 && mod::cp_want() == 0 && !scmode::extras() && mod::fxr_wanted() == mod::kFxOff);   // (the project's file: fx off)
  CHECK(cmd("scmode=samples").find("scmode: sample offload on, fx offload off") == 0);
  CHECK(scmode::bits() == 1 && mod::cp_want() == 1);
  flush();
  // (0.6.1 F1/F12: a sample switch is no FX answer: the built-in default's FX stays unanswered, no FXOFFLOAD line)
  CHECK(rd("/.rytm/mode/MB.txt") == "#sidecar mode 2\nSAMPLES 1\nTRACKS 0x000\n");
  to_project("MA");
  CHECK(scmode::bits() == 3 && mod::cp_want() == 1 && mod::fxr_wanted() == mod::kFxOn);   // the project's bit is the wish
  to_project("MB");
  CHECK(scmode::bits() == 1 && mod::cp_want() == 1 && mod::fxr_wanted() == mod::kFxOff);

  // off is written too (a file that says off, not a missing one; FX still unanswered: no line for it)
  CHECK(cmd("scmode=off").find("scmode: sample offload off, fx offload off") == 0);
  flush();
  CHECK(rd("/.rytm/mode/MB.txt") == "#sidecar mode 2\nSAMPLES 0\nTRACKS 0x000\n" && mod::cp_want() == 0);
  CHECK(cmd("scmode=fx").find("sample offload off, fx offload on") != std::string::npos && scmode::bits() == 2);
  CHECK(cmd("scmode=loud").find("cannot") != std::string::npos && scmode::bits() == 2);
  CHECK(cmd("scmode").find("sample offload off, fx offload on") != std::string::npos);

  // the excluded tracks: saved, sent with the ask, 12 bits only
  CHECK(cmd("scmode=tracks:0x0A5").find("tracks 0x0A5") != std::string::npos && scmode::excl() == 0x0A5 && mod::cp_excl() == 0x0A5);
  CHECK(cmd("scmode=tracks:0x1000").find("cannot") != std::string::npos && scmode::excl() == 0x0A5);
  CHECK(cmd("scmode=tracks:zz").find("cannot") != std::string::npos && scmode::excl() == 0x0A5);
  flush();
  CHECK(rd("/.rytm/mode/MB.txt") == "#sidecar mode 2\nSAMPLES 0\nFXOFFLOAD 1\nTRACKS 0x0A5\n");
  to_project("MA");
  CHECK(scmode::excl() == 0 && mod::cp_excl() == 0);
  to_project("MB");
  CHECK(scmode::bits() == 2 && scmode::excl() == 0x0A5);

  // FX OFFLOAD is switched at a project load or while the transport is stopped, never while it plays; the sample part may
  transport(seq::kPlay);
  CHECK(seq::transport_now() == seq::kPlay);
  CHECK(cmd("scmode=samples").find("FX OFFLOAD: STOP FIRST") != std::string::npos && scmode::bits() == 2);   // fx 1 -> 0
  CHECK(cmd("scmode=off").find("FX OFFLOAD: STOP FIRST") != std::string::npos && scmode::bits() == 2 && mod::cp_want() == 0 && mod::fxr_wanted() == mod::kFxOn);
  CHECK(cmd("scmode=on").find("STOP FIRST") == std::string::npos && scmode::bits() == 3);   // only the samples change
  CHECK(cmd("scmode=fx").find("STOP FIRST") == std::string::npos && scmode::bits() == 2);
  CHECK(cmd("scmode=fx").find("STOP FIRST") == std::string::npos && scmode::bits() == 2);   // no change at all
  transport(seq::kStop);
  CHECK(seq::transport_now() == seq::kStop);
  CHECK(cmd("scmode=off").find("STOP FIRST") == std::string::npos && scmode::bits() == 0);
  CHECK(cmd("scmode=fx").find("STOP FIRST") == std::string::npos && scmode::bits() == 2);
  CHECK(cmd("scmode=sample:off").find("cannot") != std::string::npos);   // (not a form)
  transport(seq::kPlay);
  to_project("MA");   // a project load applies the file's fx bit while playing
  CHECK(scmode::bits() == 3);
  to_project("MB");
  CHECK(scmode::bits() == 2);
  transport(seq::kStop);

  // an older (experiment) file: SAMPLER / SENDFX read as the two switches, written back as version 2 only after a change
  wr("/.rytm/mode/MO.txt", "#sidecar mode 1\nSAMPLER 1\nSENDFX 0\n");
  to_project("MO");
  CHECK(scmode::bits() == 1 && !scmode::locked());
  flush();
  CHECK(rd("/.rytm/mode/MO.txt") == "#sidecar mode 1\nSAMPLER 1\nSENDFX 0\n");
  CHECK(cmd("scmode=on").find("scmode: sample offload on, fx offload on") == 0);
  flush();
  CHECK(rd("/.rytm/mode/MO.txt") == "#sidecar mode 2\nSAMPLES 1\nFXOFFLOAD 1\nTRACKS 0x000\n");

  // the version lock: a newer file, or one with a line this build does not read, is taken as far as it reads and never written
  const std::string newer = "#sidecar mode 3\nSAMPLES 1\nFXOFFLOAD 1\nTRACKS 0x001\nEXTRA 5\n";
  wr("/.rytm/mode/MC.txt", newer);
  to_project("MC");
  CHECK(scmode::bits() == 3 && scmode::excl() == 1 && scmode::locked() && mod::cp_want() == 1);
  CHECK(cmd("scmode=off").find("LOCKED") != std::string::npos);
  flush();
  CHECK(rd("/.rytm/mode/MC.txt") == newer);
  const std::string odd = "#sidecar mode 2\nSAMPLES 1\nFXOFFLOAD 0\nTRACKS 0x000\nLOOK 1\n";   // version 2 with a line it does not know
  wr("/.rytm/mode/MD.txt", odd);
  to_project("MD");
  CHECK(scmode::bits() == 1 && scmode::locked());
  CHECK(cmd("scmode=on").find("LOCKED") != std::string::npos);
  flush();
  CHECK(rd("/.rytm/mode/MD.txt") == odd);
  wr("/.rytm/mode/ME.txt", "#sidecar mode 2\nSAMPLES 1\nTRACKS 0x1FFF\n");   // a mask over 12 bits: not read, locked
  to_project("ME");
  CHECK(scmode::locked() && scmode::excl() == 0);

  // the global default: both off; a project without a file takes it, one with a file keeps its own
  to_project("MF");
  CHECK(scmode::bits() == 0);
  CHECK(cmd("scmode=default:samples").find("default: sample offload on, fx offload off") != std::string::npos);
  CHECK(scmode::def_bits() == 1 && scmode::bits() == 1 && mod::cp_want() == 1);   // MF has no file: it follows
  flush();
  CHECK(rd("/.rytm/offload.txt") == "format=offload/1\nsamples=1\nfx=0\n" && rd("/.rytm/mode/MF.txt") == "<none>");
  to_project("MG");   // no file: the default
  CHECK(scmode::bits() == 1 && mod::cp_want() == 1);
  flush();
  CHECK(rd("/.rytm/mode/MG.txt") == "<none>");   // taking the default writes nothing
  to_project("MB");   // has a file (fx only): the default does not touch it
  CHECK(scmode::bits() == 2);
  CHECK(cmd("scmode=default:fx").find("default: sample offload off, fx offload on") != std::string::npos && scmode::def_bits() == 2);
  CHECK(scmode::bits() == 2);
  to_project("MG");   // no file: it follows the default, and the default's fx bit moves only while stopped
  CHECK(scmode::bits() == 2);
  transport(seq::kPlay);
  CHECK(cmd("scmode=default:samples").find("FX OFFLOAD: STOP FIRST") != std::string::npos && scmode::def_bits() == 2 && scmode::bits() == 2);
  CHECK(cmd("scmode=default:off").find("FX OFFLOAD: STOP FIRST") != std::string::npos && scmode::def_bits() == 2);
  CHECK(cmd("scmode=default:on").find("STOP FIRST") == std::string::npos && scmode::def_bits() == 3 && scmode::bits() == 3);
  CHECK(cmd("scmode=default:fx").find("STOP FIRST") == std::string::npos && scmode::def_bits() == 2 && scmode::bits() == 2);
  transport(seq::kStop);
  CHECK(cmd("scmode=default:off").find("default: sample offload off, fx offload off") != std::string::npos && scmode::def_bits() == 0 &&
        scmode::bits() == 0);
  CHECK(cmd("scmode=default:loud").find("cannot") != std::string::npos);
  flush();
  // the default is read back at the next boot (a reset of the state, the file kept), with a newer file's extra lines kept
  wr("/.rytm/offload.txt", "format=offload/1\nsamples=1\nfx=1\nfuture=7\n");
  scmode::load_default();
  CHECK(scmode::def_bits() == 3);
  CHECK(cmd("scmode=default:samples").find("default: sample offload on, fx offload off") != std::string::npos);
  flush();
  CHECK(rd("/.rytm/offload.txt") == "format=offload/1\nsamples=1\nfx=0\nfuture=7\n");

  // fxOk: false while the transport plays (the web card disables its FX boxes), true stopped
  char fj[400];
  CHECK(scmode::json(fj, sizeof fj) > 0 && strstr(fj, "\"fxOk\":true"));
  transport(seq::kPlay);
  CHECK(scmode::json(fj, sizeof fj) > 0 && strstr(fj, "\"fxOk\":false"));
  transport(seq::kPause);   // PAUSE counts as playing (x4-plan 2.4, decided 2026-12-09: the Rytm refuses the FX switch while paused)
  CHECK(scmode::json(fj, sizeof fj) > 0 && strstr(fj, "\"fxOk\":false"));
  CHECK(cmd("scmode=on").find("FX OFFLOAD: STOP FIRST") != std::string::npos);   // (paused: refused as when playing)
  transport(seq::kStop);

  // the JSON /status carries
  char js[400];
  to_project("MA");
  CHECK(scmode::json(js, sizeof js) > 0 && strstr(js, "\"samples\":true") && strstr(js, "\"fx\":true") && strstr(js, "\"tracks\":0") &&
        strstr(js, "\"default\":{\"samples\":true,\"fx\":false,\"explicit\":true}") && strstr(js, "\"notice\":false") && strstr(js, "\"locked\":false") && strstr(js, "\"rytm\":{"));

  // a project change in progress: the old project's switches are not the new one's
  scmode::want_files();
  CHECK(scmode::changing());
  scmode::load();
  CHECK(!scmode::changing());

  // a console command is the module's only: other texts are not its
  char o[40];
  CHECK(!scmode::command("scene", o, sizeof o) && !scmode::command("scmodes", o, sizeof o));
  printf("scmode: the project's two switches and tracks are saved with it, the default fills in, the Rytm's ask follows, a newer file is kept\n");
  return 0;
}
