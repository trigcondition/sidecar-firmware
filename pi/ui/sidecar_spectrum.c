// pi/ui/sidecar_spectrum.c - see sidecar_spectrum.h. One code-drawn plot (the grid, 64 bars or a line, the peak trace, the
// axes with their captions and the legend) and the view's keys. Every mark goes through th_fill / th_text, in the theme's
// colours: OLED white bars with teal peaks on a dotted grid, no smoothing; SIDECAR lavender with chalk peaks; GRID signal
// green with sage peaks (the owner's reference), the line's edges blended over a pixel.
#include "sidecar_spectrum.h"
#include "sidecar_theme.h"
#include "sidecar_ui.h"
#include "lvgl.h"
#include "src/misc/lv_area_private.h"	// lv_area_intersect, l->_clip_area: only the bands redrawn
#include <math.h>
#include <string.h>

#define N		SSP_BANDS
#define RANGE		72		// dB, top to bottom
#define GROUP		8		// bands redrawn together (LVGL takes 32 areas; the meters need a dozen)
#define STEPMAX		24		// pixels a band at most

enum { K_FREEZE, K_DISPLAY, K_PEAK, K_CLEAR, K_SLOPE };
static const int kSlope10[SSP_SLOPES] = {0, 30, 45, 60};	// dB x 10 an octave
static const char *const kSlopeKey[SSP_SLOPES] = {"0 DB", "+3 DB", "+4.5 DB", "+6 DB"}, *const kSlopeKeyC[SSP_SLOPES] = {"0 dB", "+3 dB", "+4.5 dB", "+6 dB"};
static const char *const kDisplay[] = {"BARS", "LINE", ""}, *const kDisplayC[] = {"Bars", "Line", ""};
static const char *const kPeak[] = {"DECAY", "HOLD", "OFF", ""}, *const kPeakC[] = {"Decay", "Hold", "Off", ""};

static sidecar_spectrum_set_t s_Set;		// (all 0: SCOPE, MAIN, BARS, DECAY, slope 0)
static sidecar_spectrum_view_t s_V;
static int s_bHave, s_bFrozen, s_nTouch = -1;
static unsigned s_nChanges, s_nClears;
static void (*s_pChanged) (void);
static lv_obj_t *s_Plot, *s_Freeze, *s_Display, *s_Peak, *s_Clear, *s_Slope;
static struct { int left, top, step, pw, ph, fh, gap; } G;	// the plot in its object
static float s_Y[N], s_P[N];			// where the levels and the peaks are drawn: pixels under the plot's top
static float s_Basis[STEPMAX][4];		// the line's cubic between two bands, at each pixel

static int oled (void) { return TH->id == THEME_OLED; }
static uint32_t c_dim (void) { return oled () ? TH->dim : TH->win_dim; }
static uint32_t c_level (void) { return oled () ? TH->ink : TH->accent; }
static uint32_t c_peak (void) { return oled () ? TH->accent_hi : TH->id == THEME_GRID ? th_mix (TH->accent, TH->win_dim, 176) : TH->win_ink; }
static uint32_t c_ground (void) { return oled () ? 0x000000 : TH->win; }
static uint32_t c_grid (void) { return oled () ? DOT_SHADE : th_mix (TH->win, TH->win_dim, 50); }
static uint32_t c_axis (void) { return oled () ? DOT_DOTTED : th_mix (TH->win, TH->win_dim, 95); }
static uint32_t c_touch (void) { return oled () ? 0x303030 : th_mix (TH->win, TH->win_dim, 70); }	// the band read: its column

const sidecar_spectrum_set_t *sidecar_spectrum_settings (void) { return &s_Set; }
unsigned sidecar_spectrum_changes (void) { return s_nChanges; }
int sidecar_spectrum_frozen (void) { return s_bFrozen; }
unsigned sidecar_spectrum_clears (void) { return s_nClears; }
const sidecar_spectrum_view_t *sidecar_spectrum_view (void) { return s_bHave ? &s_V : 0; }

static double band_hz (double b) { return 20.0 * pow (1000.0, b / N); }

