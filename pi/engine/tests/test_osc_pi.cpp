// pi/engine/tests/test_osc_pi.cpp - OSC OUT's Pi engine, the portable part (osc_engine.cpp, osc_cfg.h) against core/osc: the trust rule from the
// receiving interface (a packet with the cable's address arriving on Wi-Fi is NOT trusted), the settings (console, file, cmdline), events from the
// ring (drop and count, never block), the MIDI fallback and the trig report source, state changes as events, the streams' rate, hold and replace,
// /status's object. A fake Probe stands for the Rytm's state; nothing here opens a socket.
#include <string.h>

#include <string>
#include <vector>

#include "check.h"
#include "device/device.h"
#include "osc/addr.h"
#include "osc/session.h"
#include "osc/wire.h"
#include "osc_engine.h"
#include "ws_json.h"

using namespace core::osc;
using namespace osc_pi;

typedef std::vector<uint8_t> Bytes;
// the profiles by their words only (the real tables are in core/device and need the whole core to link)
static core::device::Profile make_profile (uint16_t id, const char *osc, const char *name, uint8_t tracks)
{
	core::device::Profile p = {};
	p.id = id;
	p.osc = osc;
	p.name = name;
	p.tracks = tracks;
	return p;
}
static core::device::Profile g_Rytm = make_profile (core::device::kIdRytm, "rytm", "Analog Rytm MKII", 12);
static core::device::Profile g_Dt = make_profile (2, "dt", "Digitakt mk1", 8);
static core::device::Profile g_None = make_profile (3, nullptr, "No word", 4);
static const core::device::Profile &DevR () { return g_Rytm; }
static const core::device::Profile &DevDt () { return g_Dt; }
static const core::device::Profile &DevNone () { return g_None; }
struct Sent { uint32_t ip; uint16_t port; Bytes d; };
struct World
{
	std::vector<Sent> out;
	Snap snap;
	float stems[8] = {}, ml = 0, mr = 0, voices[8] = {};
	bool levels_on = true;
	uint16_t owned = 0;
	int clock_calls = 0;
	bool clock = false;
	const char *want = "424242";
	int checks = 0;
	int asks = 0;			// the Rytm's MIDI CONFIG asked for
	Probe probe;
	World ()
	{
		static const char *const names[] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
		for (int i = 0; i < 12; i++) snap.track_name[i] = names[i];
		snap.pattern = 4;
		probe.ctx = this;
		probe.snap = [] (void *c, Snap *s) { *s = ((World *) c)->snap; return true; };
		probe.levels = [] (void *c, float *st, float *l, float *r, float *v)
		{
			World *w = (World *) c;
			memcpy (st, w->stems, sizeof w->stems);
			memcpy (v, w->voices, sizeof w->voices);
			*l = w->ml, *r = w->mr;
			return w->levels_on;
		};
		probe.owns_track = [] (void *c, int t) { return (((World *) c)->owned >> t & 1) != 0; };
		probe.check_code = [] (void *c, uint32_t, const char *got) { World *w = (World *) c; w->checks++; return got && !strcmp (got, w->want); };
		probe.want_clock = [] (void *c, bool on) { World *w = (World *) c; w->clock = on; w->clock_calls++; };
		probe.ask_channels = [] (void *c) { ((World *) c)->asks++; };
	}
	// the Rytm's MIDI CONFIG as read from it: every track on its own channel, 1..12
	void read_channels ()
	{
		snap.ch_known = true;
		for (int i = 0; i < 12; i++) snap.track_ch[i] = (uint8_t) (i + 1);
	}
};
static void send_fn (void *c, uint32_t ip, uint16_t port, const uint8_t *d, int n) { ((World *) c)->out.push_back(Sent{ip, port, Bytes(d, d + n)}); }

static Bytes enc (const char *addr, std::vector<Arg> a)
{
	uint8_t b[1400];
	int n = encode_message (b, sizeof b, addr, a.data (), (int) a.size ());
	CHECK (n > 0);
	return Bytes (b, b + n);
}
struct Got { std::string addr; std::vector<Arg> a; };
static void collect (void *c, const Message &m)
{
	Got g;
	g.addr = m.addr;
	for (int k = 0; k < m.argc; k++) g.a.push_back (m.arg[k]);
	((std::vector<Got> *) c)->push_back (g);
}
static std::vector<Got> parse_all (const World &w, size_t from = 0)
{
	std::vector<Got> v;
	for (size_t k = from; k < w.out.size (); k++) decode_packet (w.out[k].d.data (), (int) w.out[k].d.size (), collect, &v);
	return v;
}
static int count_addr (const std::vector<Got> &v, const char *a) { int n = 0; for (auto &g : v) n += g.addr == a; return n; }

static constexpr uint32_t kMac = 0xAC1F4D02;	// the cable's computer
static constexpr uint64_t kS = 1000000;

static void hello (Engine &e, uint32_t ip, Peer peer, uint64_t t, const char *code = 0)
{
	Bytes h = code ? enc ("/sc/hello", {Arg::I (9000), Arg::S (code)}) : enc ("/sc/hello", {Arg::I (9000)});
	e.rx (ip, 5555, peer, h.data (), (int) h.size (), t);
}

static void test_trust_from_interface ()
{
	// the rule takes the interface and the setting, never an address
	CHECK (osc_cfg::peer_for (usbnet::kIfUsb, true) == Peer::kUsbC);
	CHECK (osc_cfg::peer_for (usbnet::kIfUsb, false) == Peer::kOther);	// usbtrust=0 asks for the code on the cable too
	CHECK (osc_cfg::peer_for (usbnet::kIfWifi, true) == Peer::kOther);
	CHECK (osc_cfg::peer_for (usbnet::kIfEthernet, true) == Peer::kOther);
	CHECK (osc_cfg::peer_for (usbnet::kIfNone, true) == Peer::kOther);
	// the kernel's task decides the peer with exactly this function (osc_pi.cpp: osc_cfg::peer_for (usbnet_pi::Iface (), usbnet_pi::Trust ())), so this tests the rule it uses.
	// A datagram with the cable's computer address (172.31.77.2) that arrives on a Wi-Fi boot is not trusted, so a hello without the code is refused
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "t");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	hello (e, kMac, osc_cfg::peer_for (usbnet::kIfWifi, true), kS);
	CHECK (!e.session ().active () && w.out.empty ());
	hello (e, kMac, osc_cfg::peer_for (usbnet::kIfWifi, true), 3 * kS, "424242");	// the code works on Wi-Fi
	CHECK (e.session ().active ());
	// on the cable's boot the same hello needs no code
	World w2;
	Engine e2 (send_fn, &w2, w2.probe, DevR, "t");
	e2.configure (s);
	hello (e2, kMac, osc_cfg::peer_for (usbnet::kIfUsb, true), kS);
	CHECK (e2.session ().active () && w2.checks == 0);
}

