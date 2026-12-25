// pi/engine/osc_cfg.h - OSC OUT's settings (docs/osc-out.md): the console command `osc`, /.rytm/osc.txt, cmdline.txt's osc= and oscin=, and
// the trust rule that turns the interface into core::osc::Peer. Portable, the parsers are inline (no stdio: the Circle-side task includes this), the formatting is osc_cfg.cpp (hosted); tests/test_osc_pi.cpp. The Pi side is osc_pi.{h,cpp}.
#ifndef _osc_cfg_h
#define _osc_cfg_h

#include <stdint.h>
#include <string.h>

#include "osc/session.h"
#include "usbnet_cfg.h"

namespace osc_cfg {

constexpr uint16_t kDefaultLeadMs = 1000, kMaxLeadMs = 5000;
constexpr uint16_t kDefaultListen = 9001, kDefaultPort = 9000, kDefaultRate = 60, kDefaultTimeoutS = 10;
constexpr const char *kPath = "/.rytm/osc.txt";

struct Settings
{
	bool on = false;			// off by default
	uint16_t listen = kDefaultListen;	// the UDP port the Sidecar listens on (hello, heartbeat, ping)
	uint16_t port = kDefaultPort;		// the port of a target given without one
	uint16_t rate = kDefaultRate;		// streams, 1..240 Hz
	uint16_t timeout_s = kDefaultTimeoutS;	// a silent hello target is dropped after this; 0 never
	uint16_t lead_ms = kDefaultLeadMs;	// `lead`: the announce window: the most a trig is sent ahead of its sound; one further ahead is held and sent at (target - lead)
	bool hold = false;			// `hold`: hold Rytm-report trigs until (target - hold_ms): for clients that cannot schedule
	uint16_t hold_ms = 50;
	bool has_target = false;		// a target from the settings: for a tool that cannot say hello
	uint8_t ip[4] = {0, 0, 0, 0};
	uint16_t tport = kDefaultPort;
	uint8_t lanes = 0;			// bit k: MIDI-machine lane k + 1 (stored; the lanes themselves are not in this build)
};

// The trust rule: a datagram is the cable's peer when the stack it arrived on is the USB-C network (usbnet::trusted: the interface the stack runs
// on and the usbtrust setting). It takes NO address: a Wi-Fi host can send any source address, 172.31.77.2 included, and with one stack on one
// device every datagram arrived on the stack's interface (docs/usb-network.md "Trust").
inline core::osc::Peer peer_for (usbnet::Iface Iface, bool bUsbTrust)
{
	return usbnet::trusted (Iface, bUsbTrust) ? core::osc::Peer::kUsbC : core::osc::Peer::kOther;
}

inline bool parse_u (const char *p, unsigned nMin, unsigned nMax, unsigned *pOut, const char **ppEnd = 0)
{
	if (p == 0 || *p < '0' || *p > '9') return false;
	unsigned long n = 0;
	while (*p >= '0' && *p <= '9') { n = n * 10 + (unsigned) (*p++ - '0'); if (n > 1000000) return false; }
	if (ppEnd) *ppEnd = p;
	else if (*p) return false;
	if (n < nMin || n > nMax) return false;
	*pOut = (unsigned) n;
	return true;
}

// "A.B.C.D:PORT" (or A.B.C.D alone: *pPort unchanged); no multicast, no 0.x
inline bool parse_target (const char *p, uint8_t ip[4], uint16_t *pPort)
{
	uint8_t v[4];
	for (int i = 0; i < 4; i++)
	{
		unsigned n;
		if (!parse_u (p, 0, 255, &n, &p)) return false;
		v[i] = (uint8_t) n;
		if (i < 3) { if (*p++ != '.') return false; }
	}
	if (v[0] == 0 || v[0] >= 224) return false;
	unsigned port = *pPort;
	if (*p == ':') { if (!parse_u (p + 1, 1024, 65535, &port)) return false; }
	else if (*p) return false;
	memcpy (ip, v, 4);
	*pPort = (uint16_t) port;
	return true;
}

// The Sidecar's side of the network as it is now, and whether a datagram to ip can go out on it. Asked at every datagram, not when the target is set: a saved target meets
// other networks (Wi-Fi at home, then the cable, which has no router), and the Sidecar's own address changes.
struct Net
{
	uint32_t own = 0, mask = 0;	// its address and netmask, 0 none yet
	bool up = false;		// a link, and an address
	bool gateway = false;		// a router is known: the way to addresses off the subnet
};
inline bool can_reach (uint32_t ip, const Net &n) { return n.up && n.own != 0 && (((ip ^ n.own) & n.mask) == 0 || n.gateway); }

// "1,4" -> bits; false on junk
inline bool parse_lanes (const char *p, uint8_t *pOut)
{
	uint8_t m = 0;
	if (strcmp (p, "off") == 0 || *p == 0) { *pOut = 0; return true; }
	for (;;)
	{
		unsigned n;
		if (!parse_u (p, 1, 8, &n, &p)) return false;
		m = (uint8_t) (m | 1u << (n - 1));
		if (*p == 0) break;
		if (*p++ != ',') return false;
	}
	*pOut = m;
	return true;
}

// One setting by name and value; false: unknown or out of range (nothing changed)
inline bool set (Settings &s, const char *k, const char *v)
{
	unsigned n;
	if (!strcmp (k, "on")) { if (!strcmp (v, "1") || !strcmp (v, "on")) s.on = true; else if (!strcmp (v, "0") || !strcmp (v, "off")) s.on = false; else return false; }
	else if (!strcmp (k, "in")) { if (!parse_u (v, 1024, 65535, &n)) return false; s.listen = (uint16_t) n; }
	else if (!strcmp (k, "port")) { if (!parse_u (v, 1024, 65535, &n)) return false; s.port = (uint16_t) n; if (s.has_target) s.tport = s.port; }
	else if (!strcmp (k, "rate")) { if (!parse_u (v, 1, 240, &n)) return false; s.rate = (uint16_t) n; }
	else if (!strcmp (k, "lead")) { if (!parse_u (v, 0, kMaxLeadMs, &n)) return false; s.lead_ms = (uint16_t) n; }
	else if (!strcmp (k, "timeout")) { if (!parse_u (v, 0, 3600, &n)) return false; s.timeout_s = (uint16_t) n; }
	else if (!strcmp (k, "holdms")) { if (!parse_u (v, 0, 200, &n)) return false; s.hold_ms = (uint16_t) n; }
	else if (!strcmp (k, "hold"))		// "on", "on:MS", "off", "1", "0"
	{
		if (!strncmp (v, "on", 2) && (v[2] == 0 || v[2] == ':'))
		{
			unsigned ms = s.hold_ms;		// (parsed first: a bad value changes nothing)
			if (v[2] == ':' && !parse_u (v + 3, 0, 200, &ms)) return false;
			s.hold = true;
			s.hold_ms = (uint16_t) ms;
		}
		else if (!strcmp (v, "1")) s.hold = true;
		else if (!strcmp (v, "off") || !strcmp (v, "0")) s.hold = false;
		else return false;
	}
	else if (!strcmp (k, "target"))
	{
		if (!strcmp (v, "off") || *v == 0) s.has_target = false;
		else { uint16_t p = s.port; uint8_t ip[4]; if (!parse_target (v, ip, &p)) return false; memcpy (s.ip, ip, 4); s.tport = p; s.has_target = true; }
	}
	else if (!strcmp (k, "lanes")) { uint8_t m; if (!parse_lanes (v, &m)) return false; s.lanes = m; }
	else return false;
	return true;
}

// the card's file; a line it does not understand is skipped
inline void load (Settings &s, const char *text)
{
	while (*text)
	{
		const char *e = strchr (text, '\n');
		unsigned n = e ? (unsigned) (e - text) : (unsigned) strlen (text);
		char line[80];
		unsigned m = n < sizeof line - 1 ? n : sizeof line - 1;
		memcpy (line, text, m);
		line[m] = 0;
		text += n + (e ? 1 : 0);
		while (m && (line[m - 1] == '\r' || line[m - 1] == ' ')) line[--m] = 0;
		char *eq = strchr (line, '=');
		if (line[0] == '#' || eq == 0) continue;
		*eq = 0;
		set (s, line, eq + 1);
	}
}

// cmdline.txt: osc=1|0 and oscin=PORT win at boot and are not written to the card
inline void from_cmdline (Settings &s, const char *pOsc, const char *pIn, bool *pForced)
{
	*pForced = false;
	if (pOsc && (!strcmp (pOsc, "1") || !strcmp (pOsc, "0"))) { s.on = pOsc[0] == '1'; *pForced = true; }
	unsigned n;
	if (pIn && parse_u (pIn, 1024, 65535, &n)) s.listen = (uint16_t) n;
}

int format_state (const Settings &s, char *out, int cap);	// one line for the console and the log
int format (const Settings &s, char *out, int cap);		// osc.txt's text
enum Cmd { kNotOurs, kShow, kChanged, kBad };
// The console's `osc`: "osc" prints the state; "osc=on|off", "osc=in:PORT", "port:", "target:IP:PORT|off", "rate:", "lead:", "timeout:", "hold:on[:MS]|off", "lanes:1,4".
// pCmd is the whole word ("osc" or "osc=..."). reply gets the state line or a refusal.
Cmd command (Settings &s, const char *pCmd, char *reply, int cap);

// When the UDP task binds: it closes a socket whose port is no longer wanted, tries a wanted port at once, and after a failure waits 1 s, then 5 s between tries (one
// log line per run of failures). The retry time restarts only when the WANTED port changes, never because a try failed.
struct Binder
{
	enum Action { kNone, kClose, kTry };
	unsigned bound = 0;		// the port the socket is bound to, 0 none
	unsigned tried = 0;		// the port last asked for
	uint64_t retry_at = 0;
	unsigned backoff_ms = 1000;
	bool told = false;
	Action next (unsigned want, bool have_sock, uint64_t now_us)
	{
		if (want != tried) { tried = want; retry_at = 0; backoff_ms = 1000; told = false; }
		if (have_sock && want != bound) { bound = 0; return kClose; }
		if (want != 0 && !have_sock && now_us >= retry_at) return kTry;
		return kNone;
	}
	// the outcome of a kTry; true: log it (the first failure of a run)
	bool result (bool ok, unsigned want, uint64_t now_us)
	{
		if (ok) { bound = want; told = false; backoff_ms = 1000; return false; }
		retry_at = now_us + (uint64_t) backoff_ms * 1000;
		if (backoff_ms < 5000) backoff_ms = 5000;
		bool log = !told;
		told = true;
		return log;
	}
};

// What is live and what the card holds: cmdline.txt's osc= and oscin= are laid over the live copy only, so a command that is saved never writes them to /.rytm/osc.txt.
// A command applies to both (it is the user's choice); the card's text comes from `file`.
struct Store
{
	Settings live, file;
	bool forced_on = false;		// cmdline osc= is in force
	void load (const char *pFileText, const char *pOsc, const char *pOscIn);
	Cmd command (const char *pCmd, char *reply, int cap);	// on kChanged the card's copy changed too
	int file_text (char *out, int cap) const;
};

}	// namespace osc_cfg

#endif
