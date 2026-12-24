// core/tests/test_plaits_wavetable.cpp - PLAITS' WAVETABLE model never follows a pointer from outside its wave map.
// With quantization on (HARMONICS above ~0.57) the fraction of x / y / z is clamped to exactly 1.0, so a coordinate can reach 7.0:
// the neighbour index x1 / y1 was 8 (z1 was 8, mirrored to -1), and ReadWave took a pointer from behind the 256-entry map (or from
// before it) with a weight of 0. core/engines/setup_engines.sh (teensy/setup_plaits_lib.sh) holds x1 / y1 / z1 at 7.
// The map sits in a buffer whose other entries are pointers to a PROT_NONE page: a read of one faults (caught, reported).
// Bit-exactness: the in-range sweep's output hash (at all four notes) and the hash of the ends at note 48 (where the coordinates stop short of 7)
// were taken with the unpatched engine (Mac, arm64); other platforms only get the relative checks. Where a coordinate got to 7.0 or a hair
// above (7.0000005: the one-pole overshoots), the old output depended on the garbage pointer's data: no hash of the old engine there.
#include <csignal>
#include <csetjmp>
#include <cstdint>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include "check.h"
#include "plaits/dsp/engine/wavetable_engine.h"
#include "stmlib/utils/buffer_allocator.h"

static sigjmp_buf g_jump;
static volatile sig_atomic_t g_armed = 0;
static void on_fault(int) { if (g_armed) siglongjmp(g_jump, 1); _exit(2); }

static const size_t kMapEntries = 256, kGuardEntries = 64, kBufEntries = kGuardEntries + kMapEntries + 4096;

struct Hash {
  uint64_t h = 1469598103934665603ull;
  void add(float f) { uint32_t u; memcpy(&u, &f, 4); for (int i = 0; i < 4; ++i) { h ^= (u >> (8 * i)) & 0xff; h *= 1099511628211ull; } }
};

// One engine with the map at entries [64, 320) of a buffer; everything else in the buffer is `canary`. Sweeps the given
// TIMBRE x MORPH x HARMONICS values (each held 150 blocks of 24 samples from a fresh engine) at four notes: the one-pole that smooths x / y / z
// reaches 7.0 exactly only when its coefficient (2 * f0) is large: from about note 82, so the high notes matter. Returns false on a fault.
static const float kHigh[] = {48.0f, 84.0f, 100.0f, 127.0f}, kLow[] = {48.0f};
static bool sweep(const float* vals, int n_t, const float* hv, int n_h, const void* canary, Hash* hash, const float* notes = kHigh, int n_notes = 4) {
  static const int16_t* buf[kBufEntries];
  for (int ti = 0; ti < n_t; ++ti) for (int mi = 0; mi < n_t; ++mi) for (int hi = 0; hi < n_h; ++hi) for (int ni = 0; ni < n_notes; ++ni) {
    const float note = notes[ni];
    for (size_t i = 0; i < kBufEntries; ++i) buf[i] = static_cast<const int16_t*>(canary);
    stmlib::BufferAllocator alloc(buf + kGuardEntries, sizeof(buf[0]) * (kBufEntries - kGuardEntries));
    plaits::WavetableEngine eng;
    eng.Init(&alloc);
    eng.LoadUserData(nullptr);
    for (size_t i = kMapEntries + kGuardEntries; i < kBufEntries; ++i) buf[i] = static_cast<const int16_t*>(canary);   // behind the map (LoadUserData wrote 256 entries)
    plaits::EngineParameters p{plaits::TRIGGER_UNPATCHED, note, vals[ti], vals[mi], hv[hi], 0.8f};
    float out[24], aux[24];
    bool env = false;
    g_armed = 1;
    if (sigsetjmp(g_jump, 1)) { g_armed = 0; fprintf(stderr, "fault: note %g timbre %.4f morph %.4f harmonics %.4f\n", note, vals[ti], vals[mi], hv[hi]); return false; }
    for (int b = 0; b < 150; ++b) {
      eng.Render(p, out, aux, 24, &env);
      for (int i = 0; i < 24; ++i) { hash->add(out[i]); hash->add(aux[i]); }
    }
    g_armed = 0;
  }
  return true;
}

int main() {
  struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_fault; sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
  const size_t page = size_t(sysconf(_SC_PAGESIZE));
  void* dead = mmap(nullptr, page, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
  void* poison = mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  CHECK(dead != MAP_FAILED && poison != MAP_FAILED);
  for (size_t i = 0; i < page / 2; ++i) static_cast<int16_t*>(poison)[i] = 0x7fff;

  static const float inrange[] = {0.0f, 0.2f, 0.4f, 0.57f, 0.65f, 0.8f, 0.9f};   // the coordinates stay below 7
  static const float full[] = {0.0f, 0.2f, 0.4f, 0.57f, 0.65f, 0.8f, 0.9f, 0.93f, 0.97f, 0.95f, 0.99f, 0.9999f, 1.0f};   // up to the exact ends
  const int n_in = sizeof inrange / sizeof inrange[0], n_full = sizeof full / sizeof full[0];

  Hash in_dead, in_poison, full_dead, full_poison, low_poison;
  CHECK(sweep(inrange, n_in, inrange, n_in, dead, &in_dead));     // in range: no pointer outside the map is followed
  CHECK(sweep(inrange, n_in, inrange, n_in, poison, &in_poison));
  CHECK(in_dead.h == in_poison.h);
  CHECK(sweep(full, n_full, full, n_full, poison, &low_poison, kLow, 1));   // the ends at note 48: x / y / z get to 6.99999, not 7: no outside read, old output kept
  CHECK(sweep(full, n_full, full, n_full, poison, &full_poison)); // the ends at all notes, with readable stand-ins
  fprintf(stderr, "hashes: in %016llx low %016llx\n", (unsigned long long)in_dead.h, (unsigned long long)low_poison.h);
  bool ok = sweep(full, n_full, full, n_full, dead, &full_dead);  // the ends, every outside pointer faults
  CHECK(ok);                                                      // (a fault names its TIMBRE / MORPH / HARMONICS above)
  CHECK(full_dead.h == full_poison.h);
#if defined(__APPLE__) && defined(__aarch64__)
  CHECK(in_dead.h == 0x2d7fb2d03335e988ull);      // unpatched engine's hash
  CHECK(low_poison.h == 0xa3313ee4702ce9a2ull);  // unpatched engine's hash
#endif
  printf("PLAITS WAVETABLE: no read outside the wave map\n");
  return 0;
}