static void test_settings ()
{
	osc_cfg::Settings s;
	char r[200];
	CHECK (osc_cfg::command (s, "osc", r, sizeof r) == osc_cfg::kShow && strstr (r, "osc=off") && strstr (r, "in:9001"));
	CHECK (osc_cfg::command (s, "osc=on", r, sizeof r) == osc_cfg::kChanged && s.on);
	CHECK (osc_cfg::command (s, "osc=off", r, sizeof r) == osc_cfg::kChanged && !s.on);
	CHECK (osc_cfg::command (s, "osc=in:9100", r, sizeof r) == osc_cfg::kChanged && s.listen == 9100);
	CHECK (osc_cfg::command (s, "osc=in:80", r, sizeof r) == osc_cfg::kBad && s.listen == 9100);
	CHECK (osc_cfg::command (s, "osc=port:9050", r, sizeof r) == osc_cfg::kChanged && s.port == 9050);
	CHECK (osc_cfg::command (s, "osc=target:172.31.77.2:9000", r, sizeof r) == osc_cfg::kChanged && s.has_target && s.ip[3] == 2 && s.tport == 9000);
	CHECK (strstr (r, "target:172.31.77.2:9000"));
	CHECK (osc_cfg::command (s, "osc=target:224.0.0.1:9000", r, sizeof r) == osc_cfg::kBad && s.ip[0] == 172);
	CHECK (osc_cfg::command (s, "osc=target:172.31.77.9", r, sizeof r) == osc_cfg::kChanged && s.tport == 9050);	// the port setting
	CHECK (osc_cfg::command (s, "osc=target:off", r, sizeof r) == osc_cfg::kChanged && !s.has_target);
	CHECK (osc_cfg::command (s, "osc=rate:30", r, sizeof r) == osc_cfg::kChanged && s.rate == 30);
	CHECK (osc_cfg::command (s, "osc=rate:0", r, sizeof r) == osc_cfg::kBad && s.rate == 30);
	CHECK (osc_cfg::command (s, "osc=rate:241", r, sizeof r) == osc_cfg::kBad);
	CHECK (osc_cfg::command (s, "osc=lead:20", r, sizeof r) == osc_cfg::kChanged && s.lead_ms == 20);
	CHECK (osc_cfg::command (s, "osc=timeout:0", r, sizeof r) == osc_cfg::kChanged && s.timeout_s == 0);
	CHECK (osc_cfg::command (s, "osc=hold:on", r, sizeof r) == osc_cfg::kChanged && s.hold && s.hold_ms == 50);
	CHECK (osc_cfg::command (s, "osc=hold:on:80", r, sizeof r) == osc_cfg::kChanged && s.hold_ms == 80);
	CHECK (osc_cfg::command (s, "osc=hold:off", r, sizeof r) == osc_cfg::kChanged && !s.hold);
	CHECK (osc_cfg::command (s, "osc=lanes:1,4", r, sizeof r) == osc_cfg::kChanged && s.lanes == 0x9);
	CHECK (osc_cfg::command (s, "osc=lanes:9", r, sizeof r) == osc_cfg::kBad && s.lanes == 0x9);
	CHECK (osc_cfg::command (s, "osc=bogus:1", r, sizeof r) == osc_cfg::kBad);
	CHECK (osc_cfg::command (s, "oscx", r, sizeof r) == osc_cfg::kNotOurs && osc_cfg::command (s, "fan=on", r, sizeof r) == osc_cfg::kNotOurs);
	// the file round trip
	s.on = true;
	osc_cfg::command (s, "osc=target:10.1.2.3:9200", r, sizeof r);
	char text[400];
	int n = osc_cfg::format (s, text, sizeof text);
	CHECK (n > 0 && n < (int) sizeof text);
	osc_cfg::Settings t;
	osc_cfg::load (t, text);
	CHECK (t.on && t.listen == s.listen && t.port == s.port && t.rate == s.rate && t.lead_ms == s.lead_ms && t.timeout_s == s.timeout_s && t.hold == s.hold &&
	       t.has_target && !memcmp (t.ip, s.ip, 4) && t.tport == 9200 && t.lanes == s.lanes);
	// junk lines are skipped, a bad value leaves the default
	osc_cfg::Settings u;
	osc_cfg::load (u, "garbage\nrate=9999\nin=9500\n#c\non=1\nlane=3\n");
	CHECK (u.rate == 60 && u.listen == 9500 && u.on);
	// cmdline wins and is flagged
	osc_cfg::Settings c;
	bool forced = false;
	osc_cfg::from_cmdline (c, "1", "9300", &forced);
	CHECK (forced && c.on && c.listen == 9300);
	osc_cfg::from_cmdline (c, 0, 0, &forced);
	CHECK (!forced);
	osc_cfg::from_cmdline (c, "maybe", "70", &forced);
	CHECK (!forced && c.listen == 9300);
}

static std::vector<Got> run (World &w, Engine &e, uint64_t t0, uint64_t t1)
{
	size_t from = w.out.size ();
	for (uint64_t t = t0; t < t1; t += 1000) e.pump (t);
	return parse_all (w, from);
}

