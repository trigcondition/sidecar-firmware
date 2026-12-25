// pi/engine/tests/shim_tcp/udp_stubs.cpp - what Circle's network, link, ARP, ICMP, transport and UDP code calls and that needs hardware or
// tasks: the timer, the event, the logger (its lines counted), the scheduler's Yield, the network device (frames out collected, frames in given
// by the test) and the two accessors of CNetSubSystem that CSocket uses. Everything else is Circle's own code.
#include <circle/debug.h>
#include <circle/logger.h>
#include <circle/net/dnsclient.h>
#include <circle/net/netbuffer.h>
#include <circle/net/netdevlayer.h>
#include <circle/net/netsubsystem.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/synchronizationevent.h>
#include <circle/string.h>
#include <circle/synchronize.h>
#include <circle/timer.h>

#include <cstdio>
#include <cstdlib>

#include "udp_host.h"

namespace udphost {
std::vector<std::vector<unsigned char>> out;
std::deque<std::vector<unsigned char>> in;
unsigned ticks = 100 * HZ, lines = 0;
CNetConfig *config = nullptr;
CTransportLayer *transport = nullptr;
struct Pending { TKernelTimerHandler *fn; void *param, *ctx; unsigned due; bool live; };
static std::vector<Pending> pending;
void advance (unsigned dt) {
  ticks += dt;
  std::vector<Pending> run;
  for (auto &p : pending) if (p.live && (int) (ticks - p.due) >= 0) { p.live = false; run.push_back (p); }
  for (auto &p : run) p.fn (0, p.param, p.ctx);
}
}  // namespace udphost
using namespace udphost;

static char obj[1];
CTimer *CTimer::Get (void) { return (CTimer *) obj; }
unsigned CTimer::GetTicks (void) const { return ticks; }
unsigned CTimer::GetTime (void) const { return ticks / HZ; }
TKernelTimerHandle CTimer::StartKernelTimer (unsigned d, TKernelTimerHandler *fn, void *param, void *ctx) {
  pending.push_back ({fn, param, ctx, ticks + d, true});
  return pending.size ();
}
void CTimer::CancelKernelTimer (TKernelTimerHandle h) { if (h >= 1 && h <= pending.size ()) pending[h - 1].live = false; }

CSynchronizationEvent::CSynchronizationEvent (boolean) : m_pWaitListHead (0) {}
CSynchronizationEvent::~CSynchronizationEvent (void) {}
void CSynchronizationEvent::Clear (void) {}
void CSynchronizationEvent::Set (void) {}
void CSynchronizationEvent::Wait (void) {}
boolean CSynchronizationEvent::WaitWithTimeout (unsigned) { return FALSE; }

CLogger *CLogger::Get (void) { return (CLogger *) obj; }
void CLogger::Write (const char *, TLogSeverity, const char *, ...) { lines++; }
CString::CString (void) : m_pBuffer (0), m_nSize (0) {}
CString::~CString (void) {}
CString::operator const char * (void) const { return ""; }
size_t CString::GetLength (void) const { return 0; }
void CString::Format (const char *, ...) {}
void DebugHexDump (const void *, unsigned, const char *, unsigned) {}
void EnterCritical (unsigned) {}
void LeaveCritical (void) {}
extern "C" void assertion_failed (const char *expr, const char *file, unsigned line) {
  std::fprintf (stderr, "Circle assertion failed: %s (%s:%u)\n", expr, file, line);
  std::abort ();
}

CScheduler *CScheduler::Get (void) { return (CScheduler *) obj; }
void CScheduler::Yield (void) {}

static const unsigned char kMac[6] = {2, 0, 0, 0, 0, 1};
const CMACAddress *CNetDeviceLayer::GetMACAddress (void) const { static CMACAddress a (kMac); return &a; }
void CNetDeviceLayer::Send (CNetBuffer *p) {
  const unsigned char *b = (const unsigned char *) p->GetPtr ();
  out.emplace_back (b, b + p->GetLength ());
  delete p;
}
CNetBuffer *CNetDeviceLayer::Receive (void) {
  if (in.empty ()) return 0;
  CNetBuffer *p = new CNetBuffer (CNetBuffer::Receive, in.front ().size (), in.front ().data ());
  in.pop_front ();
  return p;
}
boolean CNetDeviceLayer::IsRunning (void) const { return TRUE; }
boolean CNetDeviceLayer::SetMulticastFilter (const u8 [][MAC_ADDRESS_SIZE]) { return TRUE; }

CNetConfig *CNetSubSystem::GetConfig (void) { return config; }
CTransportLayer *CNetSubSystem::GetTransportLayer (void) { return transport; }
CDNSClient::CDNSClient (CNetSubSystem *) {}
CDNSClient::~CDNSClient (void) {}
boolean CDNSClient::Resolve (const char *, CIPAddress *) { return FALSE; }
