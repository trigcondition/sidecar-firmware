// pi/engine/osc_pi.cpp - see osc_pi.h.
#include "osc_pi.h"

#include <circle/logger.h>
#include <circle/net/in.h>
#include <circle/net/ipaddress.h>
#include <circle/net/socket.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <fatfs/ff.h>

#include "bridge.h"
#include "device/device.h"
#include "osc/session.h"
#include "osc_cfg.h"
#include "osc_engine.h"
#include "paircode_pi.h"
#include "shared.h"
#include "um_pi.h"
#include "usbnet_pi.h"

static const char From[] = "osc";

namespace osc_pi {

static Engine *s_pEngine = 0;
static osc_cfg::Store s_Store;			// live settings and the card's copy (a cmdline value is never in the card's)
static volatile boolean s_bListening = FALSE;	// somebody is the target (core 0 writes, core 3 and the IN completion read)
static volatile boolean s_bHello = FALSE;	// the Rytm said hello (core 3): the dump again
static core::osc::CodeGate s_Gate;		// the pairing check for a hello from outside the cable (the web gate's rules, kept apart from it)
static CNetSubSystem *s_pNet = 0;
static CSocket *s_pSock = 0;
static float s_Stem[8], s_Main[2];		// the followed levels: core 0 writes (the IN completion), core 0's task reads

static uint64_t NowUs (void) { return CTimer::GetClockTicks64 (); }

// ---- the Probe: the Rytm's state as plain reads of the control core's, and the pairing gate
static const core::device::Profile &ActiveDev (void) { return core::device::active (); }

static bool ProbeSnap (void *, Snap *s)
{
	static const char *const Names[] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
	bridge::OscRead r;
	bridge::osc_read (&r);
	s->transport = r.transport;
	s->bpm = r.bpm;
	s->pattern = r.pattern;
	s->queued = r.queued;
	s->at_bar = r.at_bar;
	s->silenced = r.silenced;
	s->scene = r.scene;
	s->morph = r.morph;
	s->morph_a = r.morph_a;
	s->morph_b = r.morph_b;
	s->macro = r.macro;
	s->pos_valid = r.pos_valid;
	s->bar = r.bar;
	s->beat = r.beat;
	s->step = r.step;
	s->step_abs = r.step_abs;
	s->ch_known = r.ch_known;
	s->usb_out = r.usb_out;
	s->auto_ch = r.auto_ch;
	for (int i = 0; i < 12; i++) s->track_name[i] = Names[i], s->track_ch[i] = r.track_ch[i];
	return true;
}

static bool ProbeLevels (void *, float *stems, float *ml, float *mr, float *voices)
{
	for (int i = 0; i < 8; i++) stems[i] = s_Stem[i];
	*ml = s_Main[0];
	*mr = s_Main[1];
	float Pk[8][2];
	g_Output.TakeVoicePeaks (Pk);		// into every reader's share (the display's, the stats', the web's), then ours
	g_PeakFan.feed_voices (Pk);
	g_PeakFan.take_voices (peakfan::kOsc, Pk);
	for (int v = 0; v < 8; v++) voices[v] = Pk[v][0] > Pk[v][1] ? Pk[v][0] : Pk[v][1];
	return true;
}

static bool ProbeOwns (void *, int track) { return bridge::osc_owns_track (track); }

// A hello from outside the cable. Gate off (cmdline paircode=0, a dev card): open, as the web page is then. Otherwise the code, charged per peer: the box's code is only
// compared (Gate::matches), the lockout and the backstop are CodeGate's. The clock is 32-bit milliseconds from the 64-bit tick count: it wraps in 49 days, which the gate's signed
// differences handle (a 32-bit microsecond count divided by 1000 would wrap every 71 minutes).
static bool CodeMatches (void *, const char *got) { return paircode_pi::Gate ().matches (got); }

static bool ProbeCode (void *, uint32_t ip, const char *got)
{
	paircode::Gate &g = paircode_pi::Gate ();
	if (!g.gated ()) return true;
	return s_Gate.check_fn (ip, g.rng_ok () ? paircode::kDigits : 0, CodeMatches, 0, got, (uint32_t) (CTimer::GetClockTicks64 () / 1000));
}

static void ProbeClock (void *, bool on) { bridge::osc_clock (on); }
static void ProbeAsk (void *) { bridge::osc_ask_channels (); }

static uint32_t AsNumber (const u8 *p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }

static osc_cfg::Net NetNow (void)
{
	osc_cfg::Net n;
	const CNetConfig *c = s_pNet->GetConfig ();
	n.own = AsNumber (c->GetIPAddress ()->Get ());
	n.mask = AsNumber (c->GetNetMask ());
	n.up = s_pNet->IsRunning () ? true : false;		// (no link: Circle's send queue has no limit)
	n.gateway = !c->GetDefaultGateway ()->IsNull ();
	return n;
}

// ---- the socket
static void Send (void *, uint32_t ip, uint16_t port, const uint8_t *d, int n)
{
	if (s_pSock == 0) return;
	// A datagram with no route is never handed to Circle, which freed it twice and stopped (pi/circle/circle-udp-unreach.patch); asked for each one (SendTo yields:
	// the network can change within a pass)
	static boolean s_bNoWay = FALSE;
	const boolean bNoWay = !osc_cfg::can_reach (ip, NetNow ());
	if (bNoWay && !s_bNoWay)
		CLogger::Get ()->Write (From, LogWarning, "osc: %u.%u.%u.%u cannot be reached from this network: nothing is sent until it can",
					(unsigned) (ip >> 24), (unsigned) (ip >> 16 & 255), (unsigned) (ip >> 8 & 255), (unsigned) (ip & 255));
	s_bNoWay = bNoWay;
	if (bNoWay) return;
	u8 a[4] = {(u8) (ip >> 24), (u8) (ip >> 16), (u8) (ip >> 8), (u8) ip};
	CIPAddress To (a);
	s_pSock->SendTo (d, (unsigned) n, MSG_DONTWAIT, To, port);	// never blocks; a full queue drops it
}

// What keeps the Rytm's own tracks from us, in the log (the web page shows it): each kind once in a row, not every pattern without a note
static char s_Hint[260];
static void Hint (uint64_t now)
{
	static uint64_t s_nNext = 0;
	if (now < s_nNext) return;
	s_nNext = now + 1000000;
	char h[260];
	if (s_pEngine->hint (h, sizeof h, now) <= 0 || !strncmp (h, s_Hint, 20)) return;		// (the kind: not a line for every other list of tracks)
	strcpy (s_Hint, h);
	CLogger::Get ()->Write (From, LogNotice, "osc: %s", h);
}

class COscTask : public CTask
{
public:
	COscTask (CNetSubSystem *pNet) : m_pNet (pNet) { SetName ("osc"); }
	void Run (void) override
	{
		while (!m_pNet->IsRunning ()) CScheduler::Get ()->MsSleep (100);
		static u8 In[FRAME_BUFFER_SIZE];
		osc_cfg::Binder Bind;
		for (;;)
		{
			unsigned nWant = s_Store.live.on ? s_Store.live.listen : 0;
			uint64_t now = NowUs ();
			osc_cfg::Binder::Action act = Bind.next (nWant, s_pSock != 0, now);
			if (act == osc_cfg::Binder::kClose)
			{
				delete s_pSock;			// a changed port, or off (the bye went out with the setting)
				s_pSock = 0;
				s_bListening = FALSE;
				act = Bind.next (nWant, false, now);
			}
			if (act == osc_cfg::Binder::kTry)
			{
				CSocket *p = new CSocket (m_pNet, IPPROTO_UDP);
				bool bOK = p->Bind (nWant) >= 0;
				if (bOK) { s_pSock = p; CLogger::Get ()->Write (From, LogNotice, "osc: listening on UDP %u", nWant); }
				else delete p;
				if (Bind.result (bOK, nWant, now)) CLogger::Get ()->Write (From, LogWarning, "osc: UDP %u not bound (retrying)", nWant);
			}
			if (s_pSock == 0)
			{
				s_bListening = FALSE;
				CScheduler::Get ()->MsSleep (nWant ? 100 : 200);
				continue;
			}
			for (int i = 0; i < 8; i++)	// a few datagrams a pass, without waiting
			{
				CIPAddress Sender;
				u16 nPort;
				int n = s_pSock->ReceiveFrom (In, sizeof In, MSG_DONTWAIT, &Sender, &nPort);
				if (n <= 0) break;
				uint32_t ip = AsNumber (Sender.Get ());
				// the peer comes from the INTERFACE the stack runs on and the usbtrust setting (osc_cfg.h peer_for), never from the address
				s_pEngine->rx (ip, nPort, osc_cfg::peer_for (usbnet_pi::Iface (), usbnet_pi::Trust ()), In, n, now);
			}
			if (s_bHelloTake ()) s_pEngine->link_back (now);
			s_pEngine->pump (now);
			Hint (now);
			s_bListening = s_pEngine->session ().active () ? TRUE : FALSE;
			CScheduler::Get ()->MsSleep (1);
		}
	}

private:
	static bool s_bHelloTake (void)
	{
		if (!s_bHello) return false;
		s_bHello = FALSE;
		return true;
	}
	CNetSubSystem *m_pNet;
};

// ---- the sources on core 3
static void SeqTrig (int track, int note, int vel, int lead_ms)
{
	if (!s_bListening || s_pEngine == 0) return;
	s_pEngine->push (Ev{kEvSeqTrig, (uint8_t) track, (uint8_t) note, (uint8_t) vel, (uint16_t) lead_ms, (uint32_t) CTimer::GetClockTicks ()});
}

void Midi (u8 s, u8 a, u8 b)
{
	if (!s_bListening || s_pEngine == 0) return;
	u8 hi = s & 0xF0, ch = s & 0x0F;
	if (hi != 0x90 && hi != 0x80) return;		// (any channel: the engine knows which track's it is)
	bool bOn = hi == 0x90 && b != 0;
	s_pEngine->push (Ev{bOn ? kEvMidiOn : kEvMidiOff, ch, a, b, 0, (uint32_t) CTimer::GetClockTicks ()});
}

void RytmHello (void) { s_bHello = TRUE; }

boolean LevelsWanted (void) { return s_bListening; }

// fast attack, release about 100 ms at the IN block rate (48 kHz / 7 frames)
void InBlock (const u32 Peak[10])
{
	static const float kRelease = 0.99854f;
	for (int i = 0; i < 10; i++)
	{
		float v = (float) Peak[i] / 2147483648.0f;
		float *f = i < 2 ? &s_Main[i] : &s_Stem[i - 2];
		*f = v > *f ? v : *f * kRelease;
	}
}

// ---- settings, command, status
static void Save (void)
{
	char Text[400];
	int n = s_Store.file_text (Text, sizeof Text);
	if (n > 0 && n < (int) sizeof Text) SdWriteWhole (osc_cfg::kPath, Text, (unsigned) n);
}

void Start (CNetSubSystem *pNet, const char *pOsc, const char *pOscIn, const char *pVersion)
{
	s_pNet = pNet;
	FIL f;
	UINT n = 0;
	char Text[400];
	Text[0] = 0;
	if (f_open (&f, "SD:/.rytm/osc.txt", FA_READ) == FR_OK)
	{
		f_read (&f, Text, sizeof Text - 1, &n);
		f_close (&f);
	}
	Text[n] = 0;
	s_Store.load (Text, pOsc, pOscIn);		// the card's copy and the live one with cmdline.txt's osc= / oscin= laid over it
	Probe P = {0, ProbeSnap, ProbeLevels, ProbeOwns, ProbeCode, ProbeClock, ProbeAsk};
	s_pEngine = new Engine (Send, 0, P, ActiveDev, pVersion);
	s_pEngine->configure (s_Store.live);
	bridge::osc_trig_hook (SeqTrig);
	new COscTask (pNet);
	char Line[200];
	osc_cfg::format_state (s_Store.live, Line, sizeof Line);
	CLogger::Get ()->Write (From, LogNotice, "%s%s", Line, s_Store.forced_on ? " (cmdline)" : "");
}

boolean Command (const char *pCmd)
{
	char Reply[200];
	osc_cfg::Cmd r = s_Store.command (pCmd, Reply, sizeof Reply);
	if (r == osc_cfg::kNotOurs) return FALSE;
	if (s_pEngine == 0) { CLogger::Get ()->Write (From, LogWarning, "osc: not started (no network)"); return TRUE; }
	if (r == osc_cfg::kChanged)
	{
		if (!s_Store.live.on) s_bListening = FALSE;		// off: core 3's producers stop at once (the engine releases everything in configure)
		s_pEngine->configure (s_Store.live);
		Save ();
	}
	CLogger::Get ()->Write (From, r == osc_cfg::kBad ? LogWarning : LogNotice, "%s", Reply);
	char h[260];
	if (s_pEngine->hint (h, sizeof h, NowUs ()) > 0) CLogger::Get ()->Write (From, LogNotice, "osc: %s", h);
	return TRUE;
}

void Status (CString *pOut)
{
	if (s_pEngine == 0) return;
	char Buf[900];
	int n = s_pEngine->status_json (Buf, sizeof Buf, NowUs ());
	if (n <= 0 || n >= (int) sizeof Buf) return;
	pOut->Append (",");
	pOut->Append (Buf);
}

}	// namespace osc_pi