static void test_events_and_sources ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	// nobody listening: the ring is drained, nothing sent, and a full ring drops and counts without blocking
	for (int i = 0; i < 300; i++) e.push (Ev{kEvMidiOn, 0, 36, 100, 0, 0});
	CHECK (e.stats ().dropped == 300 - 256);
	e.pump (kS);
	CHECK (w.out.empty ());
	// a listener: the dump, the clock-only track asked for
	hello (e, kMac, Peer::kUsbC, 2 * kS);
	size_t first = w.out.size ();
	CHECK (first > 0);
	e.pump (2 * kS + 1000);
	CHECK (w.clock && w.clock_calls == 1);
	// MIDI fallback: note-on on track 3 (channel 3), the end with its length in steps (120 BPM: 1 step = 125 ms)
	w.snap.bpm = 120;
	w.snap.transport = 1;
	e.pump (2 * kS + 2000);
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 2, 38, 127, 0, 0});
	e.pump (3 * kS);
	e.push (Ev{kEvMidiOff, 2, 38, 0, 0, 0});
	e.pump (3 * kS + 250000);
	std::vector<Got> v = parse_all (w);
	int trig = 0, end = 0;
	for (auto &g : v)
	{
		if (g.addr == "/sc/dev/rytm/trk/3/trig") { trig++; CHECK (g.a[0].i == 38 && g.a[1].f == 1.0f && g.a[2].f == 0.0f && g.a[3].f == 0.0f); }
		if (g.addr == "/sc/dev/rytm/trk/3/end") { end++; CHECK (g.a[0].i == 38 && g.a[1].f > 1.9f && g.a[1].f < 2.1f); }
	}
	CHECK (trig == 1 && end == 1);
	// a track the Sidecar sequencer owns: its MIDI note is not a Rytm trig
	w.owned = 1u << 4;
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 4, 40, 90, 0, 0});
	e.pump (4 * kS);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/5/trig") == 0);
	// a muted track sends none
	w.snap.silenced = 1u << 1;
	e.pump (4 * kS + 1000);
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 1, 40, 90, 0, 0});
	e.pump (4 * kS + 2000);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/2/trig") == 0);
	// the Sidecar sequencer's trig carries its lead, less the time in the ring
	w.snap.silenced = 0;
	e.pump (4 * kS + 3000);
	w.out.clear ();
	e.push (Ev{kEvSeqTrig, 6, 60, 64, 30, (uint32_t) (5 * kS)});
	e.pump (5 * kS + 4000);
	v = parse_all (w);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/7/trig") == 1);
	for (auto &g : v) if (g.addr == "/sc/dev/rytm/trk/7/trig") CHECK (g.a[0].i == 60 && g.a[3].f > 25.5f && g.a[3].f < 26.5f && g.a[2].f == 0.0f);
	// the report source: the first report switches off the MIDI notes
	w.out.clear ();
	Report r = {1, 3, 0, 36, 100, 0, 0};
	r.target_us = (int64_t) (6 * kS) + 20000;
	e.report (r, 6 * kS);
	CHECK (e.report_source ());
	e.pump (6 * kS + 1000);
	v = parse_all (w);
	for (auto &g : v) if (g.addr == "/sc/dev/rytm/trk/1/trig") CHECK (g.a[0].i == 36 && g.a[3].f > 19.5f && g.a[3].f < 20.5f);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/1/trig") == 1);
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 8, 36, 100, 0, 0});
	e.pump (7 * kS);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/9/trig") == 0);
	e.link_back (9 * kS);					// the Rytm's hello: back to the MIDI notes, and a dump
	CHECK (!e.report_source ());
	// a report for a muted track is dropped (the Rytm applies mute after its commit)
	w.snap.silenced = 1u;
	e.pump (10 * kS);
	w.out.clear ();
	e.report (r, 10 * kS);
	e.pump (10 * kS + 1000);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/1/trig") == 0 && e.stats ().report_dropped_muted == 1);
}

static void test_changes_and_streams ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	std::vector<Got> d = parse_all (w);
	CHECK (d[0].addr == "/sc/hello/ack" && d[0].a[5].i == 1);
	CHECK (count_addr (d, "/sc/dev/rytm/trk/1/mute") == 1);
	w.out.clear ();
	uint64_t t = 2 * kS;
	e.pump (t);					// the baseline: no events for what the dump already said
	w.out.clear ();
	w.snap.transport = 1; w.snap.bpm = 127; w.snap.pos_valid = true; w.snap.step_abs = 0; w.snap.bar = 1; w.snap.beat = 1; w.snap.step = 1;
	w.snap.pattern = 5; w.snap.queued = 20; w.snap.at_bar = 3; w.snap.scene = 2; w.snap.silenced = 0x5;
	e.pump (t += 1000);
	std::vector<Got> v = parse_all (w);
	CHECK (count_addr (v, "/sc/transport") >= 1 && count_addr (v, "/sc/pos") == 1 && count_addr (v, "/sc/dev/rytm/pattern") == 1);
	CHECK (count_addr (v, "/sc/dev/rytm/pattern/next") == 1 && count_addr (v, "/sc/dev/rytm/scene") == 1 && count_addr (v, "/sc/dev/rytm/trk/1/mute") == 1 &&
	       count_addr (v, "/sc/dev/rytm/trk/3/mute") == 1 && count_addr (v, "/sc/dev/rytm/trk/2/mute") == 0);
	for (auto &g : v)
	{
		if (g.addr == "/sc/dev/rytm/pattern") CHECK (g.a[0].i == 1 && g.a[1].i == 6);
		if (g.addr == "/sc/dev/rytm/pattern/next") CHECK (g.a[0].i == 2 && g.a[1].i == 5 && g.a[2].i == 3);
		if (g.addr == "/sc/pos") CHECK (g.a[0].i == 1 && g.a[1].i == 1 && g.a[2].i == 1);
	}
	// nothing changes: nothing sent (but the heartbeat and the streams' refresh)
	w.out.clear ();
	v = run (w, e, t + 1000, t + 500000);
	CHECK (count_addr (v, "/sc/pos") == 0 && count_addr (v, "/sc/dev/rytm/scene") == 0 && count_addr (v, "/sc/transport") == 0);
	t += 500000;
	// a new step is a /sc/pos; the queue cleared is -1 -1 -1
	w.snap.step_abs = 1; w.snap.step = 2; w.snap.queued = -1;
	w.out.clear ();
	e.pump (t += 1000);
	v = parse_all (w);
	CHECK (count_addr (v, "/sc/pos") == 1);
	for (auto &g : v) if (g.addr == "/sc/dev/rytm/pattern/next") CHECK (g.a[0].i == -1 && g.a[1].i == -1 && g.a[2].i == -1);
	// the streams: a level that changes every pass goes out at 60 Hz, not at 1 kHz
	t += 1000;
	w.out.clear ();
	int n = 0;
	for (uint64_t u = 0; u < kS; u += 1000)
	{
		w.stems[0] = (float) (u / 1000) / 1000.0f;
		e.pump (t + u);
	}
	for (auto &g : parse_all (w)) n += g.addr == "/sc/dev/rytm/levels";
	CHECK (n >= 58 && n <= 62);
	// the voices' peaks held between sends
	t += kS;
	w.out.clear ();
	w.voices[3] = 0.9f;
	e.pump (t);
	w.voices[3] = 0.0f;
	for (uint64_t u = 1000; u < 40000; u += 1000) e.pump (t + u);
	float got = -1;
	for (auto &g : parse_all (w)) if (g.addr == "/sc/voice/levels") got = std::max (got, g.a[3].f);
	CHECK (got > 0.89f);
	// levels off: no levels messages, the rest goes on
	w.levels_on = false;
	w.out.clear ();
	v = run (w, e, t + 100000, t + 300000);
	CHECK (count_addr (v, "/sc/dev/rytm/levels") == 0);
	// a Digitakt: only trig and end, no per-device state or levels
	World wd;
	Engine ed (send_fn, &wd, wd.probe, DevDt, "0.6.0");
	ed.configure (s);
	hello (ed, kMac, Peer::kUsbC, kS);
	d = parse_all (wd);
	CHECK (d[0].addr == "/sc/hello/ack" && d[1].addr == "/sc/state/dev" && d[1].a[0].t == 's' && count_addr (d, "/sc/dev/dt/pattern") == 0);
	// a profile without an osc word is not offered
	World wn;
	Engine en (send_fn, &wn, wn.probe, DevNone, "0.6.0");
	en.configure (s);
	hello (en, kMac, Peer::kUsbC, kS);
	d = parse_all (wn);
	CHECK (d[0].a[5].i == 0 && count_addr (d, "/sc/state/dev") == 0);
}

