// pi/engine/tests/test_specview.cpp - the touchscreen's spectrum view: the analysis (specview.h: a sine in its band at its
// level at any frequency, two close tones, noise and its slopes), the fall and the peak trace against time, the engine's
// taps and rules (specview_pi.cpp: sources, a switch, a gap, silence, no Rytm audio, FREEZE, CLEAR, closed), the kept line
// (ui_spectrum.h). Prints the analysis's cost on this machine (make -C pi/engine/tests bench-specview: without sanitizers).
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <vector>

#include "check.h"
#include "pic_rate.h"
#include "scope_pi.h"
#include "specview.h"
#include "specview_pi.h"
#include "ui_spectrum.h"

extern "C" int core_snprintf (char *out, size_t n, const char *fmt, ...)	// core/fx/out.cpp's value names
{
	va_list ap;
	va_start (ap, fmt);
	int r = vsnprintf (out, n, fmt, ap);
	va_end (ap);
	return r;
}
static uint32_t g_ms = 100000;
static int g_track = 0;
namespace core {
uint32_t now_ms () { return g_ms; }
namespace ui { int remote_selected_track (uint32_t *) { return g_track; } }
}
namespace scope_pi {		// (scope_pi.cpp's, tested there)
int SourceOfTrack (int t) { static const int k[12] = {1, 2, 3, 3, 4, 5, 6, 6, 7, 7, 8, 8}; return k[t]; }
}

static const double kPi = 3.14159265358979323846;
static int band_of (double f) { return (int) floor (log (f / 20.0) / log (1000.0) * specview::kBands); }
static int argmax (const float *b) { int m = 0; for (int i = 1; i < specview::kBands; i++) if (b[i] > b[m]) m = i; return m; }
static double dbfs (double a) { return 20.0 * log10 (a); }

static void test_sines ()
{
	static specview::Analyser an;
	static float x[specview::kN];
	float db[specview::kBands];
	memset (x, 0, sizeof x);
	an.run (x, db);
	for (float v : db) CHECK (v == specview::kFloorDb);			// silence
	double worst = 0;
	int runs = 0;
	for (double f = 22.0; f < 19900.0; f *= 1.0137, runs++)		// ~470 frequencies: on a bin, between two, near an edge
		for (double lev : {0.0, -20.0, -60.0})
		{
			const double a = pow (10.0, lev / 20.0);
			for (int i = 0; i < specview::kN; i++) x[i] = (float) (a * sin (2 * kPi * f * i / 48000.0 + f));
			an.run (x, db);
			const int k = argmax (db), w = band_of (f);
			CHECK (k == w || (abs (k - w) == 1 && db[k] - db[w] < 0.05f));	// its own band (on an edge: the neighbour as high)
			const double err = fabs (db[w] - lev);
			if (err > worst) worst = err;
			CHECK (err < 0.5);					// calibration (asked: 1 dB)
			for (int b = 0; b < specview::kBands; b++)		// away from it: down
				if (specview::band_edge (b) > 2 * f + 60 || specview::band_edge (b + 1) < f / 2 - 30) CHECK (db[b] < lev - 45.0);
		}
	printf ("test_specview: %d sines, the worst level error %.2f dB\n", runs, worst);
	// two tones a third apart at 800 Hz and 1 kHz: two peaks, each its level, a dip between them
	for (int i = 0; i < specview::kN; i++) x[i] = (float) (0.5 * sin (2 * kPi * 800 * i / 48000.0) + 0.1 * sin (2 * kPi * 1000 * i / 48000.0 + 1));
	an.run (x, db);
	const int a = band_of (800), b = band_of (1000);
	CHECK (b - a == 2 && fabs (db[a] - dbfs (0.5)) < 1.0 && fabs (db[b] - dbfs (0.1)) < 1.0 && db[a + 1] < db[b] - 6.0);
	// a kick's 50 Hz and a bass's 82 Hz (three bins apart): both there at their level
	for (int i = 0; i < specview::kN; i++) x[i] = (float) (0.5 * sin (2 * kPi * 50 * i / 48000.0) + 0.25 * sin (2 * kPi * 82.4 * i / 48000.0 + 1));
	an.run (x, db);
	CHECK (fabs (db[band_of (50)] - dbfs (0.5)) < 1.0 && fabs (db[band_of (82.4)] - dbfs (0.25)) < 1.0);
	// the FFT's size is a parameter: 2048 and 8192 points say the same level
	static specview::AnalyserOf<2048> a2;
	static specview::AnalyserOf<8192> a8;
	static float y[8192];
	for (int i = 0; i < 8192; i++) y[i] = (float) (0.1 * sin (2 * kPi * 1234.5 * i / 48000.0));
	a2.run (y, db);
	CHECK (argmax (db) == band_of (1234.5) && fabs (db[band_of (1234.5)] + 20.0) < 1.0);
	a8.run (y, db);
	CHECK (argmax (db) == band_of (1234.5) && fabs (db[band_of (1234.5)] + 20.0) < 1.0);
}

