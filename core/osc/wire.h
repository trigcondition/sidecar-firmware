// core/osc/wire.h - OSC 1.0 on the wire for OSC OUT (docs/osc-out.md): encoder, decoder and the packer that builds
// UDP datagrams. Types i, f and s only (a decoder also skips b); every number big-endian; every string and blob
// padded with zeros to a multiple of 4. Portable, no sockets, no allocation, no clock: the Pi's UDP task and the
// Mac's tests call the same code. Nothing here ever reads past the end of a packet it was given.
#pragma once
#include <stdint.h>

namespace core {
namespace osc {

constexpr int kMaxPacket = 1400;   // one datagram: no IP fragments over the 1500-byte link
constexpr int kMaxArgs = 24;       // arguments of one decoded message (a track-name list has 12, levels 8)
constexpr int kMaxAddr = 96;       // an address built here

struct Arg {
  char t;           // 'i', 'f' or 's'
  int32_t i;
  float f;
  const char* s;    // a decoded string points into the packet; an encoded one must outlive the call
  static Arg I(int32_t v) { return Arg{'i', v, 0.0f, nullptr}; }
  static Arg F(float v) { return Arg{'f', 0, v, nullptr}; }
  static Arg S(const char* v) { return Arg{'s', 0, 0.0f, v}; }
};

// One message into buf: address, type tags, arguments. Returns the bytes written (a multiple of 4), 0 when it does not
// fit in cap, the address does not start with '/', or an argument is not i, f or s.
int encode_message(uint8_t* buf, int cap, const char* addr, const Arg* args, int n);

struct Message {
  const char* addr;   // into the packet, zero-terminated
  int argc;
  Arg arg[kMaxArgs];
};
typedef void (*MessageFn)(void* ctx, const Message& m);

// A datagram: one message, or a bundle (nested too, to a depth of 4) whose messages come in order. fn gets each message
// that decoded; one that does not (truncated, a type tag of unknown size, a string without its end) is skipped and the next
// element of its bundle is read; a bundle element with a bad size ends that bundle. Tags of known size that this layer does not
// use (T F N I, c r m, h t d, and the blob b) are skipped and kept in position as arguments of their own type, so a client that
// adds one to a message does not lose the message. Returns the messages delivered.
int decode_packet(const uint8_t* d, int len, MessageFn fn, void* ctx);

// Messages into datagrams of at most kMaxPacket bytes. A datagram with one message goes out as that message, one with more as
// a bundle (timetag 1: at once). add() sends the datagram it is filling first when the message would not fit, so a long
// list splits on a message boundary and order is kept. A message that cannot fit alone is dropped (counted).
class Packer {
 public:
  typedef void (*SendFn)(void* ctx, const uint8_t* d, int n);
  Packer(SendFn fn, void* ctx) : fn_(fn), ctx_(ctx) {}
  bool add(const char* addr, const Arg* args, int n);
  void flush();
  uint32_t packets() const { return packets_; }
  uint32_t messages() const { return messages_; }
  uint32_t dropped() const { return dropped_; }
  int pending() const { return count_; }
  void set_sink(SendFn fn, void* ctx) { fn_ = fn; ctx_ = ctx; }

 private:
  SendFn fn_;
  void* ctx_;
  uint8_t buf_[kMaxPacket];
  int len_ = 0;      // bytes in buf_ including the 16-byte bundle head once count_ > 0
  int count_ = 0;
  uint32_t packets_ = 0, messages_ = 0, dropped_ = 0;
};

}  // namespace osc
}  // namespace core
