// pi/engine/web.h - the Pi's own web page (docs/pi-engine.md "Web page"): http://sidecar.local over the on-board
// Ethernet. Circle's mDNS daemon answers sidecar.local and publishes an _http._tcp service; Circle's HTTP daemon
// serves one page (www/index.html, built in), /status (JSON), /log?since=N (the console log's tail from a ring
// buffer), POST /cmd (c=<command>: the serial console's parser, CConsole::Command), /um (the user machines' JSON),
// /lists (the pool and JUNO / FM lists' JSON, core/user/lists.h), /ws (a WebSocket: web_ws.h, docs/web-ws.md), /fs/* (fsweb.h) and /wifi/* (wifi.h: status, scan,
// and the POSTs join, forget, power, accepted from this page only: wifi_conf.h's same_origin) and /pair* (paircode.h:
// the pairing code). Everything that changes something needs the pairing code as well (paircode.h's Gate; /status and
// /log never do). Everything runs as Circle
// tasks on core 0 (Circle's scheduler and network stack are core 0's), between the loop's 1 ms sleeps; the
// Overbridge stream and the USB-C gadget run in core 0's interrupts, which the tasks never mask.
// cmdline.txt web=0: no HTTP daemon and no mDNS (the network itself stays up for link=tcp).
#ifndef _web_h
#define _web_h

#include <circle/device.h>
#include <circle/logger.h>
#include <circle/net/httpdaemon.h>
#include <circle/net/netsubsystem.h>
#include <circle/sched/task.h>
#include <circle/spinlock.h>
#include <circle/string.h>
#include <circle/types.h>

#include "ws_session.h"

class CConsole;

// The logger's target: everything to the serial port as before, and a copy into a ring buffer (64 KB) the page
// reads. Any core may log: one spin lock (IRQs off while a line is copied, a few hundred bytes).
class CLogTee : public CDevice
{
public:
	static const unsigned Size = 65536;		// a power of two
	CLogTee (CDevice *pTarget) : m_pTarget (pTarget) {}
	int Write (const void *pBuffer, size_t nCount) override;
	// The log from byte position nSince (counted from the boot) to now, at most nMax bytes, into pOut; the oldest
	// still held if nSince has been overwritten (or is in the future). *pStart: where the copy begins.
	unsigned ReadSince (u64 nSince, char *pOut, unsigned nMax, u64 *pStart, u64 *pEnd);
private:
	CDevice *m_pTarget;
	char m_Ring[Size];
	volatile u64 m_nTotal = 0;
	CSpinLock m_Lock;
};

// The page's /status fields the kernel knows (kernel.cpp), as JSON members without the braces. The same shape serves
// /health, which is the open one: a different function, not a filter, so nothing can leak into it by being added to
// /status (pi/engine/paircode.h, docs/pi-engine.md "Pairing code").
typedef void TWebStatus (CString *pOut, void *pParam);

class CWebServer : public CHTTPDaemon
{
public:
	static const unsigned MaxContent = 192 * 1024;	// the page (130 KB raw; ?raw sends it whole), 64 KB of /fs/get, the log, the /lists JSON (48 KB)
	static const unsigned MaxMultipart = 66 * 1024;	// an upload chunk (fsweb::kChunkMax) and its multipart framing
	CWebServer (CNetSubSystem *pNet, CLogTee *pLog, CConsole *pConsole, TWebStatus *pStatus, TWebStatus *pHealth,
		    void *pParam, CSocket *pSocket = 0);
	CHTTPDaemon *CreateWorker (CNetSubSystem *pNet, CSocket *pSocket) override;
	THTTPStatus GetContent (const char *pPath, const char *pParams, const char *pFormData, u8 *pBuffer,
				unsigned *pLength, const char **ppContentType) override;
	void WriteAccessLog (const CIPAddress &rRemoteIP, THTTPRequestMethod Method, const char *pURI,
			     THTTPStatus Status, unsigned nContentLength) override {}	// quiet: the page polls
	// GET /ws with an Upgrade header: the WebSocket (web_ws.h, docs/web-ws.md; pi/circle/circle-http-ws.patch calls it)
	boolean UpgradeConnection (const char *pPath, CSocket *pSocket) override;
	static const unsigned MaxWs = 4;	// WebSocket connections at once (each holds its worker task; not in MaxWorkers). A page
						// refused one falls back to polling /status (no levels): 2 was too few for a phone, a
						// laptop and a second tab
	static unsigned WsOpen (void)		{ return s_nWs; }