static void test_hold_and_replace ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true; s.hold = true; s.hold_ms = 50;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	e.pump (2 * kS);
	w.out.clear ();
	uint64_t t = 3 * kS;
	Report a = {1, 4, 2, 36, 100, 0, 0};
	a.target_us = (int64_t) t + 200000;
	e.report (a, t);
	e.pump (t + 1000);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/3/trig") == 0);	// held until (target - 50 ms)
	Report b = a;				// the same step again with another note: replaces
	b.note = 40;
	b.target_us = (int64_t) t + 210000;
	e.report (b, t + 2000);
	std::vector<Got> v = run (w, e, t + 2000, t + 159000);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/3/trig") == 0);
	v = run (w, e, t + 159000, t + 170000);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/3/trig") == 1);
	for (auto &g : v) if (g.addr == "/sc/dev/rytm/trk/3/trig") CHECK (g.a[0].i == 40 && g.a[3].f > 45.0f && g.a[3].f < 51.0f);
	// STOP voids what is held
	t += kS;
	w.snap.transport = 1;
	e.pump (t);
	Report c = a;
	c.step = 9;
	c.target_us = (int64_t) t + 100000;
	e.report (c, t);
	w.snap.transport = 0;
	e.pump (t + 1000);
	w.out.clear ();
	v = run (w, e, t + 2000, t + 300000);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/3/trig") == 0);
	// a full table sends the oldest at once, never drops
	t += kS;
	w.snap.transport = 1;
	e.pump (t);
	w.out.clear ();
	for (int i = 0; i < 65; i++)
	{
		Report x = a;
		x.step = (uint8_t) i;
		x.track = (uint8_t) (i % 12);
		x.target_us = (int64_t) t + 1000000 + i;
		e.report (x, t);
	}
	CHECK (e.stats ().held_full == 1);
	e.pump (t + 1000);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/1/trig") >= 1);
}

static void test_status_json ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	char b[600];
	int n = e.status_json (b, sizeof b, kS);
	CHECK (n > 0 && n < (int) sizeof b && strstr (b, "\"osc\":{\"on\":true") && strstr (b, "\"target\":\"\"") && strstr (b, "\"source\":\"midi\""));
	hello (e, kMac, Peer::kUsbC, kS);
	Bytes sc = enc ("/vis/scene", {Arg::S ("Intro")});
	e.rx (kMac, 5555, Peer::kUsbC, sc.data (), (int) sc.size (), kS + 10);
	e.pump (kS + 100000);
	n = e.status_json (b, sizeof b, kS + 200000);
	CHECK (strstr (b, "\"target\":\"172.31.77.2:9000\"") && strstr (b, "\"scene\":\"Intro\"") && strstr (b, "\"aliveMs\":"));
	CHECK (!strstr (b, "424242"));
}

static void test_status_escapes_the_clients_text ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	// a name that tries to close the string, add a member and open markup
	Bytes sc = enc ("/vis/scene", {Arg::S ("x\",\"y\":1,\"z\":\"<b>&\\\x01 ok")});
	e.rx (kMac, 5555, Peer::kUsbC, sc.data (), (int) sc.size (), kS + 10);
	char b[700];
	int n = e.status_json (b, sizeof b, kS + 100);
	CHECK (n > 0 && n < (int) sizeof b);
	const char *p = strstr (b, "\"scene\":\"");
	CHECK (p != 0);
	p += 9;
	const char *q = p;
	while (*q && *q != '"') { if (*q == '\\') q++; q++; }	// the string ends at its first unescaped quote
	CHECK (*q == '"' && q[1] == '}' && q[2] == 0);		// ... and that is the object's end: nothing was injected
	for (const char *c = p; c < q; c++) CHECK (*c != '<' && *c != '>' && *c != '&' && (unsigned char) *c >= 0x20);
	CHECK (!strstr (b, "\"y\":1") && !strstr (b, "\"z\":"));
	// the longest name still fits
	std::string longname (80, '"');
	Bytes sl = enc ("/vis/scene", {Arg::S (longname.c_str ())});
	e.rx (kMac, 5555, Peer::kUsbC, sl.data (), (int) sl.size (), kS + 200);
	n = e.status_json (b, sizeof b, kS + 300);
	CHECK (n > 0 && n < (int) sizeof b);
}

