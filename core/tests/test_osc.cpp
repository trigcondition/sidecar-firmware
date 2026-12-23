// core/tests/test_osc.cpp - OSC OUT's portable layer (core/osc/): OSC 1.0 golden bytes and the decoder on bad and short input
// (a page of guard behind every packet: a read past its end is a crash), the packer's bundles and split at 1400 bytes, the
// stream rate limiter, the session (hello, repeated hello, replace, rate limit, pairing code, heartbeat, timeout, bye,
// ping, the state dump's order and its device rows), the address table, and the device ids in device::Profile.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "check.h"
#include "device/a4.h"
#include "device/device.h"
#include "device/digitakt.h"
#include "osc/addr.h"
#include "osc/session.h"
#include "osc/wire.h"

using namespace core;
using namespace core::osc;

typedef std::vector<uint8_t> Bytes;

static Bytes enc(const char* addr, std::vector<Arg> a) {
  uint8_t b[kMaxPacket];
  int n = encode_message(b, sizeof b, addr, a.data(), int(a.size()));
  CHECK(n > 0 && n % 4 == 0);
  return Bytes(b, b + n);
}
static Bytes hex(const char* s) {
  Bytes r;
  for (; s[0] && s[1]; s += 2) {
    r.push_back(uint8_t(strtol(std::string(s, 2).c_str(), nullptr, 16)));
  }
  return r;
}

// A packet laid against a protected page: its last byte is the last byte before a no-access page, so a read past the end faults
struct Guarded {
  uint8_t* base;
  size_t page;
  Guarded() {
    page = size_t(sysconf(_SC_PAGESIZE));
    base = static_cast<uint8_t*>(mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0));
    CHECK(base != MAP_FAILED);
    CHECK(mprotect(base + page, page, PROT_NONE) == 0);
  }
  ~Guarded() { munmap(base, 2 * page); }
  const uint8_t* put(const uint8_t* d, int n) {
    uint8_t* p = base + page - size_t(n);
    memcpy(p, d, size_t(n));
    return p;
  }
};

// What decode_packet delivered
struct Got {
  std::string addr;
  std::vector<Arg> a;
  std::vector<std::string> s;   // the strings, copied (Arg::s points into the packet)
};
static void collect(void* ctx, const Message& m) {
  Got g;
  g.addr = m.addr;
  for (int k = 0; k < m.argc; ++k) {
    g.a.push_back(m.arg[k]);
    g.s.push_back(m.arg[k].t == 's' ? m.arg[k].s : "");
  }
  static_cast<std::vector<Got>*>(ctx)->push_back(g);
}
static std::vector<Got> parse(const Bytes& b) {
  std::vector<Got> v;
  decode_packet(b.data(), int(b.size()), collect, &v);
  return v;
}

static void test_encode_golden() {
  CHECK(enc("/sc/hb", {Arg::I(3)}) == hex("2f73632f68620000""2c690000""00000003"));
  CHECK(enc("/a", {Arg::F(1.0f)}) == hex("2f610000""2c660000""3f800000"));
  CHECK(enc("/sc/hello", {Arg::I(9000)}) == hex("2f73632f68656c6c6f000000""2c690000""00002328"));
  CHECK(enc("/s", {Arg::S("hi")}) == hex("2f730000""2c730000""68690000"));
  CHECK(enc("/s", {Arg::S("abc")}) == hex("2f730000""2c730000""61626300"));          // 3 chars + the zero fill one word
  CHECK(enc("/s", {Arg::S("abcd")}) == hex("2f730000""2c730000""6162636400000000")); // 4 chars + the zero: a whole extra word
  CHECK(enc("/abc", {}) == hex("2f616263""00000000""2c000000"));                     // address of 4: a word of zeros
  CHECK(enc("/x", {Arg::I(-2), Arg::F(-0.5f), Arg::S("")}) == hex("2f780000""2c696673""00000000""fffffffe""bf000000""00000000"));
  CHECK(enc("/m", {Arg::I(1), Arg::I(2), Arg::I(3)}) == hex("2f6d0000""2c696969""00000000""00000001""00000002""00000003"));
  // refusals
  uint8_t b[64];
  CHECK(encode_message(b, sizeof b, "nope", nullptr, 0) == 0);
  CHECK(encode_message(b, 8, "/sc/hb", nullptr, 0) == 0);             // does not fit
  Arg bad = {'x', 0, 0, nullptr};
  CHECK(encode_message(b, sizeof b, "/a", &bad, 1) == 0);
  CHECK(encode_message(b, sizeof b, "/a", nullptr, 1) == 0);
  Arg ns = Arg::S(nullptr);
  CHECK(encode_message(b, sizeof b, "/a", &ns, 1) == 0);
  // exactly full
  int n = encode_message(b, sizeof b, "/a", nullptr, 0);
  CHECK(n == 8);
  CHECK(encode_message(b, 8, "/a", nullptr, 0) == 8);
  CHECK(encode_message(b, 7, "/a", nullptr, 0) == 0);
}

static void test_decode() {
  std::vector<Got> v = parse(enc("/x", {Arg::I(-2), Arg::F(-0.5f), Arg::S("hello"), Arg::I(7)}));
  CHECK(v.size() == 1 && v[0].addr == "/x" && v[0].a.size() == 4);
  CHECK(v[0].a[0].t == 'i' && v[0].a[0].i == -2);
  CHECK(v[0].a[1].t == 'f' && v[0].a[1].f == -0.5f);
  CHECK(v[0].a[2].t == 's' && v[0].s[2] == "hello");
  CHECK(v[0].a[3].i == 7);
  // a client's hello
  v = parse(hex("2f73632f68656c6c6f000000""2c690000""00002328"));
  CHECK(v.size() == 1 && v[0].addr == "/sc/hello" && v[0].a.size() == 1 && v[0].a[0].i == 9000);
  // no type tag string (old OSC): no arguments
  Bytes old = hex("2f73632f68620000");
  v = parse(old);
  CHECK(v.size() == 1 && v[0].addr == "/sc/hb" && v[0].a.empty());
  // a blob is skipped but kept in position
  v = parse(hex("2f620000""2c626900""00000003aabbcc00""00000009"));
  CHECK(v.size() == 1 && v[0].a.size() == 2 && v[0].a[0].t == 'b' && v[0].a[1].i == 9);
  // unknown tag, bad address, empty: nothing
  CHECK(parse(hex("2f610000""2c740000")).empty());
  CHECK(parse(hex("61626364""00000000")).empty());
  CHECK(parse(Bytes()).empty());
  // bundle with two messages, the second with a size past the end: the first is delivered, the rest dropped
  Bytes m1 = enc("/a", {Arg::I(1)}), m2 = enc("/b", {Arg::I(2)});
  Bytes bun = hex("2362756e646c6500""0000000000000001");
  auto put_size = [&](Bytes& b, uint32_t n) { for (int s = 24; s >= 0; s -= 8) b.push_back(uint8_t(n >> s)); };
  put_size(bun, uint32_t(m1.size())); bun.insert(bun.end(), m1.begin(), m1.end());
  put_size(bun, uint32_t(m2.size())); bun.insert(bun.end(), m2.begin(), m2.end());
  v = parse(bun);
  CHECK(v.size() == 2 && v[0].addr == "/a" && v[1].addr == "/b");
  Bytes cut = bun;
  cut.resize(bun.size() - 4);
  v = parse(cut);
  CHECK(v.size() == 1 && v[0].addr == "/a");
  // nested bundle
  Bytes outer = hex("2362756e646c6500""0000000000000001");
  put_size(outer, uint32_t(bun.size()));
  outer.insert(outer.end(), bun.begin(), bun.end());
  put_size(outer, uint32_t(m1.size())); outer.insert(outer.end(), m1.begin(), m1.end());
  v = parse(outer);
  CHECK(v.size() == 3 && v[0].addr == "/a" && v[1].addr == "/b" && v[2].addr == "/a");
  // nesting: four bundles around a message still deliver, five do not
  auto nest = [&](int levels) {
    Bytes deep = m1;
    for (int k = 0; k < levels; ++k) {
      Bytes w = hex("2362756e646c6500""0000000000000001");
      put_size(w, uint32_t(deep.size()));
      w.insert(w.end(), deep.begin(), deep.end());
      deep = w;
    }
    return deep;
  };
  CHECK(parse(nest(1)).size() == 1 && parse(nest(4)).size() == 1);
  CHECK(parse(nest(5)).empty() && parse(nest(6)).empty());
  // type tags of known size that are not used are skipped, the message survives (T, h, c in position)
  v = parse(hex("2f78000000""2c54686369000000""0000000000000005""0000000000000007""41424344""0000002a"));
  CHECK(v.empty());   // (the address above is not padded: this packet is malformed)
  v = parse(hex("2f780000""2c5468636900""0000""0000000000000005""41424344""0000002a"));
  CHECK(v.size() == 1 && v[0].a.size() == 4 && v[0].a[0].t == 'T' && v[0].a[1].t == 'h' && v[0].a[2].t == 'c' && v[0].a[3].t == 'i' && v[0].a[3].i == 42);
  v = parse(hex("2f73632f68656c6c6f000000""2c695400""00002328"));   // a hello with a trailing T
  CHECK(v.size() == 1 && v[0].a[0].i == 9000);
  CHECK(parse(hex("2f780000""2c680000""00000000")).empty());   // h needs its 8 bytes
}