	static unsigned Requests (void)		{ return s_nRequests; }
	static unsigned MaxUs (void)		{ return s_nMaxUs; }	// the longest GetContent, in us
	static unsigned Commands (void)		{ return s_nCommands; }
	// One log line (kernel.cpp, once a minute): requests, refused (503), connections closed without a request
	// (Circle's "httpd: Receive failed (-12)": nothing arrived within Timeout s, e.g. a browser's spare connection), the
	// longest connection. Nothing when nothing happened since the last line.
	static void LogStats (CLogger *pLogger);
	~CWebServer (void);
	static const unsigned MaxWorkers = 4;	// connections served at once (CreateWorker)
	// Circle's receive timeout per Receive (seconds): a connection that sends nothing for this long ends (its worker
	// with it), so a browser's idle spare connections, or the ones of a client gone with a link change, free their
	// slot after it. A request trickling a byte at a time could hold a slot longer: none of the page's do.
	static const unsigned Timeout = 3;
private:
	static unsigned s_nWorkers, s_nRefused, s_nIdle, s_nMaxLifeMs;
	static CWebServer *s_pWorker[MaxWorkers];	// the live workers (the oldest one's age in the busy line)
	CNetSubSystem *m_pNet;
	CLogTee *m_pLog;
	CConsole *m_pConsole;
	TWebStatus *m_pStatus, *m_pHealth;	// /status (gated) and /health (open: paircode.h's open set)
	void *m_pParam;
	boolean m_bWorker;
	unsigned m_nStart;			// the connection's start, CTimer::GetClockTicks
	boolean m_bServed;			// GetContent ran (FALSE at the end: closed without a request)
	u32 m_nPeer;				// the client's IPv4 address: the pairing code's rate-limit key (paircode.h)
	static unsigned s_nRequests, s_nMaxUs, s_nCommands;
	static unsigned s_nWs, s_nWsTotal, s_nWsRefused;	// /ws: open now, since the boot, refused (web_ws.h)
	void StatusJson (CString *pOut);	// what /status answers (and /ws's status topic)
	static bool WsToken (void *pParam, const char *pToken);
	static size_t WsBuild (void *pParam, wsproto::Topic Topic, char *pOut, size_t nMax);	// the /ws topics' payloads
	static const char *WsCommand (void *pParam, const char *pCmd);
	static bool WsStrip (void *pParam, const char *pName);		// the spectrum topic's strip (spectrum_pi.h)
	static bool WsBox (void *pParam, wsproto::Topic Topic, const char *pSel);	// levels' / spectrum's box (docs/web-ws.md)
	void WsRefuse (const char *pStatus, const char *pWhy);
	CSocket *m_pSocketForWs = 0;
	unsigned m_nWsSlot = 0;			// which of the MaxWs connections (its own share of the peaks, peak_fan.h)
	char m_WsLevelsBox[12] = "";		// the "levels" topic's box selector (bridge::box_slot; "" the base box)
	u64 m_nWsLogAt = 0;			// the "log" topic: the log position sent up to
	boolean m_bWsLogStarted = FALSE;		// the socket being upgraded (UpgradeConnection; Circle keeps its own private)
	static unsigned s_nUnpaired;		// requests refused by the pairing code's gate (paircode.h)
};

// Starts the web page once the network is up (the link may come later than the boot): mDNS (blocks until its
// hostname is claimed: a task of its own, not core 0's loop), the service record, the HTTP daemon.
class CWebStart : public CTask
{
public:
	CWebStart (CNetSubSystem *pNet, CLogTee *pLog, CConsole *pConsole, TWebStatus *pStatus, TWebStatus *pHealth,
		   void *pParam);
	void Run (void) override;
	static const char *Hostname (void)	{ return s_Hostname; }	// "" until mDNS runs
private:
	CNetSubSystem *m_pNet;
	CLogTee *m_pLog;
	CConsole *m_pConsole;
	TWebStatus *m_pStatus, *m_pHealth;
	void *m_pParam;
	static char s_Hostname[64];
};

#endif
