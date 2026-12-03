// core/osc/session.h - OSC OUT's session logic (docs/osc-out.md), portable and without sockets or a clock of its own: the
// platform calls rx() with a datagram and its sender, tick() every pass of its task, and gives a send function for the
// datagrams that go out. What this decides: who the target is (hello replaces it, the same peer's repeated hello re-sends
// the state dump, bye clears it), whether a hello is allowed (the USB-C cable's peer is trusted; in the host build so is
// loopback; anyone else sends the pairing code), when a silent target is dropped (the stream stops, /sc/bye once), the
// 1 Hz heartbeat, ping / pong, the state dump in the table's order, and the rate limit of streams. Events (trig, end,
// pattern, ...) are never limited or delayed: the source adds them to out() and flushes at the end of its pass.
//
// The pairing code is only ever handed to Source::check_code (the platform's gate: per-peer lockout, as the web page's) and is
// never stored, copied or logged here; nothing in this module logs.
// Time is microseconds from any steady clock (the Pi's clock ticks, the tests' counter), 64 bit. Every difference of two times goes
// through since(), which is 0 for a `now` that is earlier than `then` (a clock read before the datagram's stamp): a backwards step
// never makes a target time out.
// One Session is used from one task (rx, tick, out and request_dump from the same thread): it keeps the datagram it decodes in a
// member. Stack use: a dump holds four DevView (about 1 KB each) and a Packer (1.4 KB); a ping reply a second Packer; about 6 KB at
// the deepest, no heap.
#pragma once
#include <stdint.h>

#include "device/device.h"
#include "osc/addr.h"
#include "osc/wire.h"

#if defined(SIDECAR_OSC_HOST_TRUST) && defined(SIDECAR_PI)
#error "SIDECAR_OSC_HOST_TRUST (loopback is trusted) is for the Mac host build only: never together with SIDECAR_PI"
#endif

