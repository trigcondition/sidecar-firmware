// pi/engine/web.cpp - see web.h.
#include "web.h"
#include "wifi.h"
#include "usb_mode.h"	// usbmode=overbridge: /cmd takes it from this page only (strict)

#include <circle/logger.h>
#include <circle/net/in.h>
#include <circle/net/mdnsdaemon.h>
#include <circle/net/mdnspublisher.h>
#include <circle/sched/scheduler.h>
#include <circle/timer.h>
#include <circle/util.h>

#include <fatfs/ff.h>

#include "bridge.h"
#include "bundleweb.h"
#include "console.h"
#include "crumb.h"		// the crash breadcrumb: the log's tail and the request being served (2026-10-29)
#include "core_port.h"	// core::File: a drive's reads (platform_pi.cpp)
#include "fsweb.h"
#include "rec_pi.h"		// TakeBusy: /fs never deletes the take being recorded
#include "lib/library.h"
#include "poolweb.h"
#include "presetweb.h"
#include "paircode.h"
#include "paircode_pi.h"
#include "usbnet_pi.h"		// the USB-C cable is trusted (docs/usb-network.md)
#include "update_pi.h"		// the firmware update from this page (update.h, docs/web-update.md)
#include "blackbox_pi.h"
#include "midibridge_pi.h"
#include "sidecar_gadget.h"	// usbmidi=os: /cmd refuses link=tcp:<address> while it is on
#include "wifi_conf.h"
#include "web_cmd.h"		// the commands the web may send (/cmd and /ws)
#include "teensy_flash.h"	// the Pi writes the Teensy relay's program: /teensy/put, /teensy/flash, /teensy/state
#include "web_ws.h"		// /ws (docs/web-ws.md)
#include "ws_frame.h"		// its handshake
#include "webnext_path.h"	// /next: the new app from the card
#include "voiceview_json.h"	// the voices topic
#include "voice_pi.h"
#include "ws_topics.h"		// its levels and log payloads
#include "sendfx_pi.h"		// the buses' meters
#include "spectrum_pi.h"		// the spectrum topic
#include "shared.h"		// g_Output, g_PeakFan: the levels
#if SIDECAR_SEQED
#include "seqed_pi.h"		// the sequencer view (the touch editor's)
#include "seqview_json.h"
#endif
#include "version.h"		// the hello's version (tools/gen_version.sh)
#include "hosted/web_page.h"	// build.sh: www/index.html as WebPage[] (a raw string)
#include "hosted/web_page_gz.h"	// build.sh: the same, gzip -9n, as WebPageGz[] (what "/" sends)
#include "user/lists.h"
#include "user/um.h"

static const char From[] = "web";

// A line that names an SSID (wpa_supplicant's own, at the debug level) has the name blanked, on the serial port too
// (wifi_conf.h's redact_ssids): no network's name in the log
static boolean MaySsid (const char *p, size_t n)
{
	for (size_t i = 0; i + 4 <= n; i++)
		if ((p[i] | 0x20) == 's' && (p[i + 1] | 0x20) == 's' && (p[i + 2] | 0x20) == 'i' && (p[i + 3] | 0x20) == 'd') return TRUE;
	return FALSE;
}

int CLogTee::Write (const void *pBuffer, size_t nCount)
{
	char Line[512];
	size_t nAsked = nCount;
	if (MaySsid ((const char *) pBuffer, nCount))
	{
		size_t n = nCount < sizeof Line ? nCount : sizeof Line - 1;	// longer: cut (one log line is shorter)
		memcpy (Line, pBuffer, n);
		nCount = wificonf::redact_ssids (Line, n);
		pBuffer = Line;
	}
	{						// the breadcrumb's copy of the log (crumb.h): under the ring's lock, in order with it
		m_Lock.Acquire ();
		crumb::Log ((const char *) pBuffer, nCount);
		m_Lock.Release ();
	}
	int nResult = m_pTarget->Write (pBuffer, nCount);
	if (nResult == (int) nCount) nResult = (int) nAsked;
	const char *p = (const char *) pBuffer;
	m_Lock.Acquire ();
	u64 n = m_nTotal;
	for (size_t i = 0; i < nCount; i++)
	{
		if (p[i] == '\r') continue;
		m_Ring[n++ & (Size - 1)] = p[i];
	}
	m_nTotal = n;
	m_Lock.Release ();
	return nResult;
}

unsigned CLogTee::ReadSince (u64 nSince, char *pOut, unsigned nMax, u64 *pStart, u64 *pEnd)
{
	m_Lock.Acquire ();
	u64 nEnd = m_nTotal;
	u64 nOldest = nEnd > Size ? nEnd - Size : 0;
	if (nSince < nOldest || nSince > nEnd) nSince = nOldest;
	if (nEnd - nSince > nMax) nSince = nEnd - nMax;		// the newest nMax bytes
	unsigned n = 0;
	for (u64 i = nSince; i < nEnd; i++) pOut[n++] = m_Ring[i & (Size - 1)];
	m_Lock.Release ();
	*pStart = nSince;
	*pEnd = nEnd;
	return n;
}

unsigned CWebServer::s_nWorkers = 0, CWebServer::s_nRefused = 0, CWebServer::s_nIdle = 0, CWebServer::s_nMaxLifeMs = 0;
unsigned CWebServer::s_nRequests, CWebServer::s_nMaxUs, CWebServer::s_nCommands, CWebServer::s_nUnpaired;
CWebServer *CWebServer::s_pWorker[MaxWorkers];
unsigned CWebServer::s_nWs = 0, CWebServer::s_nWsTotal = 0, CWebServer::s_nWsRefused = 0;

CWebServer::CWebServer (CNetSubSystem *pNet, CLogTee *pLog, CConsole *pConsole, TWebStatus *pStatus, TWebStatus *pHealth,
			void *pParam, CSocket *pSocket)
:	CHTTPDaemon (pNet, pSocket, MaxContent, 80, MaxMultipart, Timeout),	// a request that stalls Timeout s is dropped
	m_pNet (pNet), m_pLog (pLog), m_pConsole (pConsole), m_pStatus (pStatus), m_pHealth (pHealth), m_pParam (pParam),
	m_bWorker (pSocket != 0),
	m_nStart (CTimer::GetClockTicks ()), m_bServed (FALSE), m_nPeer (0)
{
	if (!m_bWorker) return;
	const u8 *pIP = pSocket->GetForeignIP ();	// the pairing code limits wrong codes per address (paircode.h)
	if (pIP != 0) m_nPeer = (u32) pIP[0] | (u32) pIP[1] << 8 | (u32) pIP[2] << 16 | (u32) pIP[3] << 24;
	s_nWorkers++;
	for (unsigned i = 0; i < MaxWorkers; i++) if (s_pWorker[i] == 0) { s_pWorker[i] = this; break; }
}

CWebServer::~CWebServer (void)
{
	if (!m_bWorker) return;
	s_nWorkers--;
	for (unsigned i = 0; i < MaxWorkers; i++) if (s_pWorker[i] == this) s_pWorker[i] = 0;
	unsigned ms = (CTimer::GetClockTicks () - m_nStart) / 1000;
	if (ms > s_nMaxLifeMs) s_nMaxLifeMs = ms;
	if (!m_bServed) s_nIdle++;		// ended in ParseRequest: Circle's "Receive failed", or closed before a request
}

void CWebServer::LogStats (CLogger *pLogger)
{
	static unsigned s_nReq, s_nRef, s_nIdl;
	if (s_nRequests == s_nReq && s_nRefused == s_nRef && s_nIdle == s_nIdl) return;
	pLogger->Write ("web", LogNotice, "web: %u requests, %u refused (503), %u not paired, %u closed without a request, "
			"longest connection %u ms, %u open (in the last minute: +%u, +%u, +%u)", s_nRequests, s_nRefused,
			s_nUnpaired, s_nIdle, s_nMaxLifeMs, s_nWorkers,
			s_nRequests - s_nReq, s_nRefused - s_nRef, s_nIdle - s_nIdl);
	s_nReq = s_nRequests;
	s_nRef = s_nRefused;
	s_nIdl = s_nIdle;
	s_nMaxLifeMs = 0;
}

// At most MaxWorkers connections at once (each is one of Circle's tasks): with Wi-Fi's tasks, Circle's own limit of 10
// clients passed MAX_TASKS (20) and panicked ("System limit of tasks exceeded") when a browser's requests, piled up
// while the Pi was away, all arrived at once (measured 2026-10-17, 12 s after a boot). One more gets a fixed 503 with
// Retry-After (one non-blocking send, no task) and is closed: the page retries it (www/index.html, fsRetry).
CHTTPDaemon *CWebServer::CreateWorker (CNetSubSystem *pNet, CSocket *pSocket)
{
	if (s_nWorkers >= MaxWorkers)
	{
		static const char k503[] = "HTTP/1.0 503 Service Unavailable\r\nRetry-After: 1\r\nContent-Type: text/plain\r\n"
					   "Content-Length: 9\r\nConnection: close\r\n\r\n503 busy\n";
		s_nRefused++;
		static unsigned s_nWarnAt = 0;		// the busy line at most every 10 s: the oldest connection's age
		unsigned now = CTimer::GetClockTicks (), nOldest = 0;
		for (unsigned i = 0; i < MaxWorkers; i++)
			if (s_pWorker[i] != 0 && now - s_pWorker[i]->m_nStart > nOldest) nOldest = now - s_pWorker[i]->m_nStart;
		if (s_nWarnAt == 0 || now - s_nWarnAt > 10000000)
		{
			s_nWarnAt = now | 1;
			CLogger::Get ()->Write (From, LogWarning, "busy: %u connections open (the oldest %u ms): 503 (%u so far)",
						s_nWorkers, nOldest / 1000, s_nRefused);
		}
		pSocket->Send (k503, sizeof k503 - 1, MSG_DONTWAIT);
		delete pSocket;
		return 0;
	}
	return new CWebServer (pNet, m_pLog, m_pConsole, m_pStatus, m_pHealth, m_pParam, pSocket);
}