static uint32_t g_rng = 0x12345678;
static uint32_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }

static void sink(void*, const Message&) {}

static void test_decode_never_overreads() {
  Guarded g;
  std::vector<Bytes> seeds;
  seeds.push_back(enc("/sc/hello", {Arg::I(9000), Arg::S("123456")}));
  seeds.push_back(enc("/x", {Arg::I(1), Arg::F(2), Arg::S("abcdefg"), Arg::S("")}));
  seeds.push_back(hex("2f620000""2c626900""00000003aabbcc00""00000009"));
  Bytes m1 = enc("/a", {Arg::I(1)}), m2 = enc("/bb", {Arg::S("zz")});
  Bytes bun = hex("2362756e646c6500""0000000000000001");
  for (const Bytes* m : {&m1, &m2}) {
    for (int s = 24; s >= 0; s -= 8) bun.push_back(uint8_t(m->size() >> s));
    bun.insert(bun.end(), m->begin(), m->end());
  }
  seeds.push_back(bun);
  // every prefix of every seed
  for (const Bytes& s : seeds)
    for (size_t n = 0; n <= s.size(); ++n) decode_packet(g.put(s.data(), int(n)), int(n), sink, nullptr);
  // random damage: bytes, sizes, tags
  for (int it = 0; it < 30000; ++it) {
    Bytes s = seeds[rnd() % seeds.size()];
    int flips = 1 + int(rnd() % 4);
    for (int f = 0; f < flips; ++f) s[rnd() % s.size()] = uint8_t(rnd());
    size_t n = rnd() % (s.size() + 1);
    decode_packet(g.put(s.data(), int(n)), int(n), sink, nullptr);
  }
  // pure noise
  for (int it = 0; it < 5000; ++it) {
    Bytes s(rnd() % 80);
    for (auto& b : s) b = uint8_t(rnd());
    decode_packet(g.put(s.data(), int(s.size())), int(s.size()), sink, nullptr);
  }
  // a string with its zero missing: never delivered
  Bytes nz = hex("2f730000""2c730000""61626364");
  CHECK(parse(nz).empty());
  // too many arguments: refused, not overrun
  std::string tags = ",";
  Bytes big = hex("2f610000");
  for (int k = 0; k < kMaxArgs + 3; ++k) tags += 'i';
  big.insert(big.end(), tags.begin(), tags.end());
  big.resize(big.size() + 4 - big.size() % 4, 0);
  big.resize(big.size() + 4 * (kMaxArgs + 3), 0);
  CHECK(parse(big).empty());
}

static void test_packer() {
  struct S { std::vector<Bytes> p; } s;
  Packer pk([](void* c, const uint8_t* d, int n) { static_cast<S*>(c)->p.push_back(Bytes(d, d + n)); }, &s);
  // one message goes out as itself
  CHECK(pk.add("/sc/hb", nullptr, 0));
  pk.flush();
  CHECK(s.p.size() == 1 && s.p[0] == enc("/sc/hb", {}));
  // several: a bundle with timetag 1
  s.p.clear();
  pk.add("/a", nullptr, 0);
  pk.add("/b", nullptr, 0);
  pk.flush();
  CHECK(s.p.size() == 1 && !memcmp(s.p[0].data(), "#bundle", 8));
  Bytes tt(s.p[0].begin() + 8, s.p[0].begin() + 16);
  CHECK(tt == hex("0000000000000001"));
  std::vector<Got> v = parse(s.p[0]);
  CHECK(v.size() == 2 && v[0].addr == "/a" && v[1].addr == "/b");
  CHECK(pk.pending() == 0);
  pk.flush();   // nothing pending: nothing sent
  CHECK(s.p.size() == 1);
  // a long list splits at a message boundary, every datagram <= 1400, order kept
  s.p.clear();
  for (int k = 0; k < 400; ++k) {
    Arg a[] = {Arg::I(k), Arg::F(float(k)), Arg::S("some text to fill")};
    CHECK(pk.add("/sc/seq", a, 3));
  }
  pk.flush();
  CHECK(s.p.size() > 3);
  int next = 0;
  for (const Bytes& p : s.p) {
    CHECK(p.size() <= size_t(kMaxPacket));
    for (const Got& g : parse(p)) {
      CHECK(g.addr == "/sc/seq" && g.a[0].i == next);
      ++next;
    }
  }
  CHECK(next == 400);
  // a datagram filled to the byte: 1400 exactly is allowed, never more
  s.p.clear();
  uint32_t drop0 = pk.dropped();
  std::string big(1380, 'x');
  Arg a[] = {Arg::S(big.c_str())};
  CHECK(!pk.add("/z", a, 1));   // alone it does not fit with the bundle head
  CHECK(pk.dropped() == drop0 + 1);
  std::string ok(1300, 'x');
  Arg b[] = {Arg::S(ok.c_str())};
  CHECK(pk.add("/z", b, 1));
  pk.flush();
  CHECK(s.p.size() == 1 && s.p[0].size() <= size_t(kMaxPacket));
  // with a too-long message in the middle the others still go, in order
  s.p.clear();
  pk.add("/a", nullptr, 0);
  pk.add("/z", a, 1);
  pk.add("/b", nullptr, 0);
  pk.flush();
  v = parse(s.p[0]);
  CHECK(s.p.size() == 1 && v.size() == 2 && v[0].addr == "/a" && v[1].addr == "/b");
}

