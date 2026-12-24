// pi/engine/sendfx_pi.cpp - see sendfx_pi.h.
#include "sendfx_pi.h"

#include "fx/insert.h"
#include "fx/out.h"
#include "fx/send_fx.h"
#include "fx/stock_fx.h"
#include "fx/stockfx_follow.h"
#include "mod/fx_switch.h"
#include "mod/rytm_fxrep.h"
#include "mod/rytm_owner.h"
#include "platform.h"
#include "spectrum_pi.h"
#include "spsc.h"

#include <string.h>

#include <new>

namespace sendfx_pi {

struct Stem { float v[8], vs[3]; uint8_t own; };   // vs: the Sidecar voices' sends to the buses (fx-ins); own: the shared voices' tracks at this frame (voice_owner.h)
struct Ret { float l, r, pl, pr, s[4], st[4]; };   // the PRE pair (onto 2/3) and the POST pair (onto 0/1), each slot's effect and STUTTER on the pair its P1 names; st: the stock pair's own PRE L/R, POST L/R (unclamped: AddReturn / AddStockReturn add it)
static Spsc<Stem, kRing> s_Stems;
static volatile float s_BusPk[3];   // the buses' peaks since TakeBusPeaks (core 2 writes, core 0 takes: racy floats, a meter)
static Spsc<Ret, kRing> s_Rets;
// Built by Init() (CKernel::Initialize, core 0, after the logger), not as a static object: SendFx is 5.9 MB with
// lookup tables and a full clear, which would otherwise run inside sysinit's static constructors, before the first
// log line, with nothing printed if it ever stalled. Its memory is the platform's (Init), reserved once at boot and
// not in .bss (Circle's KERNEL_MAX_SIZE counts .bss); hosted (the Mac tests), Fx() builds it on the heap on first use.
static core::fx::SendFx* volatile s_pFx = nullptr;
static core::fx::SendFx& Fx() {
  if (!s_pFx) s_pFx = new core::fx::SendFx(48000.0f);
  return *s_pFx;
}
// s_nCycles (render core 2's busy ticks) and s_nFrames only ever grow: Command (core 3) reads them and keeps what it saw
// last, so there is no read-and-clear shared with core 2 (a clear lost what core 2 added in between). The busy total is
// 64-bit and the elapsed time milliseconds: core::cycles() is 32-bit and wraps every 79.5 s at 54 MHz, so a "sendfx" a
// few minutes after the last one (or after boot) measured against the wrapped difference - 1-2 % read as ~60 %.
static volatile uint64_t s_nCycles;
static volatile uint32_t s_nFrames, s_nUnder, s_nDropIn, s_nDropOut;
static volatile float s_Peak;
static bool s_bPrimed = false;   // core 0's (AddReturn)
static uint64_t s_nLastBusy;     // core 3's (Command): the busy ticks, frames and clock at the last "sendfx"
static uint32_t s_nLastFrames, s_nLastMs;

unsigned long Bytes() { return sizeof(core::fx::SendFx); }

// the stock-following pair (sendfx_pi.h): built only in the memory InitStock was given (the Pi's stockfx=1 boot
// option; never allocated here, so nothing allocates on an audio core); on only by the console
static core::fx::sfx::StockFx* volatile s_pStock = nullptr;
static core::fx::sfx::StockFx& Stock() { return *s_pStock; }   // (only where s_pStock is set)
static volatile bool s_bStock = false;     // the console's: the pair is heard (AddReturn / AddStockReturn add it)
static uint8_t s_nEndSeen = 0;    // core::fx::control.tailsend as the render core last saw it (a note-on or PLAY ends a STOP STOP's tails)
static uint8_t s_nStopSeen = 0;   // core::fx::control.stopstop as the render core last saw it (only a CC 120 bumps it: STOP STOP for the pair)
static volatile bool s_bKillReq = false;   // the shadow ended: core 2 kills the pair's tails before its next block
static volatile bool s_bShadow = false;    // the switch's: the pair renders and is only tapped (SetShadow)
static volatile bool s_bRender = false;    // the switch's: the pair renders from the report (ARMING, AUDIBLE, the ring-out, HOLD)
// the switch's output as core 3 publishes it (SetOutput), read on core 0 through a sequence count; the fade is core 0's alone
static uint32_t s_nOutSeq = 0;
static bool s_bOutTarget = false;
static uint32_t s_nOutUntil = 0, s_nOutPub = 0;
static float s_fFade = 0.0f;               // the stock return's gain, 0..1, core 0 (AddStockReturn)
static volatile float s_fHeard = 0.0f;     // s_fFade as the meters may read it (racy)
static core::fx::sfx::StockWords s_StockW;   // core 3 writes (Command), core 2 copies (Render) under s_nStockSeq
static int s_nStockComp = 0;
// following the Rytm's FX report (`stockfx follow`): control core 3 only, where the console's Command and the report's
// parser (the listener, OnReport) both run, so neither needs a lock against the other; core 2 sees only the words
static bool s_bFollow = false, s_bHaveRep = false;
static core::mod::FxReport s_Rep;   // the last report that decoded (kept while follow is off, applied when it goes on)
static uint32_t s_nStockSeq = 0, s_nStockSeen = 0;   // odd while core 3 writes; core 2's last copied
static void OnReport(const core::mod::FxReport& r);
static void OnLinkLost();
static void OnSilenced();
static void OnShadow(bool on);
static void OnRender(bool on);
unsigned long StockBytes() { return sizeof(core::fx::sfx::StockFx); }
void InitStock(void* mem) {
  if (!s_pStock && mem) {
    core::fx::sfx::StockFx* p = new (mem) core::fx::sfx::StockFx();
    p->Init();
    s_pStock = p;
    core::mod::fxr_listener() = OnReport;
    core::mod::fxr_link_listener() = OnLinkLost;
    core::fx::silenced_listener = OnSilenced;
    core::mod::fx_switch_shadow_listener() = OnShadow;
    core::mod::fx_switch_out_listener() = SetOutput;
  }
}

// ---- which track each shared voice plays (sendfx_pi.h). s_Own is core 0's USB interrupt's alone; core 3 sets the flags and reads the
// counts (racy, for a console line)
static core::fx::vo::Owners s_Own;
static core::fx::vo::Scan s_OwnScan;
// the owners at each frame of the block that FromRytm takes next; not known (never 0, the pairs' first tracks) before the first
static struct OwnFrames { uint8_t at[kOwnMax]; OwnFrames() { memset(at, core::fx::vo::kNone, sizeof at); } } s_OwnFr;
static volatile bool s_bOwnForget = false, s_bOnset = false, s_bOwnTake = true;
// voiceown=measure: from a change's message on, the pair's first stem sample well over what it had before: the frames after the
// start of the change's block (what kLag stands for). Play the pairs' pads with a pause between them for it
static struct { int left = 0, stem = 0; uint32_t f = 0; float floor[8] = {}; volatile int32_t last = 0; volatile uint32_t n = 0; } s_On;
static uint32_t s_nOwnF = 0;              // the stem frames counted here (s_On only)
static void OnsetFrames(const int32_t (*stems)[8], unsigned n) {
  for (unsigned i = 0; i < n; ++i, ++s_nOwnF) {
    for (int v = 0; v < 8; ++v) {
      const float x = (float)stems[i][v] * (1.0f / 2147483648.0f), a = x < 0 ? -x : x;
      if (s_On.left > 0 && v == s_On.stem) {
        if (a > 0.002f + 4.0f * s_On.floor[v]) s_On.last = (int32_t)(s_nOwnF - s_On.f), s_On.n = s_On.n + 1, s_On.left = 0;
      } else if (s_On.left <= 0) {
        s_On.floor[v] = a > s_On.floor[v] ? a : s_On.floor[v] * 0.999f;
      }
    }
    if (s_On.left > 0) --s_On.left;
  }
}
void OwnerBlock(unsigned n, unsigned lost, bool first) {
  if (n > kOwnMax) n = kOwnMax;
  if (s_bOwnForget) s_bOwnForget = false, s_Own.Forget();
  if (first) s_Own.NewStream();
  s_Own.Lost(lost);
  s_Own.Frames(s_OwnFr.at, (int)n);
}
void OwnerMidi(const uint8_t* p, unsigned n) {
  for (unsigned i = 0; i < n; ++i) {
    if (!s_OwnScan.Feed(p[i])) continue;
    if (s_bOwnForget) s_bOwnForget = false, s_Own.Forget();
    if (!s_bOwnTake) continue;
    const uint8_t was = s_Own.Now(), own = s_OwnScan.owners();
    s_Own.Message(own, s_OwnScan.block());
    uint32_t f;
    if (s_bOnset && !(own & core::fx::vo::kState) && was != core::fx::vo::kNone && s_Own.Frame(s_OwnScan.block(), &f))
      for (int v = 0; v < 8; ++v)
        if (core::fx::vo::which(was, v) != core::fx::vo::which(own, v))
          s_On.stem = v, s_On.f = s_nOwnF + (f - s_Own.Count()) - (uint32_t)s_Own.Lag(), s_On.left = 1440;
  }
}
static const core::fx::vo::Owners& OwnView() { return s_Own; }
static void OwnForget() { s_bOwnForget = true; }
static void OwnTake(bool on) { s_bOwnTake = on; }
static void OwnLag(int n) { s_Own.SetLag(n); }
static void OwnMeasure(bool on) { s_bOnset = on; }
static int32_t OwnOnset(uint32_t* n) { return *n = s_On.n, s_On.last; }
static const core::mod::VoBoard s_VoBoard = {OwnView, OwnForget, OwnTake, OwnLag, OwnMeasure, OwnOnset};

void Init(void* mem) {
  core::mod::vo_board = &s_VoBoard;
  if (!s_pFx) s_pFx = new (mem) core::fx::SendFx(48000.0f);
  s_nEndSeen = core::fx::control.tailsend;
  s_nStopSeen = core::fx::control.stopstop;   // (a bump from before this start is not a STOP STOP now)
}

void Clock(uint8_t status, uint16_t spp) { core::fx::clock_in(status, spp); }

void AllSoundOff() {
  if (core::fx::all_sound_off()) {
    core::fx::control.stopstop = (uint8_t)(core::fx::control.stopstop + 1);   // a modded Rytm's CC 120 (cores.cpp: NoteAdapter is not in that path): STOP STOP for the pair
    core::log("sendfx: all sound off -> cleared");
  }
}

void NoteSeen() { core::fx::control.tailsend = (uint8_t)(core::fx::control.tailsend + 1); }

bool On() { return core::fx::any_on() || core::ins::bus3_on() || s_bStock || s_bShadow || s_bRender; }
bool StockReserved() { return s_pStock != nullptr; }

// core 0 only (the OUT fill writes, the IN completion reads): the voices' bus sends and stem stand-ins waiting for their
// stem frame
struct Vq { float vs[3], st[8]; };
static Vq s_Vs[1024];
static unsigned s_nVsR = 0, s_nVsW = 0;
static uint32_t s_nVsDrop = 0;
void FromVoices(const int16_t (*v)[8], unsigned n, const float (*feed)[8]) {
  if (!On()) return;
  // (a voice off TRK queues every frame, silent ones too: the queue's depth - the lag - stays the stems')
  bool sends = core::ins::sends_on(), fd = feed && core::out::any_stereo();
  if (!sends && !fd) return;
  float o[16][3];
  while (n) {
    unsigned k = n > 16 ? 16 : n;
    if (sends) core::ins::voice_sends(v, (int)k, o);
    for (unsigned i = 0; i < k; ++i) {
      if (s_nVsW - s_nVsR >= kVoiceLag) ++s_nVsR, ++s_nVsDrop;   // a backlog: the oldest goes
      Vq& d = s_Vs[s_nVsW++ & 1023];
      for (int b = 0; b < 3; ++b) d.vs[b] = sends ? o[i][b] : 0.0f;
      for (int s = 0; s < 8; ++s) d.st[s] = fd ? feed[i][s] : 0.0f;
    }
    v += k, n -= k;
    if (feed) feed += k;
  }
}

void Read(View* v) {
  for (int k = 0; k < 2; ++k) {
    const char* n = core::fx::type_name(core::fx::control.knob[k][0], k);
    unsigned i = 0;
    for (; n && n[i] && i < sizeof v->type[k] - 1; ++i) v->type[k][i] = n[i];
    v->type[k][i] = 0;
    v->post[k] = core::fx::control.route == core::fx::kRouteMain || (core::fx::control.route == core::fx::kRouteSlot && core::fx::control.knob[k][1] >= 64);
    for (int t = 0; t < 12; ++t) v->send[k][t] = core::fx::control.send[t][k];
    int b, w;
    core::ins::eq_bw(core::ins::kBus0 + k, &b, &w);
    v->bw[k][0] = (uint8_t)b, v->bw[k][1] = (uint8_t)w;
  }
}

void FromRytm(const int32_t (*stems)[8], unsigned n) {
  if (s_bOnset) OnsetFrames(stems, n);
  if (!On()) return;
  // a voice routed PRE / POST stands in its silent stem (below) as it was rendered, some ms before the stem itself: no frame of the
  // stem is the right one to switch at, so its pair goes by send_fx.h stem_tracks while the route is off TRK
  uint8_t off = 0;
  const core::out::Device& dev = core::out::device();
  for (int v = 0; v < 8; ++v) {
    const int p = core::fx::vo::kStemBit[dev.stem[v] & 7];
    if (p >= 0 && core::out::control.route[v] != core::out::kTrk) off |= core::fx::vo::Unknown(p);
  }
  for (unsigned f = 0; f < n; ++f) {
    Stem s;
    s.own = (uint8_t)(s_OwnFr.at[f < kOwnMax ? f : kOwnMax - 1] | off);
    for (int v = 0; v < 8; ++v) s.v[v] = (float)stems[f][v] * (1.0f / 2147483648.0f);
    if (s_nVsR != s_nVsW) {
      const Vq& d = s_Vs[s_nVsR++ & 1023];
      s.vs[0] = d.vs[0], s.vs[1] = d.vs[1], s.vs[2] = d.vs[2];
      for (int v = 0; v < 8; ++v) s.v[core::out::device().stem[v]] += d.st[v];   // a PRE / POST voice in its silent stem's place
    } else {
      s.vs[0] = s.vs[1] = s.vs[2] = 0.0f;
    }
    if (!s_Stems.push(s)) s_nDropIn = s_nDropIn + 1;
  }
}

void Render() {
  unsigned n = s_Stems.size();
  if (n == 0) return;
  if (n > kMaxPerRender) n = kMaxPerRender;
  uint32_t t0 = core::cycles();
  float st[core::fx::SendFx::kMaxFrames][8], o[core::fx::SendFx::kMaxFrames][2], m[core::fx::SendFx::kMaxFrames][2];   // m: the POST pair
  float sl[core::fx::SendFx::kMaxFrames][4];   // each FX's own return (the recorder's FX1/FX2)
  float vs[core::fx::SendFx::kMaxFrames][3], b3[core::fx::SendFx::kMaxFrames];   // fx-ins: the voices' bus sends
  uint8_t own[core::fx::SendFx::kMaxFrames];   // the shared voices' tracks by the frame
  unsigned k = 0;
  Stem s;
  bool anyv = false;
  while (k < n && s_Stems.pop(&s)) {
    for (int v = 0; v < 8; ++v) st[k][v] = s.v[v];
    vs[k][0] = s.vs[0], vs[k][1] = s.vs[1], vs[k][2] = b3[k] = s.vs[2];
    own[k] = s.own;
    anyv |= s.vs[0] != 0.0f || s.vs[1] != 0.0f || s.vs[2] != 0.0f;
    ++k;
  }
  Fx().Process(st, (int)k, o, core::fx::control, m, sl, anyv ? vs : nullptr, own);
  float b3o[core::fx::SendFx::kMaxFrames];   // bus 3's chain output (silence while off), for the spectrum (spectrum_pi.h)
  const bool spec = spectrum_pi::WantBus3();
  if (spec) memset(b3o, 0, sizeof(float) * k);
  core::ins::bus3(b3, (int)k, o, m, spec ? b3o : nullptr);   // bus 3: the dry bus's chain onto its pair (nothing while off)
  if (spec) spectrum_pi::FromBus3(b3o, k);
  if (s_bShadow && !s_bStock && !core::fx::any_on() && !core::ins::bus3_on()) {   // (the shadow alone renders: no send FX tail reaches USB 0..3)
    memset(o, 0, sizeof(float) * 2 * k);
    memset(m, 0, sizeof(float) * 2 * k);
  }
  float stk[core::fx::SendFx::kMaxFrames][4];   // the stock pair's return: PRE L/R, POST L/R (zero while it is off)
  if (__atomic_exchange_n(&s_bKillReq, false, __ATOMIC_ACQ_REL) && !s_bStock && s_pStock) Stock().Kill();
  // the Rytm's CC 120 alone (not killfx, not a host-link attach: those only Kill); one load per check, a bump in between is the next block's
  // a note-on or PLAY since the last block ends the tails first, so a note in the request's own block is no end (the request follows)
  const uint8_t endNow = core::fx::control.tailsend;
  const bool noteSeen = s_nEndSeen != endNow;
  s_nEndSeen = endNow;
  if (noteSeen && (s_bStock || s_bShadow || s_bRender) && s_pStock) Stock().EndTails();
  const uint8_t stopNow = core::fx::control.stopstop;
  const bool stopstop = s_nStopSeen != stopNow;
  s_nStopSeen = stopNow;
  if (stopstop && (s_bStock || s_bShadow || s_bRender) && s_pStock) Stock().TailsOut();   // STOP STOP: the delay plays what it holds once, the reverb dies in ~0.5 s (step3 Q3)
  if ((s_bStock || s_bShadow || s_bRender) && s_pStock) {   // the stock pair (console override, the shadow, or following the report): its words when core 3 changed them, then its return
    const uint32_t q = __atomic_load_n(&s_nStockSeq, __ATOMIC_ACQUIRE);
    if (q != s_nStockSeen && !(q & 1)) {
      core::fx::sfx::StockWords w = s_StockW;
      const int comp = s_nStockComp;
      __atomic_thread_fence(__ATOMIC_ACQUIRE);
      if (__atomic_load_n(&s_nStockSeq, __ATOMIC_RELAXED) == q) Stock().Set(w, comp, core::fx::sfx::StockFx::kReportRampFrames), s_nStockSeen = q;
    }
    float sp[core::fx::SendFx::kMaxFrames][2], sq[core::fx::SendFx::kMaxFrames][2];
    Stock().Process(st, sp, sq, (int)k, own);   // each effect on the pair its own route names
    for (unsigned i = 0; i < k; ++i) stk[i][0] = sp[i][0], stk[i][1] = sp[i][1], stk[i][2] = sq[i][0], stk[i][3] = sq[i][1];
  } else {
    memset(stk, 0, sizeof(float) * 4 * k);
  }
  float pk = s_Peak, bp[3] = {0.0f, 0.0f, 0.0f};   // bp: the buses' meters (B1, B2: each FX's own return; B3: its input)
  for (unsigned i = 0; i < k; ++i) {
    if (!s_Rets.push(Ret{o[i][0], o[i][1], m[i][0], m[i][1], {sl[i][0], sl[i][1], sl[i][2], sl[i][3]},
                         {stk[i][0], stk[i][1], stk[i][2], stk[i][3]}}))
      s_nDropOut = s_nDropOut + 1;
    float a = o[i][0] < 0 ? -o[i][0] : o[i][0], b = m[i][0] < 0 ? -m[i][0] : m[i][0];
    if (b > a) a = b;
    for (int j = 0; j < 4 && s_fHeard > 0.0f; j += 2) {   // (only what is heard counts: not the shadow's, not the pair while the Rytm's FX run) (the stock pair's L, as its return was part of the sum before it had its own words)
      const float x = stk[i][j] < 0 ? -stk[i][j] : stk[i][j];
      if (x > a) a = x;
    }
    if (a > pk) pk = a;
    for (int j = 0; j < 4; ++j) {
      const float x = sl[i][j] < 0 ? -sl[i][j] : sl[i][j];
      if (x > bp[j >> 1]) bp[j >> 1] = x;
    }
    const float x3 = b3[i] < 0 ? -b3[i] : b3[i];
    if (x3 > bp[2]) bp[2] = x3;
  }
  s_Peak = pk;
  for (int j = 0; j < 3; ++j)
    if (bp[j] > s_BusPk[j]) s_BusPk[j] = bp[j];
  s_nFrames = s_nFrames + k;
  s_nCycles = s_nCycles + (uint32_t)(core::cycles() - t0);   // (one block's ticks: far below the 32-bit wrap)
}

void TakeBusPeaks(float* pk) {
  for (int j = 0; j < 3; ++j) {
    const float p = s_BusPk[j];
    pk[j] = p > 1.0f ? 1.0f : p;
    s_BusPk[j] = 0.0f;
  }
}

static int32_t Add(int32_t a, float x) {
  int64_t s = (int64_t)a + (int64_t)(x * 2147483648.0f);
  return s > 2147483647 ? 2147483647 : s < -2147483647 - 1 ? -2147483647 - 1 : (int32_t)s;
}

// the stock return of the block AddReturn deferred (defer_stock), for AddStockReturn: PRE L/R, POST L/R a frame
static const unsigned kStockBlock = 32;
static float s_StockOut[kStockBlock][4];
static float s_Gf[kStockBlock];   // the stock return's fade gain a frame of the deferred block (core 0)

// one frame of the stock return's fade (core 0): toward 1 while the switch says audible, toward 0 otherwise, kFadeMs end to end
static float FadeStep(bool goal) {
  const float step = 1.0f / (float)(core::mod::kFadeMs * 48);
  s_fFade = goal ? (s_fFade + step > 1.0f ? 1.0f : s_fFade + step) : (s_fFade - step < 0.0f ? 0.0f : s_fFade - step);
  s_fHeard = s_fFade;
  return s_fFade;
}

void AddReturn(int32_t (*out)[12], unsigned n, float (*slots)[4], bool defer_stock) {
  const bool goal = Audible();
  if (defer_stock) {   // once a block: the fade's gain a frame (AddStockReturn may run more than once and reads these)
    memset(s_StockOut, 0, sizeof s_StockOut);   // (a dry or priming ring: nothing to add later)
    for (unsigned f = 0; f < kStockBlock; ++f) s_Gf[f] = f < n ? FadeStep(goal) : s_fFade;
  }
  if (!s_bPrimed) {
    if (s_Rets.size() < kPrime) return;
    s_bPrimed = true;
  }
  const uint8_t* pre = core::out::device().pre;   // the device's table: the Rytm's 2 / 3, a stereo mix's main pair
  for (unsigned f = 0; f < n; ++f) {
    Ret r;
    if (!s_Rets.pop(&r)) {   // ran dry: silence, and prime again
      s_nUnder = s_nUnder + 1;
      s_bPrimed = false;
      return;
    }
    if (slots) slots[f][0] = r.s[0], slots[f][1] = r.s[1], slots[f][2] = r.s[2], slots[f][3] = r.s[3];
    out[f][pre[0]] = Add(out[f][pre[0]], r.l);   // PRE: MAIN FX, through the analog distortion + compressor
    out[f][pre[1]] = Add(out[f][pre[1]], r.r);
    if (r.pl != 0.0f || r.pr != 0.0f) out[f][0] = Add(out[f][0], r.pl), out[f][1] = Add(out[f][1], r.pr);   // POST: MAIN
    if (defer_stock) {
      if (f < kStockBlock) memcpy(s_StockOut[f], r.st, sizeof r.st);
    } else {   // (only while the switch says so, faded) the stock pair's own return, here and so before any scale after this call (saturating, as the send FX's); not the shadow's
      const float g = FadeStep(goal);   // (the non-deferred path, which has no AddStockReturn after it, fades here)
      if (g > 0.0f) {
        if (r.st[0] != 0.0f || r.st[1] != 0.0f) out[f][pre[0]] = Add(out[f][pre[0]], r.st[0] * g), out[f][pre[1]] = Add(out[f][pre[1]], r.st[1] * g);
        if (r.st[2] != 0.0f || r.st[3] != 0.0f) out[f][0] = Add(out[f][0], r.st[2] * g), out[f][1] = Add(out[f][1], r.st[3] * g);
      }
    }
  }
}

void StockTap(float (*out)[4], unsigned n) {
  if (n > kStockBlock) n = kStockBlock;
  memcpy(out, s_StockOut, sizeof(float) * 4 * n);
}

void AddStockReturn(int32_t (*out)[12], unsigned n, float scale, const float* gain) {
  // heard only while the switch says so (AUDIBLE, the ring-out), faded over kFadeMs (480 frames) in and out and gone when core 3's
  // publish is stale; the shadow's and the console's return alone are never added (StockTap has the shadow's)
  const uint8_t* pre = core::out::device().pre;
  if (n > kStockBlock) n = kStockBlock;
  for (unsigned f = 0; f < n; ++f) {
    if (s_Gf[f] <= 0.0f) continue;
    const float g = (gain ? scale * gain[f] : scale) * s_Gf[f];
    const float* s = s_StockOut[f];
    if (s[0] != 0.0f || s[1] != 0.0f) out[f][pre[0]] = Add(out[f][pre[0]], s[0] * g), out[f][pre[1]] = Add(out[f][pre[1]], s[1] * g);
    if (s[2] != 0.0f || s[3] != 0.0f) out[f][0] = Add(out[f][0], s[2] * g), out[f][1] = Add(out[f][1], s[3] * g);
  }
}

static uint32_t Take(volatile uint32_t* p) {
  uint32_t v = *p;
  *p = 0;
  return v;
}

// a word of the stock pair's console line: its place in StockWords
static int* StockWord(core::fx::sfx::StockWords& w, const char* n, int len) {
  struct { const char* n; int* v; } t[] = {
      {"tim", &w.del.tim256}, {"x", &w.del.x}, {"wid", &w.del.wid}, {"fdb", &w.del.fdb}, {"dhpf", &w.del.dhpf},
      {"dlpf", &w.del.dlpf}, {"dov", &w.del.dov}, {"rpre", &w.rev.pre}, {"rdec", &w.rev.rdec}, {"rfrq", &w.rev.frq},
      {"gai", &w.rev.gai}, {"rhpf", &w.rev.rhpf}, {"rlpf", &w.rev.rlpf}, {"drev", &w.drev}, {"dvol", &w.dvol},
      {"rvol", &w.rvol}, {"lev", &w.lev}, {"bpm", &w.bpm120}, {"comp", &s_nStockComp}};
  for (auto& e : t)
    if ((int)strlen(e.n) == len && strncmp(e.n, n, len) == 0) return e.v;
  return nullptr;
}
// the next token of p (spaces between): its start and length; false at the end
static bool Token(const char*& p, const char** t, int* n) {
  while (*p == ' ') ++p;
  if (!*p) return false;
  *t = p;
  while (*p && *p != ' ') ++p;
  *n = (int)(p - *t);
  return true;
}
static bool Number(const char* t, int n, int* v) {
  int x = 0, i = 0;
  if (n == 0 || n > 6) return false;
  for (; i < n; ++i) {
    if (t[i] < '0' || t[i] > '9') return false;
    x = x * 10 + (t[i] - '0');
  }
  *v = x;
  return true;
}
// the words (and the comp) to core 2, odd count while written (control core 3 is the only writer)
static void PublishStock(const core::fx::sfx::StockWords& w, int comp) {
  __atomic_store_n(&s_nStockSeq, s_nStockSeq + 1, __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);   // (the odd count before the words: the seqlock writer)
  s_StockW = w, s_nStockComp = comp;
  __atomic_store_n(&s_nStockSeq, s_nStockSeq + 1, __ATOMIC_RELEASE);
}
// a report that decoded (the parser's listener, control core 3): kept; with follow on its words go to core 2 at once, as
// one set: the stock pair takes them at its next block. Nothing here touches the audio path; a malformed, stale or no
// report never gets here, and the words that were last published stay until the next valid one.
// The shadow takes DVOL / RVOL / LEV from the report too (the A/B has to hear the Rytm's own levels); followed with the pair
// audible (the console), they stay the console's.
static void ApplyReport(const core::mod::FxReport& r) {
  core::fx::sfx::StockWords w = s_StockW;
  core::fx::sfx::words_from_report(r, &w);   // (dvol, rvol, lev and the reverb's core stay the console's)
  if ((s_bShadow || s_bRender) && !s_bStock) w.dvol = r.fx[7] >> 8, w.rvol = r.fx[16] >> 8, w.lev = r.lev >> 8;
  PublishStock(w, s_nStockComp);
}
static bool Following() { return s_bFollow || ((s_bShadow || s_bRender) && !s_bStock); }   // (neither the shadow nor the switch overwrites the console's words)
static void OnReport(const core::mod::FxReport& r) {
  s_Rep = r, s_bHaveRep = true;
  if (!s_pStock) return;
  if (Following()) ApplyReport(r);
}
// the Rytm's mutes or solos changed (the sequencer link, control core 3 as OnReport): the last report's words again, a
// shared pair's by its heard track
static void OnSilenced() {
  if (s_pStock && s_bHaveRep && Following()) ApplyReport(s_Rep);
}
// the switch's shadow flag (control core 3): on, the pair takes the last report's words at once (the next report keeps them
// coming); off, the pair is cleared unless the console holds it audible, so a later shadow starts from silence
static void OnShadow(bool on) {
  if (!s_pStock) return;
  s_bShadow = on;
  if (on) {
    if (s_bHaveRep && !s_bStock) ApplyReport(s_Rep);
  } else if (!s_bStock && !s_bRender) {
    s_bKillReq = true;   // (core 2 clears the tails before its next block: Kill() here could run inside Process)
  }
}
void SetShadow(bool on) { OnShadow(on); }
// the switch's render flag: the pair takes the report's words (its DVOL / RVOL / LEV too: the Pi follows the Rytm's own volumes)
// from the last report at once; when it stops the pair is cleared (unless the console or the shadow holds it)
static void OnRender(bool on) {
  if (on == s_bRender) return;
  s_bRender = on;
  if (on) {
    if (s_bHaveRep && !s_bStock) ApplyReport(s_Rep);
  } else if (!s_bStock && !s_bShadow) {
    s_bKillReq = true;
  }
}
void SetOutput(bool render, bool target, uint32_t t_until, uint32_t pub_ms) {
  if (!s_pStock) return;   // (no memory: the pair never renders and is never heard)
  __atomic_store_n(&s_nOutSeq, s_nOutSeq + 1, __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);   // (the odd count before the words: a seqlock, one writer: control core 3)
  s_bOutTarget = target, s_nOutUntil = t_until, s_nOutPub = pub_ms;
  __atomic_store_n(&s_nOutSeq, s_nOutSeq + 1, __ATOMIC_RELEASE);
  OnRender(render);
}
// core 0: the target, not past its end, core 3's publish not older than kCore3StaleMs (a stalled control core fades the pair)
bool Audible() {
  static bool t = false;   // (the last consistent read: a block that meets a write in progress keeps it)
  static uint32_t until = 0, pub = 0;
  const uint32_t q = __atomic_load_n(&s_nOutSeq, __ATOMIC_ACQUIRE);
  if (!(q & 1)) {
    const bool t1 = s_bOutTarget;
    const uint32_t u1 = s_nOutUntil, p1 = s_nOutPub;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&s_nOutSeq, __ATOMIC_RELAXED) == q) t = t1, until = u1, pub = p1;
  }
  const uint32_t now = core::now_ms();
  // (the shadow's pair alone is never heard: only the console's override or the switch's render plays)
  return t && (s_bStock || s_bRender) && (int32_t)(now - until) < 0 && now - pub <= core::mod::kCore3StaleMs;
}
bool Shadow() { return s_bShadow; }
// the Rytm's link gone (the parser's link listener, control core 3): its last report is no longer followed; the words
// already published stay until the console or the next link's first report changes them
static void OnLinkLost() { s_bHaveRep = false; }

