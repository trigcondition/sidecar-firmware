// pi/engine/osc_engine.cpp - see osc_engine.h.
#include "osc_engine.h"

#include "osc_fmt.h"
#include "ws_json.h"
#include <string.h>

using namespace core::osc;

namespace osc_pi {

static constexpr uint64_t kSecond = 1000000;
static constexpr uint64_t kAskPlay = 300000;		// the MIDI CONFIG read this long after PLAY: not in the moment the pattern starts
static constexpr uint64_t kAskGap = 5 * kSecond;	// a note that does not fit what was read: read again, not more often than this
static constexpr unsigned kAsks = 3;			// ... and so many times in all until the next hello, listener or STOP
static constexpr uint64_t kQuiet = 8 * kSecond;	// a pattern plays this long without a note of a track: the hint

Engine::Engine (SendFn send, void *sctx, const Probe &probe, DevFn dev, const char *version)
:	m_Send (send), m_SendCtx (sctx), m_Probe (probe), m_Dev (dev),
	m_Session (&Engine::SendCount, this, Source{this, &Engine::NDev, &Engine::DevAt, &Engine::Global, &Engine::Check}, version)
{
}

void Engine::SendCount (void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, int n)
{
	Engine *e = (Engine *) ctx;
	e->m_Stats.sent_packets++;
	e->m_RateCount++;
	if (e->m_Send) e->m_Send (e->m_SendCtx, ip, port, d, n);
}

int Engine::NDev (void *ctx)
{
	Engine *e = (Engine *) ctx;
	return core::device::osc_id_ok (e->Dev().osc) ? 1 : 0;
}

bool Engine::DevAt (void *ctx, int k, DevView *v)
{
	Engine *e = (Engine *) ctx;
	if (k != 0 || !core::device::osc_id_ok (e->Dev().osc)) return false;
	Snap s;
	if (e->m_Probe.snap) e->m_Probe.snap (e->m_Probe.ctx, &s);
	v->id = e->Dev().osc;
	v->model = e->Dev().name;
	v->ntracks = e->Dev().tracks > kMaxTracks ? kMaxTracks : e->Dev().tracks;
	v->nstems = stems_of (e->Dev ());
	v->features = features_of (e->Dev ());
	for (int t = 0; t < kMaxTracks; t++) v->track_name[t] = s.track_name[t];
	v->bank = s.pattern >= 0 ? s.pattern / 16 + 1 : 1;
	v->pattern = s.pattern >= 0 ? s.pattern % 16 + 1 : 1;
	v->next_bank = s.queued >= 0 ? s.queued / 16 + 1 : -1;
	v->next_pattern = s.queued >= 0 ? s.queued % 16 + 1 : -1;
	v->next_at_bar = s.queued >= 0 ? s.at_bar : -1;
	v->scene = s.scene;
	v->morph = s.morph;
	v->morph_a = s.morph_a;
	v->morph_b = s.morph_b;
	v->nmacro = s.macro >= 0 ? 1 : 0;
	v->macro[0] = s.macro >= 0 ? s.macro : 0;
	v->muted = s.silenced;
	float st[8] = {}, ml = 0, mr = 0, vo[8] = {};
	if (e->m_Probe.levels) e->m_Probe.levels (e->m_Probe.ctx, st, &ml, &mr, vo);
	for (int i = 0; i < kMaxStems; i++) v->levels[i] = st[i];
	v->master_l = ml;
	v->master_r = mr;
	return true;
}

bool Engine::Global (void *ctx, GlobalView *g)
{
	Engine *e = (Engine *) ctx;
	Snap s;
	if (e->m_Probe.snap) e->m_Probe.snap (e->m_Probe.ctx, &s);
	g->transport = s.transport;
	g->bpm = s.bpm;
	g->bar = s.bar;
	g->beat = s.beat;
	g->step = s.step;
	float st[8], ml, mr;
	if (e->m_Probe.levels) e->m_Probe.levels (e->m_Probe.ctx, st, &ml, &mr, g->voice);
	return true;
}

bool Engine::Check (void *ctx, uint32_t ip, const char *got)
{
	Engine *e = (Engine *) ctx;
	return e->m_Probe.check_code ? e->m_Probe.check_code (e->m_Probe.ctx, ip, got) : false;
}

void Engine::configure (const osc_cfg::Settings &s)
{
	if (m_Set.on && !s.on) release ();		// off releases everything first (the bye goes out while the session is still on)
	m_Set = s;
	Config c;
	c.rate_hz = s.rate;
	c.timeout_s = s.timeout_s;
	c.has_fixed = s.has_target;
	c.fixed_ip = (uint32_t) s.ip[0] << 24 | (uint32_t) s.ip[1] << 16 | (uint32_t) s.ip[2] << 8 | s.ip[3];
	c.fixed_port = s.tport;
	m_Session.configure (c);
	m_Session.set_on (s.on);
}

bool Engine::push (const Ev &e)
{
	if (!m_Ring.push (e)) { m_Stats.dropped++; return false; }
	return true;
}

void Engine::rx (uint32_t ip, uint16_t port, Peer peer, const uint8_t *d, int n, uint64_t now_us)
{
	m_Stats.rx_packets++;
	m_Session.rx (ip, port, peer, d, n, now_us);
}

void Engine::trig (int track, int note, int vel, float length_steps, float lead_ms)
{
	add_trk_trig (m_Session.out (), Dev().osc, track + 1, note, vel < 0 ? 1.0f : (float) vel / 127.0f, length_steps, lead_ms);
}

// the announce window and when a trig is due: with hold on a Rytm-report trig waits until (target - hold, at most the window), else until (target - window); within it, at once
static int64_t before_us (const osc_cfg::Settings &s)
{
	unsigned w = s.lead_ms;
	if (s.hold && s.hold_ms < w) w = s.hold_ms;
	return (int64_t) w * 1000;
}

// one trig out: the Pi applies mute and solo (they apply after the Rytm's commit), the lead is the time to the target, never more than the announce window
void Engine::emit_report (const Report &r, uint64_t now_us)
{
	if (m_bHaveLast && (m_Last.silenced >> r.track & 1)) { m_Stats.report_dropped_muted++; return; }
	float lead = r.target_us > (int64_t) now_us ? (float) (r.target_us - (int64_t) now_us) / 1000.0f : 0.0f;
	if (lead > (float) m_Set.lead_ms) lead = (float) m_Set.lead_ms;
	trig (r.track, r.note, r.vel, r.length_sub ? (float) r.length_sub / 96.0f : 0.0f, lead);
}

void Engine::schedule (const Report &r, uint64_t now_us)
{
	if (r.target_us - before_us (m_Set) <= (int64_t) now_us) { emit_report (r, now_us); return; }
	bool keyed = r.pattern != 0xFF || r.step != 0xFF;
	if (keyed)
		for (auto &h : m_Held)			// a later report for the same step replaces the earlier, unsent one
			if (h.used && h.r.pattern == r.pattern && h.r.step == r.step && h.r.track == r.track) { h.r = r; return; }
	for (auto &h : m_Held) if (!h.used) { h.used = true; h.r = r; return; }
	m_Stats.held_full++;				// full: the oldest goes out at once, never dropped
	Held *o = &m_Held[0];
	for (auto &h : m_Held) if (h.r.target_us < o->r.target_us) o = &h;
	emit_report (o->r, now_us);
	o->r = r;
}

void Engine::report (const Report &r, uint64_t now_us)
{
	if (r.track >= kMaxTracks) return;
	m_bReport = true;				// the first report switches the source
	if (!m_Session.active ()) return;
	schedule (r, now_us);
	m_Stats.report_trigs++;
}

// The Rytm sends a track's notes on that track's own channel (its MIDI CONFIG > CHANNELS, 1..12 as it comes, or OFF); until that is read, and for another
// box, channel n is track n. Two tracks on one channel cannot be told apart: the first that the Sidecar sequencer does not play (that one sends no notes).
int Engine::track_of (int ch) const
{
	if (!rytm () || !m_Now.ch_known) return ch < kMaxTracks ? ch : -1;
	int own = -1;
	for (int t = 0; t < kMaxTracks; t++)
	{
		if (m_Now.track_ch[t] != ch + 1) continue;
		if (!m_Probe.owns_track || !m_Probe.owns_track (m_Probe.ctx, t)) return t;
		if (own < 0) own = t;
	}
	return own;
}

void Engine::ask_due (uint64_t now_us)
{
	if (m_nAskAt == 0 || now_us < m_nAskAt) return;
	m_nAskAt = 0;
	if (!rytm () || !m_Probe.ask_channels) return;
	m_nAskedAt = now_us;
	m_Probe.ask_channels (m_Probe.ctx);
}

// the held trigs whose time has come
void Engine::send_held (uint64_t now_us)
{
	int64_t before = before_us (m_Set);
	for (auto &h : m_Held)
		if (h.used && h.r.target_us - before <= (int64_t) now_us) { emit_report (h.r, now_us); h.used = false; }
}

void Engine::drain (uint64_t now_us)
{
	Ev e;
	for (int n = 0; n < 128 && m_Ring.pop (&e); n++)
	{
		m_Stats.events++;
		if (!m_bActive) continue;			// nobody listens: the ring is emptied, nothing is sent
		if (e.kind == kEvSeqTrig)
		{
			if (e.track >= kMaxTracks) continue;
			if (m_bDropSeq) continue;			// planned for after a STOP seen this pass: it will not sound
			uint32_t dwell = (uint32_t) now_us - e.at_us;	// time in the ring (wrap-safe)
			int64_t lead_us = (int64_t) e.lead_ms * 1000 - (int64_t) dwell;
			Report r = {0xFF, 0xFF, e.track, e.note, e.vel, 0, (int64_t) now_us + (lead_us > 0 ? lead_us : 0)};
			schedule (r, now_us);
			m_Stats.seq_trigs++;
		}
		else if (e.kind == kEvMidiOn)
		{
			int t = track_of (e.track);
			if (!m_Now.usb_out) m_bUsbNote = true;
			// a Rytm without the mods tells no PLAY: the first note after a rest stands for it
			if (t >= 0 && m_Now.transport == 0 && m_nAskAt == 0 && now_us - m_nNoteAt >= kAskGap && now_us - m_nAskedAt >= kAskGap) ask_at (now_us);
			if (t >= 0) m_nNoteAt = now_us;
			// not read yet, a channel no track has (but the pads' AUTO CHANNEL), or OUTPUT TO without USB: the Rytm's settings have changed
			if ((!m_Now.ch_known || !m_Now.usb_out || (t < 0 && e.track + 1 != m_Now.auto_ch)) && m_nAskAt == 0 && m_nAsks < kAsks && now_us - m_nAskedAt >= kAskGap)
				m_nAsks++, ask_at (now_us);
			if (t < 0) continue;
			if (m_bReport || (m_Probe.owns_track && m_Probe.owns_track (m_Probe.ctx, t))) continue;	// the other sources own this one
			m_nHeard |= (uint16_t) (1u << t);
			m_nHeardPat |= (uint16_t) (1u << t);
			if (m_bHaveLast && (m_Last.silenced >> t & 1)) continue;
			trig (t, e.note, e.vel, 0.0f, 0.0f);
			m_On[t] = On{true, e.note, e.track, now_us};
			m_Stats.midi_trigs++;
		}
		else if (e.kind == kEvMidiOff)
		{
			int t = 0;
			while (t < kMaxTracks && !(m_On[t].used && m_On[t].ch == e.track && m_On[t].note == e.note)) t++;
			if (m_bReport || t == kMaxTracks) continue;
			On &o = m_On[t];
			float bpm = m_Last.bpm > 0 ? m_Last.bpm : 120.0f;
			float steps = (float) (now_us - o.at) / 1e6f * bpm * 4.0f / 60.0f;	// 16ths
			add_trk_end (m_Session.out (), Dev().osc, t + 1, e.note, steps);
			o.used = false;
		}
	}
}

void Engine::changes (uint64_t now_us)
{
	Snap s;
	if (!m_Probe.snap || !m_Probe.snap (m_Probe.ctx, &s)) return;
	m_Now = s;
	if (s.transport != 1) m_nQuietFrom = 0;
	else if (m_nQuietFrom == 0 || (m_bHaveLast && s.pattern != m_Last.pattern)) m_nQuietFrom = now_us, m_nHeardPat = 0;	// PLAY, or another pattern
	if (s.usb_out) m_bUsbNote = false;
	if (!m_bHaveLast) { m_Last = s; m_bHaveLast = true; return; }
	const char *id = Dev().osc;
	Session &ss = m_Session;
	if (s.transport != m_Last.transport || (s.bpm != m_Last.bpm && (s.bpm - m_Last.bpm > 0.05f || m_Last.bpm - s.bpm > 0.05f)))
		add_transport (ss.out (), s.transport, s.bpm);
	if (s.transport != 1 && m_Last.transport == 1) { clear_held (); m_bDropSeq = true; }	// STOP / pause: what was announced and not sent is void
	if (s.transport == 0 && m_Last.transport != 0) m_nAsks = 0, ask_at (now_us + kSecond);	// STOP
	if (s.transport == 1 && m_Last.transport == 0) ask_at (now_us + kAskPlay);	// PLAY: whatever was changed while stopped, in the menu or by a project load
	if (s.pos_valid && s.step_abs != m_Last.step_abs)
	{
		add_pos (ss.out (), s.bar, s.beat, s.step);
		if (s.beat == 1 && s.step == 1) add_transport (ss.out (), s.transport, s.bpm);	// on change, and every bar
	}
	if (s.pattern != m_Last.pattern && s.pattern >= 0)
	{
		add_pattern (ss.out (), id, s.pattern / 16 + 1, s.pattern % 16 + 1);
		clear_held ();
	}
	if (s.queued != m_Last.queued || s.at_bar != m_Last.at_bar)
	{
		if (s.queued >= 0) add_pattern_next (ss.out (), id, s.queued / 16 + 1, s.queued % 16 + 1, s.at_bar);
		else add_pattern_next (ss.out (), id, -1, -1, -1);
	}
	if (s.scene != m_Last.scene) add_scene (ss.out (), id, s.scene);
	uint16_t dm = (uint16_t) (s.silenced ^ m_Last.silenced);
	for (int t = 0; t < kMaxTracks; t++)
		if (dm >> t & 1) add_trk_mute (ss.out (), id, t + 1, s.silenced >> t & 1);
	m_Last = s;
}

void Engine::streams (uint64_t now_us)
{
	float st[8] = {}, ml = 0, mr = 0, vo[8] = {};
	if (!m_Probe.levels || !m_Probe.levels (m_Probe.ctx, st, &ml, &mr, vo)) return;
	StreamLimiter &L = m_Session.streams ();
	const char *id = Dev().osc;
	for (int i = 0; i < 8; i++) if (vo[i] > m_VoiceAcc[i]) m_VoiceAcc[i] = vo[i];
	int ns = stems_of (Dev ());
	if (ns > 0 && L.offer (0, st, ns, now_us)) add_levels (m_Session.out (), id, st, ns);
	float m2[2] = {ml, mr};
	if (ns > 0 && L.offer (1, m2, 2, now_us)) add_master (m_Session.out (), id, ml, mr);
	if (L.offer (2, m_VoiceAcc, 8, now_us))
	{
		add_voice_levels (m_Session.out (), m_VoiceAcc);
		for (float &f : m_VoiceAcc) f = 0;
	}
	if (Dev().id == core::device::kIdRytm)
	{
		float mo[3] = {m_Now.morph, (float) m_Now.morph_a, (float) m_Now.morph_b};
		if (L.offer (3, mo, 3, now_us)) add_morph (m_Session.out (), id, m_Now.morph, m_Now.morph_a, m_Now.morph_b);
		if (m_Now.macro >= 0)
		{
			float m1[1] = {m_Now.macro};
			if (L.offer (4, m1, 1, now_us)) add_macro (m_Session.out (), id, 1, m_Now.macro);
		}
	}
}

void Engine::pump (uint64_t now_us)
{
	if (m_RateAt == 0 || now_us - m_RateAt >= kSecond)
	{
		m_Stats.pkt_rate = m_RateCount;
		m_RateCount = 0;
		m_RateAt = now_us;
	}
	bool active = m_Session.active ();
	if (active != m_bActive)
	{
		m_bActive = active;
		if (active) { Ev stale; while (m_Ring.pop (&stale)) {} }	// anything pushed across an off: gone before the first event of this listener
		if (active && m_Probe.snap) { m_Probe.snap (m_Probe.ctx, &m_Last); m_bHaveLast = true; }	// the dump has the state: only changes from here
		if (m_Probe.want_clock && active != m_bClock) { m_bClock = active; m_Probe.want_clock (m_Probe.ctx, active); }
		if (!active) { clear_held (); for (auto &o : m_On) o.used = false; }
		m_nHeard = m_nHeardPat = 0, m_nQuietFrom = 0, m_nAsks = 0, m_bUsbNote = false;
		ask_at (active ? now_us : 0);		// a listener: which channel is whose
	}
	m_bDropSeq = false;
	if (m_bActive)
	{
		changes (now_us);			// first: a STOP's /sc/transport goes before anything queued, and what it voids is not sent
		drain (now_us);
		send_held (now_us);
		streams (now_us);
		ask_due (now_us);
	}
	else drain (now_us);
	m_Session.tick (now_us);
	m_Session.flush ();
}

void Engine::release ()
{
	if (m_Session.active ())
	{
		uint32_t ip;
		uint16_t port;
		if (m_Session.target (&ip, &port)) { add_bye (m_Session.out ()); m_Session.flush (); }
	}
	if (m_Probe.want_clock && m_bClock) { m_bClock = false; m_Probe.want_clock (m_Probe.ctx, false); }
	clear_held ();
	for (auto &o : m_On) o.used = false;
	Ev e;
	while (m_Ring.pop (&e)) {}			// nothing stale at the next hello
	m_bActive = false;
	m_bHaveLast = false;
}

// "1, 8" for a set of tracks
static void track_list (uint16_t m, const char *sep, char *out, int cap)
{
	int n = 0;
	out[0] = 0;
	for (int t = 0; t < kMaxTracks; t++)
		if (m >> t & 1) n += OSC_FMT (out + n, (size_t) (cap - n), "%s%d", n ? sep : "", t + 1);
}

int Engine::hint (char *out, int cap, uint64_t now_us) const
{
	out[0] = 0;
	if (!m_bActive || !rytm () || m_bReport) return 0;
	char l[48];
	if (m_Now.ch_known)
	{
		if (!m_Now.usb_out && !m_bUsbNote)
			return OSC_FMT (out, (size_t) cap, "the Rytm sends no notes over USB: set GLOBAL > MIDI CONFIG > PORT CONFIG > OUTPUT TO to MIDI+USB");
		uint16_t off = 0, same = 0;
		for (int t = 0; t < kMaxTracks; t++)
		{
			if (m_Now.track_ch[t] == 0 && !(m_Probe.owns_track && m_Probe.owns_track (m_Probe.ctx, t))) off |= (uint16_t) (1u << t);
			for (int u = 0; u < t; u++)
				if (m_Now.track_ch[t] != 0 && m_Now.track_ch[t] == m_Now.track_ch[u]) same |= (uint16_t) (1u << t | 1u << u);
		}
		if (off)
		{
			track_list (off, ", ", l, sizeof l);
			return OSC_FMT (out, (size_t) cap, "no trigs from the Rytm's tracks %s: TRACK n CHANNEL is OFF in GLOBAL > MIDI CONFIG > CHANNELS", l);
		}
		if (same)
		{
			track_list (same, ", ", l, sizeof l);
			return OSC_FMT (out, (size_t) cap, "the Rytm's tracks %s share the same MIDI channel, so their trigs cannot be told apart: GLOBAL > MIDI CONFIG > CHANNELS", l);
		}
	}
	if (m_nQuietFrom == 0 || now_us < m_nQuietFrom + kQuiet) return 0;
	uint16_t quiet = 0;				// (a muted track sends none, the sequencer's are not the Rytm's; one without trigs cannot be told: a question)
	for (int t = 0; t < kMaxTracks; t++)
		if (!((m_nHeardPat | m_Now.silenced) >> t & 1) && !(m_Probe.owns_track && m_Probe.owns_track (m_Probe.ctx, t))) quiet |= (uint16_t) (1u << t);
	if (!quiet) return 0;
	track_list (quiet, ", ", l, sizeof l);
	return OSC_FMT (out, (size_t) cap, "no notes from track %s: is TRK n SEND MIDI on in this pattern (FUNC + TRIG)? A track without trigs sends none", l);
}

int Engine::status_json (char *out, int cap, uint64_t now_us) const
{
	uint32_t ip = 0;
	uint16_t port = 0;
	bool has = m_Session.target (&ip, &port);
	char t[32] = "";
	if (has) OSC_FMT (t, sizeof t, "%u.%u.%u.%u:%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, port);
	char scene[100];
	wsjson::escape (m_Session.vis_scene (), scene, sizeof scene);	// a client's text: escaped into the JSON string
	unsigned alive = has ? (unsigned) (m_Session.silent_us (now_us) / 1000) : 0;
	char heard[40], h[260];
	track_list (m_nHeard, ",", heard, sizeof heard);
	hint (h, sizeof h, now_us);			// (our own words: nothing to escape)
	return OSC_FMT (out, (size_t) cap, "\"osc\":{\"on\":%s,\"listen\":%u,\"target\":\"%s\",\"aliveMs\":%u,\"pktS\":%u,\"sent\":%u,\"rx\":%u,\"dropped\":%u,"
			 "\"source\":\"%s\",\"trigs\":{\"midi\":%u,\"report\":%u,\"seq\":%u},\"heard\":[%s],\"channels\":\"%s\",\"hint\":\"%s\",\"refused\":%u,\"scene\":\"%s\"}",
			 m_Set.on ? "true" : "false", m_Set.listen, t, alive, m_Stats.pkt_rate, m_Stats.sent_packets, m_Stats.rx_packets, m_Stats.dropped,
			 m_bReport ? "report" : "midi", m_Stats.midi_trigs, m_Stats.report_trigs, m_Stats.seq_trigs, heard, m_Now.ch_known ? "read" : "default", h, m_Session.stats ().hello_refused,
			 scene);
}

}	// namespace osc_pi