static void test_addresses() {
  char b[kMaxAddr];
  CHECK(dev_addr(b, sizeof b, "rytm", kTrkTrig, 3) && !strcmp(b, "/sc/dev/rytm/trk/3/trig"));
  CHECK(dev_addr(b, sizeof b, "rytm", kTrkEnd, 12) && !strcmp(b, "/sc/dev/rytm/trk/12/end"));
  CHECK(dev_addr(b, sizeof b, "dt", kTrkMute, 1) && !strcmp(b, "/sc/dev/dt/trk/1/mute"));
  CHECK(dev_addr(b, sizeof b, "a4", kPattern) && !strcmp(b, "/sc/dev/a4/pattern"));
  CHECK(dev_addr(b, sizeof b, "a4", kPatternNext) && !strcmp(b, "/sc/dev/a4/pattern/next"));
  CHECK(dev_addr(b, sizeof b, "rytm", kScene) && !strcmp(b, "/sc/dev/rytm/scene"));
  CHECK(dev_addr(b, sizeof b, "rytm", kMorph) && !strcmp(b, "/sc/dev/rytm/morph"));
  CHECK(dev_addr(b, sizeof b, "rytm", kMacro, 5) && !strcmp(b, "/sc/dev/rytm/macro/5"));
  CHECK(dev_addr(b, sizeof b, "rytm", kLevels) && !strcmp(b, "/sc/dev/rytm/levels"));
  CHECK(dev_addr(b, sizeof b, "rytm", kMaster) && !strcmp(b, "/sc/dev/rytm/master"));
  CHECK(dev_addr(b, sizeof b, "rytm", kStateTracks) && !strcmp(b, "/sc/dev/rytm/state/tracks"));
  CHECK(dev_addr(b, sizeof b, "my_box-2", kScene) && !strcmp(b, "/sc/dev/my_box-2/scene"));
  CHECK(!dev_addr(b, sizeof b, "Rytm", kScene));            // uppercase
  CHECK(!dev_addr(b, sizeof b, "a/b", kScene));
  CHECK(!dev_addr(b, sizeof b, "", kScene));
  CHECK(!dev_addr(b, sizeof b, nullptr, kScene));
  CHECK(!dev_addr(b, 10, "rytm", kScene));                  // does not fit
  CHECK(vis_trig_addr(b, sizeof b, 4) && !strcmp(b, "/sc/vis/4/trig"));
  CHECK(vis_val_addr(b, sizeof b, 8, 2) && !strcmp(b, "/sc/vis/8/val/2"));
  // the messages: shape of each
  struct S { std::vector<Bytes> p; } s;
  Packer pk([](void* c, const uint8_t* d, int n) { static_cast<S*>(c)->p.push_back(Bytes(d, d + n)); }, &s);
  add_trk_trig(pk, "rytm", 2, 36, 0.5f, 0.0f, 0.0f);
  pk.flush();
  CHECK(s.p[0] == enc("/sc/dev/rytm/trk/2/trig", {Arg::I(36), Arg::F(0.5f), Arg::F(0), Arg::F(0)}));
  s.p.clear();
  add_trk_end(pk, "rytm", 2, 36, 1.5f);
  add_pattern_next(pk, "rytm", -1, -1, -1);
  add_morph(pk, "rytm", 0.25f, 1, 2);
  add_pos(pk, 4, 3, 2);
  add_transport(pk, 1, 127.0f);
  add_hello_ack(pk, "0.6.0", 12, 8, 8, 1);
  pk.flush();
  std::vector<Got> v = parse(s.p[0]);
  CHECK(v.size() == 6);
  CHECK(v[0].addr == "/sc/dev/rytm/trk/2/end" && v[0].a[0].i == 36 && v[0].a[1].f == 1.5f);
  CHECK(v[1].addr == "/sc/dev/rytm/pattern/next" && v[1].a[0].i == -1 && v[1].a[2].i == -1);
  CHECK(v[2].addr == "/sc/dev/rytm/morph" && v[2].a[0].f == 0.25f && v[2].a[2].i == 2);
  CHECK(v[3].addr == "/sc/pos" && v[3].a[0].i == 4 && v[3].a[1].i == 3 && v[3].a[2].i == 2);
  CHECK(v[4].addr == "/sc/transport" && v[4].a[0].i == 1 && v[4].a[1].f == 127.0f);
  CHECK(v[5].addr == "/sc/hello/ack" && v[5].s[0] == "0.6.0" && v[5].a[1].i == kProto && v[5].a[5].i == 1);
  // a bad id adds nothing
  CHECK(!add_scene(pk, "Bad Id", 1));
  CHECK(pk.pending() == 0);
}

static void test_limiter() {
  StreamLimiter lim;
  float v[2] = {0, 0};
  // 60 Hz, a value that changes every ms, offered every ms for 10 s: 60 a second
  int sent = 0;
  for (uint64_t t = 0; t < 10000000; t += 1000) {
    v[0] = float(t / 1000);
    if (lim.offer(1, v, 2, t)) ++sent;
  }
  CHECK(sent >= 599 && sent <= 601);
  // unchanged: once at the start, once a second after
  lim.reset();
  std::vector<uint64_t> at;
  for (uint64_t t = 0; t < 3500000; t += 1000) if (lim.offer(2, v, 2, t)) at.push_back(t);
  CHECK(at.size() == 4 && at[0] == 0 && at[1] >= 1000000 && at[1] < 1017000 && at[2] >= 2000000 && at[3] >= 3000000);
  // a change goes out within one period of the last send, not later
  lim.reset();
  CHECK(lim.offer(3, v, 2, 5000000));
  v[1] = 0.5f;
  CHECK(!lim.offer(3, v, 2, 5005000));                // inside the period
  CHECK(lim.offer(3, v, 2, 5017000));
  CHECK(!lim.offer(3, v, 2, 5018000));                // same values again
  // streams do not hold each other back
  CHECK(lim.offer(4, v, 2, 5017000));
  // a different count is a change
  float w[3] = {0, 0.5f, 0};
  CHECK(lim.offer(3, w, 3, 5100000));
  // other rates
  lim.set_rate(30);
  lim.reset();
  sent = 0;
  for (uint64_t t = 0; t < 4000000; t += 1000) { v[0] = float(t); if (lim.offer(5, v, 2, t)) ++sent; }
  CHECK(sent >= 119 && sent <= 121);
  lim.set_rate(120);
  lim.reset();
  sent = 0;
  for (uint64_t t = 0; t < 2000000; t += 1000) { v[0] = float(t); if (lim.offer(5, v, 2, t)) ++sent; }
  CHECK(sent >= 239 && sent <= 242);
  lim.set_rate(0);
  CHECK(lim.rate() == 1);
  lim.set_rate(1000);
  CHECK(lim.rate() == 240);
  // a late pass does not make a burst
  lim.set_rate(60);
  lim.reset();
  CHECK(lim.offer(6, v, 2, 0));
  v[0] = -1;
  CHECK(lim.offer(6, v, 2, 500000));
  v[0] = -2;
  CHECK(!lim.offer(6, v, 2, 500001));
  // bad ids and counts
  CHECK(!lim.offer(-1, v, 2, 0) && !lim.offer(StreamLimiter::kMaxStreams, v, 2, 0) && !lim.offer(0, v, StreamLimiter::kMaxVals + 1, 0));
}

// ---- the session ----
struct Sent { uint32_t ip; uint16_t port; Bytes d; };
struct World {
  std::vector<Sent> out;
  DevView dev[kMaxDev];
  int ndev = 1;
  GlobalView g;
  Source src;
  CodeGate gate;
  uint64_t clock = 0;          // the time of the call in progress (the hook's clock)
  const char* want = "424242";   // the Sidecar's code (null or "": none set)
  World() {
    memset(&g, 0, sizeof g);
    g.transport = 1; g.bpm = 127; g.bar = 3; g.beat = 2; g.step = 1;
    for (int k = 0; k < kVoices; ++k) g.voice[k] = 0.1f * float(k);
    for (int k = 0; k < kMaxDev; ++k) fill_rytm(dev[k], k == 0 ? "rytm" : k == 1 ? "rytm2" : k == 2 ? "rytm3" : "rytm4");
    src.ctx = this;
    src.ndev = [](void* c) { return static_cast<World*>(c)->ndev; };
    src.dev = [](void* c, int k, DevView* v) { *v = static_cast<World*>(c)->dev[k]; return true; };
    src.global = [](void* c, GlobalView* gv) { *gv = static_cast<World*>(c)->g; return true; };
    src.check_code = [](void* c, uint32_t ip, const char* got) {
      World* w = static_cast<World*>(c);
      return w->gate.check(ip, w->want, got, uint32_t(w->clock / 1000));
    };
  }
  static void fill_rytm(DevView& d, const char* id) {
    memset(&d, 0, sizeof d);
    static const char* const names[] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
    d.id = id; d.model = "Analog Rytm MKII"; d.ntracks = 12; d.nstems = 8; d.features = kFeatAll;
    for (int k = 0; k < 12; ++k) d.track_name[k] = names[k];
    d.bank = 1; d.pattern = 5; d.next_bank = 2; d.next_pattern = 1; d.next_at_bar = 9;
    d.scene = 3; d.morph = 0.5f; d.morph_a = 1; d.morph_b = 2; d.nmacro = 2; d.macro[0] = 0.25f; d.macro[1] = 0.75f;
    d.muted = 0x5;
    for (int k = 0; k < 8; ++k) d.levels[k] = 0.05f * float(k);
    d.master_l = 0.4f; d.master_r = 0.5f;
  }
};
static void world_send(void* c, uint32_t ip, uint16_t port, const uint8_t* d, int n) {
  static_cast<World*>(c)->out.push_back(Sent{ip, port, Bytes(d, d + n)});
}
static constexpr uint32_t kMac = 0xAC1F4D02, kOther = 0xC0A80017, kLoop = 0x7F000001;
static constexpr uint64_t kS = 1000000;

