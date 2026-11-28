// core/osc/wire.cpp - see wire.h.
#include "osc/wire.h"

#include <string.h>

namespace core {
namespace osc {

static constexpr int kHead = 16;   // "#bundle\0" and the timetag
static constexpr int kDepth = 4;

static inline int pad4(int n) { return (n + 3) & ~3; }

static inline void put32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
static inline uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// A zero-terminated string and its padding, at most cap bytes: the bytes used, 0 if it does not fit
static int put_str(uint8_t* p, int cap, const char* s) {
  int n = int(strlen(s));
  int need = pad4(n + 1);
  if (need > cap) return 0;
  memcpy(p, s, size_t(n));
  memset(p + n, 0, size_t(need - n));
  return need;
}

int encode_message(uint8_t* buf, int cap, const char* addr, const Arg* args, int n) {
  if (!addr || addr[0] != '/' || n < 0 || n > kMaxArgs || (n && !args)) return 0;
  int o = put_str(buf, cap, addr);
  if (!o) return 0;
  char tags[kMaxArgs + 2];
  tags[0] = ',';
  for (int k = 0; k < n; ++k) {
    if (args[k].t != 'i' && args[k].t != 'f' && args[k].t != 's') return 0;
    if (args[k].t == 's' && !args[k].s) return 0;
    tags[k + 1] = args[k].t;
  }
  tags[n + 1] = 0;
  int t = put_str(buf + o, cap - o, tags);
  if (!t) return 0;
  o += t;
  for (int k = 0; k < n; ++k) {
    if (args[k].t == 's') {
      int s = put_str(buf + o, cap - o, args[k].s);
      if (!s) return 0;
      o += s;
    } else {
      if (o + 4 > cap) return 0;
      uint32_t v;
      if (args[k].t == 'i') v = uint32_t(args[k].i);
      else memcpy(&v, &args[k].f, 4);
      put32(buf + o, v);
      o += 4;
    }
  }
  return o;
}

// The padded string at d[o..len): its length without the padding in *sl, the offset past it; -1 when it has no zero in
// the packet or its padding is cut off
static int take_str(const uint8_t* d, int len, int o, int* sl) {
  int e = o;
  while (e < len && d[e]) ++e;
  if (e >= len) return -1;
  int next = o + pad4(e - o + 1);
  if (next > len) return -1;
  *sl = e - o;
  return next;
}

// One message at d[0..len): delivered to fn; false when it is malformed
static bool decode_message(const uint8_t* d, int len, MessageFn fn, void* ctx) {
  if (len < 4 || d[0] != '/') return false;
  Message m;
  int sl = 0;
  int o = take_str(d, len, 0, &sl);
  if (o < 0) return false;
  m.addr = reinterpret_cast<const char*>(d);
  m.argc = 0;
  if (o == len) {   // no type tag string (old OSC): no arguments
    fn(ctx, m);
    return true;
  }
  if (d[o] != ',') return false;
  const char* tags = reinterpret_cast<const char*>(d + o);
  int tl = 0;
  int a = take_str(d, len, o, &tl);
  if (a < 0) return false;
  for (int k = 1; k < tl; ++k) {
    if (m.argc >= kMaxArgs) return false;
    Arg& g = m.arg[m.argc];
    g = Arg{tags[k], 0, 0.0f, nullptr};
    switch (tags[k]) {
      case 'i':
      case 'f': {
        if (a + 4 > len) return false;
        uint32_t v = get32(d + a);
        if (tags[k] == 'i') g.i = int32_t(v);
        else memcpy(&g.f, &v, 4);
        a += 4;
        break;
      }
      case 's': {
        int l2 = 0;
        int nx = take_str(d, len, a, &l2);
        if (nx < 0) return false;
        g.s = reinterpret_cast<const char*>(d + a);
        a = nx;
        break;
      }
      case 'b': {   // skipped, kept as an argument of type b so the positions stay
        if (a + 4 > len) return false;
        uint32_t bl = get32(d + a);
        if (bl > uint32_t(len - a - 4)) return false;
        int nx = a + 4 + pad4(int(bl));
        if (nx > len) return false;
        a = nx;
        break;
      }
      case 'T': case 'F': case 'N': case 'I': break;        // no data: skipped, kept as an argument so the positions stay
      case 'c': case 'r': case 'm':                         // 4 bytes
        if (a + 4 > len) return false;
        a += 4;
        break;
      case 'h': case 't': case 'd':                         // 8 bytes
        if (a + 8 > len) return false;
        a += 8;
        break;
      default: return false;
    }
    ++m.argc;
  }
  fn(ctx, m);
  return true;
}

static int decode_rec(const uint8_t* d, int len, MessageFn fn, void* ctx, int depth) {
  if (len >= 8 && memcmp(d, "#bundle", 8) == 0) {
    if (depth >= kDepth || len < kHead) return 0;
    int o = kHead, got = 0;
    while (o + 4 <= len) {
      uint32_t sz = get32(d + o);
      o += 4;
      if (sz == 0 || sz > uint32_t(len - o) || (sz & 3)) break;
      got += decode_rec(d + o, int(sz), fn, ctx, depth + 1);
      o += int(sz);
    }
    return got;
  }
  return decode_message(d, len, fn, ctx) ? 1 : 0;
}

int decode_packet(const uint8_t* d, int len, MessageFn fn, void* ctx) {
  if (!d || len <= 0 || !fn) return 0;
  return decode_rec(d, len, fn, ctx, 0);
}

bool Packer::add(const char* addr, const Arg* args, int n) {
  uint8_t tmp[kMaxPacket];
  int m = encode_message(tmp, kMaxPacket - kHead - 4, addr, args, n);
  if (!m) {
    ++dropped_;
    return false;
  }
  if (count_ > 0 && len_ + 4 + m > kMaxPacket) flush();
  if (count_ == 0) {
    memcpy(buf_, "#bundle", 8);
    memset(buf_ + 8, 0, 8);
    buf_[15] = 1;   // timetag 1: immediately
    len_ = kHead;
  }
  put32(buf_ + len_, uint32_t(m));
  memcpy(buf_ + len_ + 4, tmp, size_t(m));
  len_ += 4 + m;
  ++count_;
  ++messages_;
  return true;
}

void Packer::flush() {
  if (count_ == 0) return;
  if (count_ == 1) fn_(ctx_, buf_ + kHead + 4, len_ - kHead - 4);
  else fn_(ctx_, buf_, len_);
  ++packets_;
  count_ = 0;
  len_ = 0;
}

}  // namespace osc
}  // namespace core