// "stockfx ..." (sendfx_pi.h); false when the line is not one or does not parse (nothing changed then)
static bool StockCommand(const char* p) {
  if (strncmp(p, "stockfx", 7) != 0 || (p[7] != 0 && p[7] != ' ')) return false;
  if (!s_pStock) {
    core::log("stockfx: not reserved (the boot option stockfx=1 reserves its memory)");
    return true;
  }
  p += 7;
  core::fx::sfx::StockWords w = s_StockW;
  int comp = s_nStockComp, on = -1, kill = 0;
  bool follow = s_bFollow;
  const char* t;
  int n;
  bool any = false;
  while (Token(p, &t, &n)) {
    any = true;
    int v, s;
    if (n == 2 && !strncmp(t, "on", 2)) on = 1;
    else if (n == 3 && !strncmp(t, "off", 3)) on = 0;
    else if (n == 4 && !strncmp(t, "kill", 4)) kill = 1;
    else if (n == 3 && !strncmp(t, "pre", 3)) w.post = false, w.rev_route = -1;   // (one route for both: a follow session's reverb route goes)
    else if (n == 4 && !strncmp(t, "post", 4)) w.post = true, w.rev_route = -1;
    else if (n == 6 && !strncmp(t, "follow", 6)) {
      if (!Token(p, &t, &n) || !((n == 2 && !strncmp(t, "on", 2)) || (n == 3 && !strncmp(t, "off", 3)))) return false;
      follow = n == 2;
    } else if (n == 4 && !strncmp(t, "core", 4)) {
      if (!Token(p, &t, &n) || !Number(t, n, &v) || v > 1) return false;
      w.core = v;
    } else if (n == 3 && (!strncmp(t, "del", 3) || !strncmp(t, "rev", 3) || !strncmp(t, "pan", 3))) {
      const char k = t[0];
      if (!Token(p, &t, &n) || !Number(t, n, &s) || s > 7 || !Token(p, &t, &n) || !Number(t, n, &v) || v > 127) return false;
      (k == 'd' ? w.del_send : k == 'r' ? w.rev_send : w.pan)[s] = (uint8_t)v;
    } else {
      int* d = StockWord(w, t, n);
      if (!d || !Token(p, &t, &n) || !Number(t, n, &v)) return false;
      const bool bpm = d == &w.bpm120, cm = d == &s_nStockComp, tim = d == &w.del.tim256;
      if ((bpm && (v < 300 || v > 3000)) || (cm && v > 2000) || (!bpm && !cm && v > 127)) return false;
      if (cm) comp = v;
      else *d = tim ? v << 8 : bpm ? v * 12 : v;   // (bpm: typed in 0.1 BPM, kept in 1/120)
    }
  }
  w.pairs = false;   // (the console's words are a stem's, whichever track plays)
  if (follow && s_bHaveRep) core::fx::sfx::words_from_report(s_Rep, &w);   // following: the report's words win, this line's too
  PublishStock(w, comp);
  const bool follow_changed = follow != s_bFollow;
  s_bFollow = follow;
  if (kill || on == 0) Stock().Kill();   // (off: the tails cleared, so a later `on` starts silent)
  if (on >= 0) s_bStock = on == 1;
  if (!any || on >= 0 || kill || follow_changed) {
    const bool rpost = w.rev_route < 0 ? w.post : w.rev_route != 0;
    const char* route = rpost == w.post ? (w.post ? "POST" : "PRE") : w.post ? "delay POST reverb PRE" : "delay PRE reverb POST";
    const char* fol = !s_bFollow ? "follow off" : s_bHaveRep ? "follow on" : "follow on, no report yet";
    core::log("stockfx: %s, core %d, %s, TIM %d FDB %d DOV %d, RDEC %d GAI %d, DREV %d DVOL %d RVOL %d LEV %d, BPM/10 %d, "
              "comp %d, %s, faults %u",
              s_bStock ? "on" : "off", w.core, route, w.del.tim256 >> 8, w.del.fdb, w.del.dov, w.rev.rdec,
              w.rev.gai, w.drev, w.dvol, w.rvol, w.lev, w.bpm120 / 12, comp, fol, (unsigned)Stock().Faults());
    if (s_bFollow && s_bHaveRep) core::log("stockfx: following report #%u", (unsigned)s_Rep.seq);
  }
  return true;
}