static Bytes hello_pkt(int port, const char* code = nullptr) {
  if (code) return enc(kHello, {Arg::I(port), Arg::S(code)});
  return enc(kHello, {Arg::I(port)});
}
// the addresses of everything sent since `from`, in order (bundles unpacked)
static std::vector<std::string> addrs(const World& w, size_t from = 0, std::vector<Got>* all = nullptr) {
  std::vector<std::string> r;
  for (size_t k = from; k < w.out.size(); ++k)
    for (const Got& g : parse(w.out[k].d)) {
      r.push_back(g.addr);
      if (all) all->push_back(g);
    }
  return r;
}

static void test_pairing() {
  CHECK(code_equal("123456", "123456"));
  CHECK(!code_equal("123456", "123457"));
  CHECK(!code_equal("123456", "12345"));
  CHECK(!code_equal("123456", "1234567"));
  CHECK(!code_equal("", ""));
  CHECK(!code_equal("123456", ""));
  CHECK(!code_equal("", "123456"));
  CHECK(!code_equal(nullptr, "123456"));
  CHECK(!code_equal("123456", nullptr));
  std::string long65(65, '1'), long64(64, '1');
  CHECK(!code_equal(long65.c_str(), long65.c_str()));
  CHECK(code_equal(long64.c_str(), long64.c_str()));
  CHECK(trusted_peer(Peer::kUsbC));
  CHECK(trusted_peer(Peer::kLoopback));   // this test is the host build (SIDECAR_OSC_HOST_TRUST); test_osc_nohost is the Pi's
  CHECK(!trusted_peer(Peer::kOther));
}

static void test_dump_order() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  Config c;
  s.configure(c);
  s.set_on(true);
  CHECK(!s.active());
  Bytes h = hello_pkt(9000);
  w.clock = kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), kS);
  CHECK(s.active());
  CHECK(w.out.size() >= 1);
  for (const Sent& x : w.out) CHECK(x.ip == kMac && x.port == 9000 && x.d.size() <= size_t(kMaxPacket));
  std::vector<Got> all;
  std::vector<std::string> a = addrs(w, 0, &all);
  std::vector<std::string> want = {"/sc/hello/ack", "/sc/state/dev", "/sc/dev/rytm/state/tracks", "/sc/transport", "/sc/pos",
                                   "/sc/dev/rytm/pattern", "/sc/dev/rytm/pattern/next", "/sc/dev/rytm/scene", "/sc/dev/rytm/morph",
                                   "/sc/dev/rytm/macro/1", "/sc/dev/rytm/macro/2"};
  for (int t = 1; t <= 12; ++t) want.push_back("/sc/dev/rytm/trk/" + std::to_string(t) + "/mute");
  want.push_back("/sc/dev/rytm/levels");
  want.push_back("/sc/dev/rytm/master");
  want.push_back("/sc/voice/levels");
  CHECK(a == want);
  // the contents
  CHECK(all[0].s[0] == "0.6.0" && all[0].a[1].i == 1 && all[0].a[2].i == 12 && all[0].a[3].i == 8 && all[0].a[4].i == 8 && all[0].a[5].i == 1);
  CHECK(all[1].s[0] == "rytm" && all[1].s[1] == "Analog Rytm MKII" && all[1].a[2].i == 12 && all[1].a[3].i == 8 && uint32_t(all[1].a[4].i) == kFeatAll);
  CHECK(all[2].a.size() == 12 && all[2].s[0] == "BD" && all[2].s[11] == "CB");
  CHECK(all[3].a[0].i == 1 && all[3].a[1].f == 127.0f);
  CHECK(all[4].a[0].i == 3 && all[4].a[1].i == 2 && all[4].a[2].i == 1);
  CHECK(all[5].a[0].i == 1 && all[5].a[1].i == 5);
  CHECK(all[6].a[0].i == 2 && all[6].a[1].i == 1 && all[6].a[2].i == 9);
  CHECK(all[7].a[0].i == 3);
  CHECK(all[8].a[0].f == 0.5f && all[8].a[1].i == 1 && all[8].a[2].i == 2);
  CHECK(all[9].a[0].f == 0.25f && all[10].a[0].f == 0.75f);
  CHECK(all[11].a[0].i == 1 && all[12].a[0].i == 0 && all[13].a[0].i == 1 && all[14].a[0].i == 0);   // mutes 0x5: tracks 1 and 3
  CHECK(all[23 + 0].addr == "/sc/dev/rytm/levels" && all[23].a.size() == 8 && all[23].a[7].f == 0.35f);
  CHECK(all[24].a[0].f == 0.4f && all[24].a[1].f == 0.5f);
  CHECK(all[25].a.size() == 8 && all[25].a[3].f == 0.3f);
  // the Digitakt and the A4: rows, trig and end only, no per-device state
  World w2;
  memset(&w2.dev[0], 0, sizeof w2.dev[0]);
  w2.dev[0].id = "dt"; w2.dev[0].model = "Digitakt mk1"; w2.dev[0].ntracks = 8; w2.dev[0].nstems = 0;
  w2.dev[0].features = kFeatTrig | kFeatEnd;
  Session s2(world_send, &w2, w2.src, "0.6.0");
  s2.set_on(true);
  w2.clock = kS; w2.want = nullptr;
  s2.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), kS);
  CHECK(addrs(w2) == (std::vector<std::string>{"/sc/hello/ack", "/sc/state/dev", "/sc/transport", "/sc/pos", "/sc/voice/levels"}));
  // several devices: ndev, a row each, the ack from the first, and the dump splits at 1400 bytes in order
  World w3;
  w3.ndev = 4;
  Session s3(world_send, &w3, w3.src, "0.6.0");
  s3.set_on(true);
  w3.clock = kS; w3.want = nullptr;
  s3.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), kS);
  CHECK(w3.out.size() >= 2);
  size_t tot = 0;
  for (const Sent& x : w3.out) { CHECK(x.d.size() <= size_t(kMaxPacket)); tot += x.d.size(); }
  CHECK(tot > size_t(kMaxPacket));
  std::vector<Got> g3;
  std::vector<std::string> a3 = addrs(w3, 0, &g3);
  CHECK(a3[0] == "/sc/hello/ack" && g3[0].a[5].i == 4);
  int rows = 0;
  for (auto& x : a3) rows += x == "/sc/state/dev";
  CHECK(rows == 4);
  CHECK(a3[1] == "/sc/state/dev" && a3[4] == "/sc/state/dev" && a3[5] == "/sc/dev/rytm/state/tracks");
  CHECK(a3.back() == "/sc/voice/levels");
  // a device with a bad id is left out; ndev counts the rest
  World w4;
  w4.ndev = 2;
  w4.dev[1].id = "Bad Id";
  Session s4(world_send, &w4, w4.src, "0.6.0");
  s4.set_on(true);
  w4.clock = kS; w4.want = nullptr;
  s4.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), kS);
  std::vector<Got> g4;
  addrs(w4, 0, &g4);
  CHECK(g4[0].a[5].i == 1);
}

