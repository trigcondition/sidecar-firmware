// pi/engine/pic_rate.h - how often the spectrum view draws: 30 pictures a second, 15 while one costs core 0 too much. By the
// time measured on this unit (the analysis, the drawing and the flush to the screen, which waits for its DMA), not by the
// board. Portable, header only (tests/test_specview.cpp).
#ifndef _pic_rate_h
#define _pic_rate_h

#include <stdint.h>

class PicRate
{
public:
	static const unsigned kFastUs = 33000, kSlowUs = 66000;
	static const unsigned kLongUs = 12000;		// a picture dearer than this (over a third of core 0 at 30 a second) is long
	static const unsigned kShortUs = 8000;		// one cheaper than this is clearly short; between the two nothing changes
	static const unsigned kDrop = 2, kReturn = 10;	// seconds in a row before the rate falls, before it rises again

	void start (uint32_t now) { m_At = now, m_nSpent = m_nPics = m_nRun = 0; }	// the view opens: the rate it had stays
	unsigned every () const { return m_bSlow ? kSlowUs : kFastUs; }
	unsigned rate () const { return m_bSlow ? 15 : 30; }
	unsigned pass () const { return m_nPass; }	// a picture's time, us, the mean over the last second
	void spent (unsigned us) { m_nSpent += us; }	// analysing, or a display update
	void picture () { m_nPics++; }
	// call often (now: us, wraps); true: the rate just changed. The mean of a second, as a drawing may come one update late
	bool tick (uint32_t now)
	{
		if (now - m_At < 1000000u) return false;
		m_At = now;
		if (!m_nPics) return false;
		m_nPass = m_nSpent / m_nPics;
		m_nSpent = m_nPics = 0;
		const bool want = m_bSlow ? m_nPass < kShortUs : m_nPass > kLongUs;
		m_nRun = want ? m_nRun + 1 : 0;
		if (m_nRun < (m_bSlow ? kReturn : kDrop)) return false;
		m_bSlow = !m_bSlow, m_nRun = 0;
		return true;
	}

private:
	uint32_t m_At = 0;
	unsigned m_nSpent = 0, m_nPics = 0, m_nPass = 0, m_nRun = 0;
	bool m_bSlow = false;
};

#endif
