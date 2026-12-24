// pi/ui/sidecar_ui.h - the Pi display's screen (docs/pi-display.md): LVGL only, no Circle, so the same file builds
// in the Pi kernel and on the Mac (pi/ui/host: a PNG of the layout). The caller owns LVGL (lv_init, the display,
// the input device, lv_timer_handler) and calls these from that one thread.
#ifndef SIDECAR_UI_H
#define SIDECAR_UI_H

#ifdef __cplusplus
extern "C" {
#endif

#define SIDECAR_UI_TRACKS	8
#define SIDECAR_UI_CORES	4
#define SIDECAR_UI_SENDS	12		// the Rytm's tracks, each with a send level to FX 1 and FX 2

typedef struct
{
	int		rytm;				// 1: the Rytm is enumerated
	unsigned	blocks;				// Overbridge blocks seen
	unsigned	underruns;
	int		load[SIDECAR_UI_CORES];		// percent per core, -1: not known
	const char	*track[SIDECAR_UI_TRACKS];	// voice/machine names, 0: "-"
	const char	*note;				// a free line at the bottom (build, link), 0: none
	// the settings page's state (the web page's /status): re-read by the caller, so a change from the web page, the
	// serial console or this page shows here
	int		notes;				// MIDI notes on
	int		out_tracks;			// 0: out=main, 1: out=tracks
	int		mac;				// computer audio: 0/1, -1: no USB-C Sidecar gadget
	int		drone;				// -1 off, 0..7 one voice, 8 all
	unsigned	fifo;				// FIFO target, frames
	int		web;				// the web page runs (cmdline web=, not switchable at run time)
	char		fx_type[2][12];			// FX 1 / FX 2 TYPE names ("OFF" when none)
	unsigned char	fx_post[2];			// 1 = returned POST (0/1, clean), 0 = PRE (2/3, through the analog dist + comp)
	unsigned char	send[2][SIDECAR_UI_SENDS];	// 0..127: track t's send level to FX 1 / FX 2 (the kit's)
	unsigned char	fx_bw[2][2];			// FX 1 / FX 2's return filter: BASE, WIDTH 0..127 (bus 1 / 2's POST EQ; 0.5.0)
	char		ip[20], host[40];		// "169.254.61.60", "sidecar.local" ("" until mDNS runs)
	char		link[12], gadget[12];		// "usb", "sidecar"
	char		build[48], circle[24];		// "0.1.0 (1332761)" (core/version.h), "Circle 51.1.1"
	int		touch_hidden;			// 1: the home page's touch test is hidden (touchtest=0, /.rytm/display.txt)
	int		screensaver;			// minutes without a touch until black (0: never), -1: not known
	int		brightness;			// 10..100 %: the picture dimmed (the panel has no backlight control); 0: not known
	// the user machines (core/user/um.h UiView): the Rytm's project and U1..U5 as the Rytm shows them
	char		project[24];			// "" until the engine has published
	char		uslot[5][12];			// "ACID", "---" empty, "!ACID" missing, "ACID..." loading
	unsigned char	uslot_state[5];			// 0 empty 1 ready 6 loading, else a problem (rmp_slot_state)
	int		rec;				// the recorder: 0 off, 1 armed (waits for PLAY), 2 recording
	unsigned	rec_secs;			// the take's length so far
	int		ui_style;			// the display's theme (sidecar_theme.h THEME_*: 0 OLED, 1 SIDECAR, 2 GRID), -1: not known
	int		ui_look;			// UX review L1: the OLED look, 0 STUDIO 1 STAGE (sidecar_dot_look), -1: not known
	int		ui_contrast;			// 0.5.1: the SIDECAR theme's high contrast, 0 off 1 blue 2 green 3 viper (uicontrast=), -1: not known
	int		vload[SIDECAR_UI_TRACKS];	// 0.5.1 HOME: voice v's render time, tenths of a percent of one render core, -1 not known
	unsigned char	vmuted[SIDECAR_UI_TRACKS];	// 1: the voice guard muted it (HOME's voice tile in trouble)
	unsigned	poly;				// UX review S1: bit v - voice v plays a poly track (a POLY badge on HOME)
	int		pattern;			// UX review T1: the Rytm's pattern 0..127 (-1 not known) and transport (0 stop,
	int		transport;			// 1 play, 2 pause): HOME's NOW panel
	int		bpm10;				// the Rytm's tempo x 10 (1215: 121.5 BPM), 0: not known (the header strip at 1024x600 and up)
	int		touch_cal;			// 1: the touch is calibrated (touchcal=, Settings > Display), 0: the default
	int		temp_c;				// the SoC's temperature, 0: not known
	int		temp_warn;			// 1: the temperature warning is on (80 C up, off below 75 C: pi/engine/thermal.h): a banner
	int		clock_low_mhz;			// the ARM clock Circle's throttle lowered it to (thermal.h clock_low_mhz), 0: not lowered
	int		lfo_full;			// 0.5.0 LFO FINAL: 1 the Rytm link is full (core/lfo.h link_full): a banner, "RYTM LINK
							// FULL: LFOs update slower" (the supply's and the temperature's warnings win)
	int		cpu_mhz;			// the CPU clock setting (Settings > System: 1500 / 1200 / 1000), 0: not known
	int		fx_engine;			// UX phase 1 item 1d: who plays the Rytm's delay and reverb (core/ui/fx_words.h;
							// core/mod/scmode.h extras): 1 the Sidecar, 0 the Rytm, -1 not known
	// Settings > Offload and the header's FX badge (pi/engine/bridge.h offload_ui; core/mod/scmode.h ui_view). A switch sends
	// the console's scmode= line, as the PROJECT page's keys and the web page's Settings > Project card do (one path)
	int		fx_offload;			// the project's FX OFFLOAD switch: 1 on, 0 off, -1 not known
	int		sample_offload;			// the project's SAMPLE OFFLOAD switch: 1 on, 0 off
	int		fx_gate;			// the Rytm's own FX: 1 closed (the Sidecar plays them), 0 open, 2 asking, -1 no Rytm
	int		fx_why;				// why FX OFFLOAD cannot go on: 0 nothing, 1 a newer Rytm build, 2 stockfx=1, 3 usb mirror
	int		fx_stopped;			// 1: the transport is stopped, the FX switch may change (else it is refused)
	int		sample_cap;			// 1: the Rytm's mod says S5, sample offload (caps3 bit 1); 0: the sample row is greyed
	int		offload_locked;			// 1: the project's mode file is a newer build's (a change is not saved)
	// the USB-C mode (Settings > Sound; pi/engine/usb_mode.h): 0 CLASS COMPLIANT, 1 OVERBRIDGE (the box passed through)
	int		usb_mode;			// the mode set
	int		usb_modes;			// bit m: mode m can run here (0: USB-C is not the Sidecar's device, cmdline gadget=)
	int		usb_shown;			// what the computer sees: 0 the Sidecar device, 1 the box, 2 a replug, -1 none
	// Settings > MIDI (0.5.0): the keyboards on the Pi (core/keys.h; the console's keys=..., /.rytm/keys.txt) and MIDI
	// learn (core/mod/learn.h), read the way the console's `keys` reads them
	int		keys_mode;			// 0 SELECTED (the Rytm's selected track), 1 CHANNEL (channel N plays track N)
	int		keys_auto;			// the Rytm's auto channel 1..16, 0: not known (before the engine's first state)
	int		keys_mac;			// 1: the computer's notes (USB-C) routed here, 0: straight to the Rytm
	char		keys_in[48];			// the USB-A devices by name, "MPKMINI, LAUNCHCONTROLXL" ("" none)
	char		keys_last[40];			// where the last key went, "MPKMINI > SD POLY" ("" none yet)
	int		learn_routes;			// MIDI-learn routes in use (-1: the file is a newer build's, locked)
	// the box in use (core/device): every page names it and its voices so; a change rebuilds the pages (once a boot, as a rule)
	const char	*box;				// its word for the user ("Rytm", "A4"), 0: "Rytm"
	const char	*voice[SIDECAR_UI_TRACKS];	// voice v's name for the user ("T1", "-" one it does not use), 0: the Rytm's (sidecar_vlabel.h)
	// the web update's full-screen notice (pi/engine/update.h notice()): "INSTALLING UPDATE" / "DO NOT POWER OFF", the trial's
	// countdown, "UPDATED TO x", "UPDATE FAILED"; "" in notice1: none
	char		notice1[40];
	char		notice2[40];
} sidecar_ui_status_t;

// A command line as the serial console takes it (":notes=1", without the colon): the caller runs it (CConsole::Command)
// and re-reads its state shortly after. Called from sidecar_ui's event handlers, on the thread that calls LVGL.
typedef void (*sidecar_ui_command_t) (const char *cmd, void *param);
void sidecar_ui_set_command (sidecar_ui_command_t fn, void *param);
// 0 home, 1 settings/Sound, 2 settings/Send FX, 3 settings/About, 4 SEQ (sidecar_seqed.h), 5 the Rytm pattern
// (sidecar_rytmpat.h), 6 settings/Display, 7 the WAVETABLE / GRANULAR machine view (sidecar_wgview.h; the host render shows each)
// 8 VOICE: the Rytm's selected track (sidecar_voice.h; rui1036b UP + T4 on the Rytm), 9 INSERT FX (sidecar_insfx.h;
// Settings > Send FX > Inserts, or UP + T5 on the Rytm), 10 SONG (sidecar_song.h; SONG RECORD; UP + T6),
// 11 REC (sidecar_rec.h: the Overbridge recorder; UP + T7 on the Rytm, or a tap on the home page's REC status),
// 12 SCOPE (sidecar_scope.h; UP + T9, or a tap on VOICE's scope), 13 SIDECAR STATUS (sidecar_status.h; UP + T10, or a tap
// on the home page's ENGINE / Status panel), 14 PROJECT (sidecar_project.h: project bundles; a tap on
// the home page's PROJECT panel), 15 POOL (sidecar_wgview.h's POOL page: the three pool lists; Settings > Pool, or the
// machine view's ALL POOLS), 16 SERVICE (settings), 17 CHOP (sidecar_chop.h: a CHOP voice's page; VOICE on a CHOP track), 18 PRESET (sidecar_preset.h: the POOL page's JUNO / 6-OP FM tabs),
// 21 SAMPLE EDIT (sidecar_sedit.h: shown while the sample editor has an edit open), 22 XY PAD (sidecar_xy.h: Send FX > XY),
// 23 settings/MIDI (0.5.0: the keyboards' route, auto channel, computer notes; MIDI learn's routes),
// 24 HOME > Perform (0.5.1: the XY pad with HOLD and SETUP, the targets, kill tails and REC; sidecar_xy.h's second pad),
// 25 LOOP (the master looper), 26 settings/Offload (FX OFFLOAD and SAMPLE OFFLOAD, the header's FX badge opens it); page 0 is
// HOME > Overview
void sidecar_ui_show (int page);
// The remote UI's app (docs/remote-ui.md) feeds only some pages: a page it does not feed (on 0) shows "NOT IN THE REMOTE YET" over its
// content, and its navigation key / sub-page pill is greyed (a section's key only when none of its pages is fed). Every page is fed
// until this says otherwise; the Pi's own screen never calls it.
void sidecar_ui_page_enable (int page, int on);
int sidecar_ui_page_count (void);				// the pages there are (pages 0 .. count-1)
int sidecar_ui_nofeed_shown (void);				// the "not in the remote yet" panel is up (tests)
int sidecar_ui_nav_enabled (int i);				// navigation key i (0..7) is not greyed (tests)
// A computer started its USB network after the boot chose another network (net=auto): mode 1 asks "restart to use it?" (RESTART /
// NOT NOW), 2 says the unit did not restart (the card's saves did not settle), 0 hides it; idempotent, cheap when unchanged. The tap
// is taken with _take: 0 none, 1 RESTART, 2 NOT NOW / OK. _hit: the keys' middles (tests): 0 RESTART, 1 NOT NOW; 1: given
void sidecar_ui_latenet (int mode);
int sidecar_ui_latenet_take (void);
int sidecar_ui_latenet_hit (int what, int *x, int *y);
// UX review N3: the Rytm's UP held alone: the UP + T map over the screen (0: gone); cheap when unchanged
void sidecar_ui_combo_map (int on);
int sidecar_ui_combo_map_shown (void);
const char *sidecar_ui_banner (void);				// the warning banner's text while it is shown (the supply's, the temperature's, the link-full), else 0 (tests)
int sidecar_ui_banner_close (int *x, int *y);			// 1: the supply warning's close key is shown, at x, y (its middle, UI coordinates; tests)
void sidecar_ui_banner_reopen (void);				// forget the closed supply warning (tests: a new boot)
int sidecar_ui_page (void);					// the page shown
int sidecar_ui_nav_lit (void);					// the navigation key lit for it (-1: none; tests)
// rui1052: navigation key i (0..7 top to bottom), its page's name in the device's table and the caption painted on the
// key ("T1"; "" when the device has no key for that page) - the tests hold the two to the same order (pi/ui/host/shot.c)
const char *sidecar_ui_nav_page (int i);
const char *sidecar_ui_nav_key (int i);
void *sidecar_ui_home_obj (int what);	// the object behind a home_hit number (the host's checks; 17: the header's Rytm text)
int sidecar_ui_home_hit (int what, int *x, int *y);		// HOME's tiles (tests): 0..7 voices, 8 Now, 9 XY, 10 / 11 send FX, 12 recorder, 13 health, 14 links, 15 Perform's REC, 16 its Kill tails; 1: given
unsigned sidecar_ui_taps (void);				// the touch test's TAP count (tests)
int sidecar_ui_touch_test_shown (void);				// HOME shows the touch test (until the first tap)

// The caller creates LVGL's display at the screen's (physical) size; sidecar_ui_create then sets the theme's resolution
// (OLED: half of it, 400x240 dots on 800x480: docs/UI-THEMES.md) and builds the pages. Each flush then carries UI
// pixels: the caller expands them by sidecar_ui_dot () (sidecar_dot_expand, at sidecar_ui_origin ()) and divides its
// pointer's coordinates the same way (sidecar_ui_to_ui).
void sidecar_ui_create (void);					// on lv_screen_active ()
// The theme (THEME_OLED / THEME_SIDECAR): the screen is rebuilt and redrawn at once (core 0's loop only: a few ms of
// object creation plus one full redraw; nothing on the audio cores). A tap on Settings > Display > UI style calls it
// and sends "uistyle=oled|sidecar|guide" (GRID; stored in /.rytm/display.txt); a status with another ui_style calls it too.
void sidecar_ui_style (int style);
int sidecar_ui_get_style (void);
int sidecar_ui_dot (void);					// physical pixels a UI pixel now: 1 or SIDECAR_DOT
void sidecar_ui_origin (int *x, int *y);			// where the UI's pixel 0,0 is on the screen (the dot grid centred)
void sidecar_ui_to_ui (int *x, int *y);				// screen -> UI coordinates (clamped)
int sidecar_ui_bright (void);					// OLED: the dots' brightness for the expansion, 0..256
								// (SIDECAR: 256, a black layer dims the picture)
void sidecar_ui_status (const sidecar_ui_status_t *s);		// labels change only when their text does
// The box in use, as the last status said (the Rytm before one): its word ("Rytm", "A4"; upper: "RYTM", "A4") and its voices'
// names, for every page. A box with its own names lists its voices in their order; the Rytm's in its track order.
const char *sidecar_ui_box (void);
const char *sidecar_ui_box_up (void);
const char *sidecar_ui_voice (int v);				// voice v's name ("BD", "T1")
int sidecar_ui_voice_at (int n);				// the n-th place in a list of the voices: its voice
int sidecar_ui_voice_pos (int v);				// voice v's place in that list
int sidecar_ui_scope_name (void);				// SCOPE's name in the header follows its view (SCOPE, SPECTRUM); 1: the header has one (from 1024x600, not the OLED)
int sidecar_ui_box_names (void);				// 1: the box has its own voices' names (not the Rytm's)
void sidecar_ui_touch (int pressed, int raw_x, int raw_y, int x, int y);	// the calibration readout
// Settings > Offload (page 26) and the header's FX badge, for the tests: _hit gives a control's middle (UI coordinates; 0 the FX
// switch's ON, 1 its OFF, 2 the sample switch's ON, 3 the badge); 1: given. _msg: the refusal's message shown ("" none); _badge:
// the badge's text and dimmed (asking); _sample_enabled: the sample switch takes taps
int sidecar_ui_offload_hit (int what, int *x, int *y);
const char *sidecar_ui_offload_msg (void);
const char *sidecar_ui_badge (int *dimmed);
int sidecar_ui_offload_sample_enabled (void);
int sidecar_ui_badge_shown (void);				// the header's FX badge is shown (OLED: HOME and the settings only)
// 0.6.1: the second finger (the display's touch id 1), UI coordinates; first_down: the first finger is down. The XY page
// takes it while it shows (sidecar_xy_touch2: its keys while the pad drags), else the SEQ page's pinch (only with the first down)
void sidecar_ui_touch2 (int down, int first_down, int x, int y);
// Settings > Display > CALIBRATE (touch_cal.h): the 4 crosses over everything; each release on one takes its raw values,
// then "touchcal=X0,X1,Y0,Y1,SWAP" is sent (RESET: "touchcal=off"). The step 0..3 shown, -1: not calibrating (tests)
void sidecar_ui_touch_cal_start (void);
int sidecar_ui_touch_cal_step (void);
// The picture's brightness, 10..100 %: a black layer over everything (software dimming: the 5" HDMI (H) panel's
// backlight has no software control without a hardware change). Applied at once; 100: no layer.
void sidecar_ui_dim (int percent);

#ifdef __cplusplus
}
#endif

#endif