// ---- where things are
static void layout (int w, int h)
{
	const lv_font_t *f = TH->f_micro;
	const int O = oled (), cap = LU (O ? 2 : 4);
	G.fh = lv_font_get_line_height (f);
	int yl = th_text_width (f, "-72") + LU (O ? 4 : 8);
	G.step = (w - yl - 1) / N;				// whole pixels a band: every bar as wide as the next
	if (G.step > STEPMAX) G.step = STEPMAX;
	G.pw = G.step * N;
	G.left = yl + (w - yl - 1 - G.pw) / 2;
	G.top = G.fh / 2;
	G.ph = h - G.top - 2 * G.fh - 2 * cap - 1;		// under it the frequencies, then the captions
	G.gap = G.step >= 8 ? 2 : 1;
	for (int i = 0; i < G.step; i++)
	{
		const float t = (float) i / G.step, u = t * t, v = u * t;
		s_Basis[i][0] = 2 * v - 3 * u + 1, s_Basis[i][1] = v - 2 * u + t, s_Basis[i][2] = 3 * u - 2 * v, s_Basis[i][3] = v - u;
	}
}
static const int kHz[] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
static int hz_x (int i) { return (int) (log10 (kHz[i] / 20.0) / 3.0 * G.pw + 0.5); }	// a grid line, from the plot's left
static int db_y (int db) { return G.top - db * G.ph / RANGE; }			// a grid line
static float y_of (int db10, int b)		// a level, tilted by the slope around 1 kHz, held inside the plot
{
	if (db10 <= SSP_NONE) return (float) G.ph;
	const float oct = 9.965784f * ((b + 0.5f) / N) - 5.643856f;		// log2 (the band's middle / 1 kHz)
	float y = -(db10 + kSlope10[s_Set.slope] * oct) * 0.1f * G.ph / RANGE;
	y = y < 0 ? 0 : y > G.ph ? G.ph : y;
	return oled () || s_Set.display == SSP_BARS ? (float) (int) (y + 0.5f) : (float) (int) (y * 8 + 0.5f) * 0.125f;	// (an eighth of a pixel: a smaller move is none)
}

// ---- drawing
static void grid (lv_layer_t *l, const lv_area_t *c)
{
	static const char *const kName[] = {"20", "50", "100", "200", "500", "1K", "2K", "5K", "10K", "20K"}, *const kNameC[] = {"20", "50", "100", "200", "500", "1k", "2k", "5k", "10k", "20k"};
	const int O = oled (), x1 = G.left + G.pw;
	const uint32_t g = c_grid (), e = c_axis ();
	const int below = l->_clip_area.y2 - c->y1 > G.top + G.ph, beside = l->_clip_area.x1 - c->x1 < G.left - 2;
	for (int db = 0; db >= -RANGE; db -= 12)
	{
		const int y = db_y (db);
		th_fill (l, c, G.left, y, x1, y, db == -RANGE ? e : g, LV_OPA_COVER, 0);
		char b[8];
		lv_snprintf (b, sizeof b, "%d", db);
		if (beside) th_text (l, c, 0, y - G.fh / 2, G.left - LU (O ? 3 : 6), TH->f_micro, c_dim (), LV_TEXT_ALIGN_RIGHT, b);
	}
	for (int i = 0; i < 10; i++)
	{
		const int x = G.left + hz_x (i);
		th_fill (l, c, x, G.top, x, G.top + G.ph, i == 0 ? e : g, LV_OPA_COVER, 0);
		const int w = LU (O ? 24 : 40);
		if (below) th_text (l, c, i == 0 ? x : i == 9 ? x - w + 1 : x - w / 2, G.top + G.ph + LU (O ? 2 : 4), w, TH->f_micro, c_dim (),
				    i == 0 ? LV_TEXT_ALIGN_LEFT : i == 9 ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_CENTER, O ? kName[i] : kNameC[i]);
	}
}