uint64_t StockBench(int core, uint32_t* worst) {
  *worst = 0;
  if (!s_pStock) return 0;
  core::fx::sfx::StockFx& f = Stock();
  core::fx::sfx::StockWords w;
  w.del.tim256 = 23 << 8, w.del.fdb = 64, w.del.dov = 32, w.del.dhpf = 16, w.del.dlpf = 96, w.del.wid = 32;
  w.rev.rdec = 96, w.rev.gai = 64, w.rev.frq = 64, w.rev.rhpf = 8, w.rev.rlpf = 120;
  w.drev = 64, w.core = core;
  for (int s = 0; s < 8; ++s) w.del_send[s] = 64, w.rev_send[s] = 80;
  f.Set(w, 0);
  float z[12][8] = {}, y[12][2];
  while (f.Clearing()) f.Process(z, y, 12);
  float x[12][8];
  uint64_t sum = 0;
  uint32_t wst = 0, seed = 1;
  for (int b = 0; b < 4000; ++b) {
    for (int i = 0; i < 12; ++i)   // (the test signal outside the timing)
      for (int s = 0; s < 8; ++s) seed = seed * 1664525u + 1013904223u, x[i][s] = (float)((int32_t)seed >> 8) * (1.0f / 33554432.0f);
    const uint32_t t0 = core::cycles();
    f.Process(x, y, 12);
    const uint32_t t = core::cycles() - t0;
    sum += t;
    if (t > wst) wst = t;
  }
  *worst = wst;
  f.Set(core::fx::sfx::StockWords(), 0);   // back as at boot, cleared
  f.Kill();
  while (f.Clearing()) f.Process(z, y, 12);
  s_nStockSeen = s_nStockSeq;
  return sum;
}