static void test_hello_logic() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  Config c;
  s.configure(c);
  // off: nothing is answered
  Bytes h = hello_pkt(9000);
  w.clock = kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), kS);
  CHECK(w.out.empty() && !s.active());
  s.set_on(true);
  // no code and a wrong code from a stranger: refused, silent, and each charged to the pairing gate
  Bytes hn = hello_pkt(9000), hw = hello_pkt(9000, "000000"), hr = hello_pkt(9000, "424242");
  w.clock = 2 * kS; w.want = "424242";
  s.rx(kOther, 5555, Peer::kOther, hn.data(), int(hn.size()), 2 * kS);
  w.clock = 4 * kS;
  s.rx(kOther, 5555, Peer::kOther, hw.data(), int(hw.size()), 4 * kS);
  CHECK(w.out.empty() && !s.active() && s.stats().hello_refused == 2);
  // no code set on the Sidecar: a stranger can never get in, with a code or without
  w.clock = 10 * kS; w.want = "";
  s.rx(kOther + 1, 5555, Peer::kOther, hr.data(), int(hr.size()), 10 * kS);
  w.clock = 12 * kS; w.want = nullptr;
  s.rx(kOther + 1, 5555, Peer::kOther, hr.data(), int(hr.size()), 12 * kS);
  CHECK(w.out.empty() && s.stats().hello_refused == 4);
  // the host build (this one) trusts loopback; the Pi's build does not (test_osc_nohost)
  // the right code: accepted; the code is nowhere in what went out
  w.clock = 20 * kS; w.want = "424242";
  s.rx(kOther, 6000, Peer::kOther, hr.data(), int(hr.size()), 20 * kS);
  CHECK(s.active() && !w.out.empty());
  for (const Sent& x : w.out) {
    CHECK(x.ip == kOther && x.port == 9000);
    CHECK(std::string(x.d.begin(), x.d.end()).find("424242") == std::string::npos);
  }
  uint32_t ip; uint16_t port;
  CHECK(s.target(&ip, &port) && ip == kOther && port == 9000);
  // loopback needs no code here
  World wh;
  Session sh(world_send, &wh, wh.src, "0.6.0");
  sh.set_on(true);
  wh.clock = kS; wh.want = nullptr;
  sh.rx(kLoop, 5555, Peer::kLoopback, hn.data(), int(hn.size()), kS);
  CHECK(wh.gate.check(kLoop, "1", "1", 99999));   // (the gate was never charged)
  CHECK(sh.active() && !wh.out.empty() && wh.out[0].ip == kLoop);
  // bad hello (no port, a float port): counted, no target
  World w5;
  Session s5(world_send, &w5, w5.src, "0.6.0");
  s5.set_on(true);
  Bytes nop = enc(kHello, {}), fp = enc(kHello, {Arg::F(9000)});
  w5.clock = kS; w5.want = nullptr;
  s5.rx(kMac, 1, Peer::kUsbC, nop.data(), int(nop.size()), kS);
  w5.clock = 3 * kS; w5.want = nullptr;
  s5.rx(kMac, 1, Peer::kUsbC, fp.data(), int(fp.size()), 3 * kS);
  CHECK(!s5.active() && s5.stats().hello_bad == 2);
  // the port is clamped to 1024..65535
  Bytes lo = hello_pkt(80), hi = hello_pkt(99999);
  w5.clock = 5 * kS; w5.want = nullptr;
  s5.rx(kMac, 1, Peer::kUsbC, lo.data(), int(lo.size()), 5 * kS);
  CHECK(s5.target(&ip, &port) && port == 1024);
  w5.clock = 7 * kS; w5.want = nullptr;
  s5.rx(kMac, 1, Peer::kUsbC, hi.data(), int(hi.size()), 7 * kS);
  CHECK(s5.target(&ip, &port) && port == 65535);
}

static void test_repeat_replace_limit() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  s.set_on(true);
  Bytes h = hello_pkt(9000);
  w.clock = 10 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 10 * kS);
  size_t first = w.out.size();
  CHECK(first >= 1);
  // a stream value is known to the limiter
  float v[2] = {1, 2};
  CHECK(s.streams().offer(1, v, 2, 10 * kS));
  CHECK(!s.streams().offer(1, v, 2, 10 * kS + 20000));
  // a repeated hello inside a second: nothing
  w.clock = 10 * kS + 500000; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 10 * kS + 500000);
  CHECK(w.out.size() == first && s.stats().hello_limited == 1);
  // after a second: the dump again, target and streams unchanged (the limiter was not reset)
  CHECK(s.streams().offer(1, v, 2, 11 * kS));        // (its once-a-second refresh)
  w.clock = 11 * kS + 1; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 11 * kS + 1);
  CHECK(w.out.size() == 2 * first);
  std::vector<std::string> aa = addrs(w, 0), a2 = addrs(w, first);
  CHECK(aa.size() == 2 * a2.size() && std::vector<std::string>(aa.begin(), aa.begin() + long(a2.size())) == a2);
  CHECK(!s.streams().offer(1, v, 2, 11 * kS + 100));
  uint32_t ip; uint16_t port;
  CHECK(s.target(&ip, &port) && ip == kMac && port == 9000);
  // a different port from the same peer replaces the target (and resets the streams)
  Bytes h2 = hello_pkt(9100);
  w.clock = 13 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h2.data(), int(h2.size()), 13 * kS);
  CHECK(s.target(&ip, &port) && port == 9100);
  CHECK(w.out.back().port == 9100);
  CHECK(s.streams().offer(1, v, 2, 13 * kS + 100));
  // and within a second of that, yet another hello is ignored: still 9100
  Bytes h3 = hello_pkt(9200);
  w.clock = 13 * kS + 900000; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h3.data(), int(h3.size()), 13 * kS + 900000);
  CHECK(s.target(&ip, &port) && port == 9100);
  // another computer after the second takes over
  w.clock = 15 * kS; w.want = nullptr;
  s.rx(kOther, 5555, Peer::kUsbC, h3.data(), int(h3.size()), 15 * kS);
  CHECK(s.target(&ip, &port) && ip == kOther && port == 9200);
  // dumps from the link coming back: at most one a second
  size_t before = w.out.size();
  s.request_dump(15 * kS + 100);
  CHECK(w.out.size() == before);
  s.request_dump(16 * kS + 100);
  CHECK(w.out.size() > before);
  size_t b2 = w.out.size();
  s.request_dump(16 * kS + 200);
  CHECK(w.out.size() == b2);
  // hello from a client with a code it need not send, on the cable
  Bytes hc = hello_pkt(9300, "whatever");
  w.clock = 20 * kS; w.want = nullptr;
  s.rx(kOther, 5555, Peer::kUsbC, hc.data(), int(hc.size()), 20 * kS);
  CHECK(s.target(&ip, &port) && port == 9300);
}

static void test_heartbeat_timeout_bye() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  Config c;
  c.timeout_s = 10;
  s.configure(c);
  s.set_on(true);
  Bytes h = hello_pkt(9000);
  uint64_t t = 100 * kS;
  w.clock = t; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), t);
  w.out.clear();
  // 1 Hz /sc/hb, uptime counts from the first tick
  s.tick(t);
  CHECK(addrs(w) == std::vector<std::string>{"/sc/hb"});
  uint64_t t0 = t;
  for (; t < t0 + 3 * kS; t += 100000) s.tick(t);
  int hb = 0;
  for (auto& x : addrs(w)) hb += x == "/sc/hb";
  CHECK(hb == 3);
  std::vector<Got> g;
  addrs(w, 0, &g);
  CHECK(g.back().a[0].i == 2);
  // the client's heartbeat keeps it alive
  Bytes beat = enc(kVisHeartbeat, {});
  for (uint64_t u = t; u < t + 30 * kS; u += kS) {
    w.clock = u; w.want = nullptr;
    s.rx(kMac, 5555, Peer::kUsbC, beat.data(), int(beat.size()), u);
    s.tick(u);
  }
  CHECK(s.active() && s.stats().timeouts == 0);
  t += 29 * kS;   // (the last beat was at t)
  // a packet from another address does not
  Bytes noise = enc("/x", {});
  w.out.clear();
  for (uint64_t u = t; u < t + 9 * kS; u += kS) { w.clock = u; s.rx(kOther, 7, Peer::kOther, noise.data(), int(noise.size()), u); s.tick(u); }
  CHECK(s.active());
  CHECK(s.silent_us(t + 9 * kS) == 9 * kS);
  // silence past the timeout: /sc/bye once to the target, then it is gone and nothing more is sent
  w.out.clear();
  s.tick(t + 10 * kS + 1);
  std::vector<std::string> a = addrs(w);
  CHECK(!a.empty() && a[0] == "/sc/bye" && w.out[0].port == 9000);
  CHECK(!s.active() && s.stats().timeouts == 1);
  size_t n = w.out.size();
  for (uint64_t u = t + 11 * kS; u < t + 30 * kS; u += kS) s.tick(u);
  CHECK(w.out.size() == n);
  // a new hello brings it back
  w.clock = t + 40 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), t + 40 * kS);
  CHECK(s.active());
  // bye from the client clears the target; from somebody else it does not
  Bytes bye = enc(kBye, {});
  w.clock = t + 41 * kS; w.want = nullptr;
  s.rx(kOther, 5555, Peer::kUsbC, bye.data(), int(bye.size()), t + 41 * kS);
  CHECK(s.active());
  w.clock = t + 42 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, bye.data(), int(bye.size()), t + 42 * kS);
  CHECK(!s.active() && s.stats().bye == 1);
  // timeout 0: never
  c.timeout_s = 0;
  s.configure(c);
  w.clock = t + 50 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), t + 50 * kS);
  s.tick(t + 5000 * kS);
  CHECK(s.active());
  // off drops the target without a word
  w.out.clear();
  s.set_on(false);
  CHECK(!s.active() && w.out.empty());
}