static void captions (lv_layer_t *l, const lv_area_t *c, int w, int h)
{
	const int O = oled (), y = h - G.fh, m = LU (O ? 8 : 14), g = LU (O ? 3 : 6);
	const lv_font_t *f = TH->f_micro;
	if (l->_clip_area.y2 - c->y1 < y) return;
	char b[48];
	const char *fr = O ? "FREQUENCY / HZ" : "Frequency / Hz", *lv = O ? "LEVEL" : "Level", *pk = O ? "PEAK" : "Peak";
	// the axis says dBFS only while a height is one: with a slope that holds at 1 kHz alone
	if (!s_Set.slope) lv_snprintf (b, sizeof b, "%s", O ? "LEVEL / DBFS" : "Level / dBFS");
	else lv_snprintf (b, sizeof b, "%s", O ? "DBFS AT 1K, " : "dBFS at 1k, "), strcat (b, O ? kSlopeKey[s_Set.slope] : kSlopeKeyC[s_Set.slope]), strcat (b, O ? "/OCT" : "/oct");
	const int wf = th_text_width (f, fr), wl = th_text_width (f, lv), wp = th_text_width (f, pk), wr = th_text_width (f, b);
	th_text (l, c, 0, y, wf + 2, f, c_dim (), LV_TEXT_ALIGN_LEFT, fr);
	th_text (l, c, w - wr - 2, y, wr + 2, f, s_Set.slope ? (O ? TH->accent_hi : TH->win_ink) : c_dim (), LV_TEXT_ALIGN_RIGHT, b);
	const int on = s_Set.peak != SSP_OFF, all = m + g + wl + (on ? 2 * g + m + g + wp : 0);
	int x = (wf + w - wr - all) / 2;
	const int my = y + G.fh / 2;
	th_fill (l, c, x, my - (O ? 1 : 2), x + m - 1, my + (O ? 1 : 2), c_level (), LV_OPA_COVER, 0);
	th_text (l, c, x + m + g, y, wl + 2, f, c_dim (), LV_TEXT_ALIGN_LEFT, lv);
	x += m + g + wl + 2 * g;
	if (on)
	{
		th_fill (l, c, x, my, x + m - 1, my + (O ? 0 : 1), c_peak (), LV_OPA_COVER, 0);
		th_text (l, c, x + m + g, y, wp + 2, f, c_dim (), LV_TEXT_ALIGN_LEFT, pk);
	}
}

// the line's direction at band b (Catmull-Rom: through every band's level, a round top over two alike)
static float tangent (const float *y, int b)
{
	if (b <= 0 || b >= N - 1) return 0;
	return (y[b + 1] - y[b - 1]) * 0.5f;
}
// LINE is drawn here into a picture of the plot (its ground, the grid, the band read, the two lines) that LVGL then only
// copies from: as LVGL fills, a few a column, a frame cost five times as much. pix: pw + 1 by ph + 1 pixels
static uint16_t *s_Pix;
static int s_nPix;
static lv_image_dsc_t s_Img;
static uint16_t c16 (uint32_t rgb) { return lv_color_to_u16 (lv_color_hex (rgb)); }
static void pix_line (const float *y, uint32_t rgb, float thick)
{
	const int O = oled (), W = G.pw + 1;
	const uint16_t col = c16 (rgb);
	for (int b = 0; b < N - 1; b++)
	{
		if (y[b] >= G.ph && y[b + 1] >= G.ph) continue;		// nothing there: the axis, no line on it
		const float m0 = tangent (y, b), m1 = tangent (y, b + 1);
		float v = y[b];
		uint16_t *p = s_Pix + b * G.step + G.step / 2;
		for (int i = 0; i < G.step; i++, p++)
		{
			const float *k = s_Basis[i + 1 < G.step ? i + 1 : 0];
			float w = i + 1 < G.step ? k[0] * y[b] + k[1] * m0 + k[2] * y[b + 1] + k[3] * m1 : y[b + 1];
			w = w < 0 ? 0 : w > G.ph ? G.ph : w;
			// the column's span: from the line's height at its left to that at its right, the ends by how much they cover
			float lo = (v < w ? v : w) + 0.5f - thick * 0.5f, hi = (v < w ? w : v) + 0.5f + thick * 0.5f;
			v = w;
			if (lo < 0) lo = 0;
			if (hi > G.ph + 1) hi = (float) (G.ph + 1);
			int a = (int) (lo + 0.5f), z = (int) (hi + 0.5f);	// (OLED: whole dots)
			if (!O)
			{
				a = (int) ceilf (lo), z = (int) hi;
				if (a > lo && a > 0) { uint16_t *q = p + (a - 1) * W; *q = lv_color_16_16_mix (col, *q, (uint8_t) ((a - lo) * 255)); }
				if (hi > z && z <= G.ph) { uint16_t *q = p + z * W; *q = lv_color_16_16_mix (col, *q, (uint8_t) ((hi - z) * 255)); }
			}
			for (uint16_t *q = p + a * W; a < z; a++, q += W) *q = col;
		}
	}
}
static void picture (void)
{
	const int W = G.pw + 1, H = G.ph + 1, O = oled ();
	if (s_nPix < W * H)
	{
		lv_free (s_Pix);
		s_Pix = (uint16_t *) lv_malloc ((size_t) W * H * 2);
		s_nPix = s_Pix ? W * H : 0;
	}
	if (!s_Pix) return;
	const uint16_t bg = c16 (c_ground ()), g = c16 (c_grid ()), e = c16 (c_axis ()), t = c16 (c_touch ());
	uint16_t *r = s_Pix;						// a row between the grid's lines, then its copies
	for (int x = 0; x < W; x++) r[x] = bg;
	if (s_nTouch >= 0) for (int x = s_nTouch * G.step + 1; x <= (s_nTouch + 1) * G.step - G.gap; x++) r[x] = t;
	for (int i = 0; i < 10; i++) r[hz_x (i)] = i ? g : e;
	for (int y = 1; y < H; y++) memcpy (s_Pix + y * W, r, W * 2);
	for (int db = 0; db >= -RANGE; db -= 12)
	{
		uint16_t *q = s_Pix + (db_y (db) - G.top) * W;
		for (int x = 0; x < W; x++) q[x] = db == -RANGE ? e : g;
	}
	if (s_Set.peak != SSP_OFF) pix_line (s_P, c_peak (), O ? 1.0f : 1.5f);
	pix_line (s_Y, c_level (), O ? 1.0f : 2.0f);
	memset (&s_Img, 0, sizeof s_Img);
	s_Img.header.magic = LV_IMAGE_HEADER_MAGIC, s_Img.header.cf = LV_COLOR_FORMAT_RGB565;
	s_Img.header.w = W, s_Img.header.h = H, s_Img.header.stride = W * 2;
	s_Img.data = (const uint8_t *) s_Pix, s_Img.data_size = W * H * 2;
}

