// pi/engine/tests/test_http_headers.cpp - what the Sidecar's web server makes of a request's address, Host, Origin and Referer: Circle's
// real HTTP daemon (lib/net/httpdaemon.cpp with the pi/circle/circle-http-*.patch chain) reads a request's bytes, and the
// same-origin rules of wifi_conf.cpp judge what it kept. The socket, the task and the log are stubs. The Makefile builds it with
// the whole chain, without circle-http-toolong.patch ("origin", "referer" and "host" must fail there) and without
// circle-http-longuri.patch ("path" and "params" must fail there).
#include <circle/logger.h>
#include <circle/net/httpdaemon.h>
#include <circle/net/ipaddress.h>
#include <circle/net/socket.h>
#include <circle/sched/task.h>
#include <circle/string.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../wifi_conf.h"
#include "check.h"

static std::string in;		// the request's bytes the daemon has not read yet
static unsigned piece = ~0u;	// at most so many come in at once

CTask::CTask (unsigned, boolean) {}
CTask::~CTask (void) {}
void CTask::Run (void) {}
void CTask::SetName (const char *) {}
CSynchronizationEvent::CSynchronizationEvent (boolean) {}
CSynchronizationEvent::~CSynchronizationEvent (void) {}
CNetSocket::CNetSocket (CNetSubSystem *) {}
CNetSocket::~CNetSocket (void) {}
CSocket::CSocket (CNetSubSystem *p, int) : CNetSocket (p) {}
CSocket::~CSocket (void) {}
int CSocket::Bind (u16) { return 0; }
int CSocket::Connect (const CIPAddress &, u16) { return -1; }
int CSocket::Listen (unsigned) { return 0; }
CSocket *CSocket::Accept (CIPAddress *, u16 *) { return 0; }
int CSocket::Send (const void *, unsigned n, int) { return (int) n; }
int CSocket::Receive (void *p, unsigned n, int)
{
	if (n > in.size ()) n = in.size ();
	if (n > piece) n = piece;
	memcpy (p, in.data (), n);
	in.erase (0, n);
	return (int) n;
}
int CSocket::SetOptionReceiveTimeout (unsigned) { return 0; }
int CSocket::SetOptionSendTimeout (unsigned) { return 0; }
int CSocket::SetOptionBroadcast (boolean) { return 0; }
int CSocket::SetOptionAddMembership (const CIPAddress &) { return 0; }
int CSocket::SetOptionDropMembership (const CIPAddress &) { return 0; }
int CSocket::SendTo (const void *, unsigned, int, const CIPAddress &, u16) { return -1; }
int CSocket::ReceiveFrom (void *, unsigned, int, CIPAddress *, u16 *) { return -1; }
int CNetSocket::Connect (const char *, const char *) { return -1; }
const u8 *CSocket::GetForeignIP (void) const { static const u8 a[4] = {127, 0, 0, 1}; return a; }
static char obj[1];
CLogger *CLogger::Get (void) { return (CLogger *) obj; }
void CLogger::Write (const char *, TLogSeverity, const char *, ...) {}
CString::CString (void) : m_pBuffer (0), m_nSize (0) {}
CString::~CString (void) {}
CString::operator const char * (void) const { return ""; }
size_t CString::GetLength (void) const { return 0; }
void CString::Format (const char *, ...) {}
extern "C" void assertion_failed (const char *e, const char *f, unsigned l) { fprintf (stderr, "Circle assertion failed: %s (%s:%u)\n", e, f, l); abort (); }

struct Seen { bool served; std::string host, origin, referer, auth, form, path, params; int status; };
static Seen seen;
class Server : public CHTTPDaemon
{
public:
	Server (void) : CHTTPDaemon (0, new CSocket (0, 0), 4096) {}
	CHTTPDaemon *CreateWorker (CNetSubSystem *, CSocket *) { return 0; }
	void WriteAccessLog (const CIPAddress &, THTTPRequestMethod, const char *, THTTPStatus Status, unsigned) { seen.status = Status; }
	THTTPStatus GetContent (const char *pPath, const char *pParams, const char *pForm, u8 *, unsigned *pLength, const char **)
	{
		seen = {true, GetRequestHost (), GetRequestOrigin (), GetRequestReferer (), GetRequestAuth (), pForm, pPath, pParams, 0};
		*pLength = 0;
		return HTTPOK;
	}
};
static const Seen &send (const std::string &request)
{
	seen = Seen ();
	in = request;
	Server s;
	s.Run ();
	return seen;
}
static const Seen &ask (const std::string &headers)	// a form's POST with these headers
{
	return send ("POST /cmd HTTP/1.1\r\n" + headers + "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 9\r\n\r\nc=notes=1");
}

