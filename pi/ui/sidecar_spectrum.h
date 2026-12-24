// pi/ui/sidecar_spectrum.h - the SCOPE page's second view: the spectrum of one signal, 64 log-spaced bands over 20 Hz ..
// 20 kHz, 0 .. -72 dBFS, as BARS or a LINE, with a peak trace (DECAY 8 dB/s, HOLD, OFF), a slope and FREEZE. The page
// (sidecar_scope.c) owns it: the VIEW key, the meters that pick the signal and the title are the page's; this file is the
// plot and its row of keys. A touch on the plot reads a band: "63 HZ / -18.4 DBFS".
//   The levels a view brings, the readout and the peaks are always true dBFS. The slope only tilts the drawing around
//   1 kHz, and the caption then says so ("LEVEL / DB +4.5/OCT AT 1K" instead of "LEVEL / DBFS").
// LVGL only (pi/ui/host renders it). Cost: only the bands that moved are drawn again, nothing when none did.
#ifndef SIDECAR_SPECTRUM_H
#define SIDECAR_SPECTRUM_H

#ifdef __cplusplus
extern "C" {
#endif

#define SSP_BANDS	64
#define SSP_MIX		11		// view.src past the scope's 0..10: no audio from the Rytm, the Sidecar's own mix
#define SSP_NONE	(-1200)		// a level: nothing there

enum { SSP_BARS = 0, SSP_LINE = 1 };
enum { SSP_DECAY = 0, SSP_HOLD = 1, SSP_OFF = 2 };
enum { SSP_SLOPES = 4 };		// 0, 3, 4.5, 6 dB per octave

// what the user chose: kept across a reboot (pi/engine/ui_spectrum.h)
typedef struct
{
	int		on;			// the page's view: 0 SCOPE, 1 SPECTRUM
	int		src;			// 0 MAIN, 1..8 the stems, 9 / 10 IN L / R (sidecar_scope.h), -1 TRACK: the Rytm's selected track
	int		display, peak, slope;	// SSP_BARS.., SSP_DECAY.., 0..SSP_SLOPES-1
} sidecar_spectrum_set_t;

typedef struct
{
	int		valid;			// 0: no audio at all yet
	int		src;			// the signal shown: 0..10, SSP_MIX
	short		level[SSP_BANDS];	// dBFS x 10, SSP_NONE nothing
	short		peak[SSP_BANDS];
	unsigned	gen;			// changes with the levels, the peaks or the signal
} sidecar_spectrum_view_t;

// ---- the provider's side (pi/engine/specview_pi.h)
const sidecar_spectrum_set_t *sidecar_spectrum_settings (void);
void sidecar_spectrum_load (const sidecar_spectrum_set_t *s);	// at boot: what was kept (out of range: the default)
unsigned sidecar_spectrum_changes (void);			// counts the user's changes of the settings: store them
int sidecar_spectrum_frozen (void);				// FREEZE: the levels, the peaks and the signal stand still
unsigned sidecar_spectrum_clears (void);			// counts CLEAR PEAKS
void sidecar_spectrum_set (const sidecar_spectrum_view_t *v);	// copied

// ---- the page's side (sidecar_scope.c)
// the plot at x, y, w, h and the keys from kx, ky to kx + kw, kh tall, both hidden; changed: the title's texts did
void sidecar_spectrum_create (void *page, int x, int y, int w, int h, int kx, int ky, int kw, int kh, void (*changed) (void));
void sidecar_spectrum_show (int on);
const sidecar_spectrum_view_t *sidecar_spectrum_view (void);	// null: none yet
void sidecar_spectrum_choose (int on, int src);			// VIEW, a meter, TRACK: kept; a new signal runs again
const char *sidecar_spectrum_readout (void);			// the touched band's text, "" none
// host renders and tests: the choices set directly; band b's bar, in the plot's own object (x0 .. x1), and that object
void sidecar_spectrum_debug (const sidecar_spectrum_set_t *s, int frozen);
void *sidecar_spectrum_plot (int b, int *x0, int *x1);

#ifdef __cplusplus
}
#endif

#endif