// A fault of 0.6.0 (only the poly sequencer's tracks came through OSC): the Rytm sends a track's notes on that track's TRACK n CHANNEL (GLOBAL > MIDI
// CONFIG > CHANNELS), which a user may have changed or switched OFF; the channel number is not the track number then
static void test_the_rytms_own_track_channels ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.1");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	e.pump (kS);
	CHECK (w.asks == 0);						// nobody listens: the Rytm is not asked anything
	hello (e, kMac, Peer::kUsbC, 2 * kS);
	e.pump (2 * kS + 1000);
	CHECK (w.asks == 1);						// a listener: its MIDI CONFIG is asked for, once
	// not answered yet: the Rytm's defaults, channel n = track n
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 8, 36, 100, 0, 0});
	e.pump (4 * kS);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/9/trig") == 1);
	// read: BD on channel 16, SD on 1, RS OFF, the rest as they were
	w.read_channels ();
	w.snap.track_ch[0] = 16; w.snap.track_ch[1] = 1; w.snap.track_ch[2] = 0;
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 15, 36, 100, 0, 0});
	e.push (Ev{kEvMidiOn, 0, 37, 100, 0, 0});
	e.pump (5 * kS);
	e.push (Ev{kEvMidiOff, 15, 36, 0, 0, 0});
	e.push (Ev{kEvMidiOff, 0, 37, 0, 0, 0});
	e.pump (5 * kS + 100000);
	std::vector<Got> v = parse_all (w);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/1/trig") == 1 && count_addr (v, "/sc/dev/rytm/trk/1/end") == 1);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/2/trig") == 1 && count_addr (v, "/sc/dev/rytm/trk/2/end") == 1);
	for (auto &g : v)
	{
		if (g.addr == "/sc/dev/rytm/trk/1/trig") CHECK (g.a[0].i == 36);
		if (g.addr == "/sc/dev/rytm/trk/2/trig") CHECK (g.a[0].i == 37);
	}
	// a channel no track has (3: RS is OFF) is no trig, never the wrong track's; mute and the sequencer's tracks go by the TRACK, not the channel
	w.out.clear ();
	w.owned = 1u << 0;						// BD (channel 16) is the Sidecar sequencer's
	w.snap.silenced = 1u << 1;					// SD (channel 1) muted
	e.pump (6 * kS);
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 2, 38, 100, 0, 0});
	e.push (Ev{kEvMidiOn, 15, 36, 100, 0, 0});
	e.push (Ev{kEvMidiOn, 0, 37, 100, 0, 0});
	e.pump (6 * kS + 1000);
	for (auto &g : parse_all (w)) CHECK (g.addr.find ("/trig") == std::string::npos);
	// two tracks on one channel: the first one that the Sidecar sequencer does not play
	w.owned = 1u << 4;
	w.snap.silenced = 0;
	w.snap.track_ch[4] = 6;						// BT with LT on 6
	e.pump (7 * kS);
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 5, 40, 100, 0, 0});
	e.pump (7 * kS + 1000);
	v = parse_all (w);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/6/trig") == 1 && count_addr (v, "/sc/dev/rytm/trk/5/trig") == 0);
	// another box keeps channel n = track n, whatever was read from a Rytm before, and is never asked for a Rytm's dump
	World wd;
	wd.read_channels ();
	wd.snap.track_ch[0] = 5;
	Engine ed (send_fn, &wd, wd.probe, DevDt, "0.6.1");
	ed.configure (s);
	hello (ed, kMac, Peer::kUsbC, kS);
	ed.pump (kS + 1000);
	wd.out.clear ();
	ed.push (Ev{kEvMidiOn, 4, 60, 100, 0, 0});
	ed.pump (kS + 2000);
	CHECK (count_addr (parse_all (wd), "/sc/dev/dt/trk/5/trig") == 1 && wd.asks == 0);
}

// The settings are read once when they can have changed: a client, the Rytm's hello, STOP, PLAY, and (a few times) a note that does not fit what was read.
// Never by the clock: a SYSEX DUMP the user records over USB-C while the Rytm stands still would get the answer mixed in
static void test_when_the_channels_are_read ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.1");
	osc_cfg::Settings s;
	s.on = true;
	s.timeout_s = 0;
	e.configure (s);
	e.link_back (kS);						// a hello while nobody listens: nothing
	run (w, e, kS, 4 * kS);
	CHECK (w.asks == 0);
	hello (e, kMac, Peer::kUsbC, 4 * kS);
	run (w, e, 4 * kS, 4 * kS + 1000);
	CHECK (w.asks == 1);						// a client: at once
	w.read_channels ();
	run (w, e, 4 * kS + 1000, 64 * kS);
	CHECK (w.asks == 1);						// a minute of standing still: nothing
	e.link_back (64 * kS);
	run (w, e, 64 * kS, 64 * kS + 900000);
	CHECK (w.asks == 1);
	run (w, e, 64 * kS + 900000, 70 * kS);
	CHECK (w.asks == 2);						// the Rytm's hello: 1 s after it
	w.snap.transport = 1;
	run (w, e, 70 * kS, 70 * kS + 250000);
	CHECK (w.asks == 2);						// PLAY: not in the moment the pattern starts
	run (w, e, 70 * kS + 250000, 100 * kS);
	CHECK (w.asks == 3);						// ... about 300 ms after it, once
	w.snap.transport = 0;
	run (w, e, 100 * kS, 100 * kS + 900000);
	CHECK (w.asks == 3);
	run (w, e, 100 * kS + 900000, 130 * kS);
	CHECK (w.asks == 4);						// STOP: 1 s after it, once
	w.snap.transport = 1;
	run (w, e, 130 * kS, 131 * kS);
	w.snap.transport = 0;
	run (w, e, 131 * kS, 131 * kS + 500000);
	w.snap.transport = 1;
	run (w, e, 131 * kS + 500000, 140 * kS);
	CHECK (w.asks == 6);						// STOP and PLAY within a second: PLAY's alone
	for (int i = 0; i < 20; i++) { e.push (Ev{kEvMidiOn, 13, 3, 100, 0, 0}); e.pump (150 * kS + (uint64_t) i * 100000); }
	CHECK (w.asks == 6);						// the pads on the AUTO CHANNEL (14)
	for (uint64_t t = 160 * kS; t < 200 * kS; t += 100000) { e.push (Ev{kEvMidiOn, 14, 3, 100, 0, 0}); e.pump (t); }
	CHECK (w.asks == 9);						// notes on a channel of nobody: three times, then no more
	// no answer at all while it plays: a few tries while notes come, not for ever
	World wn;
	wn.snap.transport = 1;
	Engine en (send_fn, &wn, wn.probe, DevR, "0.6.1");
	en.configure (s);
	hello (en, kMac, Peer::kUsbC, kS);
	for (uint64_t t = kS; t < 100 * kS; t += 100000) { en.push (Ev{kEvMidiOn, 0, 36, 100, 0, 0}); en.pump (t); }
	CHECK (wn.asks == 4);
	// a Rytm without the mods tells no transport: the first note after 5 s without one stands for PLAY
	World wm;
	wm.read_channels ();
	Engine em (send_fn, &wm, wm.probe, DevR, "0.6.1");
	em.configure (s);
	hello (em, kMac, Peer::kUsbC, kS);
	for (uint64_t t = kS; t < 60 * kS; t += 100000) { em.push (Ev{kEvMidiOn, 0, 36, 100, 0, 0}); em.pump (t); }
	CHECK (wm.asks == 1);
	run (wm, em, 60 * kS, 120 * kS);
	CHECK (wm.asks == 1);
	for (uint64_t t = 120 * kS; t < 150 * kS; t += 100000) { em.push (Ev{kEvMidiOn, 0, 36, 100, 0, 0}); em.pump (t); }
	CHECK (wm.asks == 2);
}