namespace core {
namespace osc {

inline uint64_t since(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

// Where a datagram came from, as the platform knows it. kUsbC is decided by the INTERFACE the datagram arrived on (the USB-C
// network function), NEVER by its source address: a Wi-Fi host can send any source address, 172.31.77.x included
// (docs/usb-network.md "Trust" says the same of the web page). kLoopback is 127.0.0.1 and only counts in the host build.
enum class Peer : uint8_t { kOther, kUsbC, kLoopback };
// Trusted without a code: the USB-C cable's peer; loopback only when the build defines SIDECAR_OSC_HOST_TRUST (core/Makefile, the Mac
// host build; an #error stops it together with SIDECAR_PI). The Pi build cannot trust loopback whatever a setting says.
bool trusted_peer(Peer p);
// want and got equal and non-empty, compared in time that does not depend on where they differ (at most 64 characters)
bool code_equal(const char* want, const char* got);

// The pairing gate for a hello from a peer that is not trusted: every one of them is charged to it, a wrong code and a missing
// one alike, and while a peer is locked or too quick the code is not even compared. Same rules as the web page's pairing gate
// (pi/engine/paircode.h, which the Pi side may use in its place: it is not portable to core/): per peer (its address) one attempt
// a second, five failures lock that peer 1, 2, 4, 8, then 16 minutes, a right code clears it; behind it a global bucket of 30
// failures for everyone together, one back every 10 s; 16 peers tracked (the stalest unlocked goes, all locked: refused).
class CodeGate {
 public:
  static constexpr int kPeers = 16;
  static constexpr uint32_t kGapMs = 1000, kMaxFails = 5, kLockMs = 60u * 1000u, kLockShiftMax = 4, kGlobalBurst = 30, kGlobalRefillMs = 10000;
  bool check(uint32_t ip, const char* want, const char* got, uint32_t now_ms);
  // The same with the comparison supplied by the platform (the Pi's: the box's pairing code, which this layer never sees): want_len the code's length (0: none, nobody
  // gets in), eq(ctx, got) true for the right code. now_ms is a 32-bit millisecond clock that may wrap (differences are signed 32-bit).
  typedef bool (*EqualFn)(void* ctx, const char* got);
  bool check_fn(uint32_t ip, uint32_t want_len, EqualFn eq, void* ctx, const char* got, uint32_t now_ms);
 private:
  struct P { uint32_t ip, last, lock_until; uint8_t fails, locks; bool used, locked; };
  P p_[kPeers] = {};
  uint32_t level_ = kGlobalBurst, level_at_ = 0;
  bool started_ = false;
};

// What /sc/state/dev says of a device::Profile: its id (Profile::osc), model, track and stem counts, and which groups of
// /sc/dev/<id>/ it has. The Rytm: all of them with 8 stems; any other box: only trk/<n>/trig and /end (its mod reports no
// pattern, scene, morph or macros). Null osc word: not offered (fill_row false).
uint32_t features_of(const device::Profile& p);
int stems_of(const device::Profile& p);

// The state a dump (and a stream's first values) reads. The source fills what it has; a group a device does not have
// (features) is not read.
struct DevView {
  const char* id;
  const char* model;
  int ntracks, nstems;
  uint32_t features;
  const char* track_name[kMaxTracks];
  int bank, pattern;                  // bank 1..8, pattern 1..16
  int next_bank, next_pattern, next_at_bar;   // -1 -1 -1: none queued
  int scene;                          // 0 none, 1..12
  float morph;
  int morph_a, morph_b;
  int nmacro;
  float macro[kMaxMacros];
  uint32_t muted;                     // bit t - 1: track t silenced
  float levels[kMaxStems];
  float master_l, master_r;
};
struct GlobalView {
  int transport;                      // 0 stop, 1 play, 2 pause
  float bpm;
  int bar, beat, step;
  float voice[kVoices];
};
struct Source {
  void* ctx;
  int (*ndev)(void* ctx);
  bool (*dev)(void* ctx, int k, DevView* v);        // false: skip this device
  bool (*global)(void* ctx, GlobalView* g);
  // The pairing check for a hello from a peer that is not trusted: true when `got` ("" when the hello carried no code) is right
  // for this peer. Called once for EVERY such hello with valid arguments, so the platform's limiter is charged for missing and
  // wrong codes alike. Null: no peer outside the cable (and the host build's loopback) is ever let in.
  bool (*check_code)(void* ctx, uint32_t ip, const char* got);
};

struct Config {
  uint16_t rate_hz = 60;              // streams, 1..240
  uint16_t timeout_s = 10;            // a hello target silent this long is dropped; 0: never
  bool has_fixed = false;             // a target from the settings, for a tool that cannot say hello: it never times out
  uint32_t fixed_ip = 0;
  uint16_t fixed_port = 9000;
};

// Streams (levels, morph, macros, ...): at most rate_hz a second, unchanged values skipped, but each stream at least once a
// second so a client that joined late or lost a packet recovers. Events do not pass through here.
// The source must OFFER EVERY PASS with the stream's current value, not only when it changed: offer() answers false inside a
// period and keeps nothing, so a fader that stops is delivered by the next pass's offer (its value then differs from the one sent).
class StreamLimiter {
 public:
  static constexpr int kMaxStreams = 32;
  static constexpr int kMaxVals = kMaxArgs;
  void set_rate(int hz);
  int rate() const { return hz_; }
  void reset();                                   // a new target: everything goes out again
  // true: send these values now (they are stored as the last sent). id 0..kMaxStreams-1, n <= kMaxVals
  bool offer(int id, const float* v, int n, uint64_t now_us);

 private:
  struct Slot {
    bool valid;
    int n;
    float v[kMaxVals];
    uint64_t sent;     // when the values last went out
    uint64_t due;      // the next slot of the rate's grid
  };
  Slot s_[kMaxStreams] = {};
  int hz_ = 60;
};

// ping: pongs sent; ping_limited: pings answered with nothing because the bucket (kPongRate a second, burst kPongBurst) was empty
constexpr uint32_t kPongRate = 50, kPongBurst = 8;
struct Stats {
  uint32_t datagrams, hello, hello_refused, hello_limited, hello_bad, dumps, timeouts, ping, ping_limited, bye;
};

class Session {
 public:
  typedef void (*SendFn)(void* ctx, uint32_t ip, uint16_t port, const uint8_t* d, int n);
  Session(SendFn send, void* send_ctx, const Source& src, const char* version);

  void configure(const Config& c);
  const Config& config() const { return cfg_; }
  void set_on(bool on);                           // off: the target is dropped silently and nothing is answered
  bool on() const { return on_; }

  // A datagram from ip:port. The /vis/* messages, ping, bye and the heartbeat are taken from the target's ADDRESS only (the client's
  // listen port is not its source port): UDP has no better proof, so a host that spoofs the target's address can end it with
  // /sc/bye or keep a dead one alive. A hello needs trust or the code.
  void rx(uint32_t ip, uint16_t port, Peer peer, const uint8_t* d, int n, uint64_t now_us);
  // Every pass of the task: the silence timeout (/sc/bye once), the 1 Hz /sc/hb
  void tick(uint64_t now_us);
  // The Rytm's link came back (its hello): the dump again, at most one a second
  void request_dump(uint64_t now_us);
  // (A target from the settings gets a dump at its first tick after it is set and each time it becomes the target again, from
  // tick(); it answers ping and /vis/scene like a hello target; a bye from it is ignored: the settings own it.)

  bool active() const { return on_ && target_valid(); }   // somebody is listening: sources send
  bool target(uint32_t* ip, uint16_t* port) const;
  // Events and streams are added here and flushed at the end of the pass; with nobody listening they go nowhere
  Packer& out() { return pk_; }
  void flush() { pk_.flush(); }
  StreamLimiter& streams() { return lim_; }
  // The client's /vis/scene name ("" none), printable ASCII, at most 47 characters; cleared when the target drops or changes
  const char* vis_scene() const { return vis_scene_; }
  // Age of the last datagram from the target, microseconds; 0 without a target
  uint64_t silent_us(uint64_t now_us) const;
  const Stats& stats() const { return st_; }

 private:
  bool target_valid() const { return hello_valid_ || cfg_.has_fixed; }
  struct Dest { Session* s; uint32_t ip; uint16_t port; };
  static void send_to_target(void* ctx, const uint8_t* d, int n);
  static void send_to_dest(void* ctx, const uint8_t* d, int n);
  static void on_message(void* ctx, const Message& m);
  void send_dump(uint64_t now_us, bool force);
  void drop_target();

  SendFn send_;
  void* send_ctx_;
  Source src_;
  const char* version_;
  Config cfg_;
  bool on_ = false;
  bool hello_valid_ = false;
  uint32_t t_ip_ = 0;
  uint16_t t_port_ = 0;
  uint64_t last_rx_ = 0, last_hello_ = 0, last_dump_ = 0, last_hb_ = 0, start_ = 0;
  bool hello_seen_ = false, dump_seen_ = false, hb_seen_ = false, started_ = false;
  char vis_scene_[48] = {};
  Stats st_ = {};
  StreamLimiter lim_;
  Packer pk_;
  // the datagram being decoded
  struct Rx { Session* s; uint32_t ip; uint16_t port; Peer peer; uint64_t now; bool from_target; Packer* pong; } rx_ = {};
  uint32_t pong_milli_ = kPongBurst * 1000;   // pong token bucket, thousandths of a token
  uint64_t pong_at_ = 0;
  bool fixed_dump_ = true;
};

}  // namespace osc
}  // namespace core
