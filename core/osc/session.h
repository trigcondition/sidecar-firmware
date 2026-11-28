// core/osc/session.h - OSC OUT's session logic (docs/osc-out.md), portable and without sockets or a clock of its own: the
// platform calls rx() with a datagram and its sender, tick() every pass of its task, and gives a send function for the
// datagrams that go out. What this decides: who the target is (hello replaces it, the same peer's repeated hello re-sends
// the state dump, bye clears it), whether a hello is allowed (the USB-C cable's peer is trusted; in the host build so is
// loopback; anyone else sends the pairing code), when a silent target is dropped (the stream stops, /sc/bye once), the
// 1 Hz heartbeat, ping / pong, the state dump in the table's order, and the rate limit of streams. Events (trig, end,
// pattern, ...) are never limited or delayed: the source adds them to out() and flushes at the end of its pass.
//
// The pairing code is passed in per datagram and compared, never stored, copied or logged here; nothing in this module logs.
// Time is microseconds from any steady clock (the Pi's clock ticks, the tests' counter), 64 bit.
#pragma once
#include <stdint.h>

#include "device/device.h"
#include "osc/addr.h"
#include "osc/wire.h"

namespace core {
namespace osc {

// Where a datagram came from, as the platform knows it (the Pi: the USB-C network's peer, the host build's loopback)
enum class Peer : uint8_t { kOther, kUsbC, kLoopback };
// A hello from a trusted peer needs no code: the USB-C cable's peer, and loopback in the host build only
bool trusted_peer(Peer p, bool host_build);
// want and got equal and non-empty, compared in time that does not depend on where they differ (at most 64 characters)
bool code_equal(const char* want, const char* got);
// The hello check: trusted, or the right code
bool hello_allowed(Peer p, bool host_build, const char* want_code, const char* got_code);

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
};

struct Config {
  bool host_build = false;            // the Mac's host build: loopback is trusted
  uint16_t rate_hz = 60;              // streams, 1..240
  uint16_t timeout_s = 10;            // a hello target silent this long is dropped; 0: never
  bool has_fixed = false;             // a target from the settings, for a tool that cannot say hello: it never times out
  uint32_t fixed_ip = 0;
  uint16_t fixed_port = 9000;
};

// Streams (levels, morph, macros, ...): at most rate_hz a second, unchanged values skipped, but each stream at least once a
// second so a client that joined late or lost a packet recovers. Events do not pass through here.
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

struct Stats {
  uint32_t datagrams, hello, hello_refused, hello_limited, hello_bad, dumps, timeouts, ping, bye;
};

class Session {
 public:
  typedef void (*SendFn)(void* ctx, uint32_t ip, uint16_t port, const uint8_t* d, int n);
  Session(SendFn send, void* send_ctx, const Source& src, const char* version);

  void configure(const Config& c);
  const Config& config() const { return cfg_; }
  void set_on(bool on);                           // off: the target is dropped silently and nothing is answered
  bool on() const { return on_; }

  // A datagram from ip:port. want_code: the pairing code (null or empty: none set); only compared.
  void rx(uint32_t ip, uint16_t port, Peer peer, const uint8_t* d, int n, uint64_t now_us, const char* want_code);
  // Every pass of the task: the silence timeout (/sc/bye once), the 1 Hz /sc/hb
  void tick(uint64_t now_us);
  // The Rytm's link came back (its hello): the dump again, at most one a second
  void request_dump(uint64_t now_us);

  bool active() const { return on_ && target_valid(); }   // somebody is listening: sources send
  bool target(uint32_t* ip, uint16_t* port) const;
  // Events and streams are added here and flushed at the end of the pass; with nobody listening they go nowhere
  Packer& out() { return pk_; }
  void flush() { pk_.flush(); }
  StreamLimiter& streams() { return lim_; }
  // The client's /vis/scene name ("" none), printable ASCII, at most 47 characters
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
  struct Rx { Session* s; uint32_t ip; uint16_t port; Peer peer; uint64_t now; const char* want; bool from_target; } rx_ = {};
};

}  // namespace osc
}  // namespace core
