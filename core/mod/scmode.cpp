// core/mod/scmode.cpp - see scmode.h. Control side only, cold.
#include "mod/scmode.h"

#include <string.h>

#include "core.h"
#include "fmt/fmt.h"
#include "mod/fx_switch.h"
#include "mod/rytm_cp.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_store.h"
#include "platform.h"
#include "pool/pool.h"
#include "seq/seq.h"   // edit_refused
#include "seq/seq.h"
#include "store/store.h"

namespace core {
namespace scmode {

namespace {

constexpr int kVersion = 2;               // the file's version: SAMPLES, FXOFFLOAD, TRACKS (1: the experiment's SAMPLER, SENDFX)
constexpr int kTrackMask = 0xFFF;
const char kDefFile[] = "/.rytm/offload.txt";

uint8_t g_bits = 0, g_def = 0;
uint16_t g_excl = 0;
bool g_locked = false, g_dirty = false, g_said = false, g_pending = false;   // g_pending: a project change is filling
bool g_loaded = false;                    // load() ran (a project's switches, or the boot's first fill): UX phase 1 item 1b
bool g_has_file = false;                  // the project's own file (read, or written by a change): else the default's bits
bool g_def_dirty = false;
bool g_def_explicit = false;              // the default is /.rytm/offload.txt's (or the console's): else the built-in one
bool g_auto = false;                      // the project's FX is unanswered (no file, or a file without FXOFFLOAD) and the
                                          // built-in default applies: FX OFFLOAD wanted
bool g_notice = false;                    // its FX OFFLOAD came from the built-in default, not answered yet
uint32_t g_notice_asks = 0;
uint32_t g_dirty_ms = 0;
char g_proj[24] = "";                     // the project the bits are of
fmt::KvKeep g_keep;                       // the default file's lines a newer build wrote (kept, class S)

CORE_COLD void name_of(const char* proj, char* fn, int cap) {
  if (cap > 0) fn[0] = 0;   // fmt::path leaves it untouched without a name
  fmt::path("mode", proj, -1, fn, cap);
}
// op 62 carries the sample part and the kept tracks only: FX OFFLOAD is the Pi's own wish on 6D (x4-plan 2.4, X4.4), driven below
CORE_COLD void apply() { mod::cp_set(g_bits & kSamples, g_excl); }
CORE_COLD void drive_fx() { mod::fxr_set_wish(g_bits & kFx ? mod::kFxOn : mod::kFxOff); }
CORE_COLD bool playing() {
#if CORE_POLY
  return seq::transport_now() != seq::kStop;   // paused counts as playing: the Rytm refuses the FX switch then too
#else
  return false;
#endif
}
// FX OFFLOAD moves only at a project load or while the transport is stopped (owner 2026-12-02)
CORE_COLD bool fx_ok(int now, int to) { return !((now ^ to) & kFx) || !playing(); }
// 0.6.1 (owner 2026-12-19): the built-in default's FX OFFLOAD for a project without a file, where the Rytm can take it
// (its hello's gate, the Pi's stock pair and usb mode: fx_switch_refusal), at the project's load or later while stopped
CORE_COLD void take_builtin(bool at_load) {
  if (!g_auto || g_locked || g_pending || (g_bits & kFx)) return;
  if (mod::fx_switch_refusal() || (!at_load && playing())) return;
  g_bits |= kFx, g_auto = false, g_notice = true, ++g_notice_asks;
  if (!at_load) apply(), drive_fx();
}
CORE_COLD const char* mode_word(int b) { return b == 0 ? "off" : b == kSamples ? "samples" : b == kFx ? "fx" : "on"; }
// "0x0A5" or decimal, 0..0xFFF, nothing after it
CORE_COLD bool parse_mask(const char* s, int* out) {
  int v = 0, base = 10;
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) base = 16, s += 2;
  if (!*s) return false;
  for (; *s; ++s) {
    int d = *s >= '0' && *s <= '9' ? *s - '0' : base == 16 && *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : base == 16 && *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;
    if (d < 0) return false;
    v = v * base + d;
    if (v > kTrackMask) return false;
  }
  *out = v;
  return true;
}

}  // namespace

CORE_COLD int bits() { return g_bits; }
CORE_COLD int excl() { return g_excl; }
CORE_COLD int def_bits() { return g_def; }
CORE_COLD bool locked() { return g_locked; }
CORE_COLD bool changing() { return g_pending; }
CORE_COLD bool loaded() { return g_loaded; }
CORE_COLD void loaded_reset() { g_loaded = false; }
CORE_COLD bool extras() { return (g_bits & kFx) && mod::fx_room(); }
CORE_COLD bool notice() { return g_notice && !g_pending; }   // (F4: not while a project change fills: the header names the new one)
CORE_COLD uint32_t notice_asks() { return g_notice_asks; }
CORE_COLD void force_notice(bool on) { g_notice = on, g_notice_asks += on; }
CORE_COLD bool set(int b) {
  if (b < 0 || b > 3 || b == g_bits) return b >= 0 && b <= 3;
  if (!fx_ok(g_bits, b)) return false;
  if ((b ^ g_bits) & kFx) g_auto = g_notice = false;   // an FX switch answers the notice (a sample switch does not: F12)
  g_bits = (uint8_t)b, g_has_file = true;
  g_dirty = true, g_dirty_ms = now_ms();
  apply();
  drive_fx();
  return true;
}
CORE_COLD bool notice_answer(bool keep) {
  if (g_pending) return false;   // (F4: the old project's notice is not answered while the new one fills)
  if (!g_notice) return true;
  if (!keep) return set(g_bits & ~kFx);   // (refused while the transport plays: the notice stays)
  g_notice = g_auto = false, g_has_file = true;   // keep: the file says FXOFFLOAD 1 from now on
  g_dirty = true, g_dirty_ms = now_ms();
  return true;
}
CORE_COLD bool set_excl(int mask) {
  if (mask < 0 || mask > kTrackMask) return false;
  if (mask == g_excl) return true;
  g_excl = (uint16_t)mask, g_has_file = true;
  g_dirty = true, g_dirty_ms = now_ms();
  apply();
  return true;
}
CORE_COLD void save_due() {
  if (g_dirty) g_dirty_ms = now_ms() - 1000;
}
CORE_COLD bool dirty() { return g_dirty; }
CORE_COLD void rekey(const char* name) { sniprintf(g_proj, sizeof g_proj, "%s", name ? name : ""); }

#if CORE_MSAMP
CORE_COLD bool set_default(int b) {
  if (b < 0 || b > 3) return false;
  if (b == g_def && g_def_explicit) return true;
  // the project in force has no file, or its FX is unanswered (a file without FXOFFLOAD): it takes the default (that part)
  const bool follows = (!g_has_file || g_auto || g_notice) && !g_locked && !g_pending;
  const int to = !g_has_file ? b : (g_bits & kSamples) | (b & kFx);
  if (follows && !fx_ok(g_bits, to)) return false;
  g_def = (uint8_t)b, g_def_dirty = true, g_def_explicit = true;
  if (follows) {
    const bool asked = g_auto || g_notice;
    g_bits = (uint8_t)to, g_auto = g_notice = false, apply(), drive_fx();
    // (rc2 review LOW) the default answered the FX ask: a project with a file says so (FXOFFLOAD line), the ask is not lost silently
    if (asked && g_has_file) g_dirty = true, g_dirty_ms = now_ms();
  }
  return true;
}
CORE_COLD void load_default() {
  g_keep.n = 0;
  fmt::post_wait(kDefFile);   // a posted save of it lands before we read it back (fmt.h)
  fmt::recover(kDefFile);     // a power cut between write_atomic's renames: the previous file back
  g_def_dirty = false;
  File f;
  if (!f.open(kDefFile, kRead)) return;
  g_def_explicit = true;   // the file's default, not the built-in one
  static char b[512];
  memset(b, 0, sizeof b);
  int got = f.read(b, sizeof b - 1);
  f.close();
  static const char* const kKnown[] = {"samples", "fx", nullptr};
  if (got > 0) fmt::kv_keep(b, (uint32_t)got, kKnown, &g_keep);
  int d = 0;
  for (const char* l = b; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : nullptr) {
    if (!strncmp(l, "samples=", 8) && (l[8] == '0' || l[8] == '1') && (!l[9] || l[9] == '\n' || l[9] == '\r')) d |= l[8] == '1' ? kSamples : 0;
    else if (!strncmp(l, "fx=", 3) && (l[3] == '0' || l[3] == '1') && (!l[4] || l[4] == '\n' || l[4] == '\r')) d |= l[3] == '1' ? kFx : 0;
  }
  g_def = (uint8_t)d;
  if (!g_has_file && !g_locked && !g_pending && fx_ok(g_bits, g_def)) g_bits = g_def, g_auto = g_notice = false, apply();   // (not the wish: only a project in force speaks)
}
static CORE_COLD bool save_default() {
  if (!g_def_dirty) return false;
  char* t = fmt::post_begin();
  if (!t) return false;   // another settings write is in flight: at a later pass (still dirty)
  uint32_t n = (uint32_t)sniprintf(t, 64, CORE_STR("format=offload/1\nsamples=%d\nfx=%d\n"), g_def & kSamples ? 1 : 0, g_def & kFx ? 1 : 0);
  n = fmt::kv_append(g_keep, t, n, fmt::kPostMax);
  if (!fmt::post_end(kDefFile, n)) return false;
  g_def_dirty = false;
  return true;
}

CORE_COLD void want_files() {
  char fn[96];
  name_of(project, fn, sizeof fn);
  store::want(fn);
  g_pending = true;   // until load(): bits() still holds the old project's
}
CORE_COLD void load() {
  g_bits = 0, g_excl = 0, g_locked = g_dirty = g_said = g_pending = g_has_file = g_auto = g_notice = false;
  strcpy(g_proj, project);
  g_loaded = true;
  char fn[96], b[64];
  name_of(g_proj, fn, sizeof fn);
  const uint8_t* d;
  uint32_t len, at = 0;
  store::State st = store::get(fn, &d, &len);
  if (st == store::kPresent) {
    int bad = 0;
    fmt::Sniffed sn;
    const bool hdr = fmt::text_header(fmt::Bytes{d, len}, "mode", &sn);
    const int ver = hdr ? sn.version : 0;
    if (!hdr || ver < 1 || ver > kVersion) ++bad;
    g_has_file = true;
    bool fx_said = false;   // F1: a file without FXOFFLOAD: the project's FX is unanswered, the default's applies
    for (int k; (k = fmt::next_line(d, len, &at, b, sizeof b)) >= 0;) {
      if (k == 0 || b[0] == '#') continue;
      int v;
      if (ver == 1 && !strcmp(b, "SAMPLER 1")) g_bits |= kSamples;
      else if (ver == 1 && !strcmp(b, "SENDFX 1")) g_bits |= kFx, fx_said = true;
      else if (ver == 1 && !strcmp(b, "SAMPLER 0")) {}
      else if (ver == 1 && !strcmp(b, "SENDFX 0")) fx_said = true;
      else if (!strcmp(b, "SAMPLES 1")) g_bits |= kSamples;
      else if (!strcmp(b, "FXOFFLOAD 1")) g_bits |= kFx, fx_said = true;
      else if (!strcmp(b, "SAMPLES 0")) {}
      else if (!strcmp(b, "FXOFFLOAD 0")) fx_said = true;
      else if (!strncmp(b, "TRACKS ", 7) && parse_mask(b + 7, &v)) g_excl = (uint16_t)v;
      else ++bad;
    }
    if (bad) g_locked = true;
    if (!bad && !fx_said) {   // the tracks or samples saved before the notice's answer: FX from the default, asked again
      g_bits |= g_def & kFx;
      g_auto = !g_def_explicit;
      take_builtin(true);
    }
    log(CORE_STR("scmode: %s: sample offload %s, fx offload %s, tracks kept 0x%03X%s"), fn, g_bits & kSamples ? "on" : "off",
        g_bits & kFx ? "on" : "off", (unsigned)g_excl, bad ? " (lines it does not read: the file is kept, not written)" : "");
  } else if (st == store::kAbsent) {
    g_bits = g_def;   // no file: the global default
    g_auto = !g_def_explicit;   // ... or the built-in one: FX OFFLOAD where the Rytm can take it (0.6.1)
    take_builtin(true);
  } else {   // there but unreadable, or never filled: never taken for absent
    g_locked = true;
    log(CORE_STR("scmode: %s %s: off, nothing written"), fn, st == store::kLocked ? "cannot be read" : "not in the store");
  }
  apply();
  drive_fx();
}
static CORE_COLD bool save_text(bool queue) {
  if (!g_dirty || now_ms() - g_dirty_ms < 1000 || edits_held(g_proj)) return false;
  char fn[96];
  name_of(g_proj, fn, sizeof fn);
  if (!g_proj[0]) {   // no project reported yet: nothing to name the file by (never /.rytm/mode/.txt)
    g_dirty = false;
    if (project[0]) seq::edit_refused("an offload switch", true);   // (the boot's project is known, its file not read yet)
    return true;
  }
  if (g_locked) {   // 1042
    g_dirty = false;
    if (!g_said) log(CORE_STR("scmode: %s not saved: it has lines this build does not read (kept as it is)"), fn);
    g_said = true;
    return true;
  }
  char t[96], fx[16] = "";
  // F1: an unanswered FX OFFLOAD (the built-in default's, or not taken yet) is not the project's: no FXOFFLOAD line, so the
  // notice comes back after a reboot or a project change. Only an answer or an FX switch writes it.
  if (!g_auto && !g_notice) sniprintf(fx, sizeof fx, CORE_STR("FXOFFLOAD %d\n"), g_bits & kFx ? 1 : 0);
  const uint32_t n = (uint32_t)sniprintf(t, sizeof t, CORE_STR("#sidecar mode %d\nSAMPLES %d\n%sTRACKS 0x%03X\n"), kVersion,
                                         g_bits & kSamples ? 1 : 0, fx, (unsigned)g_excl);
  if (!strcmp(g_proj, project)) store::put(fn, (const uint8_t*)t, n);
  if (queue || fmt::post_stalled()) {
    if (!fmt::post_queue(fn, t, n)) log(CORE_STR("scmode: %s not written to the card (refused or out of memory: in RAM only)"), fn);
  } else {
    char* p = fmt::post_begin();
    if (!p) return false;   // another settings write is in flight: at a later pass (still dirty)
    memcpy(p, t, n);
    if (!fmt::post_end(fn, n)) return false;
  }
  g_dirty = false;
  return true;
}
CORE_COLD bool save() {
  take_builtin(false);   // a Rytm that can take FX OFFLOAD said hello after the load (stopped)
  return save_default() || save_text(false);
}
CORE_COLD void edits_drop() { g_dirty = false; }
CORE_COLD void project_leaving() {   // the edit so far into its own file
  if (g_dirty) g_dirty_ms = now_ms() - 1000, save_text(true);
}
CORE_COLD void project_changed() {
  if (edits_held(g_proj)) g_dirty = false;   // (made while the Rytm was on another project: pool.h)
  project_leaving();
  load();
}
#else
CORE_COLD bool set_default(int) { return false; }
CORE_COLD void load_default() {}
CORE_COLD void want_files() {}
CORE_COLD void load() {}
CORE_COLD bool save() { return false; }
CORE_COLD void project_changed() {}
#endif

CORE_COLD int json(char* o, int cap) {
  char c[128], rs[160];
  mod::cp_json(c, sizeof c);
  rstore::json(rs, sizeof rs);   // the Rytm sample store's progress (core/mod/rytm_store.h)
  // default: the one in force (F2): without offload.txt or a console default the built-in's FX OFFLOAD (where the Rytm can)
  const bool def_fx = g_def_explicit ? (g_def & kFx) != 0 : true;
  return sniprintf(o, cap, CORE_STR("{\"fxCan\":%s,\"fxState\":\"%s\",\"fxOk\":%s,\"samples\":%s,\"fx\":%s,\"tracks\":%d,\"default\":{\"samples\":%s,\"fx\":%s,\"explicit\":%s},\"notice\":%s,\"locked\":%s,\"extras\":%s,\"rytm\":%s,\"rsamples\":%s}"),
                   mod::fx_switch_refusal() ? "false" : "true", mod::fx_switch_state_name(mod::fx_switch_state()),
                   fx_ok(0, kFx) ? "true" : "false", g_bits & kSamples ? "true" : "false", g_bits & kFx ? "true" : "false", (int)g_excl, g_def & kSamples ? "true" : "false",
                   def_fx ? "true" : "false", g_def_explicit ? "true" : "false", notice() ? "true" : "false", g_locked ? "true" : "false",
                   extras() ? "true" : "false", c, rs);
}
CORE_COLD UiView ui_view(int caps3) {
  UiView v{};
  const char* why = mod::fx_switch_refusal();   // (the PROJECT page's order: the gate, the stock pair's memory, the usb mode)
  v.why = !why ? kWhyNone : !mod::fxr_gate_capable() ? kWhyBuild : strstr(why, "stockfx") ? kWhyStockfx : kWhyUsb;
  v.fx = (g_bits & kFx) ? 1 : 0, v.samples = (g_bits & kSamples) ? 1 : 0;
  // asking: ON wished and nothing refuses it, or OFF wished while the Rytm's last answer still has its FX stopped
  v.gate = extras() ? kUiGateClosed : (v.fx && !why) || (!v.fx && mod::fxr_rytm_fx_stopped()) ? kUiGateAsking : kUiGateOpen;
  v.stopped = fx_ok(0, kFx) ? 1 : 0;
  v.scap = (caps3 & kCaps3Samples) ? 1 : 0;
  v.locked = g_locked ? 1 : 0;
  return v;
}
CORE_COLD bool command(const char* p, char* o, int cap) {
  if (strncmp(p, "scmode", 6) != 0 || (p[6] && p[6] != '=')) return false;
  if (cap <= 0) return true;
  const char* note = "";
  bool def = false;
  if (p[6] == '=') {
    const char* a = p + 7;
    auto mode = [](const char* s) { return !strcmp(s, "off") ? 0 : !strcmp(s, "samples") ? kSamples : !strcmp(s, "fx") ? kFx : !strcmp(s, "on") ? 3 : -1; };
    int v = 0;
    if (!strncmp(a, "default:", 8)) {
      const int b = mode(a + 8);
      if (b < 0) {
        sniprintf(o, cap, CORE_STR("scmode: cannot (scmode=off|samples|fx|on, tracks:0xNNN, default:off|samples|fx|on)"));
        return true;
      }
      def = true;
      if (!set_default(b)) note = "; FX OFFLOAD: STOP FIRST (the default is not changed)";
    } else if (!strncmp(a, "tracks:", 7)) {
      if (!parse_mask(a + 7, &v)) {
        sniprintf(o, cap, CORE_STR("scmode: cannot (tracks:0x000..0xFFF, the tracks kept on the Rytm)"));
        return true;
      }
      set_excl(v);
    } else {
      const int b = mode(a);
      if (b < 0) {
        sniprintf(o, cap, CORE_STR("scmode: cannot (scmode=off|samples|fx|on, tracks:0xNNN, default:off|samples|fx|on)"));
        return true;
      }
      if (!set(b)) note = "; FX OFFLOAD: STOP FIRST (it changes only while the transport is stopped, or at a project load)";
    }
    if (!def && g_locked) note = "; LOCKED: the project's mode file is a newer build's, this is not saved";
  }
  if (def) {
    sniprintf(o, cap, CORE_STR("scmode: default: sample offload %s, fx offload %s (a project without a file)%s"), g_def & kSamples ? "on" : "off",
              g_def & kFx ? "on" : "off", note);
    return true;
  }
  sniprintf(o, cap, CORE_STR("scmode: sample offload %s, fx offload %s, tracks 0x%03X kept; the Rytm: %s (on %d)%s%s"), g_bits & kSamples ? "on" : "off",
            g_bits & kFx ? "on" : "off", (unsigned)g_excl, mod::cp_state_name(mod::cp_state()), mod::cp_on(), extras() ? "; extras available" : "", note);
  return true;
}

}  // namespace scmode
}  // namespace core