static void test_ping_scene_fixed_events() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  s.set_on(true);
  Bytes ping = enc(kPing, {Arg::I(77)});
  // a stranger without a hello gets no answer
  w.clock = kS; w.want = nullptr;
  s.rx(kOther, 4000, Peer::kOther, ping.data(), int(ping.size()), kS);
  CHECK(w.out.empty());
  // the cable's peer does, to its own address and port
  w.clock = 2 * kS; w.want = nullptr;
  s.rx(kMac, 4001, Peer::kUsbC, ping.data(), int(ping.size()), 2 * kS);
  CHECK(w.out.size() == 1 && w.out[0].ip == kMac && w.out[0].port == 4001 && w.out[0].d == enc(kPong, {Arg::I(77)}));
  // a ping without its token is nothing
  w.out.clear();
  Bytes bad = enc(kPing, {});
  w.clock = 3 * kS; w.want = nullptr;
  s.rx(kMac, 4001, Peer::kUsbC, bad.data(), int(bad.size()), 3 * kS);
  CHECK(w.out.empty());
  // /vis/scene only from the target; printable characters, 47 at most
  Bytes h = hello_pkt(9000);
  w.clock = 4 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 4 * kS);
  Bytes sc = enc(kVisScene, {Arg::S("Intro\x01 part")});
  w.clock = 5 * kS; w.want = nullptr;
  s.rx(kOther, 5555, Peer::kOther, sc.data(), int(sc.size()), 5 * kS);
  CHECK(!strcmp(s.vis_scene(), ""));
  w.clock = 5 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, sc.data(), int(sc.size()), 5 * kS);
  CHECK(!strcmp(s.vis_scene(), "Intro part"));
  std::string longname(80, 'a');
  Bytes sl = enc(kVisScene, {Arg::S(longname.c_str())});
  w.clock = 6 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, sl.data(), int(sl.size()), 6 * kS);
  CHECK(strlen(s.vis_scene()) == 47);
  // events: added in order and flushed to the target at once, one bundle for the pass
  w.out.clear();
  add_trk_trig(s.out(), "rytm", 1, 36, 1.0f, 0, 0);
  add_trk_trig(s.out(), "rytm", 2, 38, 0.5f, 0, 0);
  add_trk_end(s.out(), "rytm", 1, 36, 1.0f);
  s.flush();
  CHECK(w.out.size() == 1 && w.out[0].ip == kMac && w.out[0].port == 9000);
  std::vector<std::string> a = addrs(w);
  CHECK(a == (std::vector<std::string>{"/sc/dev/rytm/trk/1/trig", "/sc/dev/rytm/trk/2/trig", "/sc/dev/rytm/trk/1/end"}));
  // with nobody listening: nowhere to go
  Bytes bye = enc(kBye, {});
  w.clock = 7 * kS; w.want = nullptr;
  s.rx(kMac, 5555, Peer::kUsbC, bye.data(), int(bye.size()), 7 * kS);
  w.out.clear();
  add_trk_trig(s.out(), "rytm", 1, 36, 1.0f, 0, 0);
  s.flush();
  CHECK(w.out.empty());
  // a fixed target: active without a hello, never times out, a hello takes over, its bye gives it back
  World wf;
  Session f(world_send, &wf, wf.src, "0.6.0");
  Config c;
  c.has_fixed = true; c.fixed_ip = kOther; c.fixed_port = 9050; c.timeout_s = 10;
  f.configure(c);
  f.set_on(true);
  CHECK(f.active());
  f.tick(kS);
  {   // the settings' target gets a dump, then the heartbeat
    std::vector<std::string> fa = addrs(wf);
    CHECK(fa.size() > 3 && fa[0] == "/sc/hello/ack" && fa.back() == "/sc/hb");
    for (const Sent& x : wf.out) CHECK(x.ip == kOther && x.port == 9050);
  }
  f.tick(100 * kS);
  CHECK(f.active() && addrs(wf).back() == "/sc/hb");
  wf.clock = 200 * kS; wf.want = nullptr;
  f.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 200 * kS);
  uint32_t ip; uint16_t port;
  CHECK(f.target(&ip, &port) && ip == kMac && port == 9000);
  wf.clock = 201 * kS; wf.want = nullptr;
  f.rx(kMac, 5555, Peer::kUsbC, bye.data(), int(bye.size()), 201 * kS);
  CHECK(f.target(&ip, &port) && ip == kOther && port == 9050);
  // the hello target times out back to the fixed one
  wf.clock = 300 * kS; wf.want = nullptr;
  f.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 300 * kS);
  f.tick(311 * kS);
  CHECK(f.target(&ip, &port) && ip == kOther && port == 9050);
}

static void test_device_ids() {
  CHECK(!strcmp(device::rytm().osc, "rytm"));
  CHECK(!strcmp(device::kDigitakt.osc, "dt"));
  CHECK(!strcmp(device::kA4.osc, "a4"));
  CHECK(device::osc_id_ok("rytm") && device::osc_id_ok("a4") && device::osc_id_ok("dt") && device::osc_id_ok("my_box-2"));
  CHECK(device::osc_id_ok(std::string(32, 'a').c_str()));
  CHECK(!device::osc_id_ok(std::string(33, 'a').c_str()));
  CHECK(!device::osc_id_ok("") && !device::osc_id_ok(nullptr));
  CHECK(!device::osc_id_ok("Rytm") && !device::osc_id_ok("a b") && !device::osc_id_ok("a/b") && !device::osc_id_ok("é") && !device::osc_id_ok("a.b"));
  CHECK(features_of(device::rytm()) == kFeatAll && stems_of(device::rytm()) == 8);
  CHECK(features_of(device::kDigitakt) == (kFeatTrig | kFeatEnd) && stems_of(device::kDigitakt) == 0);
  CHECK(features_of(device::kA4) == (kFeatTrig | kFeatEnd));
  // add() refuses a word that is not an id
  device::Profile p = device::kA4;
  p.id = 21;
  p.osc = "Not Valid";
  CHECK(!device::add(&p));
  CHECK(features_of(p) == 0);
}


static Bytes ping_bundle(int n) {
  struct S { Bytes b; } s;
  Packer pk([](void* c, const uint8_t* d, int k) { static_cast<S*>(c)->b.assign(d, d + k); }, &s);
  Arg a[] = {Arg::I(1)};
  for (int k = 0; k < n; ++k) pk.add(kPing, a, 1);
  pk.flush();
  return s.b;
}