static u64 ParseU64 (const char *p)
{
	u64 n = 0;
	while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
	return n;
}

static int Hex (char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// "a=1&c=notes%3D1" -> the value of pName, URL-decoded (+ is a space); FALSE if absent or too long
static boolean FormValue (const char *pForm, const char *pName, char *pOut, unsigned nSize)
{
	unsigned nName = strlen (pName);
	for (const char *p = pForm; *p; )
	{
		if (strncmp (p, pName, nName) == 0 && p[nName] == '=')
		{
			p += nName + 1;
			unsigned n = 0;
			while (*p && *p != '&')
			{
				char c = *p++;
				if (c == '+') c = ' ';
				else if (c == '%' && Hex (p[0]) >= 0 && Hex (p[1]) >= 0)
				{
					c = (char) (Hex (p[0]) << 4 | Hex (p[1]));
					p += 2;
				}
				if (n + 1 >= nSize) return FALSE;
				pOut[n++] = c;
			}
			pOut[n] = 0;
			return TRUE;
		}
		while (*p && *p != '&') p++;
		if (*p == '&') p++;
	}
	return FALSE;
}

// ---- the file browser's card (fsweb.h's Backend) on FatFs: "SD:" + the path, or a drive's recordings
// (/USB/Recordings/... -> "USB:/Recordings/...", fsweb::volume_path: listed, read, deleted - fsweb refuses the writes).
// A drive's file is read through core::File (platform_pi.cpp: its FIL in an aligned slot, 64 KB pieces through an
// aligned block: the xHCI TRB rule, docs/STORAGE.md). One upload's .part stays open between its 4 KB pieces (closed
// before anything else touches a file); everything here runs in core 0's web tasks.
static CConsole *s_pConsole = 0;
static FIL s_File;
static char s_FilePath[fsweb::kPath + 8] = "";
static char s_SpectrumBox[12] = "";	// the "spectrum" topic's box selector (bridge::box_slot; "" the base box): the last pick wins
static boolean s_bFileOpen = FALSE;
static void SdPath (char *pOut, const char *p) { if (!fsweb::volume_path (p, pOut, fsweb::kPath + 8)) strcpy (pOut, "SD:/?"); }
static void FileClose (void)
{
	if (s_bFileOpen) f_close (&s_File);
	s_bFileOpen = FALSE;
	s_FilePath[0] = 0;
}
static boolean FileOpen (const char *p, boolean bCreate)
{
	if (s_bFileOpen && !bCreate && strcmp (s_FilePath, p) == 0) return TRUE;
	FileClose ();
	char sd[fsweb::kPath + 8];
	SdPath (sd, p);
	if (f_open (&s_File, sd, FA_READ | FA_WRITE | (bCreate ? FA_CREATE_ALWAYS : FA_OPEN_EXISTING)) != FR_OK) return FALSE;
	strcpy (s_FilePath, p);
	s_bFileOpen = TRUE;
	return TRUE;
}
static bool BStat (const char *p, u64 *pSize, bool *pDir)
{
	FileClose ();
	if (strcmp (p, "/") == 0) { *pSize = 0; *pDir = true; return true; }
	char sd[fsweb::kPath + 8];
	SdPath (sd, p);
	FILINFO fi;
	if (f_stat (sd, &fi) != FR_OK) return false;
	*pSize = fi.fsize;
	*pDir = (fi.fattrib & AM_DIR) != 0;
	return true;
}
static int BList (const char *p, fsweb::Entry *pOut, int nMax, bool *pMore)
{
	FileClose ();
	char sd[fsweb::kPath + 8];
	SdPath (sd, p);
	DIR d;
	FILINFO fi;
	if (f_opendir (&d, sd) != FR_OK) return -1;
	int n = 0;
	*pMore = false;
	while (f_readdir (&d, &fi) == FR_OK && fi.fname[0])
	{
		if (n == nMax) { *pMore = true; break; }
		strncpy (pOut[n].name, fi.fname, sizeof pOut[n].name - 1);
		pOut[n].name[sizeof pOut[n].name - 1] = 0;
		pOut[n].size = fi.fsize;
		pOut[n].dir = (fi.fattrib & AM_DIR) != 0;
		pOut[n].fdate = fi.fdate, pOut[n].ftime = fi.ftime;	// (0: written with no clock: get_fattime)
		n++;
	}
	f_closedir (&d);
	return n;
}
static bool BRead (const char *p, u64 nOff, void *pBuf, u32 n, u32 *pGot)
{
	*pGot = 0;
	if (s_bFileOpen && strcmp (s_FilePath, p) == 0)		// the upload's own file (its read-back)
	{
		UINT got = 0;
		if (f_sync (&s_File) != FR_OK || f_lseek (&s_File, nOff) != FR_OK || f_read (&s_File, pBuf, n, &got) != FR_OK) return false;
		*pGot = got;
		return true;
	}
	FileClose ();
	char sd[fsweb::kPath + 8];
	SdPath (sd, p);
	if (fsweb::drive_of (p))		// a drive's: in 64 KB pieces through the aligned block
	{
		core::File df;
		if (!df.open (sd, core::kRead)) return false;
		int r = nOff >= df.fileSize () ? 0 : df.seekSet (nOff) ? df.read (pBuf, n) : -1;
		df.close ();
		if (r < 0) return false;
		*pGot = (u32) r;
		return true;
	}
	FIL f;
	if (f_open (&f, sd, FA_READ) != FR_OK) return false;
	UINT got = 0;
	bool bOK = f_lseek (&f, nOff) == FR_OK && f_read (&f, pBuf, n, &got) == FR_OK;
	f_close (&f);
	*pGot = got;
	return bOK;
}
// Uploads come last at the card (core/msamp/cardq.h): a write waits while the streams need it, 200 ms at most
static void CardWait (void)
{
	for (unsigned t0 = CTimer::GetClockTicks (); bridge::card_busy () && CTimer::GetClockTicks () - t0 < 200000; )
		CScheduler::Get ()->MsSleep (1);
}
static bool BWrite (const char *p, u64 nOff, const void *pBuf, u32 n, bool bCreate)
{
	CardWait ();
	if (!FileOpen (p, bCreate)) return false;
	UINT w = 0;
	return f_lseek (&s_File, nOff) == FR_OK && f_write (&s_File, pBuf, n, &w) == FR_OK && w == n;
}
static bool BRemove (const char *p) { FileClose (); char sd[fsweb::kPath + 8]; SdPath (sd, p); return f_unlink (sd) == FR_OK; }
static bool BRename (const char *a, const char *b)
{
	FileClose ();
	char sa[fsweb::kPath + 8];
	SdPath (sa, a);
	return f_rename (sa, b) == FR_OK;		// the new name without its drive (FatFs)
}
static bool BMkdir (const char *p) { FileClose (); char sd[fsweb::kPath + 8]; SdPath (sd, p); return f_mkdir (sd) == FR_OK; }
static bool BSpace (u64 *pFree, u64 *pTotal)
{
	static u64 s_nFree, s_nTotal;
	static unsigned s_nAt = 0;
	unsigned now = CTimer::Get ()->GetUptime ();
	if (s_nTotal == 0 || now - s_nAt >= 10)			// f_getfree once in 10 s (a FAT scan when FSInfo is stale)
	{
		DWORD nFree;
		FATFS *pFs;
		if (f_getfree ("SD:", &nFree, &pFs) != FR_OK) return false;
		s_nFree = (u64) nFree * pFs->csize * 512;
		s_nTotal = (u64) (pFs->n_fatent - 2) * pFs->csize * 512;
		s_nAt = now;
	}
	*pFree = s_nFree;
	*pTotal = s_nTotal;
	return true;
}
static void BYield (void) { CScheduler::Get ()->Yield (); }
static void BChanged (const char *p)
{
	if (fsweb::drive_of (p)) return;	// a drive's recordings: nothing of the engine's
	if (strncasecmp (p, "/Plugins", 8) == 0 && s_pConsole) s_pConsole->Command ("um=rescan");	// the control core's
	if (strncasecmp (p, "/PRESETS", 8) == 0 && s_pConsole) s_pConsole->Command ("um=presets");	// the PRE lists again
	if (strncasecmp (p, "/MULTISAMPLE", 12) == 0 && s_pConsole) s_pConsole->Command ("msamp=rescan");	// the instruments again
	if (strncasecmp (p, "/WAVETABLES", 11) == 0 && s_pConsole) s_pConsole->Command ("wt=rescan");	// WAVETABLE's tables again
	if ((strncasecmp (p, "/GRANULAR", 9) == 0 || strncasecmp (p, "/Samples", 8) == 0) && s_pConsole)
		s_pConsole->Command ("gr=rescan");	// GRANULAR's samples again (its TAKES / POOL are under /Samples)
	if (s_pConsole && p[0] == '/' && strlen (p) < 160)	// the machines' LIBRARY browsers: that folder listed again
	{
		CString c;
		c.Format ("lib=changed:%s", p);
		s_pConsole->Command (c);
	}
}
// the sample library (core/lib/library.h; the web task runs on core 0, the library's core): an upload with its hash,
// a delete, a rename
static void BStored (const char *p, const u8 *pSha, u32 nCrc) { core::lib::touched (p, pSha, nCrc); }
static void BRemoved (const char *p) { if (!fsweb::drive_of (p)) core::lib::touched (p, 0, 0); }	// (the library: the SD's)
static void BRenamed (const char *a, const char *b) { core::lib::moved (a, b); }
static bool BBusy (const char *p) { return rec_pi::TakeBusy (p); }	// the take being recorded: no delete, no rename
static const fsweb::Backend s_Card = {BStat, BList, BRead, BWrite, BRemove, BRename, BMkdir, BSpace, BYield, BChanged,
				      BStored, BRemoved, BRenamed, BBusy};
const fsweb::Backend *g_pWebCard = &s_Card;	// the web update's card too (update_pi.cpp: the boot check, the commit)

// The Wi-Fi settings' changes come from this page only (wifi_conf.h's same_origin; pi/circle/circle-http-origin.patch
// keeps the headers): the Host one of the Pi's names (sidecar.local, its IP), the Origin (else the Referer) that host.
// bStrict FALSE (/cmd): a request with neither header (a tool such as curl) passes.
static boolean FromPage (CNetSubSystem *pNet, const char *pHost, const char *pOrigin, const char *pReferer, boolean bStrict)
{
	char Name[80];
	strncpy (Name, CWebStart::Hostname (), sizeof Name - 8);
	Name[sizeof Name - 8] = 0;
	if (Name[0]) strcat (Name, ".local");
	CString Ip;
	pNet->GetConfig ()->GetIPAddress ()->Format (&Ip);
	const char *Names[] = {Name, (const char *) Ip};
	return bStrict ? wificonf::same_origin (pHost, pOrigin, pReferer, Names, 2)
		       : wificonf::not_cross_site (pHost, pOrigin, pReferer, Names, 2);
}

// ---- the pairing code's gate (paircode.h, docs/pi-engine.md "Pairing code"). It sits in front of every request that
// changes something; the same-origin check above still runs behind it, so a page on another site is refused even with a
// token it somehow got. /status, /log, the page itself and the read-only JSON are deliberately NOT gated: monitoring and
// diagnostics must work with no code at all.
static const char kNotPaired[] = "not paired: enter the pairing code shown on the Rytm's screen and on the Sidecar's screen";

// THE OPEN SET, and nothing else. Everything not named here needs the pairing code, so a new endpoint is gated unless
// someone deliberately adds it (the old list was the other way round, and a read that nobody thought about - /fs/get -
// served the Wi-Fi key and, worse, the pairing code itself).
//   "/", "/index.html"  the page, so someone can load sidecar.local and see the dialog at all (with the new app on
//                       the card: a few bytes that send the browser on to /next/, see NewAppOnCard)
//   "/classic"          the classic page itself, wherever "/" goes
//   "/bundle-sw.js"     the download's service worker: the browser fetches it on its own, without the page's header,
//                       and it is a built-in static script with nothing of the device in it
//   "/health"           alive, the build, uptime, temperature, the links, the supply, underruns - no names, no
//                       settings, no counts of anything private: enough to tell whether a unit is working
//   "/status"           the whole status, open by the user's decision (2026-10-26: "open as specified" - see a device
//                       working on a shared network). It carries names and settings (host, address, machines, the
//                       project's state) but no credential: no pairing code or token, no Wi-Fi key (checked against a
//                       live answer). Keep it that way: a secret added to WebStatus is readable by anyone here.
//   "/log"              deliberate, and unredacted: it is this project's whole diagnostic basis and a tester must be
//                       able to send a URL. Its steady state is counters; name-bearing lines roll out of the 64 KB
//                       ring in about 25 s (docs/pi-engine.md "Pairing code" > "What is open")
//   "/pair", "/pair/status", "/pair/resume"   pairing itself has to work before you are paired
//   "/pair/show"        the dialog asks for the code on the Rytm's screen (rate-limited: paircode_pi::kShowGapS)
//   "/update/state"     the web update's state (update.h): the versions and where a trial stands, as /status shows
//                       the version - no secret; the page asks it while the Sidecar restarts, before it is paired again
static boolean Open (const char *pPath)
{
	static const char *const kOpen[] = {"/", "/index.html", "/classic", "/bundle-sw.js", "/health", "/status", "/log",
					    "/pair", "/pair/status", "/pair/resume", "/pair/show", "/update/state"};
	for (unsigned i = 0; i < sizeof kOpen / sizeof kOpen[0]; i++) if (strcmp (pPath, kOpen[i]) == 0) return TRUE;
	return strcmp (pPath, "/next") == 0 || strncmp (pPath, "/next/", 6) == 0;	// the new app's files (webnext_path.h): no data in them
}

// The new web app is on the card (sdboot.py web, or web-next's card script): "/" sends the browser to /next/, the
// classic page stays at /classic. Asked at each load of "/": a card without the app (or an
// app taken off again) gets the classic page at once, with no setting to forget.
static boolean NewAppOnCard (void)
{
	FILINFO fi;
	return f_stat ("SD:/.sidecar/www-next/index.html", &fi) == FR_OK || f_stat ("SD:/.sidecar/www-next/index.html.gz", &fi) == FR_OK;
}

static const char NewAppHop[] = "<!doctype html><meta charset=utf-8><title>Sidecar</title>"
	"<meta http-equiv=refresh content=\"0;url=/next/\"><script>location.replace(\"/next/\")</script>"
	"<p><a href=\"/next/\">The Sidecar's page</a> &middot; <a href=\"/classic\">the classic page</a></p>";

// GET /next/<file>: the new web app from the card (webnext_path.h), the .gz sibling when there is one. false: no such
// file (or not one of the app's names): 404; too big for the buffer: 500 and a log line
static THTTPStatus NextFile (const char *pPath, u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	char sd[160];
	if (!webnext::path (pPath, sd, sizeof sd - 4)) return HTTPNotFound;
	size_t n = strlen (sd);
	strcpy (sd + n, ".gz");
	bool bGz = true;
	FIL f;
	if (f_open (&f, sd, FA_READ) != FR_OK)
	{
		sd[n] = 0;
		bGz = false;
		if (f_open (&f, sd, FA_READ) != FR_OK) return HTTPNotFound;
	}
	FSIZE_t nSize = f_size (&f);
	UINT got = 0;
	bool bOK = nSize <= *pLength && f_read (&f, pBuffer, (UINT) nSize, &got) == FR_OK && got == nSize;
	f_close (&f);
	if (!bOK)
	{
		CLogger::Get ()->Write (From, LogWarning, "next: %s not served (%u bytes)", sd + 4, (unsigned) nSize);
		return HTTPInternalServerError;
	}
	sd[n] = 0;					// (the type from the name without .gz)
	*pLength = got;
	*ppContentType = webnext::headers (sd, bGz, webnext::immutable (pPath));
	return HTTPOK;
}

// The refusal's body: "<code> <message>" for the endpoints whose client reads text, JSON for the rest. Decided here,
// in one place, so the Content-Type and the body can never disagree.
static boolean WantsText (const char *pPath)
{
	return strncmp (pPath, "/fs/", 4) == 0 || strcmp (pPath, "/cmd") == 0 || strcmp (pPath, "/update/put") == 0
	       || strcmp (pPath, "/teensy/put") == 0 || strcmp (pPath, "/teensy/flash") == 0;
}

// The session token a request carries: the X-Sidecar-Auth header (what the page sends: a header cannot be set by
// another site's page and is not kept in a browser's history), else a tok= field in a POST's body, for a tool that
// cannot set a header (and for a kernel without circle-http-auth.patch). NEVER the query string: a URL lands in
// browser history, proxy logs and Referer headers (BACKLOG F7; the page and its worker never used it). A body tok= is
// not a CSRF hole either: the token is not ambient (no cookie), so another site's page would have to know it. "" when
// there is none.
static const char *Token (const char *pAuth, const char *pFormData, char *pBuf, unsigned nBuf)
{
	if (pAuth != 0 && pAuth[0] != 0) return pAuth;
	if (FormValue (pFormData, "tok", pBuf, nBuf)) return pBuf;
	return "";
}

// The refusal: HTTP 200 with the code in the body, as every other refusal here (Circle's error pages carry no
// message). X-Sidecar-Pair rides in the Content-Type's value (Circle's daemon writes only that header, and every line
// there ends in CRLF: the same trick as the page's Content-Encoding). The page watches for it and asks for the code
// again, so a device unpaired from somewhere else notices on its next request.
static void PairRefused (const char *pPath, u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	CString s;
	unsigned nWait = paircode_pi::Gate ().global_wait_s ();
	boolean bText = WantsText (pPath);
	if (bText) s.Format ("401 %s\n", kNotPaired);
	else s.Format ("{\"ok\":false,\"code\":401,\"pair\":true,\"wait\":%u,\"error\":\"%s\"}", nWait, kNotPaired);
	unsigned n = s.GetLength () < *pLength ? s.GetLength () : *pLength;
	memcpy (pBuffer, (const char *) s, n);
	*pLength = n;
	*ppContentType = bText ? "text/plain; charset=utf-8\r\nX-Sidecar-Pair: required"
			       : "application/json\r\nX-Sidecar-Pair: required";
}

// {"ok":true} or {"ok":false,"code":N,"error":"..."}: the Wi-Fi settings' answers (always HTTP 200, as Reply)
static void WifiReply (const char *pErr, unsigned nCode, u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	CString s;
	if (pErr == 0) s = "{\"ok\":true}";
	else
	{
		char e[400];
		wificonf::json_escape (pErr, e, sizeof e);
		s.Format ("{\"ok\":false,\"code\":%u,\"error\":\"%s\"}", nCode, e);
	}
	unsigned n = s.GetLength () < *pLength ? s.GetLength () : *pLength;
	memcpy (pBuffer, (const char *) s, n);
	*pLength = n;
	*ppContentType = "application/json";
}

// "<code> <message>" as the body (always HTTP 200: Circle's error pages carry no message); the page reads the code.
static void Reply (const fsweb::Result &r, u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	CString s;
	s.Format ("%d %s\n", r.status, r.msg);
	unsigned n = s.GetLength () < *pLength ? s.GetLength () : *pLength;
	memcpy (pBuffer, (const char *) s, n);
	*pLength = n;
	*ppContentType = "text/plain; charset=utf-8";
}

// The web update's answer: {"ok","code","msg","reboot":"none"|"plain"|"tryboot"} (HTTP 200, as every refusal here)
static void UpdateReply (const fsweb::Result &r, upd::Reboot Rb, u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	char Msg[2 * sizeof r.msg];
	unsigned q = 0;
	for (const char *c = r.msg; *c && q < sizeof Msg - 3; c++)
	{
		if (*c == '"' || *c == '\\') Msg[q++] = '\\';
		Msg[q++] = *c >= 0x20 && *c <= 0x7e ? *c : ' ';
	}
	Msg[q] = 0;
	CString s;
	s.Format ("{\"ok\":%s,\"code\":%d,\"msg\":\"%s\",\"reboot\":\"%s\"}", r.status == 200 ? "true" : "false", r.status, Msg,
		  Rb == upd::kTry ? "tryboot" : Rb == upd::kPlain ? "plain" : "none");
	unsigned n = s.GetLength () < *pLength ? s.GetLength () : *pLength;
	memcpy (pBuffer, (const char *) s, n);
	*pLength = n;
	*ppContentType = "application/json";
}

// What GET /status answers (the /ws status topic too: the same function, so the two can never differ)
void CWebServer::StatusJson (CString *pOut)
{
	CString &s = *pOut;
	s.Format ("{\"host\":\"%s\",\"uptime\":%u,\"web\":{\"requests\":%u,\"maxus\":%u,\"commands\":%u,\"refused\":%u,"
		  "\"idle\":%u,\"open\":%u},",
		  CWebStart::Hostname (), CTimer::Get ()->GetUptime (), s_nRequests, s_nMaxUs, s_nCommands, s_nRefused,
		  s_nIdle, s_nWorkers);
	(*m_pStatus) (&s, m_pParam);
	paircode_pi::Status (&s);		// "pair":{...}: the gate, the counts - never the code itself
	midibridge_pi::Status (&s);		// "midibridge":{...}: the state, the counts - never its token
	s.Append ("}");
}

// ---- /ws, the WebSocket (web_ws.h, docs/web-ws.md). The device's side of ws_session.h: the pairing gate, the status,
// the console. The token arrives in the first "auth" message, never in the URL (a browser cannot set a header on a
// WebSocket); the status topic is open, as GET /status is; a command needs the token, checked again each time.
bool CWebServer::WsToken (void *pParam, const char *pToken)
{
	return usbnet_pi::Trusted () || paircode_pi::Gate ().check (pToken);	// the USB-C cable: trusted (usbnet_pi.h)
}

// One topic's payload (ws_session.h's Host::build). Core 0 (this connection's worker task), like the display loop and the
// stats line that share the peaks (peak_fan.h) and the sequencer view (seqed_pi.h)
size_t CWebServer::WsBuild (void *pParam, wsproto::Topic Topic, char *pOut, size_t nMax)
{
	CWebServer *pThis = (CWebServer *) pParam;
	switch (Topic)
	{
	case wsproto::kStatus:
	{
		CString s;
		pThis->StatusJson (&s);
		size_t n = s.GetLength ();
		if (n > nMax) return 0;
		memcpy (pOut, (const char *) s, n);
		return n;
	}
	case wsproto::kLevels:
	{
		// the sub's box (either slot alike; "" the base box): its own stage's voices, its own buses, its own MAIN
		const int nBox = bridge::box_slot (pThis->m_WsLevelsBox), nStage = bridge::stage_of_slot (nBox);
		float Pk[8][2] = {};
		float X[peakfan::Fan::kExtra] = {};
		if (nStage < 0) return wstopics::levels (Pk, X, X + 8, 0.0f, pOut, nMax, -1);	// no such box now: all 0
		Output &Out = nStage == 0 ? g_Output : g_OutputSide;
		peakfan::Fan &Fan = nStage == 0 ? g_PeakFan : g_PeakFanSide;
		Out.TakeVoicePeaks (Pk);			// into every reader's share, then this connection's own
		Fan.feed_voices (Pk);
		Fan.feed_master (Out.TakePeak ());
		Out.TakeTrkPeaks (X);				// each voice on its own track (only the web reads these)
		sendfx_pi::TakeBusPeaks (nBox, X + 8);		// B1..B3: that box's (whose voices Out carries)
		Fan.feed_extra (X, 0, peakfan::Fan::kExtra);
		peakfan::Reader r = (peakfan::Reader) (peakfan::kWeb + pThis->m_nWsSlot);
		Fan.take_voices (r, Pk);
		Fan.take_extra (r, X);
		return wstopics::levels (Pk, X, X + 8, Fan.take_master (r), pOut, nMax, nBox);
	}
#if SIDECAR_SEQED
	case wsproto::kSeq:
	case wsproto::kSeqPos:
	{
		static sidecar_seq_view_t *s_pView = 0;		// the newest view, shared by the connections (core 0)
		static unsigned s_nSeen = 0;
		if (s_pView == 0) { s_pView = new sidecar_seq_view_t; memset (s_pView, 0, sizeof *s_pView); }
		if (s_pView == 0) return 0;
		seqed_pi::View (s_pView, &s_nSeen);		// (a copy only when it changed)
		if (Topic == wsproto::kSeq) return seqjson::view (*s_pView, pOut, nMax);
		return seqjson::pos (seqed_pi::Playhead (), s_pView->valid ? s_pView->track : -1, s_pView->transport,
				     s_pView->valid ? s_pView->pattern : -1, s_pView->bpm10, pOut, nMax);
	}
#endif
	case wsproto::kSpectrum:
	{
		u8 b[spectrum_pi::kBands];
		int s;
		spectrum_pi::SelectBox (bridge::box_slot (s_SpectrumBox));	// the picked box's slot now (it may have moved)
		boolean bOn = spectrum_pi::Read (b, &s);	// (analysed when due, shared by the connections)
		if (!bOn) memset (b, 0, sizeof b);
		return wstopics::spectrum (bOn ? spectrum_pi::StripName (s) : 0, b, spectrum_pi::kBands, spectrum_pi::kLoHz,
					   spectrum_pi::kHiHz, spectrum_pi::kFloorDb, pOut, nMax, spectrum_pi::Box ());
	}
	case wsproto::kVoices:
	{
		static sidecar_voice_view_t *s_pVoice = new sidecar_voice_view_t;	// (core 0; ~3 KB, not on the stack)
		if (s_pVoice == 0) return 0;
		voice_pi::Fill (s_pVoice, 0, -1, false);	// no scope: the display's tap is its own; no p-locks (the display's dump)
		return voicejson::view (*s_pVoice, pOut, nMax);
	}
	case wsproto::kLog:
	{
		static const unsigned kChunk = 8192;		// the log bytes in one push
		static char *s_pBuf = new char[kChunk];
		if (s_pBuf == 0) return 0;
		u64 nStart, nEnd;
		u64 nSince = pThis->m_nWsLogAt;
		if (!pThis->m_bWsLogStarted)			// a new subscriber: the last few KB for context
		{
			pThis->m_pLog->ReadSince (~0ull >> 1, s_pBuf, 0, &nStart, &nEnd);
			nSince = nEnd > kChunk ? nEnd - kChunk : 0;
		}
		unsigned n = pThis->m_pLog->ReadSince (nSince, s_pBuf, kChunk, &nStart, &nEnd);
		boolean bGap = pThis->m_bWsLogStarted && nStart > nSince;
		size_t nOut = wstopics::log (nStart, nEnd, bGap, s_pBuf, n, pOut, nMax);
		if (nOut != 0)
		{
			pThis->m_nWsLogAt = nEnd;
			pThis->m_bWsLogStarted = TRUE;
		}
		return nOut;
	}
	default:
		return 0;
	}
}

// As POST /cmd: the same list (web_cmd.h), a /ws message counting as a body (never a URL). The upgrade passed the
// strict same-origin check, so usbmode=overbridge is taken here, as on /cmd from the page.
const char *CWebServer::WsCommand (void *pParam, const char *pCmd)
{
	CSidecarGadget *pSidecar = CSidecarGadget::Get ();
	const char *pWhy = webcmd::refused (pCmd, true, pSidecar != 0 && pSidecar->OsUpdate ());
	if (pWhy != 0)
	{
		CLogger::Get ()->Write (From, LogWarning, "ws: command refused: %s", pWhy);
		return pWhy;
	}
	s_nCommands++;
	CLogger::Get ()->Write (From, LogNotice, "command :%s (ws)", CWifi::IsSecret (pCmd) ? "wifi=join:..." : pCmd);
	((CWebServer *) pParam)->m_pConsole->Command (pCmd);
	return 0;
}

static boolean WsStillOn (void) { return paircode_pi::WebOn (); }

// a sub to "spectrum" named its strip: one for all readers, the last pick wins (spectrum_pi.h)
bool CWebServer::WsStrip (void *pParam, const char *pName)
{
	int s = spectrum_pi::StripIndex (pName);
	if (s < 0) return false;
	spectrum_pi::Select (s);
	return true;
}

// a sub to "levels" or "spectrum" named its box (ws_session.h box_word checked it): levels' is this connection's,
// spectrum's one for all readers (the last pick wins, as its strip). Resolved at each push (bridge::box_slot)
bool CWebServer::WsBox (void *pParam, wsproto::Topic Topic, const char *pSel)
{
	char *pTo = Topic == wsproto::kLevels ? ((CWebServer *) pParam)->m_WsLevelsBox : s_SpectrumBox;
	strncpy (pTo, pSel, sizeof s_SpectrumBox - 1);
	pTo[sizeof s_SpectrumBox - 1] = 0;
	return true;
}

// the topics this build serves (the sequencer's only with core/seq in the tree)
static const unsigned WsTopics = 1u << wsproto::kLevels | 1u << wsproto::kLog | 1u << wsproto::kVoices | 1u << wsproto::kSpectrum
#if SIDECAR_SEQED
				 | 1u << wsproto::kSeq | 1u << wsproto::kSeqPos
#endif
				 ;

// A refused upgrade: a plain HTTP answer, no body, the connection closed
void CWebServer::WsRefuse (const char *pStatus, const char *pWhy)
{
	s_nWsRefused++;
	CLogger::Get ()->Write (From, LogWarning, "ws: refused (%s): %s (Origin \"%s\")", pStatus, pWhy, GetRequestOrigin ());
	CString s;
	s.Format ("HTTP/1.1 %s\r\nContent-Length: 0\r\nSec-WebSocket-Version: 13\r\nConnection: close\r\n\r\n", pStatus);
	m_pSocketForWs->Send ((const char *) s, s.GetLength (), MSG_DONTWAIT);
}

boolean CWebServer::UpgradeConnection (const char *pPath, CSocket *pSocket)
{
	if (strcmp (pPath, "/ws") != 0) return FALSE;		// another path: plain HTTP, as before
	m_bServed = TRUE;
	s_nRequests++;
	m_pSocketForWs = pSocket;
	char Accept[29];
	if (!paircode_pi::WebOn ()) WsRefuse ("503 Service Unavailable", paircode_pi::kWebOff);
	else if (!wsframe::is_websocket (GetRequestUpgrade ())) WsRefuse ("400 Bad Request", "Upgrade is not websocket");
	else if (strcmp (GetRequestWsVersion (), "13") != 0) WsRefuse ("426 Upgrade Required", "Sec-WebSocket-Version is not 13");
	else if (!wsframe::accept_key (GetRequestWsKey (), Accept)) WsRefuse ("400 Bad Request", "no valid Sec-WebSocket-Key");
	// the strict same-origin check, as /midibridge/set: a browser always sends Origin on a WebSocket, and another
	// site's page must not reach the console through it (WebSockets are not covered by the same-origin policy)
	else if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
		WsRefuse ("403 Forbidden", "not from this page (the strict same-origin check)");
	else if (s_nWs >= MaxWs) WsRefuse ("503 Service Unavailable", "busy: MaxWs connections open");
	else
	{
		// counted as a WebSocket, no longer as an HTTP worker (MaxWorkers stays for the page's requests)
		s_nWorkers--;
		for (unsigned i = 0; i < MaxWorkers; i++) if (s_pWorker[i] == this) s_pWorker[i] = 0;
		s_nWs++;
		static_assert (peakfan::kReaders - peakfan::kWeb == (int) MaxWs, "one peak reader per /ws connection (peak_fan.h)");
		static boolean s_bSlot[MaxWs];			// which slot is in use (each its own share of the peaks)
		m_nWsSlot = 0;
		while (m_nWsSlot < MaxWs - 1 && s_bSlot[m_nWsSlot]) m_nWsSlot++;
		s_bSlot[m_nWsSlot] = TRUE;
		s_nWsTotal++;
		CLogger::Get ()->Write (From, LogNotice, "ws: a client connected (%u open)", s_nWs);
		static const ws_pi::TDevice Device = {0, WsToken, WsBuild, WsTopics, WsCommand, WsStillOn, SIDECAR_VERSION, CWebServer::Commands, WsStrip, WsBox};
		ws_pi::TDevice Dev = Device;
		Dev.pParam = this;
		m_WsLevelsBox[0] = 0;				// a new connection: the base box's levels until its sub names one
		ws_pi::TStats St;
		m_pSocketForWs = 0;
		ws_pi::Serve (pSocket, Accept, Dev, &St);		// deletes pSocket
		m_nStart = CTimer::GetClockTicks ();		// "longest connection" (LogStats) stays the HTTP requests'
		s_bSlot[m_nWsSlot] = FALSE;
		s_nWs--;
		s_nWorkers++;					// the destructor counts it out again
		CLogger::Get ()->Write (From, LogNotice, "ws: closed (%u%s): %u pushes, %u coalesced, %u refused, %u malformed "
					"(%u open, %u since the boot, %u refused upgrades)", St.nCode,
					St.nCode == 1008 ? ", a policy close: bad requests, a ping flood or a client that stopped reading" : "",
					St.nPushes, St.nCoalesced,
					St.nRefused, St.nBad, s_nWs, s_nWsTotal, s_nWsRefused);
		return TRUE;
	}
	m_pSocketForWs = 0;
	delete pSocket;
	return TRUE;
}

THTTPStatus CWebServer::GetContent (const char *pPath, const char *pParams, const char *pFormData, u8 *pBuffer,
				    unsigned *pLength, const char **ppContentType)
{
	struct TCrumbWeb { TCrumbWeb (const char *p) { crumb::Web (p, true); } ~TCrumbWeb () { crumb::Web (0, false); } } CrumbWeb (pPath);
	unsigned t0 = CTimer::GetClockTicks ();
	THTTPStatus Status = HTTPOK;
	s_nRequests++;
	m_bServed = TRUE;
	char TokBuf[paircode::kTokenHex + 2];
	const char *pTok = Token (GetRequestAuth (), pFormData, TokBuf, sizeof TokBuf);
	if (!paircode_pi::WebOn ())		// the Rytm's SIDECAR MENU > WEB UI: off - every path refuses, the page too
	{
		CString s;
		const boolean bHtml = strcmp (pPath, "/") == 0 || strcmp (pPath, "/index.html") == 0;
		if (bHtml)
			s.Format ("<!doctype html><meta charset=utf-8><title>Sidecar</title><p>The Sidecar's %s. Turn it on "
				  "there, then reload.</p>", paircode_pi::kWebOff + 4);
		else if (WantsText (pPath)) s.Format ("503 %s\n", paircode_pi::kWebOff);
		else s.Format ("{\"ok\":false,\"code\":503,\"webui\":false,\"error\":\"%s\"}", paircode_pi::kWebOff);
		unsigned n = s.GetLength () < *pLength ? s.GetLength () : *pLength;
		memcpy (pBuffer, (const char *) s, n);
		*pLength = n;
		*ppContentType = bHtml ? "text/html; charset=utf-8" : WantsText (pPath) ? "text/plain; charset=utf-8"
											: "application/json";
		return HTTPOK;
	}
	// the pairing gate; skipped on the USB-C network (usbnet_pi.h): the stack runs on the cable, so every request came
	// over it - trust follows the interface, never an address. The X-Sidecar-Auth header must still be there (any value,
	// the pages send "usb"): another site's page open on the computer cannot send it (a CORS preflight, never answered),
	// so it cannot change the Sidecar through the trusted cable (an <img> GET, a form POST)
	if (!Open (pPath) && !(usbnet_pi::Trusted () && GetRequestAuth ()[0]) && !paircode_pi::Gate ().check (pTok))
	{
		PairRefused (pPath, pBuffer, pLength, ppContentType);
		s_nUnpaired++;
		return HTTPOK;
	}
	if ((strcmp (pPath, "/") == 0 || strcmp (pPath, "/index.html") == 0) && strstr (pParams, "raw") == 0 && NewAppOnCard ())
	{
		unsigned n = sizeof NewAppHop - 1;
		if (n > *pLength) return HTTPInternalServerError;
		memcpy (pBuffer, NewAppHop, n);
		*pLength = n;
		*ppContentType = "text/html; charset=utf-8\r\nCache-Control: no-store";
	}
	else if (strcmp (pPath, "/") == 0 || strcmp (pPath, "/index.html") == 0 || strcmp (pPath, "/classic") == 0)
	{
		// No code on the Rytm from here any more: a page load never carries the header, so every reload of a
		// PAIRED owner's tab flashed the code over the Rytm (audit 2026-10-26). The page asks for it itself, with
		// POST /pair/show, once it knows it really is unpaired (no saved pairing, or a stale one).
		// gzip (about a quarter of the 120 KB over Wi-Fi; every browser takes it). Circle's daemon writes only
		// Content-Type, so the other headers ride in its value (each line ends in CRLF there). no-cache: a reload asks
		// again (Circle answers no 304), so a new kernel's page is never stale. ?raw: plain, for tools (curl without
		// --compressed).
		boolean bRaw = strstr (pParams, "raw") != 0;
		unsigned n = bRaw ? sizeof WebPage - 1 : sizeof WebPageGz;
		if (n > *pLength) return HTTPInternalServerError;
		memcpy (pBuffer, bRaw ? (const void *) WebPage : (const void *) WebPageGz, n);
		*pLength = n;
		*ppContentType = bRaw ? "text/html; charset=utf-8\r\nCache-Control: no-store"
				      : "text/html; charset=utf-8\r\nContent-Encoding: gzip\r\nVary: Accept-Encoding\r\nCache-Control: no-cache";
	}
	else if (strcmp (pPath, "/next") == 0 || strncmp (pPath, "/next/", 6) == 0)
	{
		Status = NextFile (pPath, pBuffer, pLength, ppContentType);
	}
	else if (strcmp (pPath, "/health") == 0)
	{
		// Open, no code: is this unit alive and well? The build, the uptime, the temperature, the links, the
		// supply and the underruns - and nothing else. No host name, no address, no settings, no names, no
		// counts of paired devices. (/status carries all of that and is open too, by the user's decision; /health
		// stays the small answer for a check that needs nothing else.)
		CString s = "{\"alive\":true,";
		(*m_pHealth) (&s, m_pParam);
		s.Append ("}");
		unsigned n = s.GetLength ();
		if (n > *pLength) return HTTPInternalServerError;
		memcpy (pBuffer, (const char *) s, n);
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/status") == 0)
	{
		CString s;
		StatusJson (&s);
		unsigned n = s.GetLength ();
		if (n > *pLength) return HTTPInternalServerError;
		memcpy (pBuffer, (const char *) s, n);
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/blackbox") == 0)	// the black box's file (blackbox_pi.h; not in the open set: paired only)
	{
		const char *p = strstr (pParams, "off=");
		const unsigned long long nOff = p != 0 ? ParseU64 (p + 4) : ~0ull;
		const unsigned Head = 48, nMax = *pLength - Head < 65536 ? *pLength - Head : 65536;
		unsigned long long nSize, nFrom;
		unsigned n = blackbox_pi::Read (strstr (pParams, "old=1") != 0, nOff, (char *) pBuffer + Head, nMax, &nSize, &nFrom);
		CString h;
		h.Format ("%lu %lu\n", (unsigned long) nSize, (unsigned long) nFrom);
		unsigned nh = h.GetLength ();
		memmove (pBuffer + nh, pBuffer + Head, n);
		memcpy (pBuffer, (const char *) h, nh);
		*pLength = nh + n;
		*ppContentType = "text/plain; charset=utf-8";
	}
	else if (strcmp (pPath, "/prevboot") == 0)	// the last crashed boot's report and log tail (kernel.cpp CrumbToCard; paired only)
	{
		core::File f;
		if (!f.open ("/.sidecar/prevboot.txt", core::kRead)) return HTTPNotFound;
		const unsigned nMax = *pLength < 65536 ? *pLength : 65536;
		int n = f.read (pBuffer, nMax);
		f.close ();
		if (n < 0) return HTTPInternalServerError;
		*pLength = (unsigned) n;
		*ppContentType = "text/plain; charset=utf-8";
	}
	else if (strcmp (pPath, "/log") == 0)
	{
		// "since=N": the first line is "START END", then the log's bytes START..END (the client asks since=END next)
		const char *p = strstr (pParams, "since=");
		u64 nSince = p != 0 ? ParseU64 (p + 6) : 0;
		const unsigned Head = 48;
		u64 nStart, nEnd;
		unsigned n = m_pLog->ReadSince (nSince, (char *) pBuffer + Head, *pLength - Head, &nStart, &nEnd);
		CString h;
		h.Format ("%lu %lu\n", (unsigned long) nStart, (unsigned long) nEnd);
		unsigned nh = h.GetLength ();
		memmove (pBuffer + nh, pBuffer + Head, n);
		memcpy (pBuffer, (const char *) h, nh);
		*pLength = nh + n;
		*ppContentType = "text/plain; charset=utf-8";
	}
	else if (strcmp (pPath, "/cmd") == 0)
	{
		char Cmd[200];		// wifi=join:SSID:PASS is up to 106 characters, pool=S:<path> up to 191
		boolean bForm = FormValue (pFormData, "c", Cmd, sizeof Cmd);
		if (!bForm && !FormValue (pParams, "c", Cmd, sizeof Cmd))
		{	// (a body Circle did not read as a form lands here: circle-http-case.patch)
			CLogger::Get ()->Write (From, LogWarning, "web: /cmd refused: no c= (a form body of %u bytes)", (unsigned) strlen (pFormData));
			return HTTPBadRequest;
		}
		// another site's page cannot post commands (its Origin is not ours); wifi= only in a POST's body (never a URL)
		// midibridge= neither: /cmd's origin check is the lenient one, and the bridge can carry an OS upgrade, so it
		// is turned on only from the page (POST /midibridge/set, strict) or on the serial console. usbmidi= (and its
		// older name osupdate=) neither, for the same reason: it lets OS upgrades through the USB-C MIDI port
		// (usbmidi_os.h); cmdline.txt or the serial console only. And while usbmidi=os: is on or emu, link=tcp:<address>
		// neither: it would send the computer's MIDI (Transfer content, an OS image) to any host and bring that
		// host's MIDI back as the Rytm's. link=tcp (cmdline's emuhost=) and link=usb stay allowed. usbmode=overbridge
		// (usb_mode.h raises: the box's requests and async channel then pass unfiltered) only with the strict
		// same-origin check, as POST /midibridge/set; usbmode=class / cmdline lower the exposure and stay lenient
		// Each refusal logs why (the command itself not: it may be wifi=join with its key), the headers the same-origin
		// checks read included: the page can only say "refused" for a 400, the log says which
		CSidecarGadget *pSidecar = CSidecarGadget::Get ();
		const char *pWhy = 0;
		if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), FALSE))
			pWhy = "not from this page (the same-origin check)";
		else if (usb_mode::raises (Cmd) && !FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
			pWhy = "usbmode=overbridge: not from this page (the strict same-origin check)";
		else pWhy = webcmd::refused (Cmd, bForm, pSidecar != 0 && pSidecar->OsUpdate ());	// (web_cmd.h: the list /ws shares)
		if (pWhy != 0)
		{
			CLogger::Get ()->Write (From, LogWarning, "web: /cmd refused: %s (Host \"%s\", Origin \"%s\", Referer \"%s\")",
						pWhy, GetRequestHost (), GetRequestOrigin (), GetRequestReferer ());
			memset (Cmd, 0, sizeof Cmd);
			return HTTPBadRequest;
		}
		// (wdtest hangs core 0 on purpose: the watchdog's reboot ends a RAM kernel; web_cmd.h refuses it, and an empty one)
		s_nCommands++;
		CLogger::Get ()->Write (From, LogNotice, "command :%s", CWifi::IsSecret (Cmd) ? "wifi=join:..." : Cmd);
		m_pConsole->Command (Cmd);
		memset (Cmd, 0, sizeof Cmd);
		memcpy (pBuffer, "ok\n", 3);
		*pLength = 3;
		*ppContentType = "text/plain";
	}
	else if (strncmp (pPath, "/pair", 5) == 0 && (pPath[5] == 0 || pPath[5] == '/'))
	{						// the pairing code itself (paircode.h)
		paircode::Gate &g = paircode_pi::Gate ();
		const char *op = pPath[5] ? pPath + 6 : "";
		char Id[paircode::kIdHex + 2], Secret[paircode::kSecretHex + 2], Token2[paircode::kTokenHex + 2];
		CString s;
		if (strcmp (op, "status") == 0)		// open, no code: the page asks whether it must pair at all
		{
			// "hdr": this request carried X-Sidecar-Auth. The page always sends it once it holds a token, so
			// hdr false there means the header is not reaching GetContent at all - a kernel built without
			// pi/circle/circle-http-auth.patch - which otherwise looks exactly like "pairing does not stick".
			// "host": the mDNS name, so the page can say that http://<host>.local and http://<ip> are different
			// sites to a browser and do not share a remembered device. Both are already public on the LAN.
			// "wait": this address's own (paircode.h: per peer). "rng": false, the gate refuses everything
			// (the random generator failed its self-test). "trusted": this connection came over the USB-C cable
			// (usbnet_pi.h): nothing to pair, the page goes on as with the gate off.
			s.Format ("{\"gate\":\"%s\",\"paired\":%s,\"clients\":%u,\"sessions\":%u,\"wait\":%u,\"digits\":%u,"
				  "\"hdr\":%s,\"rng\":%s,\"host\":\"%s\",\"trusted\":%s}",
				  g.mode () == paircode::kOff ? "off" : g.mode () == paircode::kFixed ? "fixed" : "on",
				  g.check_quiet (pTok) ? "true" : "false", g.clients (), g.sessions (), g.lock_left_s (m_nPeer),
				  paircode::kDigits, GetRequestAuth ()[0] ? "true" : "false", g.rng_ok () ? "true" : "false",
				  CWebStart::Hostname (), usbnet_pi::Trusted () ? "true" : "false");
		}
		else if (strcmp (op, "show") == 0)	// open, POST: the dialog puts the code on the Rytm's screen
		{
			// Open because an unpaired page is the one that needs it; rate-limited (kShowGapS) because anyone on
			// the network can send it, and a box over the Rytm while someone plays is a disruption. Nothing
			// leaks: the code goes to the Rytm's screen, never into the answer.
			if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), FALSE))
				return HTTPBadRequest;
			// The answer says whether it was shown, or how long the gap still has to run (the page's button
			// says so); the gap is no secret, and the code is never in the answer.
			unsigned nWait = 0;
			boolean bShown = !g.check_quiet (pTok) && paircode_pi::ShowUnpaired (&nWait);
			s.Format ("{\"ok\":true,\"shown\":%s,\"wait\":%u}", bShown ? "true" : "false", nWait);
		}
		else if (op[0] == 0)			// POST /pair: code= (the body only, never the URL), name=, remember=1
		{
			if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), FALSE))
				return HTTPBadRequest;	// another site's page cannot even try the code
			char Code[paircode::kDigits + 2], Name[paircode::kNameMax + 2], Rem[4];
			boolean bCode = FormValue (pFormData, "code", Code, sizeof Code);
			if (!FormValue (pFormData, "name", Name, sizeof Name)) Name[0] = 0;
			// the name is the client's own text and it is logged below: printable ASCII only, so it cannot
			// forge a log line (paircode's clean_name does the same for the copy kept on the card)
			for (char *q = Name; *q; q++) if (*q < 0x20 || *q > 0x7e) *q = '?';
			boolean bRem = !FormValue (pFormData, "remember", Rem, sizeof Rem) || Rem[0] != '0';
			paircode::Result r = bCode ? g.pair (Code, Name, bRem, Id, Secret, Token2, m_nPeer) : paircode::kBadInput;
			memset (Code, 0, sizeof Code);
			memset ((char *) pFormData, 0, strlen (pFormData));	// the daemon's copy of the body
			if (r == paircode::kOk)
			{
				CLogger::Get ()->Write (From, LogNotice, "a device paired with the code (\"%s\"): %u paired, "
							"%u session(s)", Name, g.clients (), g.sessions ());
				paircode_pi::Hide ();		// the job is done: off the Rytm's screen
				paircode_pi::Save ();
				s.Format ("{\"ok\":true,\"token\":\"%s\",\"client\":\"%s\",\"secret\":\"%s\"}", Token2,
					  Id, Secret);
				memset (Secret, 0, sizeof Secret);
			}
			else
			{
				unsigned nSince = 0;	// at most one line every 10 s: a flood cannot push the log's tail out
				if (g.take_report (&nSince))
					CLogger::Get ()->Write (From, LogWarning, "%u pairing attempt(s) refused (the last: %s)",
								nSince, paircode::err_text (r));
				s.Format ("{\"ok\":false,\"code\":403,\"wait\":%u,\"error\":\"%s\"}", g.lock_left_s (m_nPeer),
					  paircode::err_text (r));
			}
		}
		else if (strcmp (op, "resume") == 0)	// a device that is already paired: its id and secret for a session
		{
			if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), FALSE))
				return HTTPBadRequest;
			char Cl[paircode::kIdHex + 2], Se[paircode::kSecretHex + 2];
			boolean bOK = FormValue (pFormData, "client", Cl, sizeof Cl) && FormValue (pFormData, "secret", Se, sizeof Se);
			paircode::Result r = bOK ? g.resume (Cl, Se, Token2, m_nPeer) : paircode::kNoDevice;
			memset (Se, 0, sizeof Se);
			memset ((char *) pFormData, 0, strlen (pFormData));
			unsigned nSince = 0;
			if (r != paircode::kOk && g.take_report (&nSince))
				CLogger::Get ()->Write (From, LogWarning, "%u pairing attempt(s) refused (the last: %s)", nSince,
							paircode::err_text (r));
			// stale: the page drops its saved pairing (a device this Sidecar does not know, or the gate off); any other
			// refusal (kNoRandom) keeps it for the next try
			if (r == paircode::kOk) s.Format ("{\"ok\":true,\"token\":\"%s\"}", Token2);
			else s.Format ("{\"ok\":false,\"code\":403,\"stale\":%s,\"wait\":%u,\"error\":\"%s\"}",
					r == paircode::kNoDevice || r == paircode::kOffGate ? "true" : "false", g.lock_left_s (m_nPeer),
					paircode::err_text (r));
		}
		else if (strcmp (op, "forget") == 0 || strcmp (op, "revoke") == 0)	// from the page, and paired
		{
			if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
				WifiReply ("refused: not from this page (the same-origin check)", 403, pBuffer, pLength, ppContentType);
			else		// the gate above already turned away anyone without a session
			{
				unsigned nWas = g.clients ();
				if (op[0] == 'f') g.forget (pTok);
				else
				{
					g.revoke_all ();
					midibridge_pi::PairingReset ();	// the Rytm MIDI bridge closes with it
				}
				CLogger::Get ()->Write (From, LogNotice, "pair: %s (%u paired devices, was %u)",
							op[0] == 'f' ? "this device unpaired itself" : "every device unpaired",
							g.clients (), nWas);
				paircode_pi::Save ();
				s = "{\"ok\":true}";
			}
			if (s.GetLength () == 0) { unsigned us = CTimer::GetClockTicks () - t0; if (us > s_nMaxUs) s_nMaxUs = us; return HTTPOK; }
		}
		else return HTTPNotFound;
		unsigned n = s.GetLength ();
		if (n > *pLength) return HTTPInternalServerError;
		memcpy (pBuffer, (const char *) s, n);
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/midibridge") == 0 || strcmp (pPath, "/midibridge/set") == 0)
	{						// the Rytm MIDI bridge (midibridge_pi.h): paired (the gate above) and from this page
		if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
		{
			WifiReply ("refused: not from this page (the same-origin check)", 403, pBuffer, pLength, ppContentType);
			unsigned us = CTimer::GetClockTicks () - t0;
			if (us > s_nMaxUs) s_nMaxUs = us;
			return HTTPOK;
		}
		if (pPath[11] == '/')			// set: on=, os=, data= 0|1, the body only (never the URL)
		{
			char On[4], Os[4], Da[4];
			boolean bOn = FormValue (pFormData, "on", On, sizeof On), bOs = FormValue (pFormData, "os", Os, sizeof Os);
			boolean bDa = FormValue (pFormData, "data", Da, sizeof Da);
			const char *pErr = !bOn && !bOs && !bDa ? "on=, os= or data="
					 : midibridge_pi::WebSet (bOn ? On : 0, bOs ? Os : 0, bDa ? Da : 0);
			if (pErr != 0) { WifiReply (pErr, 400, pBuffer, pLength, ppContentType); return HTTPOK; }
		}
		int n = midibridge_pi::WebJson ((char *) pBuffer, *pLength);
		if (n < 0) return HTTPInternalServerError;
		*pLength = n;
		*ppContentType = "application/json\r\nCache-Control: no-store";
	}
	else if (strncmp (pPath, "/wifi/", 6) == 0)	// the Wi-Fi settings (wifi.h, docs/pi-engine.md "Wi-Fi settings")
	{
		CWifi *w = CWifi::Get ();
		const char *op = pPath + 6;
		if (w == 0) return HTTPNotFound;
		if (strcmp (op, "status") == 0)	// the only answer with an SSID in it (the stored one, the scan's)
		{
			CString s;
			w->Settings (&s);
			unsigned n = s.GetLength ();
			if (n > *pLength) return HTTPInternalServerError;
			memcpy (pBuffer, (const char *) s, n);
			*pLength = n;
			*ppContentType = "application/json";
		}
		else if (strcmp (op, "scan") == 0) WifiReply (w->Scan (), 409, pBuffer, pLength, ppContentType);
		else if (strcmp (op, "join") == 0 || strcmp (op, "forget") == 0 || strcmp (op, "power") == 0)
		{
			if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
				WifiReply ("refused: not from this page (the same-origin check)", 403, pBuffer, pLength, ppContentType);
			else if (op[0] == 'j')		// the body only: ssid=, psk=, open=1 (never the URL)
			{
				char SSID[wificonf::kSsidMax + 2], PSK[66], Open[4];
				boolean bSSID = FormValue (pFormData, "ssid", SSID, sizeof SSID);
				boolean bPSK = FormValue (pFormData, "psk", PSK, sizeof PSK);
				boolean bOpen = FormValue (pFormData, "open", Open, sizeof Open) && Open[0] == '1';
				if (!bPSK) PSK[0] = 0;
				const char *pErr = !bSSID ? wificonf::err_text (wificonf::kSsid)
					: !bPSK && !bOpen && strstr (pFormData, "psk=") ? wificonf::err_text (wificonf::kPsk)
					: w->Join (SSID, strlen (SSID), PSK, bOpen);
				memset (PSK, 0, sizeof PSK);
				memset ((char *) pFormData, 0, strlen (pFormData));	// the daemon's copy of the body
				WifiReply (pErr, 400, pBuffer, pLength, ppContentType);
			}
			else if (op[0] == 'f') WifiReply (w->Forget (), 409, pBuffer, pLength, ppContentType);
			else
			{
				char On[4];
				if (!FormValue (pFormData, "on", On, sizeof On) || (On[0] != '0' && On[0] != '1') || On[1]) return HTTPBadRequest;
				WifiReply (w->Power (On[0] == '1'), 409, pBuffer, pLength, ppContentType);
			}
		}
		else return HTTPNotFound;
	}
	else if (strcmp (pPath, "/um") == 0)		// the user machines (core/user/um.h's JSON) and the card's space
	{
		int n = um::json_copy ((char *) pBuffer, *pLength - 128);
		if (n <= 0) { memcpy (pBuffer, "[]", 2); n = 2; }
		u64 nFree = 0, nTotal = 0;
		if (n > 2 && BSpace (&nFree, &nTotal))
		{
			CString s;
			s.Format (",{\"t\":\"mem\",\"k\":\"sd\",\"size\":%lu,\"used\":%lu}]", (unsigned long) nTotal,
				  (unsigned long) (nTotal - nFree));
			memcpy (pBuffer + n - 1, (const char *) s, s.GetLength ());	// over the closing ']'
			n += s.GetLength () - 1;
		}
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/lists") == 0)		// the JUNO / FM lists (and the old DSP SAMPLE pool) (core/user/lists.h's JSON)
	{
		int n = lists::json_copy ((char *) pBuffer, *pLength);
		if (n <= 0) { memcpy (pBuffer, "{}", 2); n = 2; }
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/pool") == 0)		// the Pool tab: one bank of a POOL list (poolweb.h; reads only)
	{
		int n = poolweb::json (pParams, (char *) pBuffer, *pLength);
		if (n <= 0) { memcpy (pBuffer, "{}", 2); n = 2; }
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/presets") == 0)		// the Pool tab's JUNO / 6-OP lists: a window of the preset index (presetweb.h; reads only)
	{
		int n = presetweb::json (pParams, (char *) pBuffer, *pLength);
		if (n <= 0) { memcpy (pBuffer, "{}", 2); n = 2; }
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strcmp (pPath, "/usbnet/reboot") == 0)	// docs/usb-network.md: the page's "Reboot onto USB-C"
	{
		// gated (above), from this page only (strict), and only while a computer's USB-C network started after the
		// boot chose Wi-Fi or Ethernet: not a general reboot button
		CString s;
		if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
			s = "{\"ok\":false,\"error\":\"not from this page (the same-origin check)\"}";
		else if (!usbnet_pi::RequestReboot ())
			s = "{\"ok\":false,\"error\":\"no computer started a USB-C network late: nothing to reboot for\"}";
		else
		{
			s = "{\"ok\":true}";
			CLogger::Get ()->Write (From, LogNotice, "the page asked for a reboot onto the USB-C network");
		}
		unsigned n = s.GetLength () < *pLength ? s.GetLength () : *pLength;
		memcpy (pBuffer, (const char *) s, n);
		*pLength = n;
		*ppContentType = "application/json";
	}
	else if (strncmp (pPath, "/bundle", 7) == 0 || strcmp (pPath, "/time") == 0 || strncmp (pPath, "/usb/", 5) == 0)
	{						// project bundles (bundleweb.h): every POST from this page only
		bundleweb::Reply r;
		boolean bPage = FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE);
		if (!bundleweb::handle (pPath, pParams, pFormData, bPage, pBuffer, *pLength, &r)) return HTTPNotFound;
		if (r.status == 404 && strcmp (pPath, "/bundle/zip") == 0) return HTTPNotFound;	// (the download's end)
		*pLength = r.len;	// other refusals: HTTP 200 with {"ok":false,...} (Circle's error pages carry no message)
		*ppContentType = r.type;
	}
	else if (strncmp (pPath, "/teensy/", 8) == 0)		// the Teensy relay's program (teensy_flash.h, docs/teensy-flash.md)
	{
		// paired (the gate above), and the writes from this page or a tool (the lenient same-origin check, as /cmd):
		// the PC's tools/teensy_flash.py sends a build without a browser
		const char *op = pPath + 8;
		char Num[24];
		if (strcmp (op, "state") == 0)
		{
			int n = teensy_flash::StateJson ((char *) pBuffer, *pLength);
			if (n <= 0) return HTTPInternalServerError;
			*pLength = n;
			*ppContentType = "application/json";
		}
		else if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), FALSE))
		{
			fsweb::Result rf = {403, "refused: not from this page (the same-origin check)"};
			Reply (rf, pBuffer, pLength, ppContentType);
		}
		else if (strcmp (op, "put") == 0)		// off=, total=, crc= ; the chunk as the multipart's one part (as /update/put)
		{
			const char *pHead;
			const u8 *pData = 0;
			unsigned nData = 0;
			if (!GetMultipartFormPart (&pHead, &pData, &nData)) { pData = (const u8 *) ""; nData = 0; }
			u64 nOff = FormValue (pParams, "off", Num, sizeof Num) ? ParseU64 (Num) : 0;
			u64 nTotal = FormValue (pParams, "total", Num, sizeof Num) ? ParseU64 (Num) : 0;
			u32 nCrc = FormValue (pParams, "crc", Num, sizeof Num) ? (u32) ParseU64 (Num) : 0;
			fsweb::Result r = {400, "bad request"};
			teensy_flash::Put (nOff, nTotal, nCrc, pData, nData, &r);
			Reply (r, pBuffer, pLength, ppContentType);
		}
		else if (strcmp (op, "flash") == 0)		// expect= (body or query): the build the relay must name afterwards
		{
			char Expect[24];
			if (!FormValue (pFormData, "expect", Expect, sizeof Expect) && !FormValue (pParams, "expect", Expect, sizeof Expect))
				Expect[0] = 0;
			fsweb::Result r = {400, "bad request"};
			teensy_flash::Start (Expect, &r);
			Reply (r, pBuffer, pLength, ppContentType);
		}
		else return HTTPNotFound;
	}
	else if (strncmp (pPath, "/update/", 8) == 0)		// the firmware update (update.h, docs/web-update.md)
	{
		// paired (the gate above; /update/state is open) and every POST from this page only (strict, as the Wi-Fi
		// settings): this is the one way from the network to the boot files when cmdline.txt has sdport=0
		const char *op = pPath + 8;
		upd::Env Env = update_pi::Env ();
		char Num[24];
		if (strcmp (op, "state") == 0)
		{
			int n = upd::state_json (Env, (char *) pBuffer, *pLength);
			if (n <= 0) return HTTPInternalServerError;
			*pLength = n;
			*ppContentType = "application/json";
		}
		else if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), TRUE))
		{
			fsweb::Result rf = {403, "refused: not from this page (the same-origin check)"};
			if (strcmp (op, "put") == 0) Reply (rf, pBuffer, pLength, ppContentType);
			else UpdateReply (rf, upd::kNone, pBuffer, pLength, ppContentType);
		}
		else if (strcmp (op, "put") == 0)		// off=, total=, crc= ; the chunk as the multipart's one part (as /fs/put)
		{
			const char *pHead;
			const u8 *pData = 0;
			unsigned nData = 0;
			if (!GetMultipartFormPart (&pHead, &pData, &nData)) { pData = (const u8 *) ""; nData = 0; }
			u64 nOff = FormValue (pParams, "off", Num, sizeof Num) ? ParseU64 (Num) : 0;
			u64 nTotal = FormValue (pParams, "total", Num, sizeof Num) ? ParseU64 (Num) : 0;
			u32 nCrc = FormValue (pParams, "crc", Num, sizeof Num) ? (u32) ParseU64 (Num) : 0;
			fsweb::Result r = {400, "bad request"};
			upd::put (Env, nOff, nTotal, nCrc, pData, nData, &r);
			if (!(r.status == 200 && strncmp (r.msg, "ok", 2) == 0)) FileClose ();
			Reply (r, pBuffer, pLength, ppContentType);
		}
		else if (strcmp (op, "install") == 0 || strcmp (op, "previous") == 0 || strcmp (op, "discard") == 0)
		{
			boolean bForce = (FormValue (pFormData, "force", Num, sizeof Num) || FormValue (pParams, "force", Num, sizeof Num)) && Num[0] == '1';
			fsweb::Result r = {400, "bad request"};
			upd::Reboot Rb = upd::kNone;
			if (op[0] == 'i') Rb = upd::install (Env, bForce, &r);
			else if (op[0] == 'p') Rb = upd::previous (Env, bForce, &r);
			else upd::discard (Env, &r);
			FileClose ();
			if (op[0] != 'd') CLogger::Get ()->Write (From, Rb != upd::kNone ? LogNotice : LogWarning, "update: %s%s: %d %s", op,
								 bForce ? " (forced)" : "", r.status, r.msg);
			if (Rb != upd::kNone) update_pi::RequestReboot (Rb);
			UpdateReply (r, Rb, pBuffer, pLength, ppContentType);
		}
		else return HTTPNotFound;
	}
	else if (strncmp (pPath, "/fs/", 4) == 0)		// the file browser (fsweb.h)
	{
		// /fs/* is the one group that never had a second layer: before the pairing code it had no origin check
		// at all, so a page on another site could reach it by DNS rebinding (the Host header is only looked at
		// when FromPage runs). Reads go strict - the page sends a Referer on its own GETs, a rebound page's
		// Host is not ours - and the four writes lenient, so a tool with no Origin still works.
		boolean bRead = strcmp (pPath + 4, "ls") == 0 || strcmp (pPath + 4, "get") == 0;
		if (!FromPage (m_pNet, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), bRead))
		{
			fsweb::Result rf = {403, "refused: not from this page (the same-origin check)"};
			Reply (rf, pBuffer, pLength, ppContentType);
			unsigned us = CTimer::GetClockTicks () - t0;
			if (us > s_nMaxUs) s_nMaxUs = us;
			return HTTPOK;
		}
		s_pConsole = m_pConsole;
		char Path[fsweb::kPath + 1], To[fsweb::kPath + 1], Num[24];
		fsweb::Result r = {400, "bad request"};
		if (!FormValue (pParams, "path", Path, sizeof Path)) Path[0] = 0;
		const char *op = pPath + 4;
		if (strcmp (op, "ls") == 0)
		{
			int n = fsweb::list_json (s_Card, Path[0] ? Path : "/", (char *) pBuffer, *pLength, &r);
			if (n <= 0) Reply (r, pBuffer, pLength, ppContentType);
			else { *pLength = n; *ppContentType = "application/json"; }
		}
		else if (strcmp (op, "get") == 0)		// a range: off=, len= (at most 64 KB)
		{
			u64 nOff = FormValue (pParams, "off", Num, sizeof Num) ? ParseU64 (Num) : 0;
			unsigned nLen = FormValue (pParams, "len", Num, sizeof Num) ? (unsigned) ParseU64 (Num) : 65536;
			if (nLen > 65536) nLen = 65536;
			if (nLen > *pLength) nLen = *pLength;
			u32 got = 0;
			// reachable(): /fs/get does not go through fsweb's own entry points, so the content
			// confinement has to be asked for here (fsweb.h "WHAT IT CAN REACH")
			if (!fsweb::reachable (Path) || !BRead (Path, nOff, pBuffer, nLen, &got)) return HTTPNotFound;
			*pLength = got;
			*ppContentType = "application/octet-stream";
		}
		else if (strcmp (op, "put") == 0)		// off=, total=, crc= ; the chunk as the multipart's one part
		{
			const char *pHead;
			const u8 *pData = 0;
			unsigned nData = 0;
			if (!GetMultipartFormPart (&pHead, &pData, &nData)) { pData = (const u8 *) ""; nData = 0; }
			u64 nOff = FormValue (pParams, "off", Num, sizeof Num) ? ParseU64 (Num) : 0;
			u64 nTotal = FormValue (pParams, "total", Num, sizeof Num) ? ParseU64 (Num) : 0;
			u32 nCrc = FormValue (pParams, "crc", Num, sizeof Num) ? (u32) ParseU64 (Num) : 0;
			fsweb::put (s_Card, Path, nOff, nTotal, nCrc, pData, nData, &r);
			if (!(r.status == 200 && strncmp (r.msg, "ok", 2) == 0)) FileClose ();
			Reply (r, pBuffer, pLength, ppContentType);
		}
		else if (strcmp (op, "del") == 0) { fsweb::remove (s_Card, Path, &r); Reply (r, pBuffer, pLength, ppContentType); }
		else if (strcmp (op, "mkdir") == 0)		// p=1: every missing folder on the way (a dropped folder)
		{
			if (FormValue (pParams, "p", Num, sizeof Num) && Num[0] == '1') fsweb::mkdirs (s_Card, Path, &r);
			else fsweb::mkdir (s_Card, Path, &r);
			Reply (r, pBuffer, pLength, ppContentType);
		}
		else if (strcmp (op, "mv") == 0)
		{
			if (!FormValue (pParams, "to", To, sizeof To)) To[0] = 0;
			fsweb::rename (s_Card, Path, To, &r);
			Reply (r, pBuffer, pLength, ppContentType);
		}
		else return HTTPNotFound;
	}
	else Status = HTTPNotFound;
	unsigned us = CTimer::GetClockTicks () - t0;
	if (us > s_nMaxUs) s_nMaxUs = us;
	return Status;
}

