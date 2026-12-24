// test_log_repeat.cpp - pi/ui/log_repeat.h on the Mac: a flood of one LVGL warning logged once and counted, the count said
// before the next different line, after the window, and when the flood simply stops (Due + Flush).
#include "../../ui/log_repeat.h"
#include "check.h"
#include <cstring>

int main (void)
{
	CLogRepeat r;
	char s[96];
	const char *w = "[Warn]\t(12.345, +2)\t lv_obj_get_display: No screen found lv_obj_tree.c:323";
	CHECK (r.Take (w, 1000, s, sizeof s) && s[0] == 0);		// the first: logged
	for (int i = 1; i < 270; i++) CHECK (!r.Take (w, 1000 + i, s, sizeof s) && s[0] == 0);	// 269 more: counted
	CHECK (r.Repeats () == 269 && !r.Due (5000) && r.Due (11000));
	CHECK (r.Take ("[Warn] something else", 2000, s, sizeof s));	// a different line: the count first
	CHECK (strcmp (s, "(the line above 269 more times in 269 ms)") == 0);
	CHECK (r.Repeats () == 0);
	// the same line past the window: logged again, the run's count before it
	CHECK (r.Take (w, 3000, s, sizeof s) && s[0] == 0);
	CHECK (!r.Take (w, 3001, s, sizeof s));
	CHECK (r.Take (w, 3000 + CLogRepeat::kWindowMs, s, sizeof s));
	CHECK (strcmp (s, "(the line above 1 more times in 1 ms)") == 0);
	// a flood that stops: Due once the window has passed, Flush says it and starts over
	for (int i = 1; i <= 5; i++) CHECK (!r.Take (w, 13000 + i, s, sizeof s));
	CHECK (!r.Due (13005) && r.Due (23000));
	r.Flush (s, sizeof s);
	CHECK (strcmp (s, "(the line above 5 more times in 5 ms)") == 0 && !r.Due (99999));
	CHECK (r.Take (w, 23001, s, sizeof s) && s[0] == 0);		// after a Flush the line is new again
	// no repeats: Flush says nothing; a tiny buffer is cut, terminated
	CLogRepeat q;
	q.Flush (s, sizeof s);
	CHECK (s[0] == 0);
	CHECK (q.Take ("a", 0, s, sizeof s) && !q.Take ("a", 1, s, sizeof s));
	char t[8];
	q.Flush (t, sizeof t);
	CHECK (strcmp (t, "(the li") == 0);
	// a long line: compared on its first kText - 1 characters
	char a[300], b[300];
	memset (a, 'x', sizeof a - 1), a[sizeof a - 1] = 0;
	memcpy (b, a, sizeof b), b[250] = 'y';
	CLogRepeat l;
	CHECK (l.Take (a, 0, s, sizeof s) && !l.Take (b, 1, s, sizeof s));
	printf ("test_log_repeat: OK\n");
	return 0;
}