// Two channels swapped in the menu (or another project loaded) with the client connected and the Rytm stopped, then PLAY at once: the right tracks, but for the
// notes before the answer (accepted: once after a change). The fake Rytm answers an ask with what its menu says at that moment
static void test_channels_changed_while_stopped ()
{
	struct Rytm : World { uint8_t menu[12]; } w;
	for (int i = 0; i < 12; i++) w.menu[i] = (uint8_t) (i + 1);
	w.probe.ctx = (World *) &w;
	w.probe.ask_channels = [] (void *c)
	{
		Rytm *r = (Rytm *) (World *) c;
		r->asks++;
		r->snap.ch_known = true;
		memcpy (r->snap.track_ch, r->menu, 12);
	};
	Engine e (send_fn, (World *) &w, w.probe, DevR, "0.6.1");
	osc_cfg::Settings s;
	s.on = true;
	s.timeout_s = 0;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	run (w, e, kS, 10 * kS);
	w.menu[0] = 2, w.menu[1] = 1;
	run (w, e, 10 * kS, 10 * kS + 100000);
	w.snap.transport = 1;
	run (w, e, 10 * kS + 100000, 10 * kS + 500000);
	w.out.clear ();
	e.push (Ev{kEvMidiOn, 1, 36, 100, 0, 0});			// BD's note, on channel 2 now
	e.pump (10 * kS + 500000);
	std::vector<Got> v = parse_all (w);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/1/trig") == 1 && count_addr (v, "/sc/dev/rytm/trk/2/trig") == 0);
}

// What is missing, in the user's words (the log, `osc`, /status): the settings that keep a Rytm track's notes from the Sidecar
static void test_the_hint ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.1");
	osc_cfg::Settings s;
	s.on = true;
	s.timeout_s = 0;
	e.configure (s);
	char h[400], b[900];
	CHECK (e.hint (h, sizeof h, kS) == 0 && h[0] == 0);		// nobody listens: nothing to say
	hello (e, kMac, Peer::kUsbC, kS);
	run (w, e, kS, 3 * kS);
	CHECK (e.hint (h, sizeof h, 3 * kS) == 0);			// stopped: nothing wrong is known
	e.status_json (b, sizeof b, 3 * kS);
	CHECK (strstr (b, "\"channels\":\"default\"") && strstr (b, "\"heard\":[]") && strstr (b, "\"hint\":\"\""));
	// a pattern plays: the tracks without a note are asked about, but not the sequencer's (1) and a muted one (12)
	w.read_channels ();
	w.owned = 1;
	w.snap.silenced = 1u << 11;
	w.snap.transport = 1;
	run (w, e, 3 * kS, 5 * kS);
	CHECK (e.hint (h, sizeof h, 5 * kS) == 0);			// not at once
	e.push (Ev{kEvMidiOn, 2, 36, 100, 0, 0});
	e.push (Ev{kEvMidiOn, 8, 36, 100, 0, 0});
	run (w, e, 5 * kS, 14 * kS);
	CHECK (e.hint (h, sizeof h, 14 * kS) > 0 && strstr (h, "track 2, 4, 5, 6, 7, 8, 10, 11:") && strstr (h, "is TRK n SEND MIDI on in this pattern"));
	e.status_json (b, sizeof b, 14 * kS);
	CHECK (strstr (b, "\"channels\":\"read\"") && strstr (b, "SEND MIDI") && strstr (b, "\"heard\":[3,9]"));
	// every track heard: gone
	for (uint8_t c = 0; c < 11; c++) e.push (Ev{kEvMidiOn, c, 36, 100, 0, 0});
	e.pump (14 * kS + 1000);
	CHECK (e.hint (h, sizeof h, 14 * kS + 2000) == 0);
	// another pattern (the switch is kept in the pattern): again
	w.snap.pattern = 9;
	run (w, e, 15 * kS, 25 * kS);
	CHECK (e.hint (h, sizeof h, 25 * kS) > 0 && strstr (h, "SEND MIDI"));
	// OUTPUT TO without USB comes first, playing or not
	w.snap.usb_out = false;
	w.snap.transport = 0;
	run (w, e, 25 * kS, 26 * kS);
	CHECK (e.hint (h, sizeof h, 26 * kS) > 0 && strstr (h, "OUTPUT TO") && !strstr (h, "SEND MIDI"));
	// ... and goes with the first note: the user has set it since it was read, so it is read again
	w.snap.transport = 1;
	e.pump (26 * kS);
	int asks = w.asks;
	e.push (Ev{kEvMidiOn, 2, 36, 100, 0, 0});
	e.pump (35 * kS);
	CHECK (e.hint (h, sizeof h, 35 * kS) == 0 || !strstr (h, "OUTPUT TO"));
	CHECK (w.asks == asks + 1);
	for (uint64_t t = 35 * kS; t < 39 * kS; t += 100000) { e.push (Ev{kEvMidiOn, 2, 36, 100, 0, 0}); e.pump (t); }
	CHECK (w.asks == asks + 1);					// not for every note
	w.snap.transport = 0;
	// a track without a channel (not the sequencer's: its trigs do go out), and two on one
	w.snap.usb_out = true;
	w.snap.track_ch[0] = 0;
	w.snap.track_ch[2] = 0;
	w.snap.track_ch[10] = 0;
	run (w, e, 46 * kS, 47 * kS);
	CHECK (e.hint (h, sizeof h, 47 * kS) > 0 && strstr (h, "OFF") && strstr (h, "tracks 3, 11"));
	w.owned = 0;
	w.read_channels ();
	w.snap.track_ch[7] = 1;
	run (w, e, 47 * kS, 48 * kS);
	CHECK (e.hint (h, sizeof h, 48 * kS) > 0 && strstr (h, "1, 8") && strstr (h, "same"));
	// the longest still fits the object
	for (int i = 0; i < 12; i++) w.snap.track_ch[i] = 0;
	run (w, e, 48 * kS, 49 * kS);
	int n = e.hint (h, sizeof h, 49 * kS);
	CHECK (n > 0 && n < 260);
	std::string longname (80, '"');
	Bytes sl = enc ("/vis/scene", {Arg::S (longname.c_str ())});
	e.rx (kMac, 5555, Peer::kUsbC, sl.data (), (int) sl.size (), 49 * kS);
	n = e.status_json (b, sizeof b, 49 * kS + 100);
	CHECK (n > 0 && n < (int) sizeof b && b[n - 1] == '}');
}

