// pi/ui/touch_fingers.h - the touch screen's two fingers between the drivers' event handlers (the USB touch screen's
// interrupt, the DSI panel's poll; core 0) and the display's Update (core 0, LVGL): each finger's pointer word, its
// event and down counters, the DSI panel's pixel -> screen mapping, and what Update shows of the second finger (the
// XY page's keys while its pad drags, the SEQ page's pinch). No Circle here: sidecar_display.cpp uses it, and
// pi/engine/tests/test_touch_fingers.cpp runs the drivers' event sequences through it on the Mac.
#ifndef TOUCH_FINGERS_H
#define TOUCH_FINGERS_H

#include <stdint.h>
#include "dsi_rotate.h"

namespace tfing {

enum { EV_DOWN, EV_MOVE, EV_UP };	// the drivers' finger events

struct Finger				// written by the handlers, read by Update
{
	volatile uint32_t pointer;	// pressed << 31 | y << 16 | x (screen pixels)
	volatile uint32_t seq;		// bumped per event
	volatile uint32_t downs;	// bumped per down: a tap shorter than an update is still seen
};

inline bool down (const Finger *f) { return (f->pointer >> 31) != 0; }

inline void press (Finger *f, unsigned x, unsigned y, bool bNew)	// a down (bNew) or a move
{
	f->pointer = 1u << 31 | (uint32_t) (y & 0x7FFF) << 16 | (uint32_t) (x & 0x7FFF);
	if (bNew) f->downs = f->downs + 1;
	f->seq = f->seq + 1;
}

inline void lift (Finger *f)		// released where it was (the coordinates kept: a release at 0,0 would land elsewhere)
{
	f->pointer = f->pointer & 0x7FFF7FFF;
	f->seq = f->seq + 1;
}

// A driver's event for finger nID (0 the first, 1 the second, others dropped). Map (rx, ry, &x, &y) turns the driver's
// position into screen pixels (not called for a lift). The finger written, or 0: dropped.
template <class TMap>
inline Finger *event (Finger *f0, Finger *f1, int nEv, unsigned nID, unsigned rx, unsigned ry, TMap Map)
{
	if (nID > 1) return 0;
	Finger *f = nID ? f1 : f0;
	if (nEv == EV_UP) { lift (f); return f; }
	unsigned x, y;
	Map (rx, ry, &x, &y);
	press (f, x, y, nEv == EV_DOWN);
	return f;
}

// The touch device went away (unplugged, re-enumerated): no lift will come for a finger that was down
inline void removed (Finger *f0, Finger *f1)
{
	lift (f0);
	lift (f1);
}

// The screensaver: a finger resting (no events while it does not move) keeps the screen on
inline bool held (const Finger *f0, const Finger *f1)
{
	return down (f0) || down (f1);
}

// The DSI panel's touch: its pixels -> the screen's. Clamped to the panel, inverted (cmdline dsitouch_inv), a portrait
// panel turned back to the landscape frame (dsi_rotate.h) or scaled to the frame, the UI's place taken off, clamped to the UI
struct DsiGeom
{
	unsigned PW, PH;	// the panel's (or the firmware touch buffer's) size
	unsigned invert;	// 1 x, 2 y
	unsigned rot;		// 0, 90, 270
	unsigned SW, SH;	// the frame the touch covers
	unsigned offX, offY;	// the UI's top left in it
	unsigned W, H;		// the UI's size
};

inline void dsi_map (const DsiGeom &g, unsigned nx, unsigned ny, unsigned *px, unsigned *py)
{
	unsigned x = nx < g.PW ? nx : g.PW - 1, y = ny < g.PH ? ny : g.PH - 1;
	if (g.invert & 1) x = g.PW - 1 - x;
	if (g.invert & 2) y = g.PH - 1 - y;
	int sx, sy;
	if (g.rot)
	{
		unsigned fx, fy;
		dsirot::to_frame (g.rot, g.PW, g.PH, x, y, &fx, &fy);
		sx = (int) fx - (int) g.offX;
		sy = (int) fy - (int) g.offY;
	}
	else
	{
		sx = (int) (x * g.SW / g.PW) - (int) g.offX;
		sy = (int) (y * g.SH / g.PH) - (int) g.offY;
	}
	*px = sx < 0 ? 0 : sx >= (int) g.W ? g.W - 1 : (unsigned) sx;
	*py = sy < 0 ? 0 : sy >= (int) g.H ? g.H - 1 : (unsigned) sy;
}

// A finger's words read together: read again while an event came in between (the USB interrupt), so the down count
// and the pointer belong to one moment. pBetween: the tests' hook, an event arriving between the reads
struct Snap { uint32_t pointer, downs, seq; };
inline Snap take (const Finger *f, void (*pBetween) (void *) = 0, void *pCtx = 0)
{
	Snap s;
	for (unsigned nTry = 0; ; nTry++)
	{
		s.seq = f->seq;
		s.downs = f->downs;
		if (pBetween) pBetween (pCtx);
		s.pointer = f->pointer;
		if (f->seq == s.seq || nTry >= 3) return s;	// (events faster than four reads: the last read taken)
	}
}

// What Update hands sidecar_ui_touch2: the second finger down or up at x, y (screen pixels)
struct Ev { int down, x, y; };
enum { MAX_EV = 6 };

struct Second
{
	Finger f;
	uint32_t shownSeq, shownDowns;
	int shownDown, shownX, shownY;	// the last state handed on

	bool Pending (void) const { return f.seq != shownSeq; }

	// The events since the last call, into pEv (MAX_EV): their number. bXY: the XY page shows (its keys: a tap shorter
	// than one update shown pressed first); bSwallow: the screensaver's waking press (the XY page's keys get nothing)
	// On the XY page every down since the last call is shown, each released before the next (a fast double tap: two
	// taps), all at the last place known; off it (the SEQ page's pinch) only the state now, as before 0.6.1. The
	// screensaver's waking press is not swallowed for the pinch (it has no first finger then: nothing starts).
	unsigned Update (bool bXY, bool bSwallow, Ev *pEv, void (*pBetween) (void *) = 0, void *pCtx = 0)
	{
		if (!Pending ()) return 0;
		const Snap s = take (&f, pBetween, pCtx);
		shownSeq = s.seq;
		const int x = (int) (s.pointer & 0x7FFF), y = (int) ((s.pointer >> 16) & 0x7FFF);
		const bool bDown = (s.pointer >> 31) != 0;
		const uint32_t nNew = s.downs - shownDowns;
		shownDowns = s.downs;
		unsigned n = 0;
		if (!bXY) pEv[n++] = Ev {bDown, x, y};
		else if (bSwallow) pEv[n++] = Ev {0, x, y};
		else
		{
			if (nNew && shownDown) pEv[n++] = Ev {0, shownX, shownY};	// the press shown ended (where it was) before the new one
			uint32_t nTaps = bDown ? (nNew ? nNew - 1 : 0) : nNew;	// whole taps (down and up) in between
			if (nTaps > 2) nTaps = 2;
			for (uint32_t i = 0; i < nTaps; i++) pEv[n++] = Ev {1, x, y}, pEv[n++] = Ev {0, x, y};
			if (bDown || n == 0 || pEv[n - 1].down) pEv[n++] = Ev {bDown, x, y};	// now (a move too)
		}
		shownDown = pEv[n - 1].down, shownX = x, shownY = y;
		return n;
	}
	void Skip (void) { shownSeq = f.seq; shownDowns = f.downs; }	// the screen black: nothing of it shown later
};

}	// namespace tfing

#endif