static void plot_draw (lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target_obj (e);
	lv_layer_t *l = lv_event_get_layer (e);
	lv_area_t c;
	lv_obj_get_coords (o, &c);
	const int O = oled (), w = lv_area_get_width (&c), h = lv_area_get_height (&c);
	if (!s_bHave || !s_V.valid)
	{
		const lv_font_t *fm = O ? TH->f_micro : TH->f_small;
		char b[64];
		lv_snprintf (b, sizeof b, O ? "THE %s'S USB AUDIO: THE TRACKS, MAIN AND IN" : "the %s's USB audio: its tracks, MAIN and IN", O ? sidecar_ui_box_up () : sidecar_ui_box ());
		grid (l, &c);
		captions (l, &c, w, h);
		const int my = G.top + G.ph / 2, bh = LU (O ? 14 : 28);
		th_fill (l, &c, G.left + G.pw / 6, my - bh, G.left + G.pw * 5 / 6, my + bh, c_ground (), LV_OPA_COVER, 0);
		th_text (l, &c, G.left, my - lv_font_get_line_height (O ? TH->f_body : TH->f_mid), G.pw, O ? TH->f_body : TH->f_mid, c_dim (), LV_TEXT_ALIGN_CENTER, O ? "NO OVERBRIDGE AUDIO YET" : "No Overbridge audio yet");
		th_text (l, &c, G.left, my + LU (3), G.pw, fm, c_dim (), LV_TEXT_ALIGN_CENTER, b);
		return;
	}
	int b0 = (l->_clip_area.x1 - c.x1 - G.left) / G.step - 1, b1 = (l->_clip_area.x2 - c.x1 - G.left) / G.step + 1;	// the bands redrawn
	if (b0 < 0) b0 = 0;
	if (b1 > N - 1) b1 = N - 1;
	const lv_area_t *k = &l->_clip_area;
	const lv_area_t pic = {c.x1 + G.left, c.y1 + G.top, c.x1 + G.left + G.pw, c.y1 + G.top + G.ph};
	const int ln = s_Set.display == SSP_LINE && s_Pix;
	if (!ln || !lv_area_is_in (k, &pic, 0))
	{
		if (s_nTouch >= 0)					// the band read: its column lit from top to bottom
		{
			const int x = G.left + s_nTouch * G.step;
			th_fill (l, &c, x + 1, G.top, x + G.step - G.gap, G.top + G.ph - 1, c_touch (), LV_OPA_COVER, 0);
		}
		grid (l, &c);
		captions (l, &c, w, h);
	}
	if (ln)
	{
		lv_draw_image_dsc_t d;
		lv_draw_image_dsc_init (&d);
		d.src = &s_Img;
		lv_draw_image (l, &d, &pic);
		return;
	}
	const int pt = O ? 1 : 2, peaks = s_Set.peak != SSP_OFF;
	for (int b = b0; b <= b1; b++)
	{
		const int x = G.left + b * G.step + 1, xe = x + G.step - G.gap - 1, y = (int) s_Y[b], p = (int) s_P[b];
		if (y < G.ph) th_fill (l, &c, x, G.top + y, xe, G.top + G.ph - 1, b == s_nTouch ? (O ? TH->accent : TH->win_ink) : c_level (), LV_OPA_COVER, 0);
		if (peaks && p < G.ph) th_fill (l, &c, x, G.top + (p < pt ? 0 : p - pt), xe, G.top + (p < pt ? pt : p) - 1, c_peak (), LV_OPA_COVER, 0);
	}
}