static void test_off_releases_everything ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	e.pump (kS + 1000);
	CHECK (w.clock && w.clock_calls == 1);
	for (int i = 0; i < 5; i++) e.push (Ev{kEvMidiOn, 1, 40, 90, 0, 0});	// events waiting in the ring
	w.out.clear ();
	s.on = false;
	e.configure (s);					// osc=off
	CHECK (!w.clock && w.clock_calls == 2);			// the clock-only track released
	std::vector<Got> v = parse_all (w);
	CHECK (count_addr (v, "/sc/bye") == 1);			// the client is told
	CHECK (!e.session ().active ());
	w.out.clear ();
	e.pump (kS + 2000);					// off: nothing at all (zero cost: the task does not even pump)
	CHECK (w.out.empty ());
	// on again: a new hello, no replay of the old events, the clock asked for again
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, 5 * kS);
	w.out.clear ();
	e.pump (5 * kS + 1000);
	e.pump (5 * kS + 2000);
	CHECK (w.clock && w.clock_calls == 3);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/2/trig") == 0);
}

static void test_announce_window_and_stop ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;					// lead 1000 ms: the default window
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	w.snap.transport = 1;
	e.pump (2 * kS);
	w.out.clear ();
	// 30 BPM and a slow track: a trig known 3 s ahead is not sent until it is 1 s away, and never with a lead over the window
	uint64_t t = 3 * kS;
	e.push (Ev{kEvSeqTrig, 3, 60, 100, 3000, (uint32_t) t});
	Report r = {1, 4, 5, 36, 100, 0, 0};
	r.target_us = (int64_t) t + 2500000;
	e.report (r, t);
	float worst = 0;
	int trigs = 0;
	for (uint64_t u = t; u < t + 3500000; u += 1000)
	{
		e.pump (u);
		for (auto &g : parse_all (w))
			if (g.addr.find ("/trig") != std::string::npos) { trigs++; if (g.a[3].f > worst) worst = g.a[3].f; }
		w.out.clear ();
		if (u == t + 1400000) CHECK (trigs == 0);	// the report's trig (target +2500 ms) is due at +1500, the sequencer's (target +3000) at +2000
		if (u == t + 1900000) CHECK (trigs == 1);
	}
	CHECK (trigs == 2);
	CHECK (worst <= 1000.0f && worst > 900.0f);		// the most a trig is announced ahead: the window
	// the window is a setting: lead 0 sends at the target
	s.lead_ms = 0;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, 20 * kS);
	e.pump (20 * kS + 1000);
	w.out.clear ();
	t = 21 * kS;
	e.push (Ev{kEvSeqTrig, 2, 50, 100, 200, (uint32_t) t});
	for (uint64_t u = t; u < t + 150000; u += 1000) e.pump (u);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/3/trig") == 0);
	for (uint64_t u = t + 150000; u < t + 250000; u += 1000) e.pump (u);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/3/trig") == 1);
	// STOP: /sc/transport goes first, what was held is void, and a sequencer trig still in the ring (planned for after the stop) is not sent
	s.lead_ms = 1000;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, 40 * kS);
	w.snap.transport = 1;
	e.pump (40 * kS + 1000);
	t = 41 * kS;
	e.push (Ev{kEvSeqTrig, 4, 60, 100, 3000, (uint32_t) t});	// held (3 s ahead)
	e.pump (t + 1000);
	w.out.clear ();
	e.push (Ev{kEvSeqTrig, 6, 62, 100, 100, (uint32_t) (t + 2000)});	// in the ring when the stop is seen
	w.snap.transport = 0;
	e.pump (t + 3000);
	std::vector<Got> v = parse_all (w);
	CHECK (!v.empty () && v[0].addr == "/sc/transport" && v[0].a[0].i == 0);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/7/trig") == 0);
	v = run (w, e, t + 4000, t + 3500000);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/5/trig") == 0);	// the held one never goes out
}

static void test_cmdline_is_never_written_to_the_card ()
{
	osc_cfg::Store st;
	st.load ("rate=45\n", "1", "9100");
	CHECK (st.live.on && st.live.listen == 9100 && st.live.rate == 45 && st.forced_on);
	char r[200], f[400];
	CHECK (st.command ("osc=rate:30", r, sizeof r) == osc_cfg::kChanged);
	int n = st.file_text (f, sizeof f);
	CHECK (n > 0 && strstr (f, "in=9001") && strstr (f, "on=0") && strstr (f, "rate=30"));	// the card keeps its own `in` and `on`
	CHECK (st.live.listen == 9100 && st.live.on && st.live.rate == 30);
	// a command that names the port or on/off is the user's choice: both copies
	CHECK (st.command ("osc=in:9200", r, sizeof r) == osc_cfg::kChanged);
	st.file_text (f, sizeof f);
	CHECK (strstr (f, "in=9200") && st.live.listen == 9200);
	CHECK (st.command ("osc=off", r, sizeof r) == osc_cfg::kChanged);
	st.file_text (f, sizeof f);
	CHECK (strstr (f, "on=0") && !st.live.on);
	// a refused command changes neither, and a half-parsed hold changes nothing
	CHECK (st.command ("osc=hold:on:bad", r, sizeof r) == osc_cfg::kBad && !st.live.hold);
	CHECK (st.command ("osc=hold:on:80", r, sizeof r) == osc_cfg::kChanged && st.live.hold && st.live.hold_ms == 80);
	CHECK (st.command ("osc=hold:on:999", r, sizeof r) == osc_cfg::kBad && st.live.hold_ms == 80);
	CHECK (st.command ("osc=lead:5000", r, sizeof r) == osc_cfg::kChanged && st.live.lead_ms == 5000);
	CHECK (st.command ("osc=lead:5001", r, sizeof r) == osc_cfg::kBad && st.live.lead_ms == 5000);
	osc_cfg::Settings d;
	CHECK (d.lead_ms == 1000);				// the announce window's default
}