bool Command(const char* p) {
  char r[400];
  if (StockCommand(p)) return true;
  if (strncmp(p, "stockfx", 7) == 0 && (p[7] == 0 || p[7] == ' ')) {
    core::log("stockfx: not understood (words: tim x wid fdb dhpf dlpf dov rpre rdec rfrq gai rhpf rlpf drev dvol rvol lev "
              "bpm comp; on off pre post kill core; follow on|off; del|rev|pan <stem> <v>)");
    return false;   // (not taken: nothing changed)
  }
  if (strcmp(p, "killfx") == 0) {   // the display's "kill tails"
    core::log(core::fx::all_sound_off() ? "sendfx: kill tails -> cleared" : "sendfx: kill tails ignored (a request within 100 ms)");
    return true;
  }
  if (!core::fx::command(p, r, sizeof r)) return false;
  core::log("%s", r);
  if (p[6] == 0) {   // "sendfx": the stats since the last one
    uint32_t ms = core::now_ms(), dt_ms = ms - s_nLastMs, fr = s_nFrames, frames = fr - s_nLastFrames;
    uint64_t total = s_nCycles, busy = total - s_nLastBusy;
    s_nLastMs = ms, s_nLastFrames = fr, s_nLastBusy = total;
    uint64_t window = (uint64_t)dt_ms * core::cycles_per_second() / 1000;   // the window in ticks (no 32-bit wrap)
    unsigned load = window ? (unsigned)(busy * 100000 / window) : 0;        // 1/1000 %
    unsigned ns = frames ? (unsigned)((double)busy * 1e9 / core::cycles_per_second() * 12 / frames) : 0;   // (a long window: busy x 1e9 passes 2^64)
    unsigned pk = (unsigned)(s_Peak * 1000.0f);
    s_Peak = 0.0f;
    core::log("sendfx: %u frames, core 2 load %u.%03u percent, %u ns a 12-frame block, underruns %u, drops in %u out %u, "
              "peak %u/1000, faults %u",
              frames, load / 1000, load % 1000, ns, Take(&s_nUnder), Take(&s_nDropIn), Take(&s_nDropOut), pk,
              Fx().Faults());
  }
  return true;
}

}  // namespace sendfx_pi
