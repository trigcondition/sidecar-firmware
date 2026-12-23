// test_touch_fingers.cpp - pi/ui/touch_fingers.h on the Mac: the touch drivers' event sequences for two fingers (ids 0
// and 1) through the handlers' path (tfing::event) and what the display's Update then hands sidecar_ui_touch2
// (tfing::Second::Update): a short tap replayed on the XY page only, the release at the down's coordinates, the
// screensaver's waking press, the DSI panel's rotation for both fingers, the device removed with a finger down, an event
// between Update's reads, a fast double tap, and the screensaver kept off while a finger rests.
#include "../../ui/touch_fingers.h"
#include "check.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace tfing;

struct Pair { Finger f0; Second s; };

static void Ident (unsigned rx, unsigned ry, unsigned *x, unsigned *y) { *x = rx; *y = ry; }

static void Ev1 (Pair *p, int nEv, unsigned nID, unsigned x = 0, unsigned y = 0)
{
	event (&p->f0, &p->s.f, nEv, nID, x, y, Ident);
}

static std::vector<Ev> Upd (Pair *p, bool bXY, bool bSwallow = false, void (*pBetween) (void *) = 0, void *pCtx = 0)
{
	Ev e[MAX_EV];
	memset (e, 0x55, sizeof e);
	unsigned n = p->s.Update (bXY, bSwallow, e, pBetween, pCtx);
	CHECK (n <= MAX_EV);
	return std::vector<Ev> (e, e + n);
}

static bool Is (const std::vector<Ev> &v, std::initializer_list<Ev> w)
{
	if (v.size () != w.size ()) return false;
	size_t i = 0;
	for (const Ev &e : w)
	{
		if (v[i].down != e.down || v[i].x != e.x || v[i].y != e.y) return false;
		i++;
	}
	return true;
}

static void Show (const char *pWhat, const std::vector<Ev> &v)
{
	fprintf (stderr, "  %s:", pWhat);
	for (const Ev &e : v) fprintf (stderr, " (%d %d,%d)", e.down, e.x, e.y);
	fprintf (stderr, "\n");
}
#define EXPECT_EVS(v, ...) do { auto _v = (v); if (!Is (_v, __VA_ARGS__)) { Show (#v, _v); CHECK (Is (_v, __VA_ARGS__)); } } while (0)

// review M1 (a): a second-finger tap between two Updates on the XY page: pressed, then released, both at the down's place
static void short_tap_xy (void)
{
	Pair p = {};
	Ev1 (&p, EV_DOWN, 1, 300, 120);
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, true), {{1, 300, 120}, {0, 300, 120}});
	EXPECT_EVS (Upd (&p, true), {});				// nothing new: nothing handed on
	// a press, a move, a lift over three Updates: the lift where the finger last was, not 0,0
	Ev1 (&p, EV_DOWN, 1, 10, 20);
	EXPECT_EVS (Upd (&p, true), {{1, 10, 20}});
	Ev1 (&p, EV_MOVE, 1, 15, 25);
	EXPECT_EVS (Upd (&p, true), {{1, 15, 25}});
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, true), {{0, 15, 25}});
	CHECK (!down (&p.s.f) && !down (&p.f0));
}

// M1 (b): the same off the XY page (the SEQ page's pinch): no replay, the release only
static void short_tap_seq (void)
{
	Pair p = {};
	Ev1 (&p, EV_DOWN, 1, 300, 120);
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, false), {{0, 300, 120}});
	Ev1 (&p, EV_DOWN, 1, 40, 50);
	EXPECT_EVS (Upd (&p, false), {{1, 40, 50}});
}

// M1 (c): the screensaver's waking press: the XY page's keys get no second finger (down = 0, no replay)
static void swallowed (void)
{
	Pair p = {};
	Ev1 (&p, EV_DOWN, 1, 300, 120);
	EXPECT_EVS (Upd (&p, true, true), {{0, 300, 120}});
	Ev1 (&p, EV_UP, 1);
	Ev1 (&p, EV_DOWN, 1, 301, 121);
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, true, true), {{0, 301, 121}});
	Ev1 (&p, EV_DOWN, 1, 302, 122);
	EXPECT_EVS (Upd (&p, true, false), {{1, 302, 122}});	// the waking finger up: the next press counts
}

