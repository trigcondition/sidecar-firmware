// pi/engine/osc_engine.h - OSC OUT's engine on the Pi, the portable part (docs/osc-out.md; the Circle task around it is osc_pi.cpp, tests in
// tests/test_osc_pi.cpp). It owns the core::osc::Session, the ring that events come in on from core 3, and what turns the Sidecar's state into
// OSC messages: events at once (trig, end, transport, pattern, scene, mutes), streams through the rate limiter (levels, master, voices, morph,
// macro). It never touches a socket, a core module or a clock: the state it reads comes through a Probe (the Pi's is osc_pi.cpp, the test's a fake),
// the time through pump(now_us).
//   core 3  push(): note-ons / note-offs the Rytm sends (the MIDI fallback source; drain finds the track from the channel, which is the track's own
//           TRACK n CHANNEL in the Rytm's MIDI CONFIG, 1..12 as it comes), the Sidecar sequencer's planned trigs with
//           their lead. A full ring drops the event and counts it (never blocks: Spsc).
//   core 0  everything else (the UDP task's loop): rx(), pump().
// Trig source of a Rytm track (notes/design/osc-trig-report.md): the look-ahead's early trig report when there is one (report()), else the
// Rytm's MIDI notes; the first report switches the source, and a hello (reset_source()) switches back.
#ifndef _osc_engine_h
#define _osc_engine_h

#include <stdint.h>

#include "osc/addr.h"
#include "osc/session.h"
#include "osc_cfg.h"
#include "spsc.h"

namespace osc_pi {

enum EvKind : uint8_t { kEvMidiOn = 1, kEvMidiOff, kEvSeqTrig };
struct Ev
{
	uint8_t kind, track, note, vel;	// track 0..11; kEvMidiOn / kEvMidiOff: the MIDI channel 0..15
	uint16_t lead_ms;		// kEvSeqTrig: the lead when it was planned
	uint32_t at_us;			// the pusher's clock then (low 32 bits of the same microsecond clock as pump's)
};

// The Rytm's state as the Probe reads it (plain reads: any core, drawing-grade)
struct Snap
{
	int transport = 0;		// 0 stop, 1 play, 2 pause
	float bpm = 0;
	int pattern = -1;		// 0..127, -1 none yet
	int queued = -1;		// 0..127, -1 none
	int at_bar = -1;		// when the queued pattern lands, -1 unknown
	uint16_t silenced = 0;		// bit t: Rytm track t + 1 not heard (muted, or not soloed)
	int scene = 0;			// the Rytm's scene 0 none, 1..12
	float morph = 0;		// 0..1
	int morph_a = 0, morph_b = 0;	// 0 none, 1..12
	float macro = -1;		// the QUICK PERF knob 0..1, -1 none
	bool pos_valid = false;		// the clock runs
	int bar = 1, beat = 1, step = 1;
	int64_t step_abs = -1;		// steps since PLAY (a change = a new /sc/pos)
	const char *track_name[core::osc::kMaxTracks] = {};
	// the Rytm's MIDI CONFIG: the channel each track sends its notes on, 1..16, 0 OFF (read from the Rytm when ch_known; else its defaults hold)
	bool ch_known = false, usb_out = true;	// usb_out: OUTPUT TO has USB
	uint8_t track_ch[core::osc::kMaxTracks] = {};
	uint8_t auto_ch = 14;		// the pads' channel
};

struct Probe
{
	void *ctx;
	bool (*snap) (void *ctx, Snap *s);						// false: nothing known yet
	bool (*levels) (void *ctx, float stems[8], float *ml, float *mr, float voices[8]);	// false: no levels (the tap is off)
	bool (*owns_track) (void *ctx, int track);					// the Sidecar sequencer plays this Rytm track: its trigs are the planner's
	bool (*check_code) (void *ctx, uint32_t ip, const char *got);			// the pairing gate for a hello from outside the cable
	void (*want_clock) (void *ctx, bool on);					// the clock-only track for /sc/pos while somebody listens
	void (*ask_channels) (void *ctx);						// read the Rytm's MIDI CONFIG (Snap::ch_known ..) again
};

// The look-ahead's early trig report as OSC needs it (osc-trig-report.md). target_us: the target block as a time on pump's clock
struct Report
{
	uint8_t pattern, step, track, note, vel;	// track 0..11; (pattern, step, track) is the key a later report replaces
	uint16_t length_sub;				// 1/96 steps, 0 unknown
	int64_t target_us;
};

struct Stats
{
	uint32_t dropped, events, sent_packets, rx_packets, report_trigs, midi_trigs, seq_trigs, held_full, report_dropped_muted;
	uint32_t pkt_rate;
};

class Engine
{
public:
	typedef void (*SendFn) (void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, int n);
	// dev: the profile in use now (the Pi's is core::device::active: a box that says hello later changes it)
	typedef const core::device::Profile &(*DevFn) ();
	Engine (SendFn send, void *sctx, const Probe &probe, DevFn dev, const char *version);

