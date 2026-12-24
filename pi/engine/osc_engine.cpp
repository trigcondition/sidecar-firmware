// pi/engine/osc_engine.cpp - see osc_engine.h.
#include "osc_engine.h"

#include "osc_fmt.h"
#include "ws_json.h"
#include <string.h>

using namespace core::osc;

namespace osc_pi {

static constexpr uint64_t kSecond = 1000000;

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
		if (e.track >= kMaxTracks) continue;
		if (e.kind == kEvSeqTrig)
		{
			if (m_bDropSeq) continue;			// planned for after a STOP seen this pass: it will not sound
			uint32_t dwell = (uint32_t) now_us - e.at_us;	// time in the ring (wrap-safe)
			int64_t lead_us = (int64_t) e.lead_ms * 1000 - (int64_t) dwell;
			Report r = {0xFF, 0xFF, e.track, e.note, e.vel, 0, (int64_t) now_us + (lead_us > 0 ? lead_us : 0)};
			schedule (r, now_us);
			m_Stats.seq_trigs++;
		}
		else if (e.kind == kEvMidiOn)
		{
			if (m_bReport || (m_Probe.owns_track && m_Probe.owns_track (m_Probe.ctx, e.track))) continue;	// the other sources own this one
			if (m_bHaveLast && (m_Last.silenced >> e.track & 1)) continue;
			trig (e.track, e.note, e.vel, 0.0f, 0.0f);
			m_On[e.track] = On{true, e.note, now_us};
			m_Stats.midi_trigs++;
		}
		else if (e.kind == kEvMidiOff)
		{
			On &o = m_On[e.track];
			if (m_bReport || !o.used || o.note != e.note) continue;
			float bpm = m_Last.bpm > 0 ? m_Last.bpm : 120.0f;
			float steps = (float) (now_us - o.at) / 1e6f * bpm * 4.0f / 60.0f;	// 16ths
			add_trk_end (m_Session.out (), Dev().osc, e.track + 1, e.note, steps);
			o.used = false;
		}
	}
}

void Engine::changes (uint64_t now_us)
{
	Snap s;
	if (!m_Probe.snap || !m_Probe.snap (m_Probe.ctx, &s)) return;
	m_Now = s;
	if (!m_bHaveLast) { m_Last = s; m_bHaveLast = true; return; }
	const char *id = Dev().osc;
	Session &ss = m_Session;
	if (s.transport != m_Last.transport || (s.bpm != m_Last.bpm && (s.bpm - m_Last.bpm > 0.05f || m_Last.bpm - s.bpm > 0.05f)))
		add_transport (ss.out (), s.transport, s.bpm);
	if (s.transport != 1 && m_Last.transport == 1) { clear_held (); m_bDropSeq = true; }	// STOP / pause: what was announced and not sent is void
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
	(void) now_us;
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
	}
	m_bDropSeq = false;
	if (m_bActive)
	{
		changes (now_us);			// first: a STOP's /sc/transport goes before anything queued, and what it voids is not sent
		drain (now_us);
		send_held (now_us);
		streams (now_us);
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
	return OSC_FMT (out, (size_t) cap, "\"osc\":{\"on\":%s,\"listen\":%u,\"target\":\"%s\",\"aliveMs\":%u,\"pktS\":%u,\"sent\":%u,\"rx\":%u,\"dropped\":%u,"
			 "\"source\":\"%s\",\"trigs\":{\"midi\":%u,\"report\":%u,\"seq\":%u},\"refused\":%u,\"scene\":\"%s\"}",
			 m_Set.on ? "true" : "false", m_Set.listen, t, alive, m_Stats.pkt_rate, m_Stats.sent_packets, m_Stats.rx_packets, m_Stats.dropped,
			 m_bReport ? "report" : "midi", m_Stats.midi_trigs, m_Stats.report_trigs, m_Stats.seq_trigs, m_Session.stats ().hello_refused,
			 scene);
}

}	// namespace osc_pi
