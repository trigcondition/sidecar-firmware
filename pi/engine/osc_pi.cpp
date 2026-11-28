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
static osc_cfg::Settings s_Set;
static bool s_bFileOn = false;			// osc.txt's `on`: a cmdline osc= is not written to the card
static volatile boolean s_bListening = FALSE;	// somebody is the target (core 0 writes, core 3 and the IN completion read)
static volatile boolean s_bApply = FALSE;	// the settings changed: the task re-binds
static volatile boolean s_bHello = FALSE;	// the Rytm said hello (core 3): the dump again
static core::osc::CodeGate s_Gate;		// the pairing check for a hello from outside the cable (the web gate's rules, kept apart from it)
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
	for (int i = 0; i < 12; i++) s->track_name[i] = Names[i];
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

// A hello from outside the cable. Gate off (cmdline paircode=0, a dev card): open, as the web page is then. Otherwise the code, charged per peer.
static bool ProbeCode (void *, uint32_t ip, const char *got)
{
	paircode::Gate &g = paircode_pi::Gate ();
	if (!g.gated ()) return true;
	return s_Gate.check (ip, g.code (), got, (uint32_t) (CTimer::GetClockTicks () / 1000));
}

static void ProbeClock (void *, bool on) { bridge::osc_clock (on); }

// ---- the socket
static void Send (void *, uint32_t ip, uint16_t port, const uint8_t *d, int n)
{
	if (s_pSock == 0) return;
	u8 a[4] = {(u8) (ip >> 24), (u8) (ip >> 16), (u8) (ip >> 8), (u8) ip};
	CIPAddress To (a);
	s_pSock->SendTo (d, (unsigned) n, MSG_DONTWAIT, To, port);	// never blocks; a full queue drops it
}

class COscTask : public CTask
{
public:
	COscTask (CNetSubSystem *pNet) : m_pNet (pNet) { SetName ("osc"); }
	void Run (void) override
	{
		while (!m_pNet->IsRunning ()) CScheduler::Get ()->MsSleep (100);
		static u8 In[FRAME_BUFFER_SIZE];
		unsigned nBound = 0;
		for (;;)
		{
			if (s_bApply || (s_Set.on && s_pSock == 0)) { Rebind (&nBound); s_bApply = FALSE; }
			if (!s_Set.on || s_pSock == 0)
			{
				s_bListening = FALSE;
				CScheduler::Get ()->MsSleep (100);
				continue;
			}
			uint64_t now = NowUs ();
			for (int i = 0; i < 8; i++)	// a few datagrams a pass, without waiting
			{
				CIPAddress Sender;
				u16 nPort;
				int n = s_pSock->ReceiveFrom (In, sizeof In, MSG_DONTWAIT, &Sender, &nPort);
				if (n <= 0) break;
				const u8 *p = Sender.Get ();
				uint32_t ip = (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
				// the peer comes from the INTERFACE the stack runs on, never from the address (usbnet_pi.h Trusted: the USB-C cable)
				s_pEngine->rx (ip, nPort, usbnet_pi::Trusted () ? core::osc::Peer::kUsbC : core::osc::Peer::kOther, In, n, now);
			}
			if (s_bHelloTake ()) s_pEngine->link_back (now);
			s_pEngine->pump (now);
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
	void Rebind (unsigned *pBound)
	{
		s_bListening = FALSE;
		if (s_pSock != 0) { delete s_pSock; s_pSock = 0; *pBound = 0; }
		if (!s_Set.on) return;
		CSocket *p = new CSocket (m_pNet, IPPROTO_UDP);
		if (p->Bind (s_Set.listen) < 0)
		{
			CLogger::Get ()->Write (From, LogWarning, "osc: UDP %u not bound", (unsigned) s_Set.listen);
			delete p;
			return;
		}
		s_pSock = p;
		*pBound = s_Set.listen;
		CLogger::Get ()->Write (From, LogNotice, "osc: listening on UDP %u", (unsigned) s_Set.listen);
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
	if (ch >= 12 || (hi != 0x90 && hi != 0x80)) return;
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
	osc_cfg::Settings s = s_Set;
	s.on = s_bFileOn;			// (a cmdline osc= is not written to the card)
	char Text[400];
	int n = osc_cfg::format (s, Text, sizeof Text);
	if (n > 0 && n < (int) sizeof Text) SdWriteWhole (osc_cfg::kPath, Text, (unsigned) n);
}

void Start (CNetSubSystem *pNet, const char *pOsc, const char *pOscIn, const char *pVersion)
{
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
	osc_cfg::load (s_Set, Text);
	s_bFileOn = s_Set.on;
	bool bForced = false;
	osc_cfg::from_cmdline (s_Set, pOsc, pOscIn, &bForced);
	Probe P = {0, ProbeSnap, ProbeLevels, ProbeOwns, ProbeCode, ProbeClock};
	s_pEngine = new Engine (Send, 0, P, ActiveDev, pVersion);
	s_pEngine->configure (s_Set);
	bridge::osc_trig_hook (SeqTrig);
	new COscTask (pNet);
	char Line[200];
	osc_cfg::format_state (s_Set, Line, sizeof Line);
	CLogger::Get ()->Write (From, LogNotice, "%s%s", Line, bForced ? " (cmdline)" : "");
}

boolean Command (const char *pCmd)
{
	char Reply[200];
	bool bWas = s_Set.on;
	osc_cfg::Cmd r = osc_cfg::command (s_Set, pCmd, Reply, sizeof Reply);
	if (r == osc_cfg::kNotOurs) return FALSE;
	if (s_pEngine == 0) { CLogger::Get ()->Write (From, LogWarning, "osc: not started (no network)"); return TRUE; }
	if (r == osc_cfg::kChanged)
	{
		if (s_Set.on != bWas) s_bFileOn = s_Set.on;		// the command turned it on or off: that is what the card keeps
		s_pEngine->configure (s_Set);
		s_bApply = TRUE;
		Save ();
	}
	CLogger::Get ()->Write (From, r == osc_cfg::kBad ? LogWarning : LogNotice, "%s", Reply);
	return TRUE;
}

void Status (CString *pOut)
{
	if (s_pEngine == 0) return;
	char Buf[500];
	int n = s_pEngine->status_json (Buf, sizeof Buf, NowUs ());
	if (n <= 0 || n >= (int) sizeof Buf) return;
	pOut->Append (",");
	pOut->Append (Buf);
}

}	// namespace osc_pi