// Noise falling s dB per octave (white noise through a fractional integrator), tilted back by the view's slope of s (the
// drawing's: +s x log2 (f / 1 kHz) at the band's middle): as level as white noise under slope 0. White noise itself climbs a
// little towards the highs: the highest of a band's bins, one or two of them at 150 Hz, ~90 at 10 kHz.
static void test_noise ()
{
	static specview::Analyser an;
	static const double slopes[] = {0.0, 3.0, 4.5, 6.0};
	const int wins = 24, taps = 1024, len = wins * specview::kN;
	std::vector<float> white (len + taps), y (len), h (taps);
	uint32_t seed = 1;
	for (float &v : white) seed = seed * 1664525u + 1013904223u, v = (float) ((double) (int32_t) seed / 2147483648.0 * 0.1);
	double tilt[4];
	for (int s = 0; s < 4; s++)
	{
		h[0] = 1.0f;
		for (int k = 1; k < taps; k++) h[k] = (float) (h[k - 1] * (k - 1 + slopes[s] / 6.0206) / k);
		for (int i = 0; i < len; i++)
		{
			const float *w = &white[i + taps];
			float v = 0;
			for (int k = 0; k < taps; k++) v += h[k] * w[-k];
			y[i] = v;
		}
		double mean[specview::kBands] = {}, sx = 0, sy = 0, sxx = 0, sxy = 0;
		float db[specview::kBands];
		for (int w = 0; w < wins; w++)
		{
			an.run (&y[w * specview::kN], db);
			for (int b = 0; b < specview::kBands; b++) mean[b] += db[b] / wins;
		}
		int m = 0;
		for (int b = band_of (300); b <= band_of (10000); b++, m++)
		{
			const double oct = log2 (sqrt (specview::band_edge (b) * specview::band_edge (b + 1)) / 1000.0), v = mean[b] + slopes[s] * oct;
			sx += oct, sy += v, sxx += oct * oct, sxy += oct * v;
		}
		tilt[s] = (m * sxy - sx * sy) / (m * sxx - sx * sx);
	}
	printf ("test_specview: noise of 0 / 3 / 4.5 / 6 dB an octave under its slope: %+.2f %+.2f %+.2f %+.2f dB an octave left\n", tilt[0], tilt[1], tilt[2], tilt[3]);
	CHECK (tilt[0] > 0.3 && tilt[0] < 2.0);
	for (int s = 1; s < 4; s++) CHECK (fabs (tilt[s] - tilt[0]) < 0.45);
}

static void test_trace ()
{
	float on[specview::kBands], low[specview::kBands];
	for (int b = 0; b < specview::kBands; b++) on[b] = -10.0f, low[b] = -50.0f;
	// up at once; the same picture after half a second at 15, 30, 60 and an uneven rate
	float ref_l = 0, ref_p = 0;
	const int steps[4] = {66, 33, 16, 0};
	for (int r = 0; r < 4; r++)
	{
		specview::Trace t;
		CHECK (t.step (on, 0.033f, specview::kPeakDecay) && t.level[7] == -10.0f && t.peak[7] == -10.0f);
		int ms = 0, i = 0;
		while (ms < 500)
		{
			int d = steps[r] ? steps[r] : 5 + (i++ * 37) % 90;
			if (ms + d > 500) d = 500 - ms;
			ms += d;
			t.step (low, d * 0.001f, specview::kPeakDecay);
		}
		if (!r) ref_l = t.level[7], ref_p = t.peak[7];
		CHECK (fabsf (t.level[7] - ref_l) < 0.05f && fabsf (t.peak[7] - ref_p) < 0.05f);
	}
	CHECK (fabsf (ref_l - (-50.0f + 40.0f * expf (-0.5f / specview::kFallS))) < 0.1f);
	CHECK (fabsf (ref_p - -14.0f) < 0.05f);				// 8 dB a second
	specview::Trace t;
	t.step (on, 0.033f, specview::kPeakHold);
	for (int i = 0; i < 300; i++) t.step (low, 0.033f, specview::kPeakHold);
	CHECK (t.peak[3] == -10.0f && t.level[3] == -50.0f);			// HOLD: ten seconds later
	CHECK (!t.step (low, 0.033f, specview::kPeakHold));			// arrived: nothing moves, nothing to draw
	t.clear ();
	CHECK (t.peak[3] == -50.0f);
	t.step (on, 0.033f, specview::kPeakOff);
	t.step (low, 0.033f, specview::kPeakOff);
	CHECK (t.peak[3] == t.level[3]);					// OFF keeps none
	for (int i = 0; i < 200; i++) t.step (0, 0.033f, specview::kPeakDecay);	// silence: the levels to the floor
	CHECK (t.level[3] == specview::kFloorDb);
	for (int i = 0; i < 400; i++) t.step (0, 0.033f, specview::kPeakDecay);
	CHECK (t.peak[3] == specview::kFloorDb && !t.step (0, 0.033f, specview::kPeakDecay));
}

