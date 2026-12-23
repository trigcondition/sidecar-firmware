// pi/ui/host/spec_fake.cpp - shot.c's spectrum: a made-up drum mix (a kick on every beat, a snare, hats, a bass line) or one
// of its parts, through the view's own analysis and ballistics (pi/engine/specview.h), as specview_pi.cpp does on the Pi.
#include <math.h>
#include <stdint.h>

#include "../../engine/specview.h"
#include "../sidecar_spectrum.h"

static const double kPi2 = 6.283185307179586;
static double noise (int64_t i) { uint32_t h = (uint32_t) i * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return (double) (int32_t) h / 2147483648.0; }
static double kick (double t) { return t < 0 ? 0 : 0.62 * exp (-t * 7) * sin (kPi2 * (49 * t + 3.4 * (1 - exp (-t * 38)))) + 0.10 * exp (-t * 260) * sin (kPi2 * 2100 * t); }
static double snare (double t, int64_t i) { return t < 0 ? 0 : 0.26 * exp (-t * 16) * (sin (kPi2 * 187 * t) + 0.6 * sin (kPi2 * 331 * t)) + 0.17 * exp (-t * 13) * (noise (i) - 0.6 * noise (i - 1)); }
static double hat (double t, int64_t i, double fall) { return t < 0 ? 0 : 0.085 * exp (-t * fall) * (noise (i) - 1.7 * noise (i - 1) + 0.9 * noise (i - 2)); }
static double bass (double t)
{
	static const double f[8] = {55, 55, 65.41, 55, 82.41, 55, 73.42, 98};
	const int s = (int) (t / 0.25);
	const double u = t - s * 0.25, e = 0.19 * exp (-u * 5) * (1 - exp (-u * 400));
	double y = 0;
	for (int h = 1; h <= 9; h++) y += sin (kPi2 * f[s & 7] * h * t) / (h * (1 + 0.1 * h * h * (0.3 + u * 4)));
	return e * y;
}
// sample i of signal src (0 MAIN, 1 BD, 2 SD, 7 CH/OH, else the bass) at 120 BPM
static double at (int src, int64_t i)
{
	const double t = (double) i / 48000.0, b = fmod (t, 0.5), s = fmod (t + 0.5, 1.0), h = fmod (t, 0.125), o = fmod (t + 0.25, 0.5);
	double y = 0.0002 * noise (i * 7);
	if (src == 0 || src == 1) y += kick (b);
	if (src == 0 || src == 2) y += snare (s, i);
	if (src == 0 || src == 7) y += hat (h, i, 60) + hat (o, i, 11);
	if (src == 0 || (src > 2 && src != 7)) y += bass (t);
	return y;
}

// the view n frames of 33 ms on (from: 1 starts over)
extern "C" void spec_fake (sidecar_spectrum_view_t *v, int src, int peak, int n, int from)
{
	static specview::Analyser an;
	static specview::Trace tr;
	static float x[specview::kN], db[specview::kBands];
	static int64_t pos;
	if (from) tr.reset (), pos = 48000;
	while (n-- > 0)
	{
		pos += 1584;
		for (int i = 0; i < specview::kN; i++) x[i] = (float) at (src == SSP_MIX ? 0 : src, pos - specview::kN + i);
		an.run (x, db);
		tr.step (db, 0.033f, peak);
	}
	v->valid = 1, v->src = src, v->gen++;
	for (int b = 0; b < SSP_BANDS; b++) v->level[b] = (short) (tr.level[b] * 10 - 0.5f), v->peak[b] = (short) (tr.peak[b] * 10 - 0.5f);
}