// ids 2 and up dropped; the first finger's own word untouched by the second's events
static void ids (void)
{
	Pair p = {};
	CHECK (event (&p.f0, &p.s.f, EV_DOWN, 2, 5, 5, Ident) == 0);
	CHECK (p.f0.seq == 0 && p.s.f.seq == 0);
	Ev1 (&p, EV_DOWN, 0, 7, 8);
	Ev1 (&p, EV_DOWN, 1, 9, 10);
	CHECK (down (&p.f0) && (p.f0.pointer & 0xFFFF) == 7 && (p.f0.pointer >> 16 & 0x7FFF) == 8 && p.f0.downs == 1);
	CHECK (down (&p.s.f) && (p.s.f.pointer & 0xFFFF) == 9 && p.s.f.downs == 1);
	Ev1 (&p, EV_UP, 0);
	CHECK (!down (&p.f0) && down (&p.s.f));
}

// M1 (d): the DSI panel's touch, a portrait Touch Display 2 at 270 (and 90): id 1 lands where id 0 does, which is the
// frame pixel dsi_rotate.h gives, minus the UI's place
static void dsi_rotation (void)
{
	for (unsigned rot : {270u, 90u})
	{
		DsiGeom g = {720, 1280, 0, rot, 1280, 720, 128, 60, 1024, 600};
		auto Map = [&g] (unsigned rx, unsigned ry, unsigned *x, unsigned *y) { dsi_map (g, rx, ry, x, y); };
		for (unsigned py : {0u, 300u, 640u, 1279u})
			for (unsigned px : {0u, 200u, 500u, 719u})
			{
				Pair p = {};
				event (&p.f0, &p.s.f, EV_DOWN, 0, px, py, Map);
				event (&p.f0, &p.s.f, EV_DOWN, 1, px, py, Map);
				CHECK (p.f0.pointer == p.s.f.pointer);
				unsigned fx, fy;
				dsirot::to_frame (rot, 720, 1280, px, py, &fx, &fy);
				int ex = (int) fx - 128, ey = (int) fy - 60;
				ex = ex < 0 ? 0 : ex > 1023 ? 1023 : ex;
				ey = ey < 0 ? 0 : ey > 599 ? 599 : ey;
				CHECK ((int) (p.s.f.pointer & 0x7FFF) == ex && (int) (p.s.f.pointer >> 16 & 0x7FFF) == ey);
				event (&p.f0, &p.s.f, EV_UP, 1, 0, 0, Map);	// the lift: where it was
				CHECK (!down (&p.s.f) && (p.s.f.pointer & 0x7FFF7FFF) == (p.f0.pointer & 0x7FFF7FFF));
			}
	}
	// unrotated and inverted (Pi 4's firmware buffer 800x480 on an 800x480 screen, dsitouch_inv=3): both fingers alike
	DsiGeom g = {800, 480, 3, 0, 800, 480, 0, 0, 800, 480};
	unsigned x, y;
	dsi_map (g, 0, 0, &x, &y); CHECK (x == 799 && y == 479);
	dsi_map (g, 5000, 5000, &x, &y); CHECK (x == 0 && y == 0);
}

// review M2: the USB touch screen removed (unplugged, re-enumerated) while finger 2 owns the XY pad: both fingers released,
// both counters bumped, so Update hands on the release (the pad's xy=up) and the first finger's readout changes
static void removed_while_down (void)
{
	Pair p = {};
	Ev1 (&p, EV_DOWN, 0, 100, 100);
	Ev1 (&p, EV_DOWN, 1, 200, 150);
	EXPECT_EVS (Upd (&p, true), {{1, 200, 150}});
	const uint32_t s0 = p.f0.seq, s1 = p.s.f.seq;
	removed (&p.f0, &p.s.f);
	CHECK (!down (&p.f0) && !down (&p.s.f));
	CHECK (p.f0.seq != s0 && p.s.f.seq != s1);
	CHECK ((p.f0.pointer & 0x7FFF7FFF) == (100u << 16 | 100));	// released where they were
	EXPECT_EVS (Upd (&p, true), {{0, 200, 150}});
}