static const char *const kNames[] = {"sidecar.local", "192.168.1.20"};
static bool lenient (const Seen &s) { return wificonf::not_cross_site (s.host.c_str (), s.origin.c_str (), s.referer.c_str (), kNames, 2); }
static bool strict (const Seen &s) { return wificonf::same_origin (s.host.c_str (), s.origin.c_str (), s.referer.c_str (), kNames, 2); }
static bool ours (const Seen &s) { return wificonf::not_rebound (s.host.c_str (), kNames, 2); }
// a host name of n characters, in labels of at most 63 (253 is the longest DNS allows)
static std::string name (unsigned n)
{
	std::string s;
	while (s.size () < n) s += (s.size () % 64 == 63) ? '.' : 'a';
	return s;
}
static const std::string kHost = "Host: sidecar.local\r\n";

int main (void)		// (Circle declares it so; CASE=<name> runs one)
{
	const std::string t = getenv ("CASE") ? getenv ("CASE") : "";
	const bool all = t.empty ();
	if (all || t == "works")
	{
		Seen s = ask (kHost + "Origin: http://sidecar.local\r\nReferer: http://sidecar.local/next/\r\nX-Sidecar-Auth: usb\r\n");
		CHECK (s.served && s.form == "c=notes=1" && s.auth == "usb");
		CHECK (lenient (s) && strict (s) && ours (s));		// the page
		s = ask (kHost);
		CHECK (s.served && s.origin.empty () && s.referer.empty () && lenient (s) && !strict (s));	// curl
		CHECK (!lenient (ask (kHost + "Origin: http://evil.example\r\n")) && seen.served);
		CHECK (!lenient (ask (kHost + "Origin: null\r\n")) && seen.served);
		// the longest that fit are kept as they are
		const std::string o = "http://" + name (249), h = name (128);
		CHECK (o.size () == 256 && ask (kHost + "Origin: " + o + "\r\n").origin == o);
		CHECK (ask ("Host: " + h + "\r\n").host == h && !ours (seen));
		// a token that is too long is no token
		CHECK (ask (kHost + "X-Sidecar-Auth: " + std::string (65, 'a') + "\r\n").auth.empty () && seen.served);
	}
	if (all || t == "origin")	// too long an Origin is refused
	{
		const std::string o = "http://" + name (253);
		CHECK (!lenient (ask (kHost + "Origin: " + o + "\r\nReferer: " + o + "/\r\n")));
		CHECK (seen.served && !strict (seen));
		CHECK (!lenient (ask (kHost + "Origin: http://" + name (250) + "\r\n")));	// one character too long
	}
	if (all || t == "referer")
		CHECK (!lenient (ask (kHost + "Referer: http://evil.example/" + std::string (300, 'a') + "\r\n")));
	if (all || t == "host")		// too long a Host is refused
	{
		CHECK (!ours (ask ("Host: " + name (129) + "\r\n")));
		CHECK (seen.served && !lenient (seen));
	}
	// every part of a request in its own buffer, or refused: at the limit, one below, one above, in one piece and in many
	for (unsigned p : {~0u, 100u, 1u})
	{
		piece = p;
		const std::string end = " HTTP/1.1\r\n" + kHost + "\r\n";
		for (unsigned n = HTTP_MAX_PATH - 1; n <= HTTP_MAX_PATH + 1; n++)
			for (const char *q : {"", "?a=1"})
			{
				const std::string path = "/" + std::string (n - 1, 'p');
				const bool fits = n <= HTTP_MAX_PATH;
				if (!all && t != (fits ? "works" : "path")) continue;
				send ("GET " + path + q + end);
				CHECK (seen.served == fits && seen.status == (fits ? 200 : 414));
				if (fits) CHECK (seen.path == path && seen.params == (*q ? q + 1 : "") && seen.form.empty ());
			}
		for (unsigned n : {HTTP_MAX_PARAMS - 1, HTTP_MAX_PARAMS, HTTP_MAX_PARAMS + 1})
		{
			const std::string params (n, 'x');
			const bool fits = n <= HTTP_MAX_PARAMS;
			if (!all && t != (fits ? "works" : "params")) continue;
			send ("GET /cmd?" + params + end);
			CHECK (seen.served == fits && seen.status == (fits ? 200 : 414));
			if (fits) CHECK (seen.path == "/cmd" && seen.params == params && seen.form.empty ());
		}
		for (unsigned n = HTTP_MAX_FORM_DATA - 1; n <= HTTP_MAX_FORM_DATA + 1; n++)
		{
			const std::string form (n, 'f');
			const bool fits = n <= HTTP_MAX_FORM_DATA;
			if (!all && t != "works") continue;
			send ("POST /cmd HTTP/1.1\r\n" + kHost + "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " + std::to_string (n) + "\r\n\r\n" + form);
			CHECK (seen.served == fits && seen.status == (fits ? 200 : 413));
			if (fits) CHECK (seen.form == form);
		}
	}
	if (all) puts ("test_http_headers: ok");
	return 0;
}
