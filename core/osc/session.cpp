// core/osc/session.cpp - see session.h.
#include "osc/session.h"

#include <string.h>

namespace core {
namespace osc {

static constexpr uint64_t kSecond = 1000000;

bool trusted_peer(Peer p) {
#if defined(SIDECAR_OSC_HOST_TRUST)
  return p == Peer::kUsbC || p == Peer::kLoopback;
#else
  return p == Peer::kUsbC;
#endif
}

bool code_equal(const char* want, const char* got) {
  if (!want || !got || !*want || !*got) return false;
  uint32_t lw = 0, lg = 0;
  while (lw < 65 && want[lw]) ++lw;
  while (lg < 65 && got[lg]) ++lg;
  if (lw > 64 || lg > 64) return false;
  uint32_t diff = lw ^ lg;
  for (uint32_t k = 0; k < 64; ++k) diff |= uint32_t((k < lw ? uint8_t(want[k]) : 0) ^ (k < lg ? uint8_t(got[k]) : 0));
  return diff == 0;
}

bool CodeGate::check(uint32_t ip, const char* want, const char* got, uint32_t now_ms) {
  struct W { const char* want; } w = {want};
  return check_fn(ip, want ? (uint32_t)strlen(want) : 0, [](void* c, const char* g) { return code_equal(static_cast<W*>(c)->want, g); }, &w, got, now_ms);
}

bool CodeGate::check_fn(uint32_t ip, uint32_t want_len, EqualFn eq, void* ctx, const char* got, uint32_t now_ms) {
  if (!started_) { started_ = true; level_at_ = now_ms; }
  // the global bucket's refill (a time that went backwards refills nothing)
  uint32_t el = int32_t(now_ms - level_at_) > 0 ? now_ms - level_at_ : 0;
  if (el >= kGlobalRefillMs) {
    uint32_t add = el / kGlobalRefillMs;
    level_ = level_ + add > kGlobalBurst ? kGlobalBurst : level_ + add;
    level_at_ += add * kGlobalRefillMs;
  }
  P* p = nullptr;
  for (P& q : p_) if (q.used && q.ip == ip) p = &q;
  if (!p) {   // a new peer takes a free slot, else the stalest one that is not locked
    for (P& q : p_) if (!q.used) { p = &q; break; }
    if (!p)
      for (P& q : p_) {
        bool locked = q.locked && int32_t(q.lock_until - now_ms) > 0;
        if (!locked && (!p || int32_t(p->last - q.last) > 0)) p = &q;
      }
    if (!p) return false;
    *p = P{ip, 0, 0, 0, 0, true, false};
  } else {
    if (p->locked && int32_t(p->lock_until - now_ms) > 0) return false;   // locked: not even compared
    if (p->last && uint32_t(now_ms - p->last) < kGapMs) return false;     // too quick
    p->locked = false;
  }
  if (level_ == 0) return false;   // the backstop: everybody waits
  p->last = now_ms ? now_ms : 1;
  // A missing or malformed code (empty, not digits, or not the length of the wanted one) cannot be a guess: it spends the peer's one-a-second
  // gap and nothing else, as the web gate's malformed code (a client that forgets the code must not lock itself out)
  size_t lw = want_len;
  bool shaped = got && *got && lw && strlen(got) == lw;
  for (size_t k = 0; shaped && got[k]; ++k) shaped = got[k] >= '0' && got[k] <= '9';
  if (!shaped) return false;
  if (eq(ctx, got)) {
    p->fails = 0;
    p->locks = 0;
    return true;
  }
  --level_;
  if (++p->fails >= kMaxFails) {
    p->fails = 0;
    p->locked = true;
    p->lock_until = now_ms + (kLockMs << (p->locks < kLockShiftMax ? p->locks : kLockShiftMax));
    if (p->locks < 255) ++p->locks;
  }
  return false;
}

uint32_t features_of(const device::Profile& p) {
  if (!device::osc_id_ok(p.osc)) return 0;
  if (p.id == device::kIdRytm) return kFeatAll;
  return kFeatTrig | kFeatEnd;
}
int stems_of(const device::Profile& p) { return p.id == device::kIdRytm ? kMaxStems : 0; }

void StreamLimiter::set_rate(int hz) { hz_ = hz < 1 ? 1 : hz > 240 ? 240 : hz; }
void StreamLimiter::reset() { memset(s_, 0, sizeof s_); }

bool StreamLimiter::offer(int id, const float* v, int n, uint64_t now_us) {
  if (id < 0 || id >= kMaxStreams || n < 0 || n > kMaxVals) return false;
  Slot& s = s_[id];
  uint64_t period = kSecond / uint64_t(hz_);
  if (s.valid && now_us < s.due && s.due - now_us <= period) return false;   // (a clock that stepped back by more than a period: the slot is stale, not waited for)
  bool changed = !s.valid || s.n != n;
  for (int k = 0; !changed && k < n; ++k) changed = !(v[k] == s.v[k]);
  if (!changed && since(now_us, s.sent) < kSecond) return false;   // unchanged: only the once-a-second refresh
  // the next slot of the rate's grid, so a 1 ms pass still averages the rate; late by a whole period: from now
  s.due = s.valid && since(now_us, s.due) < period ? s.due + period : now_us + period;
  s.valid = true;
  s.n = n;
  for (int k = 0; k < n; ++k) s.v[k] = v[k];
  s.sent = now_us;
  return true;
}

Session::Session(SendFn send, void* send_ctx, const Source& src, const char* version)
    : send_(send), send_ctx_(send_ctx), src_(src), version_(version ? version : ""), pk_(&Session::send_to_target, this) {}

void Session::configure(const Config& c) {
  bool new_fixed = c.has_fixed && (!cfg_.has_fixed || c.fixed_ip != cfg_.fixed_ip || c.fixed_port != cfg_.fixed_port);
  bool fixed_changed = cfg_.has_fixed != c.has_fixed || (c.has_fixed && (c.fixed_ip != cfg_.fixed_ip || c.fixed_port != cfg_.fixed_port));
  cfg_ = c;
  lim_.set_rate(c.rate_hz);
  if (new_fixed) fixed_dump_ = true;
  if (fixed_changed && !hello_valid_) vis_scene_[0] = 0;   // the scene name was the old settings target's
}

void Session::set_on(bool on) {
  if (on == on_) return;
  on_ = on;
  if (!on) drop_target();
  else fixed_dump_ = true;
}

void Session::drop_target() {
  pk_.flush();   // what is pending goes to the target that is ending, not to the next
  hello_valid_ = false;
  vis_scene_[0] = 0;
  lim_.reset();
  fixed_dump_ = true;   // a target from the settings, if any, is the target again: its dump goes at the next tick
}

bool Session::target(uint32_t* ip, uint16_t* port) const {
  if (!on_ || !target_valid()) return false;
  if (hello_valid_) { *ip = t_ip_; *port = t_port_; }
  else { *ip = cfg_.fixed_ip; *port = cfg_.fixed_port; }
  return true;
}

uint64_t Session::silent_us(uint64_t now_us) const { return hello_valid_ ? since(now_us, last_rx_) : 0; }

void Session::send_to_target(void* ctx, const uint8_t* d, int n) {
  Session* s = static_cast<Session*>(ctx);
  uint32_t ip;
  uint16_t port;
  if (s->send_ && s->target(&ip, &port)) s->send_(s->send_ctx_, ip, port, d, n);
}
void Session::send_to_dest(void* ctx, const uint8_t* d, int n) {
  Dest* t = static_cast<Dest*>(ctx);
  if (t->s->send_) t->s->send_(t->s->send_ctx_, t->ip, t->port, d, n);
}

void Session::send_dump(uint64_t now_us, bool force) {
  if (!on_ || !target_valid()) return;
  if (!force && dump_seen_ && since(now_us, last_dump_) < kSecond) return;
  dump_seen_ = true;
  last_dump_ = now_us;
  ++st_.dumps;
  Packer& p = pk_;
  p.flush();   // what an event left behind goes first: order is kept
  int nd = src_.ndev ? src_.ndev(src_.ctx) : 0;
  if (nd > kMaxDev) nd = kMaxDev;
  DevView dv[kMaxDev];
  bool have[kMaxDev];
  int n = 0, nt = 0, ns = 0;
  for (int k = 0; k < nd; ++k) {
    memset(&dv[k], 0, sizeof dv[k]);
    have[k] = src_.dev && src_.dev(src_.ctx, k, &dv[k]) && device::osc_id_ok(dv[k].id);
    if (!have[k]) continue;
    if (dv[k].ntracks > kMaxTracks) dv[k].ntracks = kMaxTracks;
    if (dv[k].ntracks < 0) dv[k].ntracks = 0;
    if (dv[k].nstems > kMaxStems) dv[k].nstems = kMaxStems;
    if (dv[k].nstems < 0) dv[k].nstems = 0;
    if (dv[k].nmacro > kMaxMacros) dv[k].nmacro = kMaxMacros;
    if (dv[k].nmacro < 0) dv[k].nmacro = 0;
    if (n++ == 0) { nt = dv[k].ntracks; ns = dv[k].nstems; }
  }
  GlobalView g;
  memset(&g, 0, sizeof g);
  bool hg = src_.global && src_.global(src_.ctx, &g);
  // 1. hello/ack, then the device rows (authoritative: ack's counts are the first device's)
  add_hello_ack(p, version_, nt, ns, kLanes, n);
  for (int k = 0; k < nd; ++k)
    if (have[k]) add_state_dev(p, dv[k].id, dv[k].model, dv[k].ntracks, dv[k].nstems, dv[k].features);
  // 2. the track names
  for (int k = 0; k < nd; ++k)
    if (have[k] && (dv[k].features & kFeatTracks)) add_state_tracks(p, dv[k].id, dv[k].track_name, dv[k].ntracks);
  // 3. transport, position, pattern, next
  if (hg) {
    add_transport(p, g.transport, g.bpm);
    add_pos(p, g.bar, g.beat, g.step);
  }
  for (int k = 0; k < nd; ++k) {
    if (!have[k] || !(dv[k].features & kFeatPattern)) continue;
    add_pattern(p, dv[k].id, dv[k].bank, dv[k].pattern);
    add_pattern_next(p, dv[k].id, dv[k].next_bank, dv[k].next_pattern, dv[k].next_at_bar);
  }
  // 4. scene, morph, macros, mutes
  for (int k = 0; k < nd; ++k) {
    if (!have[k]) continue;
    const DevView& d = dv[k];
    if (d.features & kFeatScene) add_scene(p, d.id, d.scene);
    if (d.features & kFeatMorph) add_morph(p, d.id, d.morph, d.morph_a, d.morph_b);
    if (d.features & kFeatMacro)
      for (int m = 1; m <= d.nmacro; ++m) add_macro(p, d.id, m, d.macro[m - 1]);
    if (d.features & kFeatMute)
      for (int t = 1; t <= d.ntracks; ++t) add_trk_mute(p, d.id, t, int(d.muted >> (t - 1) & 1u));
  }
  // 5. one levels and master each, and the Sidecar's voices
  for (int k = 0; k < nd; ++k) {
    if (!have[k]) continue;
    if (dv[k].features & kFeatLevels) add_levels(p, dv[k].id, dv[k].levels, dv[k].nstems);
    if (dv[k].features & kFeatMaster) add_master(p, dv[k].id, dv[k].master_l, dv[k].master_r);
  }
  if (hg) add_voice_levels(p, g.voice);
  p.flush();
}

void Session::request_dump(uint64_t now_us) { send_dump(now_us, false); }

void Session::on_message(void* ctx, const Message& m) {
  Rx& r = *static_cast<Rx*>(ctx);
  Session& s = *r.s;
  if (!strcmp(m.addr, kHello)) {
    ++s.st_.hello;
    if (m.argc < 1 || m.arg[0].t != 'i') { ++s.st_.hello_bad; return; }
    int32_t port = m.arg[0].i;
    port = port < 1024 ? 1024 : port > 65535 ? 65535 : port;
    if (!trusted_peer(r.peer)) {   // every hello from anyone else is charged to the pairing gate, right code or not
      const char* code = m.argc >= 2 && m.arg[1].t == 's' ? m.arg[1].s : "";
      if (!s.src_.check_code || !s.src_.check_code(s.src_.ctx, r.ip, code)) { ++s.st_.hello_refused; return; }
    }
    if (s.hello_seen_ && since(r.now, s.last_hello_) < kSecond) { ++s.st_.hello_limited; return; }
    s.hello_seen_ = true;
    s.last_hello_ = r.now;
    bool same = s.hello_valid_ && s.t_ip_ == r.ip && s.t_port_ == uint16_t(port);
    s.last_rx_ = r.now;
    if (same) {   // the client's lost-packet recovery: the dump again, nothing is reset as a new session
      s.send_dump(r.now, false);
      return;
    }
    s.pk_.flush();   // pending events belong to the old target
    s.vis_scene_[0] = 0;
    s.hello_valid_ = true;
    s.t_ip_ = r.ip;
    s.t_port_ = uint16_t(port);
    s.lim_.reset();
    s.send_dump(r.now, true);
  } else if (!strcmp(m.addr, kPing)) {
    if (m.argc < 1 || m.arg[0].t != 'i') return;
    if (!r.from_target && !trusted_peer(r.peer)) return;
    // a token bucket: kPongRate a second, burst kPongBurst; one datagram of pongs a bundle
    uint64_t el = since(r.now, s.pong_at_);
    s.pong_at_ = r.now > s.pong_at_ ? r.now : s.pong_at_;
    uint64_t fill = uint64_t(s.pong_milli_) + el * kPongRate / 1000;
    s.pong_milli_ = fill > kPongBurst * 1000ull ? kPongBurst * 1000u : uint32_t(fill);
    if (s.pong_milli_ < 1000) { ++s.st_.ping_limited; return; }
    s.pong_milli_ -= 1000;
    ++s.st_.ping;
    add_pong(*r.pong, m.arg[0].i);
  } else if (!strcmp(m.addr, kBye)) {
    if (!r.from_target || !s.hello_valid_) return;   // a target from the settings is not the client's to end
    ++s.st_.bye;
    s.drop_target();
  } else if (!strcmp(m.addr, kVisScene)) {
    if (!r.from_target || m.argc < 1 || m.arg[0].t != 's') return;
    int o = 0;
    // printable ASCII; the characters a page or a JSON string would take for markup (< > & " \) become '?': a client's text is shown, never trusted
    for (const char* c = m.arg[0].s; *c && o < int(sizeof s.vis_scene_) - 1; ++c)
      if (*c >= 32 && *c < 127) s.vis_scene_[o++] = (*c == '<' || *c == '>' || *c == '&' || *c == '"' || *c == '\\') ? '?' : *c;
    s.vis_scene_[o] = 0;
  }
  // kVisHeartbeat and anything else: the datagram itself was the heartbeat
}

void Session::rx(uint32_t ip, uint16_t port, Peer peer, const uint8_t* d, int n, uint64_t now_us) {
  if (!on_) return;
  ++st_.datagrams;
  bool from_target = hello_valid_ ? ip == t_ip_ : cfg_.has_fixed && ip == cfg_.fixed_ip;
  if (hello_valid_ && ip == t_ip_) last_rx_ = now_us;   // any datagram from the target is its heartbeat
  Dest dst = {this, ip, port};
  Packer pong(&Session::send_to_dest, &dst);
  rx_ = Rx{this, ip, port, peer, now_us, from_target, &pong};
  decode_packet(d, n, &Session::on_message, &rx_);
  pong.flush();
  rx_.pong = nullptr;
  pk_.flush();
}

void Session::tick(uint64_t now_us) {
  if (!started_) { started_ = true; start_ = now_us; }
  if (!on_) return;
  if (hello_valid_ && cfg_.timeout_s && since(now_us, last_rx_) > uint64_t(cfg_.timeout_s) * kSecond) {
    ++st_.timeouts;
    pk_.flush();
    add_bye(pk_);
    pk_.flush();
    drop_target();
  }
  if (fixed_dump_) {
    fixed_dump_ = false;
    if (!hello_valid_ && cfg_.has_fixed) send_dump(now_us, true);
  }
  if (target_valid() && (!hb_seen_ || since(now_us, last_hb_) >= kSecond)) {
    hb_seen_ = true;
    last_hb_ = now_us;
    add_hb(pk_, int(since(now_us, start_) / kSecond));
    pk_.flush();
  }
}

}  // namespace osc
}  // namespace core