// review L1: a down arriving between Update's reads of the second finger (the USB interrupt): no press at the last lift's
// place (a phantom press on HOLD), no release and press again at the next Update (a click on release)
struct Inject { Pair *p; int nLeft; };
static void InjectDown (void *pCtx)
{
	Inject *i = (Inject *) pCtx;
	if (i->nLeft-- > 0) Ev1 (i->p, EV_DOWN, 1, 500, 400);
}
static void torn_read (void)
{
	Pair p = {};
	Ev1 (&p, EV_DOWN, 1, 40, 30);				// an earlier tap, on HOLD
	EXPECT_EVS (Upd (&p, true), {{1, 40, 30}});
	Ev1 (&p, EV_UP, 1);
	Ev1 (&p, EV_MOVE, 0, 1, 1);				// (something to read: the second finger's seq moved by the lift)
	Inject i = {&p, 1};
	auto v = Upd (&p, true, false, InjectDown, &i);	// the lift, and a new press between the reads
	CHECK (i.nLeft <= 0);
	EXPECT_EVS (v, {{0, 40, 30}, {1, 500, 400}});		// the tap on HOLD released there, then the new press
	EXPECT_EVS (Upd (&p, true), {});			// nothing more: no release and press again
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, true), {{0, 500, 400}});
}

// review L2: a second-finger tap is activity for the screensaver, and the screen is not blanked while either finger rests
// (finger 1 resting on the pad sends no events: Goodix reports changes only)
static void activity (void)
{
	Pair p = {};
	CHECK (!held (&p.f0, &p.s.f));
	Ev1 (&p, EV_DOWN, 0, 10, 10);
	CHECK (held (&p.f0, &p.s.f));
	Ev1 (&p, EV_DOWN, 1, 20, 20);
	Ev1 (&p, EV_UP, 0);
	CHECK (held (&p.f0, &p.s.f));			// finger 2 still down
	Upd (&p, true);
	CHECK (!p.s.Pending ());
	Ev1 (&p, EV_UP, 1);
	CHECK (p.s.Pending ());				// its lift: something to show (Update's activity)
	CHECK (!held (&p.f0, &p.s.f));
}

// review L6: a very fast double tap of the second finger (down, up, down inside one Update) keeps both taps on the XY
// page; a press shown, then lifted and pressed again inside one Update: released in between
static void double_tap (void)
{
	Pair p = {};
	Ev1 (&p, EV_DOWN, 1, 60, 70);
	Ev1 (&p, EV_UP, 1);
	Ev1 (&p, EV_DOWN, 1, 61, 71);
	EXPECT_EVS (Upd (&p, true), {{1, 61, 71}, {0, 61, 71}, {1, 61, 71}});
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, true), {{0, 61, 71}});
	Ev1 (&p, EV_DOWN, 1, 62, 72);					// both taps whole between two Updates
	Ev1 (&p, EV_UP, 1);
	Ev1 (&p, EV_DOWN, 1, 63, 73);
	Ev1 (&p, EV_UP, 1);
	EXPECT_EVS (Upd (&p, true), {{1, 63, 73}, {0, 63, 73}, {1, 63, 73}, {0, 63, 73}});
	Ev1 (&p, EV_DOWN, 1, 64, 74);					// held and shown, then up and down again
	EXPECT_EVS (Upd (&p, true), {{1, 64, 74}});
	Ev1 (&p, EV_UP, 1);
	Ev1 (&p, EV_DOWN, 1, 65, 75);
	EXPECT_EVS (Upd (&p, true), {{0, 64, 74}, {1, 65, 75}});	// the release where the shown press was
	Ev1 (&p, EV_UP, 1);
	for (int k = 0; k < 5; k++) Ev1 (&p, EV_DOWN, 1, 66, 76), Ev1 (&p, EV_UP, 1);	// more than fits: at most MAX_EV
	auto v = Upd (&p, true);
	CHECK (v.size () <= MAX_EV && v.size () >= 2 && v.back ().down == 0);
	EXPECT_EVS (Upd (&p, false), {});
	Ev1 (&p, EV_DOWN, 1, 67, 77);					// off the XY page: the pinch's single state, as before
	Ev1 (&p, EV_UP, 1);
	Ev1 (&p, EV_DOWN, 1, 68, 78);
	EXPECT_EVS (Upd (&p, false), {{1, 68, 78}});
}

int main (void)
{
	short_tap_xy ();
	short_tap_seq ();
	swallowed ();
	ids ();
	dsi_rotation ();
	removed_while_down ();
	torn_read ();
	activity ();
	double_tap ();
	printf ("test_touch_fingers: ok\n");
	return 0;
}