// ---- the engine's side: the USB stream stood in for
static uint32_t g_t;			// frames
static double g_f[12], g_a[12];		// what each IN channel plays
static double g_mixf = 3000, g_mixa = 0.25;
static bool g_bIn = true, g_bOut = true;
static unsigned g_nCopied;
static void stream (int ms, int gap_every = 0)
{
	static int blk;
	for (int n = ms * 48 / 7; n > 0; n--, blk++)
	{
		const bool gap = gap_every && blk % gap_every == 0;
		if (gap) g_t += 7 * 5;					// five blocks that never came
		if (g_bIn && specview_pi::On ())
		{
			int a, b;
			int32_t x[7][2];
			const bool want = specview_pi::InChannels (&a, &b);
			for (int i = 0; want && i < 7; i++)
				x[i][0] = (int32_t) (g_a[a] * 2147483000.0 * sin (2 * kPi * g_f[a] * (g_t + i) / 48000.0)),
				x[i][1] = (int32_t) (g_a[b] * 2147483000.0 * sin (2 * kPi * g_f[b] * (g_t + i) / 48000.0));
			specview_pi::FromIn (want ? x : 0, 7, gap);
			g_nCopied += want ? 7 : 0;
		}
		if (g_bOut && specview_pi::On ())
		{
			int32_t o[7][12] = {};
			for (int i = 0; i < 7; i++) o[i][0] = o[i][1] = (int32_t) (g_mixa * 2147483000.0 * sin (2 * kPi * g_mixf * (g_t + i) / 48000.0));
			specview_pi::FromOut (o, 7);
		}
		g_t += 7;
	}
}
static sidecar_spectrum_view_t o;
static sidecar_spectrum_set_t set = {1, 0, SSP_BARS, SSP_DECAY, 0};
static bool g_bFrozen;
static unsigned g_nClears;
static void play (int ms, int gap_every = 0)		// the view at 30 a second
{
	for (; ms > 0; ms -= 33) { stream (33, gap_every); g_ms += 33; specview_pi::Fill (&o, &set, g_bFrozen, g_nClears); }
}
static int top () { int m = 0; for (int i = 1; i < SSP_BANDS; i++) if (o.level[i] > o.level[m]) m = i; return m; }