static void test_pairing_lockout() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  s.set_on(true);
  Bytes wrong = hello_pkt(9000, "000000"), right = hello_pkt(9000, "424242"), none = hello_pkt(9000);
  // a client that forgets the code, or sends a malformed one, spends only its 1 s gap: eight of them do not lock it
  Bytes bad = hello_pkt(9000, "12ab"), shortc = hello_pkt(9000, "4242");
  uint64_t t = 50 * kS;
  for (int k = 0; k < 8; ++k, t += 1100000) {
    w.clock = t;
    const Bytes& b = k % 3 == 0 ? none : k % 3 == 1 ? bad : shortc;
    s.rx(kOther, 5555, Peer::kOther, b.data(), int(b.size()), t);
  }
  CHECK(s.stats().hello_refused == 8 && !s.active());
  w.clock = t; s.rx(kOther, 5555, Peer::kOther, right.data(), int(right.size()), t);
  CHECK(s.active());   // (and that was the right code, not locked)
  s.set_on(false);
  s.set_on(true);
  // five WRONG codes (well formed, not the code) from one peer, 1.1 s apart
  t = 100 * kS;
  for (int k = 0; k < 5; ++k, t += 1100000) {
    w.clock = t;
    s.rx(kOther + 3, 5555, Peer::kOther, wrong.data(), int(wrong.size()), t);
  }
  CHECK(!s.active());
  // locked: the right code is refused, a minute later still refused for half of it, then let in
  w.clock = t; s.rx(kOther + 3, 5555, Peer::kOther, right.data(), int(right.size()), t);
  CHECK(!s.active());
  t += 40 * kS;
  w.clock = t; s.rx(kOther + 3, 5555, Peer::kOther, right.data(), int(right.size()), t);
  CHECK(!s.active());
  t += 25 * kS;
  w.clock = t; s.rx(kOther + 3, 5555, Peer::kOther, right.data(), int(right.size()), t);
  CHECK(s.active());
  // another peer was never held back by it (the owner is not locked out by a guesser)
  World w2;
  Session s2(world_send, &w2, w2.src, "0.6.0");
  s2.set_on(true);
  t = 100 * kS;
  for (int k = 0; k < 5; ++k, t += 1100000) { w2.clock = t; s2.rx(kOther, 1, Peer::kOther, wrong.data(), int(wrong.size()), t); }
  w2.clock = t; s2.rx(kOther + 7, 1, Peer::kOther, right.data(), int(right.size()), t);
  CHECK(s2.active());
  // one attempt a second per peer: a right code straight after a wrong one is refused
  World w3;
  Session s3(world_send, &w3, w3.src, "0.6.0");
  s3.set_on(true);
  w3.clock = 100 * kS; s3.rx(kOther, 1, Peer::kOther, wrong.data(), int(wrong.size()), 100 * kS);
  w3.clock = 100 * kS + 500000; s3.rx(kOther, 1, Peer::kOther, right.data(), int(right.size()), 100 * kS + 500000);
  CHECK(!s3.active());
  // the global backstop: 30 wrong codes from 30 addresses, then a right code from a new one waits; one comes back per 10 s
  World w4;
  Session s4(world_send, &w4, w4.src, "0.6.0");
  s4.set_on(true);
  t = 100 * kS;
  for (uint32_t k = 0; k < 30; ++k) { w4.clock = t; s4.rx(0x0A000000 + k, 1, Peer::kOther, wrong.data(), int(wrong.size()), t); }
  w4.clock = t + 2 * kS; s4.rx(0x0A010000, 1, Peer::kOther, right.data(), int(right.size()), t + 2 * kS);
  CHECK(!s4.active());
  w4.clock = t + 12 * kS; s4.rx(0x0A010000, 1, Peer::kOther, right.data(), int(right.size()), t + 12 * kS);
  CHECK(s4.active());
  // a trusted peer is not charged and not held back
  World w5;
  Session s5(world_send, &w5, w5.src, "0.6.0");
  s5.set_on(true);
  t = 100 * kS;
  for (int k = 0; k < 8; ++k, t += 1100000) { w5.clock = t; s5.rx(kOther, 1, Peer::kOther, wrong.data(), int(wrong.size()), t); }
  w5.clock = t; s5.rx(kMac, 1, Peer::kUsbC, none.data(), int(none.size()), t);
  CHECK(s5.active());
  // CodeGate by itself: an empty want never matches
  CodeGate g;
  CHECK(!g.check(1, "", "", 1000) && !g.check(2, nullptr, "x", 1000));
}

static void test_ping_bucket_since() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  s.set_on(true);
  Bytes pb = ping_bundle(57);
  CHECK(pb.size() <= size_t(kMaxPacket));
  s.rx(kMac, 4001, Peer::kUsbC, pb.data(), int(pb.size()), 100 * kS);
  // one datagram, at most the burst
  CHECK(w.out.size() == 1 && addrs(w).size() == kPongBurst && s.stats().ping == kPongBurst && s.stats().ping_limited == 57 - kPongBurst);
  // 100 ms later: the bucket gave 5 back
  w.out.clear();
  s.rx(kMac, 4001, Peer::kUsbC, pb.data(), int(pb.size()), 100 * kS + 100000);
  CHECK(addrs(w).size() == 5);
  // a long quiet: back to the burst, no more
  w.out.clear();
  s.rx(kMac, 4001, Peer::kUsbC, pb.data(), int(pb.size()), 200 * kS);
  CHECK(addrs(w).size() == kPongBurst);
  // a backwards clock neither refills nor breaks it
  w.out.clear();
  s.rx(kMac, 4001, Peer::kUsbC, pb.data(), int(pb.size()), 150 * kS);
  CHECK(addrs(w).size() == 0);
  // since(): clamped
  CHECK(since(10, 5) == 5 && since(5, 10) == 0 && since(5, 5) == 0);
  // tick with a time before the last datagram does not time the target out
  World w2;
  Session s2(world_send, &w2, w2.src, "0.6.0");
  Config c;
  c.timeout_s = 10;
  s2.configure(c);
  s2.set_on(true);
  Bytes h = hello_pkt(9000);
  s2.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 500 * kS);
  s2.tick(500 * kS - 1);
  s2.tick(500 * kS - 400000);
  CHECK(s2.active() && s2.stats().timeouts == 0);
  CHECK(s2.silent_us(499 * kS) == 0);
  // a repeated hello from the target refreshes the heartbeat like any datagram
  s2.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 509 * kS);
  s2.tick(515 * kS);
  CHECK(s2.active());
  s2.tick(520 * kS);
  CHECK(!s2.active() && s2.stats().timeouts == 1);
}

static void test_target_changes() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  s.set_on(true);
  Bytes h = hello_pkt(9000);
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 10 * kS);
  Bytes sc = enc(kVisScene, {Arg::S("Intro")});
  s.rx(kMac, 5555, Peer::kUsbC, sc.data(), int(sc.size()), 10 * kS + 1);
  CHECK(!strcmp(s.vis_scene(), "Intro"));
  // an event left pending goes to the target that is ending, not to the new one; the scene name goes with its client
  w.out.clear();
  add_trk_trig(s.out(), "rytm", 1, 36, 1.0f, 0, 0);
  s.rx(kOther, 6000, Peer::kUsbC, h.data(), int(h.size()), 12 * kS);
  CHECK(w.out.size() >= 2);
  CHECK(w.out[0].ip == kMac && addrs(w, 0)[0] == "/sc/dev/rytm/trk/1/trig");
  for (size_t k = 1; k < w.out.size(); ++k) CHECK(w.out[k].ip == kOther);
  CHECK(!strcmp(s.vis_scene(), ""));
  // bye, timeout and off clear it too
  s.rx(kOther, 6000, Peer::kUsbC, sc.data(), int(sc.size()), 13 * kS);
  CHECK(!strcmp(s.vis_scene(), "Intro"));
  Bytes bye = enc(kBye, {});
  s.rx(kOther, 6000, Peer::kUsbC, bye.data(), int(bye.size()), 14 * kS);
  CHECK(!strcmp(s.vis_scene(), ""));
  s.rx(kOther, 6000, Peer::kUsbC, h.data(), int(h.size()), 16 * kS);
  s.rx(kOther, 6000, Peer::kUsbC, sc.data(), int(sc.size()), 16 * kS + 1);
  s.tick(16 * kS + 2);
  s.tick(40 * kS);
  CHECK(!s.active() && !strcmp(s.vis_scene(), ""));
  s.rx(kOther, 6000, Peer::kUsbC, h.data(), int(h.size()), 50 * kS);
  s.rx(kOther, 6000, Peer::kUsbC, sc.data(), int(sc.size()), 50 * kS + 1);
  s.set_on(false);
  CHECK(!strcmp(s.vis_scene(), ""));
  // a target from the settings: a dump when it is set, ping (not needing the cable), /vis/scene, bye ignored, and a dump again when it
  // becomes the target after a hello target ends
  World wf;
  Session f(world_send, &wf, wf.src, "0.6.0");
  Config c;
  c.has_fixed = true; c.fixed_ip = kOther; c.fixed_port = 9050;
  f.configure(c);
  f.set_on(true);
  f.tick(kS);
  CHECK(!addrs(wf).empty() && addrs(wf)[0] == "/sc/hello/ack");
  wf.out.clear();
  Bytes ping = enc(kPing, {Arg::I(5)});
  f.rx(kOther, 7777, Peer::kOther, ping.data(), int(ping.size()), 2 * kS);
  CHECK(wf.out.size() == 1 && wf.out[0].port == 7777 && wf.out[0].d == enc(kPong, {Arg::I(5)}));
  f.rx(kOther, 7777, Peer::kOther, sc.data(), int(sc.size()), 2 * kS + 1);
  CHECK(!strcmp(f.vis_scene(), "Intro"));
  wf.out.clear();
  f.rx(kOther, 7777, Peer::kOther, bye.data(), int(bye.size()), 3 * kS);
  uint32_t ip; uint16_t port;
  CHECK(f.target(&ip, &port) && ip == kOther && port == 9050 && f.stats().bye == 0);
  f.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 10 * kS);
  f.rx(kMac, 5555, Peer::kUsbC, bye.data(), int(bye.size()), 11 * kS);
  wf.out.clear();
  f.tick(11 * kS + 1);
  CHECK(!wf.out.empty() && addrs(wf)[0] == "/sc/hello/ack" && wf.out[0].ip == kOther && wf.out[0].port == 9050);
  // a ping from a stranger outside the cable (a code-paired peer that is the target answers; a stranger does not)
  World wp;
  Session p(world_send, &wp, wp.src, "0.6.0");
  p.set_on(true);
  Bytes hr = hello_pkt(9000, "424242");
  wp.clock = 100 * kS;
  p.rx(kOther, 5555, Peer::kOther, hr.data(), int(hr.size()), 100 * kS);
  CHECK(p.active());
  wp.out.clear();
  p.rx(kOther, 5555, Peer::kOther, ping.data(), int(ping.size()), 101 * kS);
  CHECK(wp.out.size() == 1);
  p.rx(kOther + 9, 5555, Peer::kOther, ping.data(), int(ping.size()), 101 * kS);
  CHECK(wp.out.size() == 1);
}

