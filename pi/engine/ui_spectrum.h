// pi/engine/ui_spectrum.h - the spectrum view's kept choices (pi/ui/sidecar_spectrum.h) as display.txt's line. Portable,
// header only (tests/test_specview.cpp).
//
//   uispectrum=VIEW,SIGNAL,DISPLAY,PEAK,SLOPE      uispectrum=spectrum,main,line,hold,4.5
//   VIEW scope | spectrum, SIGNAL track | main | t1..t8 (the stems) | inl | inr, DISPLAY bars | line, PEAK decay | hold |
//   off, SLOPE 0 | 3 | 4.5 | 6 (dB per octave)
// The default (scope,main,bars,decay,0) is not written. A field missing or not known is its default.
#ifndef _ui_spectrum_h
#define _ui_spectrum_h

#include <string.h>

#include "../ui/sidecar_spectrum.h"

namespace ui_spectrum {

inline const char *const *words (int field, int *n)
{
	static const char *const kView[] = {"scope", "spectrum"};
	static const char *const kSrc[] = {"track", "main", "t1", "t2", "t3", "t4", "t5", "t6", "t7", "t8", "inl", "inr"};
	static const char *const kDisp[] = {"bars", "line"}, *const kPeak[] = {"decay", "hold", "off"};
	static const char *const kSlope[] = {"0", "3", "4.5", "6"};
	static const char *const *const kAll[] = {kView, kSrc, kDisp, kPeak, kSlope};
	static const int kNum[] = {2, 12, 2, 3, 4};
	*n = kNum[field];
	return kAll[field];
}

// display.txt's text: its uispectrum= line (at a line's start)
inline sidecar_spectrum_set_t from_text (const char *pText)
{
	int v[5] = {0, 1, 0, 0, 0};
	const char *p = strstr (pText, "uispectrum=");
	while (p != 0 && p != pText && p[-1] != '\n') p = strstr (p + 11, "uispectrum=");
	if (p != 0) p += 11;
	for (int f = 0; p != 0 && f < 5; f++)
	{
		size_t len = 0;	// (no strcspn in the Pi's libc)
		while (p[len] != 0 && p[len] != ',' && p[len] != '\r' && p[len] != '\n') len++;
		int n;
		const char *const *w = words (f, &n);
		for (int i = 0; i < n; i++) if (strlen (w[i]) == len && strncmp (p, w[i], len) == 0) v[f] = i;
		p = p[len] == ',' ? p + len + 1 : 0;
	}
	sidecar_spectrum_set_t s;
	s.on = v[0], s.src = v[1] - 1, s.display = v[2], s.peak = v[3], s.slope = v[4];
	return s;
}

// the line with its '\n' into out (cap 64 is enough); "" for the default
inline void to_text (const sidecar_spectrum_set_t *s, char *out, size_t cap)
{
	const int v[5] = {s->on, s->src + 1, s->display, s->peak, s->slope};
	out[0] = 0;
	if (v[0] == 0 && v[1] == 1 && v[2] == 0 && v[3] == 0 && v[4] == 0) return;
	size_t k = 0;
	for (int f = 0; f < 5; f++)
	{
		int n;
		const char *const *w = words (f, &n);
		const char *t = w[v[f] >= 0 && v[f] < n ? v[f] : 0], *lead = f ? "," : "uispectrum=";
		if (k + strlen (lead) + strlen (t) + 2 > cap) { out[0] = 0; return; }
		strcpy (out + k, lead), k += strlen (lead);
		strcpy (out + k, t), k += strlen (t);
	}
	out[k] = '\n', out[k + 1] = 0;
}

}	// namespace ui_spectrum

#endif