static void test_engine ()
{
	for (int c = 0; c < 12; c++) g_f[c] = 200.0 + 400.0 * c, g_a[c] = 0.1;
	g_f[0] = g_f[1] = 1000, g_a[0] = g_a[1] = 0.5;
	// closed: no copy, no analysis, whatever plays
	stream (500);
	CHECK (!specview_pi::On () && g_nCopied == 0 && specview_pi::Runs () == 0);
	// MAIN: L + R halved; valid; the level
	play (400);
	CHECK (specview_pi::On () && o.valid && o.src == 0 && top () == band_of (1000) && abs (o.level[top ()] - -60) <= 10);
	// each source's channel; TRACK follows the Rytm, OH on its pair's stem
	for (int s = 1; s <= 10; s++)
	{
		set.src = s;
		play (400);
		CHECK (o.src == s && top () == band_of (g_f[s + 1]) && abs (o.level[top ()] - -200) <= 10);
	}
	set.src = -1, g_track = 9;
	play (400);
	CHECK (o.src == 7 && top () == band_of (g_f[8]));
	g_track = 1;
	play (400);
	CHECK (o.src == 2 && top () == band_of (g_f[3]));
	// a switch: at once empty, no trace of the last signal, its peaks gone
	set.src = 0, set.peak = SSP_HOLD;
	play (400);
	CHECK (o.peak[band_of (1000)] > -80);
	unsigned gen = o.gen;
	set.src = 10;
	g_ms += 33, specview_pi::Fill (&o, &set, false, g_nClears);
	CHECK (o.gen != gen && o.valid && o.level[top ()] == SSP_NONE && o.peak[band_of (1000)] == SSP_NONE);
	play (400);
	CHECK (o.peak[band_of (1000)] < -600);
	// a gap in the stream: no window spans it, so the picture stays clean
	set.src = 0, g_a[0] = g_a[1] = 0.5;
	play (300);
	short clean = o.peak[band_of (100)];
	unsigned runs = specview_pi::Runs ();
	play (2000, 1300);							// one every ~190 ms
	CHECK (specview_pi::Runs () > runs + 15 && specview_pi::Runs () < runs + 55);	// (it waited for whole windows)
	CHECK (o.peak[band_of (100)] <= clean + 5 && abs (o.level[band_of (1000)] - -60) <= 10);
	runs = specview_pi::Runs ();
	play (1500, 100);							// never a whole window: the last picture stands
	CHECK (specview_pi::Runs () <= runs + 3 && o.valid && abs (o.level[band_of (1000)] - -60) <= 10);
	play (300);
	// FREEZE: the levels, the peaks and the signal stand; CLEAR works on the frozen picture; on again it goes on
	g_a[0] = g_a[1] = 0.0;
	set.peak = SSP_DECAY;
	play (100);
	g_bFrozen = true;
	const sidecar_spectrum_view_t f = o;
	set.src = 4;
	play (3000);
	CHECK (!memcmp (&f, &o, sizeof f) && f.peak[band_of (1000)] > f.level[band_of (1000)] + 20);
	g_nClears++;
	play (33);
	CHECK (!memcmp (f.level, o.level, sizeof f.level) && !memcmp (o.peak, o.level, sizeof o.peak) && o.gen != f.gen);
	set.src = 0, g_bFrozen = false;
	short before = o.level[band_of (1000)];
	play (33);
	CHECK (o.level[band_of (1000)] < before && o.level[band_of (1000)] > before - 200);	// (not three seconds of fall at once)
	// silence: the floor, still valid, then nothing moves: the generation stands
	play (16000);
	CHECK (o.valid && o.level[top ()] == SSP_NONE);
	gen = o.gen;
	play (500);
	CHECK (o.gen == gen);
	// frozen, left, back, then on: the taps come back
	g_a[0] = g_a[1] = 0.5;
	g_bFrozen = true;
	specview_pi::Leave ();
	play (200);
	g_bFrozen = false;
	play (400);
	CHECK (o.valid && o.src == 0 && abs (o.level[band_of (1000)] - -60) <= 10);
	// no audio from the Rytm: the Sidecar's own mix, by its own number; the Rytm back: MAIN again
	g_bIn = false;
	play (400);
	CHECK (o.src == 0);
	play (600);
	CHECK (o.valid && o.src == SSP_MIX && top () == band_of (3000) && abs (o.level[top ()] - -120) <= 10);
	g_bIn = true;
	play (400);
	CHECK (o.valid && o.src == 0 && top () == band_of (1000));
	g_bIn = g_bOut = false;						// nothing at all
	play (1500);
	CHECK (!o.valid);
	g_bIn = g_bOut = true;
	specview_pi::Leave ();
	const unsigned copied = g_nCopied;
	runs = specview_pi::Runs ();
	stream (1000);
	CHECK (!specview_pi::On () && g_nCopied == copied && specview_pi::Runs () == runs);
}