char CWebStart::s_Hostname[64] = "";

CWebStart::CWebStart (CNetSubSystem *pNet, CLogTee *pLog, CConsole *pConsole, TWebStatus *pStatus, TWebStatus *pHealth,
		      void *pParam)
:	m_pNet (pNet), m_pLog (pLog), m_pConsole (pConsole), m_pStatus (pStatus), m_pHealth (pHealth), m_pParam (pParam)
{
	SetName ("webstart");
}

void CWebStart::Run (void)
{
	CScheduler *S = CScheduler::Get ();
	while (!m_pNet->IsRunning ()) S->MsSleep (100);		// the Ethernet link is up
	new CWebServer (m_pNet, m_pLog, m_pConsole, m_pStatus, m_pHealth, m_pParam);	// the listener (port 80)
	CmDNSPublisher *pPub = new CmDNSPublisher (m_pNet);	// starts Circle's mDNS daemon: sidecar.local
	static const char *Text[] = {"path=/", nullptr};
	while (!pPub->PublishService ("Sidecar | Expander", "_http._tcp", 80, Text)) S->MsSleep (100);
	CString h = CmDNSDaemon::Get ()->GetHostname ();
	strncpy (s_Hostname, (const char *) h, sizeof s_Hostname - 1);
	CLogger::Get ()->Write (From, LogNotice, "http://%s.local/ (port 80, _http._tcp \"Sidecar | Expander\")", s_Hostname);
	// done: the daemons are tasks of their own; this one ends
}
