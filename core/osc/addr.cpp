// core/osc/addr.cpp - see addr.h.
#include "osc/addr.h"

#include <string.h>

#include "device/device.h"

namespace core {
namespace osc {

const char kHello[] = "/sc/hello", kHelloAck[] = "/sc/hello/ack", kBye[] = "/sc/bye", kPing[] = "/sc/ping", kPong[] = "/sc/pong",
           kHb[] = "/sc/hb", kTransport[] = "/sc/transport", kPos[] = "/sc/pos", kVoiceLevels[] = "/sc/voice/levels",
           kStateDev[] = "/sc/state/dev", kVisHeartbeat[] = "/vis/heartbeat", kVisScene[] = "/vis/scene";

namespace {
// An address under construction: text appended with its room checked, ok false once something did not fit
struct Buf {
  char* p;
  int cap, n;
  bool ok;
  void str(const char* s) {
    int l = int(strlen(s));
    if (n + l + 1 > cap) { ok = false; return; }
    memcpy(p + n, s, size_t(l));
    n += l;
    p[n] = 0;
  }
  void num(int v) {
    char t[12];
    int l = 0;
    unsigned u = v < 0 ? 0u : unsigned(v);
    do { t[l++] = char('0' + u % 10); u /= 10; } while (u);
    char r[12];
    for (int k = 0; k < l; ++k) r[k] = t[l - 1 - k];
    r[l] = 0;
    str(r);
  }
  int done() { return ok ? n : 0; }
};
}  // namespace

int dev_addr(char* out, int cap, const char* id, DevLeaf leaf, int n) {
  if (!device::osc_id_ok(id) || cap < 1) return 0;
  Buf b = {out, cap, 0, true};
  out[0] = 0;
  b.str("/sc/dev/");
  b.str(id);
  switch (leaf) {
    case kTrkTrig: b.str("/trk/"); b.num(n); b.str("/trig"); break;
    case kTrkEnd: b.str("/trk/"); b.num(n); b.str("/end"); break;
    case kTrkMute: b.str("/trk/"); b.num(n); b.str("/mute"); break;
    case kPattern: b.str("/pattern"); break;
    case kPatternNext: b.str("/pattern/next"); break;
    case kScene: b.str("/scene"); break;
    case kMorph: b.str("/morph"); break;
    case kMacro: b.str("/macro/"); b.num(n); break;
    case kLevels: b.str("/levels"); break;
    case kMaster: b.str("/master"); break;
    case kStateTracks: b.str("/state/tracks"); break;
    default: return 0;
  }
  return b.done();
}

int vis_trig_addr(char* out, int cap, int lane) {
  if (cap < 1) return 0;
  Buf b = {out, cap, 0, true};
  out[0] = 0;
  b.str("/sc/vis/"); b.num(lane); b.str("/trig");
  return b.done();
}

int vis_val_addr(char* out, int cap, int lane, int k) {
  if (cap < 1) return 0;
  Buf b = {out, cap, 0, true};
  out[0] = 0;
  b.str("/sc/vis/"); b.num(lane); b.str("/val/"); b.num(k);
  return b.done();
}

static bool send(Packer& p, char* a, int len, const Arg* g, int n) { return len > 0 && p.add(a, g, n); }

bool add_hello_ack(Packer& p, const char* version, int ntracks, int nstems, int nlanes, int ndev) {
  Arg a[] = {Arg::S(version ? version : ""), Arg::I(kProto), Arg::I(ntracks), Arg::I(nstems), Arg::I(nlanes), Arg::I(ndev)};
  return p.add(kHelloAck, a, 6);
}
bool add_state_dev(Packer& p, const char* id, const char* model, int ntracks, int nstems, uint32_t features) {
  if (!device::osc_id_ok(id)) return false;
  Arg a[] = {Arg::S(id), Arg::S(model ? model : ""), Arg::I(ntracks), Arg::I(nstems), Arg::I(int32_t(features))};
  return p.add(kStateDev, a, 5);
}
bool add_state_tracks(Packer& p, const char* id, const char* const* names, int n) {
  char ad[kMaxAddr];
  if (n < 0 || n > kMaxArgs) return false;
  Arg a[kMaxArgs];
  for (int k = 0; k < n; ++k) a[k] = Arg::S(names[k] ? names[k] : "");
  return send(p, ad, dev_addr(ad, sizeof ad, id, kStateTracks), a, n);
}
bool add_transport(Packer& p, int state, float bpm) {
  Arg a[] = {Arg::I(state), Arg::F(bpm)};
  return p.add(kTransport, a, 2);
}
bool add_pos(Packer& p, int bar, int beat, int step) {
  Arg a[] = {Arg::I(bar), Arg::I(beat), Arg::I(step)};
  return p.add(kPos, a, 3);
}
bool add_pattern(Packer& p, const char* id, int bank, int pattern) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(bank), Arg::I(pattern)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kPattern), a, 2);
}
bool add_pattern_next(Packer& p, const char* id, int bank, int pattern, int at_bar) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(bank), Arg::I(pattern), Arg::I(at_bar)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kPatternNext), a, 3);
}
bool add_scene(Packer& p, const char* id, int scene) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(scene)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kScene), a, 1);
}
bool add_morph(Packer& p, const char* id, float position, int a_, int b_) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::F(position), Arg::I(a_), Arg::I(b_)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kMorph), a, 3);
}
bool add_macro(Packer& p, const char* id, int n, float value) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::F(value)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kMacro, n), a, 1);
}
bool add_trk_trig(Packer& p, const char* id, int trk, int note, float velocity, float length_steps, float lead_ms) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(note), Arg::F(velocity), Arg::F(length_steps), Arg::F(lead_ms)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kTrkTrig, trk), a, 4);
}
bool add_trk_end(Packer& p, const char* id, int trk, int note, float length_steps) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(note), Arg::F(length_steps)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kTrkEnd, trk), a, 2);
}
bool add_trk_mute(Packer& p, const char* id, int trk, int muted) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(muted)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kTrkMute, trk), a, 1);
}
bool add_levels(Packer& p, const char* id, const float* v, int n) {
  char ad[kMaxAddr];
  if (n < 0 || n > kMaxArgs) return false;
  Arg a[kMaxArgs];
  for (int k = 0; k < n; ++k) a[k] = Arg::F(v[k]);
  return send(p, ad, dev_addr(ad, sizeof ad, id, kLevels), a, n);
}
bool add_master(Packer& p, const char* id, float left, float right) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::F(left), Arg::F(right)};
  return send(p, ad, dev_addr(ad, sizeof ad, id, kMaster), a, 2);
}
bool add_voice_levels(Packer& p, const float* v) {
  Arg a[kVoices];
  for (int k = 0; k < kVoices; ++k) a[k] = Arg::F(v[k]);
  return p.add(kVoiceLevels, a, kVoices);
}
bool add_vis_trig(Packer& p, int lane, int note, float velocity, float length_steps, float lead_ms) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::I(note), Arg::F(velocity), Arg::F(length_steps), Arg::F(lead_ms)};
  return send(p, ad, vis_trig_addr(ad, sizeof ad, lane), a, 4);
}
bool add_vis_val(Packer& p, int lane, int k, float value) {
  char ad[kMaxAddr];
  Arg a[] = {Arg::F(value)};
  return send(p, ad, vis_val_addr(ad, sizeof ad, lane, k), a, 1);
}
bool add_hb(Packer& p, int uptime_s) {
  Arg a[] = {Arg::I(uptime_s)};
  return p.add(kHb, a, 1);
}
bool add_bye(Packer& p) { return p.add(kBye, nullptr, 0); }
bool add_pong(Packer& p, int token) {
  Arg a[] = {Arg::I(token)};
  return p.add(kPong, a, 1);
}

}  // namespace osc
}  // namespace core