	void configure (const osc_cfg::Settings &s);
	const osc_cfg::Settings &settings () const	{ return m_Set; }
	bool push (const Ev &e);			// core 3
	void rx (uint32_t ip, uint16_t port, core::osc::Peer peer, const uint8_t *d, int n, uint64_t now_us);
	void pump (uint64_t now_us);
	void report (const Report &r, uint64_t now_us);	// the early trig report (tests only: nothing in the kernel calls it)
	void reset_source ()				{ m_bReport = false; }
	void set_report_source (bool on)		{ m_bReport = on; }
	bool report_source () const			{ return m_bReport; }
	void link_back (uint64_t now_us)		{ reset_source (); m_nAsks = 0; ask_at (now_us + 1000000); m_Session.request_dump (now_us); }
	core::osc::Session &session ()			{ return m_Session; }
	const Stats &stats () const			{ return m_Stats; }
	// {"on":..} the /status object's members
	int status_json (char *out, int cap, uint64_t now_us) const;
	// What keeps the notes of the Rytm's own tracks from us, for the user (the log, `osc`, /status); 0 and "": nothing known to be wrong
	int hint (char *out, int cap, uint64_t now_us) const;
	bool listening () const				{ return m_Set.on; }

private:
	static int NDev (void *ctx);
	static bool DevAt (void *ctx, int k, core::osc::DevView *v);
	static bool Global (void *ctx, core::osc::GlobalView *g);
	static bool Check (void *ctx, uint32_t ip, const char *got);
	static void SendCount (void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, int n);
	void drain (uint64_t now_us);
	bool rytm () const				{ return Dev ().id == core::device::kIdRytm; }
	int track_of (int ch) const;			// the track that sends its notes on MIDI channel ch (0..15); -1 none
	void ask_at (uint64_t us)			{ m_nAskAt = us; }	// the Rytm's MIDI CONFIG read then, while somebody listens
	void ask_due (uint64_t now_us);
	void changes (uint64_t now_us);
	void release ();				// off: bye, the clock-only track, held trigs, the ring, everything the session had
	void schedule (const Report &r, uint64_t now_us);	// a trig: at once within the announce window, else held until (target - window)
	void streams (uint64_t now_us);
	void trig (int track, int note, int vel, float length_steps, float lead_ms);
	void send_held (uint64_t now_us);
	void emit_report (const Report &r, uint64_t now_us);
	void clear_held () { for (auto &h : m_Held) h.used = false; }

	SendFn m_Send;
	void *m_SendCtx;
	Probe m_Probe;
	DevFn m_Dev;
	const core::device::Profile &Dev () const { return m_Dev (); }
	osc_cfg::Settings m_Set;
	Spsc<Ev, 256> m_Ring;
	core::osc::Session m_Session;
	Stats m_Stats = {};
	Snap m_Last, m_Now;
	bool m_bHaveLast = false, m_bActive = false, m_bReport = false, m_bClock = false;
	struct On { bool used; uint8_t note, ch; uint64_t at; };
	On m_On[core::osc::kMaxTracks] = {};
	struct Held { bool used; Report r; };
	Held m_Held[64] = {};
	bool m_bDropSeq = false;			// this pass saw a STOP: the sequencer's trigs still in the ring were planned for after it
	float m_VoiceAcc[core::osc::kVoices] = {};
	uint64_t m_nAskAt = 0, m_nAskedAt = 0;		// the MIDI CONFIG: when to ask (0 not), when it was asked last
	uint64_t m_nNoteAt = 0;				// the last note of a Rytm track
	unsigned m_nAsks = 0;				// ... for the notes of an unknown channel, since the last hello / listener
	uint16_t m_nHeard = 0;				// the tracks whose notes came since the listener did
	uint16_t m_nHeardPat = 0;			// ... since PLAY, or since this pattern came
	uint64_t m_nQuietFrom = 0;			// that moment (0: not playing)
	bool m_bUsbNote = false;			// a note came though OUTPUT TO was read without USB: changed since
	uint64_t m_RateAt = 0;
	uint32_t m_RateCount = 0;
};

}	// namespace osc_pi

#endif
