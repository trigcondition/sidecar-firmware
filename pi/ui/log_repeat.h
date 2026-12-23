// pi/ui/log_repeat.h - LVGL's log lines without the flood (rc2 tester report, 2026-12-16): one warning repeated hundreds
// of times ("lv_obj_get_display: No screen found" x270 during a heavy Rytm lag) filled the serial port and the log ring
// (pushing out the lines around it) and said no more than the first did. The same text again within kWindowMs is only
// counted; the count is said once, before the next different line or after the window: "(the line above N more times in
// M ms)". Portable, header-only (no stdio: the kernel links no snprintf): pi/engine/tests/test_log_repeat.cpp.
#pragma once
#include <stdint.h>
#include <string.h>

class CLogRepeat
{
public:
	static const unsigned kText = 120;		// compared up to this many characters
	static const uint32_t kWindowMs = 10000;

	// A line at time nMs: true when it is to be logged. pSummary (cap bytes) gets the count line of the run that ended
	// (empty when there is none): log it first.
	bool Take (const char *pText, uint32_t nMs, char *pSummary, unsigned nCap)
	{
		if (nCap) pSummary[0] = 0;
		const bool bSame = m_bHave && strncmp (pText, m_Text, kText - 1) == 0;
		if (bSame && nMs - m_nFirstMs < kWindowMs)
		{
			m_nRepeats++;
			m_nLastMs = nMs;
			return false;
		}
		Flush (pSummary, nCap);
		strncpy (m_Text, pText, sizeof m_Text - 1);
		m_Text[sizeof m_Text - 1] = 0;
		m_bHave = true;
		m_nFirstMs = m_nLastMs = nMs;
		return true;
	}

	// The count of the run so far (when there are repeats), and a new run from the next line: for the periodic stats
	void Flush (char *pSummary, unsigned nCap)
	{
		if (nCap) pSummary[0] = 0;
		if (m_nRepeats && nCap)
		{
			unsigned n = 0;
			Put (pSummary, nCap, &n, "(the line above ");
			PutDec (pSummary, nCap, &n, m_nRepeats);
			Put (pSummary, nCap, &n, " more times in ");
			PutDec (pSummary, nCap, &n, m_nLastMs - m_nFirstMs);
			Put (pSummary, nCap, &n, " ms)");
		}
		m_nRepeats = 0;
		m_bHave = false;
	}

	unsigned Repeats (void) const	{ return m_nRepeats; }
	// a run with repeats whose window has passed: its count is due (the caller's periodic check, then Flush), so a flood
	// that simply stops is still counted
	bool Due (uint32_t nMs) const	{ return m_nRepeats && nMs - m_nFirstMs >= kWindowMs; }

private:
	static void Put (char *p, unsigned nCap, unsigned *pN, const char *s)
	{
		while (*s && *pN + 1 < nCap) p[(*pN)++] = *s++;
		p[*pN] = 0;
	}
	static void PutDec (char *p, unsigned nCap, unsigned *pN, uint32_t v)
	{
		char d[11];
		int k = 0;
		do d[k++] = (char) ('0' + v % 10), v /= 10; while (v);
		char s[12];
		int i = 0;
		while (k) s[i++] = d[--k];
		s[i] = 0;
		Put (p, nCap, pN, s);
	}

	char m_Text[kText] = {0};
	bool m_bHave = false;
	unsigned m_nRepeats = 0;
	uint32_t m_nFirstMs = 0, m_nLastMs = 0;
};