// the pictures a second against what one costs: a run of the loop with a cost, the view drawing at the rate it is told
static unsigned g_nChanges;
static void run_rate (PicRate &r, uint32_t &now, int sec, unsigned cost, bool late = false)
{
	const uint32_t end = now + sec * 1000000u;
	uint32_t next = now;
	unsigned owed = 0;
	for (; (int32_t) (end - now) > 0; now += 1000)
	{
		if ((int32_t) (now - next) >= 0)
		{
			next += r.every ();
			r.spent (cost / 4), r.picture ();		// the analysis
			owed += cost - cost / 4;			// the drawing, at the next update; late: two pictures' at once
			if (!late || owed > cost) r.spent (owed), owed = 0;
		}
		if (r.tick (now)) g_nChanges++;
	}
}
static void test_rate ()
{
	PicRate r;
	uint32_t now = 0xFFFFFFFFu - 1500000u;				// (the clock wraps on the way)
	r.start (now);
	run_rate (r, now, 60, 6000);
	CHECK (r.rate () == 30 && g_nChanges == 0 && r.pass () > 5500 && r.pass () < 6500);
	run_rate (r, now, 1, 30000);					// one long second (a page's full redraw): no change
	run_rate (r, now, 5, 6000);
	CHECK (r.rate () == 30 && g_nChanges == 0);
	run_rate (r, now, 4, 15000, true);				// it stays long, its drawing now and then an update late
	CHECK (r.rate () == 15 && r.every () == 66000 && g_nChanges == 1 && r.pass () > 13500 && r.pass () < 16500);
	run_rate (r, now, 120, 15000);					// (as long a picture at 15 a second: no way back)
	run_rate (r, now, 120, 10000);					// a little shorter is not clearly short
	CHECK (r.rate () == 15 && g_nChanges == 1);
	for (int i = 0; i < 10; i++) run_rate (r, now, 8, 5000), run_rate (r, now, 2, 14000);	// short for a while only, again and again
	CHECK (r.rate () == 15 && g_nChanges == 1);
	run_rate (r, now, 13, 5000);
	CHECK (r.rate () == 30 && g_nChanges == 2);
	run_rate (r, now, 60, 10000);					// between the two limits: stays
	CHECK (r.rate () == 30 && g_nChanges == 2);
	run_rate (r, now, 4, 14000);
	CHECK (r.rate () == 15);
	r.start (now);							// left and opened again: the rate it had
	CHECK (r.rate () == 15);
}

static void test_kept ()
{
	char t[64];
	int n = 0;
	for (int on = 0; on < 2; on++) for (int src = -1; src <= 10; src++) for (int d = 0; d < 2; d++) for (int p = 0; p < 3; p++) for (int sl = 0; sl < 4; sl++, n++)
	{
		const sidecar_spectrum_set_t s = {on, src, d, p, sl};
		ui_spectrum::to_text (&s, t, sizeof t);
		char file[160];
		snprintf (file, sizeof file, "uistyle=oled\n%sres=800x480\n", t);
		const sidecar_spectrum_set_t r = ui_spectrum::from_text (file);
		CHECK (!memcmp (&r, &s, sizeof r));
	}
	const sidecar_spectrum_set_t s = {1, 0, SSP_LINE, SSP_HOLD, 2}, def = {0, 0, 0, 0, 0};
	ui_spectrum::to_text (&s, t, sizeof t);
	CHECK (!strcmp (t, "uispectrum=spectrum,main,line,hold,4.5\n"));
	ui_spectrum::to_text (&def, t, sizeof t);
	CHECK (t[0] == 0);
	for (const char *bad : {"", "uispectrum=", "uispectrum=?,?,?,?,?,?", "xuispectrum=spectrum,t3", "uispectrum=scop"})
	{
		const sidecar_spectrum_set_t r = ui_spectrum::from_text (bad);
		CHECK (!memcmp (&r, &def, sizeof r));
	}
	const sidecar_spectrum_set_t half = ui_spectrum::from_text ("uispectrum=spectrum,t8,new\r\nx=1");
	CHECK (half.on == 1 && half.src == 8 && half.display == 0 && half.peak == 0);
}

static void bench ()
{
	static specview::Analyser an;
	static specview::Trace tr;
	static float x[specview::kN];
	float db[specview::kBands];
	for (int i = 0; i < specview::kN; i++) x[i] = (float) sin (i * 0.37) * 0.3f + (float) sin (i * i * 0.001) * 0.1f;
	const int n = 2000;
	timespec t0, t1;
	clock_gettime (CLOCK_MONOTONIC, &t0);
	float sum = 0;
	for (int k = 0; k < n; k++) { x[k] += 1e-6f; an.run (x, db); tr.step (db, 0.033f, 0); sum += tr.level[k & 63]; }
	clock_gettime (CLOCK_MONOTONIC, &t1);
	const double us = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e3 / n;
	printf ("test_specview: one analysis (%d-point FFT, %d bands, the trace) %.1f us here; Pi 4 est. (x4.4) %.0f us, %.2f %% of core 0 at 30 a second (%d)\n",
		specview::kN, specview::kBands, us, us * 4.4, us * 4.4 * 30 / 1e4, sum > 0);
}

int main ()
{
	test_sines ();
	test_noise ();
	test_trace ();
	test_engine ();
	test_rate ();
	test_kept ();
	bench ();
	printf ("test_specview: OK\n");
	return 0;
}
