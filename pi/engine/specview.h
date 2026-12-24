// pi/engine/specview.h - the touchscreen's spectrum view (pi/ui/sidecar_spectrum.h): 64 log-spaced bands, 20 Hz .. 20 kHz,
// in dBFS, their fall and their peak trace, and the tap that brings one source's samples from the audio side. Portable,
// header only, no allocation (tests/test_specview.cpp, with a benchmark). The FFT and the ring are spectrum.h's; the web's
// "spectrum" topic keeps its own analyser (40 bands, each the sum of its power) and does not change with this one.
//
// A band's value is the highest point of the spectrum inside it (not the sum of its power), so a sine reads its own level
// whatever its frequency: the spectrum between the bins is a parabola through three bins in dB, which takes away the
// window's 1.4 dB between two bins and gives the bands below ~100 Hz, narrower than a bin, a curve instead of steps.
// The highest bin a band, the calibration on a sine, the slope and the ballistics in dB are ideas from tadmn/spectrum
// (MIT, Tad Nicol); no code of it is here.
#ifndef _specview_h
#define _specview_h

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "spectrum.h"

namespace specview {

static const int kN = 4096;		// the FFT: 11.7 Hz bins at 48 kHz, 85 ms of audio
static const int kBands = 64;		// band b: 20 Hz x 1000^(b / 64) .. x 1000^((b + 1) / 64), a bar's place on the axis
constexpr float kFloorDb = -120.0f;	// nothing there (the display ends at -72)
constexpr float kFallS = 0.3f;		// a band rises at once and falls to a lower level with this time constant
constexpr float kDecayDbS = 8.0f;	// PEAK TRACE, DECAY: dB a second
enum PeakMode { kPeakDecay = 0, kPeakHold = 1, kPeakOff = 2 };

inline double band_edge (int b) { return (double) spectrum::kLoHz * pow ((double) spectrum::kHiHz / spectrum::kLoHz, (double) b / kBands); }

// N samples -> kBands levels in dBFS (a full-scale sine: 0)
template <int N> class AnalyserOf
{
public:
	AnalyserOf ()
	{
		for (int b = 0; b <= kBands; b++) m_Edge[b] = (float) (band_edge (b) / (spectrum::kRate / N));
	}
	void run (const float *x, float *db)
	{
		m_Fft.power (x, m_Pow);
		for (int b = 0; b < kBands; b++)
		{
			const float lo = m_Edge[b], hi = m_Edge[b + 1];
			const int k0 = (int) ceilf (lo), k1 = (int) floorf (hi), n0 = (int) (lo + 0.5f), n1 = (int) (hi + 0.5f);
			float v = fmaxf (fmaxf (at (lo), at (hi)), top (n0, lo, hi));	// the edges, a peak by an edge
			if (n1 != n0) v = fmaxf (v, top (n1, lo, hi));
			if (k1 >= k0)						// the highest bin inside
			{
				int m = k0;
				for (int k = k0 + 1; k <= k1; k++) if (m_Pow[k] > m_Pow[m]) m = k;
				v = fmaxf (v, fmaxf (bin (m), top (m, lo, hi)));
			}
			db[b] = v < kFloorDb ? kFloorDb : v;
		}
	}

private:
	float bin (int k) const
	{
		const float p = m_Pow[k] * spectrum::Fft<N>::kNorm;
		return p > 1e-12f ? 10.0f * log10f (p) : kFloorDb;
	}
	bool peak (int k) const { return k >= 1 && k < N / 2 && m_Pow[k] >= m_Pow[k - 1] && m_Pow[k] >= m_Pow[k + 1]; }
	// the parabola through bin k and its neighbours (dB): value and its s, q for v + d (s + q d), d bins from k
	float curve (int k, float *s, float *q) const
	{
		const float a = bin (k - 1), b = bin (k), c = bin (k + 1);
		*s = 0.5f * (c - a), *q = 0.5f * (a + c) - b;
		return b;
	}
	// between the bins, at x: a peak's parabola next to a peak, else a straight line (dB). (A parabola on a flank, with the
	// window's zero two bins from a sine among its points, would shoot past the sine's level)
	float at (float x) const
	{
		int k = (int) x;
		if (k > N / 2 - 1) k = N / 2 - 1;
		const float d = x - (float) k;
		float s, q;
		if (peak (k)) { const float v = curve (k, &s, &q); return v + d * (s + q * d); }
		if (peak (k + 1)) { const float v = curve (k + 1, &s, &q); return v + (d - 1.0f) * (s + q * (d - 1.0f)); }
		const float a = bin (k);
		return a + d * (bin (k + 1) - a);
	}
	// the top of the peak at bin k when it lies inside lo..hi
	float top (int k, float lo, float hi) const
	{
		if (!peak (k)) return kFloorDb;
		float s, q;
		const float v = curve (k, &s, &q);
		if (q >= 0.0f) return kFloorDb;
		const float t = -0.5f * s / q;
		return (float) k + t >= lo && (float) k + t <= hi ? v + t * (s + q * t) : kFloorDb;
	}
	spectrum::Fft<N> m_Fft;
	float m_Pow[N / 2 + 1];
	float m_Edge[kBands + 1];				// the bands' edges, in bins
};
typedef AnalyserOf<kN> Analyser;

// What the view shows: the bands' levels and the peak trace over them, moved on by the time that passed, so the picture is
// the same at any rate of calls.
struct Trace
{
	float level[kBands], peak[kBands];
	Trace () { reset (); }
	void reset () { for (int b = 0; b < kBands; b++) level[b] = peak[b] = kFloorDb; }
	void clear () { memcpy (peak, level, sizeof peak); }	// CLEAR PEAKS: down to the levels
	// dt seconds later the analysis says db (null: silence). false: nothing moved
	bool step (const float *db, float dt, int mode)
	{
		const float k = dt > 0.0f ? expf (-dt / kFallS) : 1.0f, fall = dt > 0.0f ? kDecayDbS * dt : 0.0f;
		bool moved = false;
		for (int b = 0; b < kBands; b++)
		{
			const float x = db ? db[b] : kFloorDb;
			float l = x >= level[b] ? x : x + (level[b] - x) * k;
			if (l - x < 0.05f) l = x;		// arrived (a picture that stands still is not drawn again)
			float p = mode == kPeakHold ? peak[b] : mode == kPeakDecay ? peak[b] - fall : l;
			if (p < l) p = l;
			if (l != level[b] || p != peak[b]) moved = true;
			level[b] = l, peak[b] = p;
		}
		return moved;
	}
};

// The way from the audio side: the samples of one source, and where its unbroken run starts (a source switch, a gap in the
// Rytm's stream), so a window never spans a jump. One writer at a time, one reader, nothing waits.
class Feed
{
public:
	void write (const float *p, unsigned n) { m_Tap.write (p, n); }
	void restart () { __atomic_store_n (&m_nStart, m_Tap.written (), __ATOMIC_RELEASE); }	// the writer's side, or while it is off
	uint32_t written () const { return m_Tap.written (); }
	// the newest kN samples; false: the run is still shorter than that
	bool window (float *x) const
	{
		const uint32_t start = __atomic_load_n (&m_nStart, __ATOMIC_ACQUIRE);
		const uint32_t w = m_Tap.read (x, kN);
		return w - start >= (uint32_t) kN && __atomic_load_n (&m_nStart, __ATOMIC_ACQUIRE) == start;
	}

private:
	spectrum::TapOf<2 * kN> m_Tap;
	uint32_t m_nStart = 0;
};

}	// namespace specview

#endif
