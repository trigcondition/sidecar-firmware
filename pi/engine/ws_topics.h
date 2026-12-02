// pi/engine/ws_topics.h - the /ws topics' payloads that are not /status (docs/web-ws.md "Topics"): "levels" (the
// output's peaks, peak_fan.h), "log" (the console log's tail) and "spectrum" (a strip's bands, spectrum.h). The
// sequencer's are seqview_json.h. Portable, header only (tests/test_ws.cpp, tests/test_spectrum.cpp).
#ifndef _ws_topics_h
#define _ws_topics_h

#include "ws_session.h"

namespace wstopics {

// a peak 0..1 with three decimals ("0.625")
inline void peak (wsproto::Writer &w, float p)
{
	if (!(p > 0.0f)) p = 0.0f;			// (NaN too)
	if (p > 1.0f) p = 1.0f;
	unsigned m = (unsigned) (p * 1000.0f + 0.5f);
	char b[8] = {(char) ('0' + m / 1000), '.', (char) ('0' + m / 100 % 10), (char) ('0' + m / 10 % 10), (char) ('0' + m % 10), 0};
	w.s (b);
}

// {"master":[L,R],"strips":[V1..V8, B1, B2, B3, M]}: a voice's strip is the largest of its OUT pair (L, R) and its own
// track (trk, 0 when the voice is not on a track); the buses' are bus (null: none, a build without send FX); the
// master is the whole output's peak (Output::TakePeak gives one value: L = R). box: the slot whose strips these are
// (the sub's box, docs/web-ws.md), -1 none attached ("box":null, all 0), -2 left out
inline void box_field (wsproto::Writer &w, int box)
{
	if (box < -1) return;
	w.s ("\"box\":");
	if (box >= 0) w.u ((uint32_t) box); else w.s ("null");
	w.s (",");
}
inline size_t levels (const float (*voices)[2], const float *trk, const float *bus, float master, char *pOut, size_t max, int box = -2)
{
	wsproto::Writer w (pOut, max);
	w.s ("{");
	box_field (w, box);
	w.s ("\"master\":[");
	peak (w, master); w.s (","); peak (w, master);
	w.s ("],\"strips\":[");
	for (int v = 0; v < 8; v++)
	{
		float p = voices[v][0] > voices[v][1] ? voices[v][0] : voices[v][1];
		if (trk && trk[v] > p) p = trk[v];
		peak (w, p); w.s (",");
	}
	for (int b = 0; b < 3; b++) { if (bus) peak (w, bus[b]); else w.s ("null"); w.s (","); }
	peak (w, master);
	w.s ("]}");
	return w.ok ? w.n : 0;
}

// {"from":N,"to":M,"text":"..."}: the log's bytes from..to (CLogTee::ReadSince's positions), escaped; "gap": bytes
// before from were lost (the ring overwrote them, or the client asked for more than one push holds)
inline size_t log (unsigned long long from, unsigned long long to, bool gap, const char *text, size_t n, char *pOut, size_t max)
{
	wsproto::Writer w (pOut, max);
	char b[24];
	auto num = [&] (unsigned long long v) { int k = 23; b[k] = 0; do { b[--k] = (char) ('0' + v % 10); v /= 10; } while (v); w.s (b + k); };
	w.s ("{\"from\":"); num (from);
	w.s (",\"to\":"); num (to);
	w.s (",\"gap\":").s (gap ? "true" : "false").s (",\"text\":\"");
	static const char kHex[] = "0123456789abcdef";
	for (size_t k = 0; k < n && w.ok; k++)
	{
		unsigned char c = (unsigned char) text[k];
		char e[7];
		if (c == '"' || c == '\\') { e[0] = '\\'; e[1] = (char) c; e[2] = 0; }
		else if (c == '\n') { e[0] = '\\'; e[1] = 'n'; e[2] = 0; }
		else if (c < 0x20 || c == 0x7f) { e[0] = '\\'; e[1] = 'u'; e[2] = '0'; e[3] = '0'; e[4] = kHex[c >> 4]; e[5] = kHex[c & 15]; e[6] = 0; }
		else if (c >= 0x80) { e[0] = '?'; e[1] = 0; }	// the log is ASCII; anything else must not break the UTF-8 frame
		else { e[0] = (char) c; e[1] = 0; }
		w.s (e);
	}
	w.s ("\"}");
	return w.ok ? w.n : 0;
}

// {"strip":"V3","hz":[20,20000],"db":[-90,0],"b":[...]}: the strip's bands (spectrum.h), low to high, log-spaced over hz,
// each 0..255 across db; strip null: none selected (all 0). box: the slot whose strip it is (as levels': -2 left out)
inline size_t spectrum (const char *strip, const uint8_t *b, int n, int loHz, int hiHz, int floorDb, char *pOut, size_t max,
			int box = -2)
{
	wsproto::Writer w (pOut, max);
	w.s ("{");
	box_field (w, box);
	w.s ("\"strip\":");
	if (strip) w.str (strip); else w.s ("null");
	w.s (",\"hz\":[").u ((uint32_t) loHz).s (",").u ((uint32_t) hiHz).s ("],\"db\":[-").u ((uint32_t) -floorDb).s (",0],\"b\":[");
	for (int i = 0; i < n; i++) w.s (i ? "," : "").u (b[i]);
	w.s ("]}");
	return w.ok ? w.n : 0;
}

}	// namespace wstopics

#endif