// new heights for the levels and the peaks; what moved is drawn again, a group of bands at a time
static void update (int whole)
{
	if (!s_Plot) return;
	lv_area_t c;
	lv_obj_get_coords (s_Plot, &c);
	const int ln = s_Set.display == SSP_LINE;
	int moved = whole;
	for (int g = 0; g < N; g += GROUP)
	{
		float a = 1e9f, z = -1;
		int f = -1, t = -1;
		for (int b = g; b < g + GROUP; b++)
		{
			const float y = y_of (s_V.level[b], b), p = s_Set.peak == SSP_OFF ? y : y_of (s_V.peak[b], b);
			if (y != s_Y[b] || p != s_P[b])
			{
				if (f < 0) f = b;
				t = b;
				const float v[4] = {y != s_Y[b] ? y : 1e9f, y != s_Y[b] ? s_Y[b] : 1e9f, p != s_P[b] ? p : 1e9f, p != s_P[b] ? s_P[b] : 1e9f};
				for (int i = 0; i < 4; i++) if (v[i] < 1e8f) { if (v[i] < a) a = v[i]; if (v[i] > z) z = v[i]; }
				s_Y[b] = y, s_P[b] = p;
			}
		}
		if (whole || f < 0) continue;
		moved = 1;
		if (ln)							// the curve beside a band bends with it: two bands on, their height too
		{
			for (int b = f - 3; b <= t + 3; b++)
			{
				if (b < 0 || b >= N) continue;
				const float lo = s_P[b] < s_Y[b] ? s_P[b] : s_Y[b];
				if (lo < a) a = lo;
				if (s_Y[b] > z) z = s_Y[b];
			}
			f = f < 2 ? 0 : f - 2, t = t > N - 3 ? N - 1 : t + 2;
			const float over = (z - a) * 0.15f;		// (what the curve goes past its bands: at most 4/27 of their range)
			a -= over, z += over;
			if (a < 0) a = 0;
			if (z > G.ph) z = G.ph;
		}
		lv_area_t i = {c.x1 + G.left + f * G.step, c.y1 + G.top + (int) a - 3, c.x1 + G.left + (t + 1) * G.step, c.y1 + G.top + (int) z + 3};
		lv_obj_invalidate_area (s_Plot, &i);
	}
	if (ln && moved) picture ();
	if (whole) lv_obj_invalidate (s_Plot);
}