static void test_stream_last_value() {
  StreamLimiter lim;
  float v[1] = {1};
  CHECK(lim.offer(1, v, 1, 1000000));
  v[0] = 2;
  CHECK(!lim.offer(1, v, 1, 1005000));   // moved, inside the period: not sent, not forgotten
  bool got = false;
  for (uint64_t t = 1006000; t < 1030000 && !got; t += 1000) got = lim.offer(1, v, 1, t);
  CHECK(got);                            // the offer every pass delivers the value the fader stopped on
  CHECK(!lim.offer(1, v, 1, 1040000));
}

static void test_duplicate_osc_id() {
  device::Profile a = device::kA4, b = device::kA4;
  a.id = 31; a.osc = "dupbox";
  b.id = 32; b.osc = "dupbox";
  CHECK(device::add(&a));
  CHECK(!device::add(&b));      // the same word: refused
  b.osc = "dupbox2";
  CHECK(device::add(&b));
  device::Profile c = device::kA4;
  c.id = 33; c.osc = "rytm";
  CHECK(!device::add(&c));      // a built-in's word
  device::reset();
}

static void test_target_scene_and_stream_clock() {
  // a settings target's scene name goes when the settings change or the target is removed
  World wf;
  Session f(world_send, &wf, wf.src, "0.6.0");
  Config c;
  c.has_fixed = true; c.fixed_ip = kOther; c.fixed_port = 9050;
  f.configure(c);
  f.set_on(true);
  Bytes sc = enc(kVisScene, {Arg::S("Intro")});
  f.rx(kOther, 7777, Peer::kOther, sc.data(), int(sc.size()), kS);
  CHECK(!strcmp(f.vis_scene(), "Intro"));
  f.configure(c);                       // the same settings again: kept
  CHECK(!strcmp(f.vis_scene(), "Intro"));
  c.fixed_port = 9051;
  f.configure(c);                       // another target
  CHECK(!strcmp(f.vis_scene(), ""));
  f.rx(kOther, 7777, Peer::kOther, sc.data(), int(sc.size()), 2 * kS);
  c.has_fixed = false;
  f.configure(c);                       // removed
  CHECK(!strcmp(f.vis_scene(), ""));
  // a clock that steps back by more than a period does not stall a stream
  StreamLimiter lim;
  float v[1] = {1};
  CHECK(lim.offer(1, v, 1, 100 * kS));
  v[0] = 2;
  CHECK(lim.offer(1, v, 1, 100 * kS + 17000));
  v[0] = 3;
  CHECK(lim.offer(1, v, 1, 50 * kS));   // 50 s earlier: offered, not waited for
}

static void test_scene_name_is_sanitized() {
  World w;
  Session s(world_send, &w, w.src, "0.6.0");
  s.set_on(true);
  Bytes h = hello_pkt(9000);
  s.rx(kMac, 5555, Peer::kUsbC, h.data(), int(h.size()), 10 * kS);
  Bytes sc = enc(kVisScene, {Arg::S("x\",\"y\":1<b>&\\\x01ok")});
  s.rx(kMac, 5555, Peer::kUsbC, sc.data(), int(sc.size()), 11 * kS);
  const char* v = s.vis_scene();
  CHECK(strlen(v) > 0 && !strpbrk(v, "<>&\"\\") && !strchr(v, 1));
  CHECK(!strcmp(v, "x?,?y?:1?b???ok"));
}

static void test_code_gate_across_the_clock_wrap() {
  // a 32-bit millisecond clock that wraps in the middle of a lockout and of the global bucket's refill
  CodeGate g;
  uint32_t t = 0xFFFFF000u;
  for (int k = 0; k < 5; ++k, t += 1100) CHECK(!g.check(7, "424242", "000000", t));
  CHECK(t < 100000u);                                  // (the clock wrapped during the five)
  CHECK(!g.check(7, "424242", "424242", t));           // locked
  CHECK(!g.check(7, "424242", "424242", t + 50 * 1000));
  CHECK(g.check(7, "424242", "424242", t + 61 * 1000));   // and let in a minute later, after the wrap
  CodeGate b;
  uint32_t u = 0xFFFFFF00u;
  for (uint32_t k = 0; k < 30; ++k) CHECK(!b.check(100 + k, "424242", "000000", u));
  CHECK(!b.check(500, "424242", "424242", u + 2000));
  CHECK(b.check(500, "424242", "424242", u + 12000));  // one failure's worth refilled, across the wrap
  // the comparison supplied by the platform
  CodeGate c;
  struct Ctx { int calls; } cx = {0};
  auto eq = [](void* p, const char* got) { ++static_cast<Ctx*>(p)->calls; return !strcmp(got, "12345678"); };
  CHECK(!c.check_fn(1, 8, eq, &cx, "", 1000) && cx.calls == 0);               // missing: not compared
  CHECK(!c.check_fn(1, 8, eq, &cx, "1234", 3000) && cx.calls == 0);           // malformed
  CHECK(!c.check_fn(1, 8, eq, &cx, "87654321", 5000) && cx.calls == 1);
  CHECK(c.check_fn(1, 8, eq, &cx, "12345678", 7000) && cx.calls == 2);
  CHECK(!c.check_fn(2, 0, eq, &cx, "12345678", 7000) && cx.calls == 2);       // no code: nobody
}

int main() {
  test_encode_golden();
  test_decode();
  test_decode_never_overreads();
  test_packer();
  test_addresses();
  test_limiter();
  test_pairing();
  test_dump_order();
  test_hello_logic();
  test_repeat_replace_limit();
  test_heartbeat_timeout_bye();
  test_ping_scene_fixed_events();
  test_device_ids();
  test_pairing_lockout();
  test_ping_bucket_since();
  test_target_changes();
  test_stream_last_value();
  test_duplicate_osc_id();
  test_target_scene_and_stream_clock();
  test_scene_name_is_sanitized();
  test_code_gate_across_the_clock_wrap();
  puts("test_osc: ok");
  return 0;
}
