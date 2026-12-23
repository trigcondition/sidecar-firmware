// pi/engine/tests/shim_tcp/tcp_stubs.cpp - the few Circle parts that lib/net/tcpconnection.cpp calls and that need hardware:
// the timer (a manual clock, kernel timers fired by the test), the synchronization event, the logger, the network layer's
// Send (the segments the connection sends are collected for the test to read) and the network configuration's address.
// Everything else (CNetBuffer, the queues, the checksum, the RTO calculator, CIPAddress, CPtrList) is Circle's own code.
#include <circle/net/networklayer.h>
#include <circle/net/netconfig.h>
#include <circle/net/ipaddress.h>
#include <circle/net/netbuffer.h>
#include <circle/sched/synchronizationevent.h>
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/string.h>
#include <circle/synchronize.h>
#include <circle/debug.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "tcp_host.h"

namespace tcphost {
std::vector<Sent> sent;
unsigned ticks = 100 * HZ;
struct Pending { TKernelTimerHandler *fn; void *param; void *ctx; bool live; unsigned due; };
static std::vector<Pending> pending;
static CIPAddress own ((u32) 0xC0A84D02);

void fire_timers (void) {
  std::vector<Pending> run;
  for (auto &p : pending) if (p.live) { run.push_back (p); p.live = false; }
  for (auto &p : run) p.fn (0, p.param, p.ctx);
}
void fire_timer (unsigned type) {
  std::vector<Pending> run;
  for (auto &p : pending) if (p.live && (unsigned) (uintptr) p.param == type) { run.push_back (p); p.live = false; }
  for (auto &p : run) p.fn (0, p.param, p.ctx);
}
unsigned live_timers (unsigned type) {
  unsigned n = 0;
  for (auto &p : pending) if (p.live && (unsigned) (uintptr) p.param == type) n++;
  return n;
}
void advance (unsigned dt) {
  ticks += dt;
  std::vector<Pending> run;
  for (auto &p : pending) if (p.live && (int) (ticks - p.due) >= 0) { run.push_back (p); p.live = false; }
  for (auto &p : run) p.fn (0, p.param, p.ctx);
}
void reset (void) {
  sent.clear ();
  pending.clear ();
  ticks = 100 * HZ;
}
}  // namespace tcphost

static char timer_obj[1];
CTimer *CTimer::Get (void) { return (CTimer *) timer_obj; }
unsigned CTimer::GetTicks (void) const { return tcphost::ticks; }
unsigned CTimer::GetTime (void) const { return tcphost::ticks / HZ; }
TKernelTimerHandle CTimer::StartKernelTimer (unsigned delay, TKernelTimerHandler *fn, void *param, void *ctx) {
  tcphost::pending.push_back ({fn, param, ctx, true, tcphost::ticks + delay});
  return tcphost::pending.size ();
}
void CTimer::CancelKernelTimer (TKernelTimerHandle h) {
  if (h >= 1 && h <= tcphost::pending.size ()) tcphost::pending[h - 1].live = false;
}

CSynchronizationEvent::CSynchronizationEvent (boolean) : m_pWaitListHead (0) {}
CSynchronizationEvent::~CSynchronizationEvent (void) {}
void CSynchronizationEvent::Clear (void) {}
void CSynchronizationEvent::Set (void) {}
void CSynchronizationEvent::Wait (void) {}
boolean CSynchronizationEvent::WaitWithTimeout (unsigned) { return FALSE; }

static char logger_obj[1];
CLogger *CLogger::Get (void) { return (CLogger *) logger_obj; }
void CLogger::Write (const char *, TLogSeverity, const char *, ...) {}
void CString::Format (const char *, ...) {}
void DebugHexDump (const void *, unsigned, const char *, unsigned) {}
void EnterCritical (unsigned) {}
void LeaveCritical (void) {}
extern "C" void assertion_failed (const char *expr, const char *file, unsigned line) {
  std::fprintf (stderr, "Circle assertion failed: %s (%s:%u)\n", expr, file, line);
  std::abort ();
}

const CIPAddress *CNetConfig::GetIPAddress (void) const { return &tcphost::own; }

boolean CNetworkLayer::Send (const CIPAddress &, CNetBuffer *pPacket, int, boolean) {
  tcphost::Sent s;
  const unsigned char *p = (const unsigned char *) pPacket->GetPtr ();
  s.bytes.assign (p, p + pPacket->GetLength ());
  tcphost::sent.push_back (s);
  delete pPacket;
  return TRUE;
}