// ---- the touch: a band read under the finger
const char *sidecar_spectrum_readout (void)
{
	static char b[40];
	b[0] = 0;
	if (s_nTouch < 0 || !s_bHave || !s_V.valid) return b;
	const int O = oled (), hz = (int) (band_hz (s_nTouch + 0.5) + 0.5), d = s_V.level[s_nTouch], a = d < 0 ? -d : d;
	if (d <= SSP_NONE) lv_snprintf (b, sizeof b, O ? "%d HZ / -INF DBFS" : "%d Hz / -inf dBFS", hz);
	else lv_snprintf (b, sizeof b, O ? "%d HZ / %s%d.%d DBFS" : "%d Hz / %s%d.%d dBFS", hz, d < 0 ? "-" : "", a / 10, a % 10);
	return b;
}
static void touch (int b)
{
	if (b == s_nTouch) return;
	lv_area_t c;
	lv_obj_get_coords (s_Plot, &c);
	for (int i = 0; i < 2; i++)
	{
		if (s_nTouch >= 0)
		{
			lv_area_t a = {c.x1 + G.left + s_nTouch * G.step, c.y1 + G.top, c.x1 + G.left + (s_nTouch + 1) * G.step, c.y1 + G.top + G.ph};
			lv_obj_invalidate_area (s_Plot, &a);
		}
		s_nTouch = b;
	}
	if (s_Set.display == SSP_LINE) picture ();
	if (s_pChanged) s_pChanged ();
}
static void plot_cb (lv_event_t *e)
{
	const lv_event_code_t code = lv_event_get_code (e);
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) { touch (-1); return; }
	if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING) return;
	lv_point_t p;
	lv_area_t c;
	lv_indev_get_point (lv_indev_active (), &p);
	lv_obj_get_coords (s_Plot, &c);
	const int x = p.x - c.x1 - G.left;
	const int b = x < 0 ? 0 : x / G.step;				// (beside the plot: its first or last band)
	touch (b > N - 1 ? N - 1 : b);
}

// ---- the keys
static void keys_update (void)
{
	if (!s_Plot) return;
	const int O = oled ();
	th_key_text (s_Freeze, s_bFrozen ? (O ? "RUN" : "Run") : O ? "FREEZE" : "Freeze");
	th_key_check (s_Freeze, s_bFrozen);
	th_seg_set (s_Display, s_Set.display);
	th_seg_set (s_Peak, s_Set.peak);
	th_key_enable (s_Clear, s_Set.peak != SSP_OFF);
	th_key_sub (s_Slope, O ? kSlopeKey[s_Set.slope] : kSlopeKeyC[s_Set.slope]);
	if (s_pChanged) s_pChanged ();
}
static void key_cb (lv_obj_t *o, int idx, void *ud)
{
	(void) o;
	const sidecar_spectrum_set_t was = s_Set;
	switch ((int) (intptr_t) ud)
	{
	case K_FREEZE: s_bFrozen = !s_bFrozen; break;
	case K_DISPLAY: s_Set.display = idx == 1; break;
	case K_PEAK: if (idx >= 0 && idx < 3) s_Set.peak = idx; break;
	case K_CLEAR:
		s_nClears++;
		memcpy (s_V.peak, s_V.level, sizeof s_V.peak);		// at once; the provider's follow
		update (0);
		return;
	case K_SLOPE: s_Set.slope = (s_Set.slope + 1) % SSP_SLOPES; break;
	}
	if (memcmp (&was, &s_Set, sizeof was)) s_nChanges++, update (1);
	keys_update ();
}

static void sane (sidecar_spectrum_set_t *s)
{
	s->on = s->on != 0, s->display = s->display == SSP_LINE;
	if (s->src < -1 || s->src >= SSP_MIX) s->src = 0;
	if (s->peak < 0 || s->peak > SSP_OFF) s->peak = SSP_DECAY;
	if (s->slope < 0 || s->slope >= SSP_SLOPES) s->slope = 0;
}
void sidecar_spectrum_load (const sidecar_spectrum_set_t *s) { sidecar_spectrum_debug (s, 0); }
void sidecar_spectrum_debug (const sidecar_spectrum_set_t *s, int frozen)
{
	s_Set = *s;
	sane (&s_Set);
	s_bFrozen = frozen != 0;
	s_nTouch = -1;
	update (1);
	keys_update ();
}
void sidecar_spectrum_choose (int on, int src)
{
	const sidecar_spectrum_set_t was = s_Set;
	s_Set.on = on, s_Set.src = src;
	sane (&s_Set);
	if (memcmp (&was, &s_Set, sizeof was)) s_nChanges++;
	if (was.src != s_Set.src) s_bFrozen = 0;			// (a frozen picture is of the signal it was)
	keys_update ();
}