// the task's bind loop against a port that never binds: a try at once, one second later, then every five; no new socket per pass; one log line
static void test_bind_backoff ()
{
	osc_cfg::Binder b;
	int tries = 0, logs = 0;
	std::vector<uint64_t> at;
	for (uint64_t t = 0; t <= 21 * kS; t += 100000)		// the task's 100 ms pass while nothing is bound
	{
		osc_cfg::Binder::Action a = b.next (9001, false, t);
		CHECK (a != osc_cfg::Binder::kClose);
		if (a == osc_cfg::Binder::kTry)
		{
			tries++;
			at.push_back (t);
			if (b.result (false, 9001, t)) logs++;
		}
	}
	CHECK (tries == 6 && logs == 1);			// 0, 1, 6, 11, 16, 21 s
	CHECK (at[0] == 0 && at[1] == kS && at[2] == 6 * kS && at[3] == 11 * kS && at[4] == 16 * kS);
	// a new wanted port is tried at once, and its failure starts the 1 s, 5 s again (and may log again)
	CHECK (b.next (9100, false, 21 * kS + 100000) == osc_cfg::Binder::kTry);
	CHECK (b.result (false, 9100, 21 * kS + 100000));
	CHECK (b.next (9100, false, 21 * kS + 600000) == osc_cfg::Binder::kNone);
	CHECK (b.next (9100, false, 22 * kS + 100000) == osc_cfg::Binder::kTry);
	// success: bound; a settings change that is not the port asks for nothing; a changed port closes first, then tries; off closes
	CHECK (!b.result (true, 9100, 22 * kS + 100000));
	CHECK (b.next (9100, true, 23 * kS) == osc_cfg::Binder::kNone);
	CHECK (b.next (9200, true, 24 * kS) == osc_cfg::Binder::kClose);
	CHECK (b.next (9200, false, 24 * kS) == osc_cfg::Binder::kTry);
	CHECK (!b.result (true, 9200, 24 * kS));
	CHECK (b.next (0, true, 25 * kS) == osc_cfg::Binder::kClose);
	CHECK (b.next (0, false, 25 * kS) == osc_cfg::Binder::kNone);
}

static void test_pattern_change_voids_held_trigs ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	w.snap.transport = 1;
	w.snap.pattern = 4;
	e.pump (2 * kS);
	w.out.clear ();
	uint64_t t = 3 * kS;
	e.push (Ev{kEvSeqTrig, 2, 60, 100, 3000, (uint32_t) t});	// held: 3 s ahead, window 1 s
	e.pump (t + 1000);
	w.snap.pattern = 5;					// the pattern switches
	e.pump (t + 2000);
	std::vector<Got> v = run (w, e, t + 3000, t + 3500000);
	CHECK (count_addr (v, "/sc/dev/rytm/trk/3/trig") == 0);
	// (the cancel is global while one device is active; with several devices it would be that device's)
}

static void test_a_stale_event_does_not_survive_an_off ()
{
	World w;
	Engine e (send_fn, &w, w.probe, DevR, "0.6.0");
	osc_cfg::Settings s;
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, kS);
	e.pump (kS + 1000);
	s.on = false;
	e.configure (s);
	e.push (Ev{kEvMidiOn, 1, 40, 90, 0, 0});		// a core-3 producer that passed the flag check just before the off
	s.on = true;
	e.configure (s);
	hello (e, kMac, Peer::kUsbC, 5 * kS);
	w.out.clear ();
	e.pump (5 * kS + 1000);
	e.pump (5 * kS + 2000);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/2/trig") == 0);
	e.push (Ev{kEvMidiOn, 1, 40, 90, 0, 0});		// a real one afterwards still goes
	e.pump (5 * kS + 3000);
	CHECK (count_addr (parse_all (w), "/sc/dev/rytm/trk/2/trig") == 1);
}

static void test_json_escape_on_its_own ()
{
	char b[64];
	wsjson::escape ("a\"b\\c\x01<>&é", b, sizeof b);
	CHECK (!strcmp (b, "a\\\"b\\\\c\\u0001<>&é"));
	size_t n = wsjson::escape ("0123456789", b, 6);	// cut to fit, terminated
	CHECK (n == 5 && !strcmp (b, "01234"));
	n = wsjson::escape ("\"\"\"\"\"\"", b, 6);		// a pair that does not fit is not half written
	CHECK (n == 4 && !strcmp (b, "\\\"\\\""));
	CHECK (wsjson::escape ("", b, sizeof b) == 0 && b[0] == 0);
}

// A datagram goes to Circle only when it can go out (a saved target meets other networks): off the subnet it takes a router, and always a link and an address
static void test_a_target_out_of_reach_gets_nothing ()
{
	auto ip = [] (int a, int b, int c, int d) { return (uint32_t) a << 24 | (uint32_t) b << 16 | (uint32_t) c << 8 | (uint32_t) d; };
	using osc_cfg::Net;
	using osc_cfg::can_reach;
	Net cable;	// the USB-C cable: no router
	cable.own = ip (172, 31, 77, 1), cable.mask = ip (255, 255, 255, 0), cable.up = true;
	CHECK (can_reach (ip (172, 31, 77, 2), cable) && !can_reach (ip (192, 168, 1, 7), cable) && !can_reach (ip (127, 0, 0, 1), cable));
	Net lan = cable;
	lan.own = ip (192, 168, 1, 20);
	CHECK (can_reach (ip (192, 168, 1, 7), lan) && !can_reach (ip (192, 168, 2, 7), lan));
	lan.gateway = true;
	CHECK (can_reach (ip (192, 168, 2, 7), lan));
	Net down = lan, none = lan;
	down.up = false, none.own = 0;
	CHECK (!can_reach (ip (192, 168, 1, 7), down) && !can_reach (ip (192, 168, 1, 7), none) && !can_reach (ip (192, 168, 1, 7), Net ()));
}

int main ()
{
	test_trust_from_interface ();
	test_settings ();
	test_events_and_sources ();
	test_changes_and_streams ();
	test_hold_and_replace ();
	test_status_json ();
	test_status_escapes_the_clients_text ();
	test_the_rytms_own_track_channels ();
	test_when_the_channels_are_read ();
	test_channels_changed_while_stopped ();
	test_the_hint ();
	test_off_releases_everything ();
	test_announce_window_and_stop ();
	test_cmdline_is_never_written_to_the_card ();
	test_bind_backoff ();
	test_pattern_change_voids_held_trigs ();
	test_a_stale_event_does_not_survive_an_off ();
	test_json_escape_on_its_own ();
	test_a_target_out_of_reach_gets_nothing ();
	puts ("test_osc_pi: ok");
	return 0;
}