void sidecar_spectrum_create (void *page, int x, int y, int w, int h, int kx, int ky, int kw, int kh, void (*changed) (void))
{
	static const int kW[2][5] = {{44, 63, 98, 36, 39}, {110, 130, 216, 84, 96}};	// FREEZE, DISPLAY, PEAK TRACE, CLEAR, SLOPE at 800x480
	const int O = oled (), gap = O ? 4 : LU (8);
	lv_obj_t *pg = (lv_obj_t *) page;
	int kx5[5], kw5[5], sum = 0, at = kx;
	for (int i = 0; i < 5; i++) sum += kW[!O][i];
	for (int i = 0; i < 5; i++)
	{
		kw5[i] = i < 4 ? kW[!O][i] * (kw - 4 * gap) / sum : kx + kw - at;
		kx5[i] = at;
		at += kw5[i] + gap;
	}
	s_pChanged = 0;							// (the page is being built: its title not yet)
	s_nTouch = -1;
	s_Plot = th_box (pg, x, y, w, h);
	lv_obj_add_flag (s_Plot, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb (s_Plot, plot_draw, LV_EVENT_DRAW_MAIN, 0);
	lv_obj_add_event_cb (s_Plot, plot_cb, LV_EVENT_ALL, 0);
	layout (w, h);
	s_Freeze = th_key (pg, kx5[0], ky, kw5[0], kh, O ? "FREEZE" : "Freeze", TH_KEY_FUNC, key_cb, (void *) K_FREEZE);
	s_Display = th_seg (pg, kx5[1], ky, kw5[1], kh, O ? kDisplay : kDisplayC, TH_KEY, key_cb, (void *) K_DISPLAY);
	s_Peak = th_seg (pg, kx5[2], ky, kw5[2], kh, O ? kPeak : kPeakC, TH_KEY, key_cb, (void *) K_PEAK);
	if (O) th_seg_gap (s_Display, 1), th_seg_gap (s_Peak, 1);
	for (int i = 0; i < 3; i++) th_key_sub (th_seg_item (s_Peak, i), O ? "PEAK" : "peak");	// (what is OFF)
	s_Clear = th_key (pg, kx5[3], ky, kw5[3], kh, O ? "CLEAR" : "Clear", TH_KEY, key_cb, (void *) K_CLEAR);
	th_key_sub (s_Clear, O ? "PEAKS" : "peaks");
	s_Slope = th_key (pg, kx5[4], ky, kw5[4], kh, O ? "SLOPE" : "Slope", TH_KEY, key_cb, (void *) K_SLOPE);
	if (!s_bHave) for (int b = 0; b < N; b++) s_V.level[b] = s_V.peak[b] = SSP_NONE;
	update (1);
	keys_update ();
	s_pChanged = changed;
	sidecar_spectrum_show (0);
}

void sidecar_spectrum_show (int on)
{
	lv_obj_t *const o[] = {s_Plot, s_Freeze, s_Display, s_Peak, s_Clear, s_Slope};
	if (!s_Plot) return;
	for (int i = 0; i < 6; i++) if (on) lv_obj_remove_flag (o[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag (o[i], LV_OBJ_FLAG_HIDDEN);
	if (!on) s_nTouch = -1;
}

void *sidecar_spectrum_plot (int b, int *x0, int *x1)
{
	*x0 = G.left + b * G.step + 1, *x1 = *x0 + G.step - G.gap - 1;
	return s_Plot;
}

void sidecar_spectrum_set (const sidecar_spectrum_view_t *v)
{
	const int whole = !s_bHave || v->valid != s_V.valid, title = whole || v->src != s_V.src;
	if (!whole && !title && v->gen == s_V.gen) return;		// nothing moved
	const int read = s_nTouch >= 0 && v->level[s_nTouch] != s_V.level[s_nTouch];
	s_V = *v;
	s_bHave = 1;
	update (whole);
	if ((title || read) && s_pChanged) s_pChanged ();
}
