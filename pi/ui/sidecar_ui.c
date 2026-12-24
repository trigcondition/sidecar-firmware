// pi/ui/sidecar_ui.c - see sidecar_ui.h. The home page (the 8 voices, the engine's state, the project's user machines, the
// Sidecar's address or a touch test), the settings pages (Sound: the web page's controls; Send FX: read only + kill
// tails; Display: UI style, screensaver, touch test, brightness; About), and the frame around the pattern pages (SEQ,
// RYTM: sidecar_seqed.c, sidecar_rytmpat.c). Each page is laid out per theme (docs/UI-THEMES.md):
//   OLED     400x240 dots (512x300 on 1024x600, 640x360 on 1280x720): a dithered title bar a page, the content left, a fixed navigation
//            column right (HOME / SEQ / PAT / SONG / SET)
//   SIDECAR  800x480 (or 1024x600, 1280x720): the header band, the pages below it on cards, in the "UV night" palette;
//            the T1..T8 keys a rail at the right edge from 1024x600 (TH->nav), a row in the header at 800x480
// The 1024x600 layouts are the 800x480 ones with what the screen adds (TH->dx, dy) given to the panels that grow; 1280x720
// the same with the base in LU (sidecar_theme.h: 5/4, bigger faces and keys).
// Both build the same objects (s_*), so the status update below is one code path. Every control sends a console
// command through the caller (sidecar_ui_set_command) and shows the state the caller reads back.
#include "touch_cal.h"
#include "sidecar_ui.h"
#include "sidecar_theme.h"
#include "sidecar_vlabel.h"
#include "lvgl.h"			// the LVGL tree's root (pi/lvgl-test/Makefile, host/Makefile)
#include "src/misc/lv_area_private.h"	// lv_area_intersect, l->_clip_area (the link banner)
#include "sidecar_seqed.h"		// page 4: the touch pattern editor (docs/TOUCH-EDITOR.md)
#include "sidecar_rytmpat.h"		// page 5: the Rytm pattern, read only
#include "sidecar_wgview.h"		// page 7: WAVETABLE / GRANULAR, the machine view
#include "sidecar_voice.h"		// page 8: VOICE, the Rytm's selected track (rui1036b: UP + T4)
#include "sidecar_insfx.h"		// page 9: INSERT FX, a voice's inserts and sends (fx-ins)
#include "sidecar_mfx.h"		// MASTER FX
#include "sidecar_morph.h"		// page 20: MORPH (0.5.0 scenes: the pads, a scene's locks, the crossfader)
#include "sidecar_loop.h"		// page 25: LOOP (0.5.0 the master looper: grabs, STOP, KEEP, BAL / LEV; core/loop)
#include "sidecar_xy.h"		// page 22: XY PAD (0.5.0: the touchscreen as an XY controller, core/mod/xypad.h)
#include "sidecar_song.h"		// page 10: SONG, SONG RECORD's timeline (core/song)
#include "sidecar_rec.h"		// page 11: REC, the Overbridge multitrack recorder (UP + T7, the home page's REC status)
#include "sidecar_scope.h"		// page 12: SCOPE, an Overbridge channel's trace and the meters (UP + T9, VOICE's scope)
#include "sidecar_status.h"		// page 13: SIDECAR STATUS (UP + T10, the home page's ENGINE / Status panel)
#include "../../core/sidecar_features.h"	// SIDECAR_MORPH (0.5.0: the scene morph is off)
#include "../../core/ui/fx_words.h"	// UX phase 1 item 1: who plays the Rytm's delay and reverb, in words (one table)
#include "../../core/ui/page_keys.h"	// the device's shortcuts (the captions, the map): one table, device-agnostic
#include "sidecar_project.h"		// page 14: PROJECT (project bundles: a tap on the home page's PROJECT panel)
#include "sidecar_preset.h"		// page 18: PRESET, the POOL page's JUNO / 6-OP FM lists (the preset index; the pool tabs 4 and 5)
#include "sidecar_chop.h"		// page 17: CHOP, the slice machine's page (a CHOP voice's VOICE page; core/chop)
#include "sidecar_sedit.h"		// page 21: SAMPLE EDIT, the sample editor's touch view (core/samp/sedit.h; shown while an edit is open)
					// page 15: POOL, the three pool lists (sidecar_wgview.c's POOL page: Settings > Pool, ALL POOLS)
#include <string.h>
#include <stdlib.h>

enum { SEG_NOTES, SEG_OUT, SEG_MAC, SEG_VOICE, SEG_MACH, SEG_DRONE, SEG_SAVER, SEG_STYLE, SEG_LOOK, SEG_CONTRAST, SEG_CLOCK, SEG_USB, SEG_KEYS, SEG_KEYSMAC, SEG_FXOFF, SEG_SMPOFF, SEG_SUB, SEG_N = SEG_SUB + 8 };	// SEG_SUB + section: that section's sub-page row (0.5.1)
enum { PG_HOME, PG_SOUND, PG_FX, PG_ABOUT, PG_SEQ, PG_RYTM, PG_DISPLAY, PG_MACH, PG_VOICE, PG_INS, PG_SONG, PG_REC, PG_SCOPE, PG_STATUS, PG_PROJECT, PG_POOL,
       PG_SERVICE, PG_CHOP, PG_PRESET, PG_MFX, PG_MORPH, PG_SEDIT, PG_XY, PG_MIDI, PG_PERFORM, PG_LOOP, PG_OFFLOAD, PG_N };	// SERVICE (UX review T18): FIFO and the test drone, out of the musician's Sound page; the tab is called System: the CPU clock too

// Pool: the POOL page (the three lists, sidecar_wgview.h), a page of its own
static const char *const kOnOff[] = {"Off", "On", ""};
static const char *const kOutMap[] = {"Main", "Tracks", ""};
static const char *s_VoiceMap[9], *s_VoiceMap2[10];	// the voices' keys in list order (voice_maps: the box's names)
#define N_MACH 7	// MD in DIGIDRUM's (DD's) place since 2026-10-29
static const char *const kMachMap[] = {"PLAITS", "JUNO", "FM", "DAISY", "DSPS", "GRAIN", "MD", ""};
static const char *const kMachMap2[] = {"PLAITS", "JUNO", "FM", "DAISY", "\n", "DSPS", "GRAIN", "MD", ""};
static const char *const kMachCmd[N_MACH] = {"plaits", "juno", "fm", "daisy", "dsps", "grain", "md"};	// notemach=V:NAME
static const char *const kDroneMap[] = {"Off", "This voice", "All", ""};
static const char *const kDroneMap2[] = {"Off", "Voice", "All", ""};
static const char *const kSaverMap[] = {"Off", "15 min", "1 h", "4 h", ""};
static const int kSaverMin[4] = {0, 15, 60, 240};		// screensaver=MIN
static const char *const kClockMap[] = {"1500 MHz", "1200 MHz", "1000 MHz", ""};	// Settings > System: cpumhz= (pi/engine/cpuclock.h)
static const int kClockMHz[3] = {1500, 1200, 1000};
static const char *const kUsbMap[] = {"Class compliant", "Overbridge", ""};	// Settings > Sound: usbmode= (pi/engine/usb_mode.h)
static const char *const kUsbMap2[] = {"Class", "Overbridge", ""};			// (OLED: the narrow panel)
static const char *const kUsbCmd[2] = {"usbmode=class", "usbmode=overbridge"};
static const char *const kKeysMap[] = {"Selected track", "By channel", ""};	// Settings > MIDI: keys= (core/keys.h)
static const char *const kKeysMap2[] = {"Selected", "Channel", ""};			// (OLED)
static const char *const kStyleMap[] = {"OLED", "Sidecar", "Grid", ""};
static const char *const kStyleCmd[3] = {"uistyle=oled", "uistyle=sidecar", "uistyle=guide"};
static const char *const kLookMap[] = {"Studio", "Stage", ""};	// L1: the OLED look
static const char *const kContrastMap[] = {"Standard", "High blue", "High green", "Viper", ""};	// 0.5.1: the SIDECAR theme's high contrast
static const char *const kContrastCmd[4] = {"uicontrast=off", "uicontrast=blue", "uicontrast=green", "uicontrast=viper"};
static const char *const kSendName[SIDECAR_UI_SENDS] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
static const char *const kAboutName[8] = {"Web page", "Address", "IP", "Web server", "Link", "USB-C", "Version", "Libraries"};

// ---- the objects (both themes build all of them)
static lv_obj_t *s_Strip;			// C: the header's pixel status strip
static lv_obj_t *s_Title, *s_Rytm, *s_Blocks, *s_Underruns;
static lv_obj_t *s_NowPat, *s_NowTr, *s_NowRec, *s_Health;	// HOME > Overview: Now, the recorder, the health line
static lv_obj_t *s_Project, *s_USlot[5];	// (the project's name; s_USlot: the user slots' state, the health line reads it)
static char s_UText[5][24];
static int s_UState[5] = {-1, -1, -1, -1, -1};
static uint32_t s_UErrT0[5];
static lv_timer_t *s_UTimer;

static lv_obj_t *s_Track[SIDECAR_UI_TRACKS];
static lv_obj_t *s_Load[SIDECAR_UI_CORES];
static lv_obj_t *s_Dot;
static lv_obj_t *s_Touch2, *s_Taps2;
static lv_obj_t *s_Map;				// the UP + T map (N3)
static lv_obj_t *s_Stale;				// F2: a mirror page while the Rytm is not connected
static int s_nMap;			// Settings > Display's touch test (UX review T1)
// UX review N1: one navigation for both themes, mirroring the device's page requests (each key captioned with its key
// from the device's table, core/ui/page_keys.h: the Rytm's UP + T1..T13). rui1052: the table's first eight rows are
// this column, in this order, so the captions read T1..T8 top to bottom. OLED: the column at the right edge; SIDECAR: a
// rail at the right edge from 1024x600, a row in the header at 800x480.
enum { NAV_HOME, NAV_SEQ, NAV_PAT, NAV_VOICE, NAV_FX, NAV_SONG, NAV_REC, NAV_SET, NAV_N };
static const char *const kNavName[NAV_N] = {"HOME", "SEQ", "PAT", "VOICE", "FX", "SONG", "REC", "SET"};
static const char *const kNavPage[NAV_N] = {"HOME", "SEQ", "PAT", "VOICE", "FX", "SONG", "REC", "SET"};	// the table's names
static const char *nav_t (int i)		// its caption ("T11"; "" when the device has no key for it)
{
	static char b[NAV_N][8];
	const sc_page_key_t *k = sc_page_of_name (kNavPage[i]);
	if (k) lv_snprintf (b[i], sizeof b[i], "%s%d", sc_keymap ()->map_key, k->code); else b[i][0] = 0;
	return b[i];
}
// 0.5.1: every section has a row of sub-pages under the header (44 px keys); the first is where the T key lands, the section
// remembers the last one used. SEQ and PAT have none here: their pages carry their own row (the tracks, the pattern's pages).
// A pill is a page, SONG's Setup and REC's Takes are a view of theirs.
static const char *const kHomeMap[] = {"Overview", "Status", "Project", "Perform", ""};
static const int kHomePg[] = {PG_HOME, PG_STATUS, PG_PROJECT, PG_PERFORM};
static const char *const kVoiceMap[] = {"Sound", "Insert", "Source", "Scope", ""};
static const int kVoicePg[] = {PG_VOICE, PG_INS, PG_MACH, PG_SCOPE};
// FX's sub-pages: Morph (0.5.0) and Loop (0.5.2) are out with SIDECAR_MORPH / SIDECAR_LOOPER 0 (core/sidecar_features.h)
#if SIDECAR_MORPH
#define FX_MORPH_N	"Morph",
#define FX_MORPH_P	PG_MORPH,
#else
#define FX_MORPH_N
#define FX_MORPH_P
#endif
#if SIDECAR_LOOPER
#define FX_LOOP_N	"Loop",
#define FX_LOOP_P	, PG_LOOP
#else
#define FX_LOOP_N
#define FX_LOOP_P
#endif
static const char *const kFxMap[] = {"Sends", "Master", FX_MORPH_N "XY", FX_LOOP_N ""};
static const int kFxPg[] = {PG_FX, PG_MFX, FX_MORPH_P PG_XY FX_LOOP_P};
static const char *const kSongMap[] = {"Timeline", "Setup", ""};
static const int kSongPg[] = {PG_SONG, PG_SONG};
static const char *const kRecMap[] = {"Record", "Takes", ""};
static const int kRecPg[] = {PG_REC, PG_REC};
static const char *const kSetMap[] = {"Sound", "MIDI", "Display", "Pool", "System", "Offload", "About", ""};	// Offload: FX / SAMPLE OFFLOAD (the header's FX badge opens it)
static const int kSetPg[] = {PG_SOUND, PG_MIDI, PG_DISPLAY, PG_POOL, PG_SERVICE, PG_OFFLOAD, PG_ABOUT};
typedef struct { const char *const *map; const int *page; int n; } sub_t;
#define SUB(m, p)	{m, p, (int) (sizeof p / sizeof *p)}
static const sub_t kSub[NAV_N] = {SUB (kHomeMap, kHomePg), {0, 0, 0}, {0, 0, 0}, SUB (kVoiceMap, kVoicePg), SUB (kFxMap, kFxPg),
				  SUB (kSongMap, kSongPg), SUB (kRecMap, kRecPg), SUB (kSetMap, kSetPg)};
static int s_nSub[NAV_N];				// each section's last pill

// N3: the map's text from the same table (the device's modifier + each page request, then its combos with a map
// text), two columns (two labels: the SIDECAR font is proportional). Each entry's first word is the key, as on the
// Rytm; SIDECAR writes the page's words in its case ("T6 Insert FX"): a word of up to three letters is an abbreviation
// and stays (SEQ, PAT, FX), a plural of one gets a small s (LFOs).
static void map_word (char *d, const char *s, int mixed)
{
	for (int w = 0; *s; w++)
	{
		int len = 0;
		while (s[len] && s[len] != ' ') len++;
		int stem = len >= 2 && s[len - 1] == 'S' && len - 1 <= 3 ? len - 1 : len;
		for (int k = 0; k < len; k++)
		{
			int low = mixed && w && k && s[k] >= 'A' && s[k] <= 'Z' && (len > 3 ? stem == len || k == len - 1 : 0);
			d[k] = low ? (char) (s[k] + 32) : s[k];
		}
		d += len, s += len;
		if (*s == ' ') *d++ = *s++;
	}
	*d = 0;
}
static void map_cols (int mixed, char *c1, char *c2, int cap)	// c1: the title and the left column; c2 the right
{
	const sc_keymap_t *m = sc_keymap ();
	char col[24][24];
	int n = 0;
	for (int i = 0; i < m->npages && n < 24; i++)
	{
		char b[24];
		lv_snprintf (b, sizeof b, "%s%d %s", m->map_key, m->pages[i].code, m->pages[i].name);
		map_word (col[n++], b, mixed);
	}
	for (int i = 0; i < m->ncombos && n < 24; i++) if (m->combos[i].map) map_word (col[n++], m->combos[i].map, mixed);
	int rows = (n + 1) / 2, a = lv_snprintf (c1, cap, mixed ? "%s + key on the Rytm\n" : "%s + KEY ON THE RYTM\n", m->modifier);
	int b = lv_snprintf (c2, cap, "\n");
	for (int r = 0; r < rows; r++)
	{
		a += lv_snprintf (c1 + a, cap - a, "\n%s", col[r]);
		if (r + rows < n) b += lv_snprintf (c2 + b, cap - b, "\n%s", col[r + rows]);
	}
}
static lv_obj_t *s_Home, *s_Pages, *s_Pg[PG_N], *s_Nav[NAV_N], *s_SetTitle;
static lv_obj_t *s_PageName;			// SIDECAR's header from 1024x600: the page's name in the dot font
static const char *const kPageName[PG_N] = {"HOME", "SOUND", "SEND FX", "ABOUT", "SEQ", "PAT", "DISPLAY", "MACHINE", "VOICE",
	"INSERT FX", "SONG", "REC", "SCOPE", "STATUS", "PROJECT", "POOL", "SYSTEM", "CHOP", "PRESET", "MASTER FX", "MORPH", "EDIT", "XY PAD", "MIDI", "PERFORM", "LOOP", "OFFLOAD"};
static lv_obj_t *s_UsbInfo;			// Settings > Sound: what USB-C is now, OVERBRIDGE's warning
static lv_obj_t *s_KeysAuto, *s_KeysIn, *s_KeysLast, *s_LearnInfo;	// Settings > MIDI
// Settings > Offload: FX OFFLOAD (the engine in words, the Rytm's gate, why it cannot go on, a refused change's message) and
// SAMPLE OFFLOAD (greyed until the Rytm's mod says S5, and while FX OFFLOAD is off: s5-plan Q7); the header's FX badge
static lv_obj_t *s_OffEngine, *s_OffGate, *s_OffWhy, *s_OffMsg, *s_OffSmpWhy, *s_OffSmpOnly, *s_OffSmpHint, *s_Badge;
static char s_OffMsgText[48];				// the message shown ("" none): kept until the cause goes or the next tap
static char s_BadgeText[12];
static int s_bBadgeDim, s_bSmpOn;
static int s_nAutoLocal;				// the auto channel the - / + keys asked for (0: none waits)
static uint32_t s_AutoAt;				// when (lv_tick): held until the engine's state says so, or 1 s
static lv_obj_t *s_Seg[SEG_N], *s_FifoVal, *s_DroneInfo, *s_FxName[2], *s_FxRoute[2], *s_Bar[2][SIDECAR_UI_SENDS], *s_Kill;
static lv_obj_t *s_Bw[2][2];	// 0.5.0: FX k's return filter, BASE / WIDTH as dials (read only: the Rytm's SEND FX knobs G / H)
static lv_obj_t *s_About[8], *s_Bright, *s_BrightVal, *s_Dim, *s_Power;
static char s_Banner[96];				// the warning banner's text (s_Power draws it itself: tests read it here)
// The supply warning's close key (an x at the banner's right end, the top layer): a tap hides that warning for the rest
// of this boot - s_PowerShut keeps the text it closed (never reset: RAM, so a restart that still finds the supply weak
// shows it once again); another text (another supply, the warning changed) shows the banner again. HOME's Health line
// keeps saying it while it lasts. The temperature banner has no close key: it changes with the heat and wants a look.
static lv_obj_t *s_PowerX;
static char s_PowerShut[48];

// ---- state (kept across a theme switch)
static int s_nStyle = THEME_OLED, s_nBuilt, s_nStyleSeen = -1;
static int s_PhysW, s_PhysH;				// the screen's size (the display as the caller created it)
static int s_nNavLit = -1;				// the navigation key lit now (-1: none)
static int s_nTouchShown = 1, s_nTouchSeen = -1, s_bTouchDown;	// the touch test shown now; the caller's last value (-1: none yet)
static unsigned s_nTaps;
static int s_nRytm = -1, s_nPage, s_nPoolFrom = PG_HOME;
static sidecar_ui_command_t s_Cmd;
static void *s_CmdParam;
static sidecar_ui_status_t s_St;			// the last state given: the voice selector and a rebuild re-read it
static int s_bHaveSt;
// the box in use (sidecar_ui_status_t box / voice): the Rytm until a status names another
static char s_Box[24] = "Rytm", s_BoxUp[24] = "RYTM", s_VName[SIDECAR_UI_TRACKS][8];
static int s_bVNames;					// 1: s_VName holds the box's own names
const char *sidecar_ui_box (void) { return s_Box; }
const char *sidecar_ui_box_up (void) { return s_BoxUp; }
const char *sidecar_ui_voice (int v) { return s_bVNames ? s_VName[v & 7] : kVoiceName[v & 7]; }
int sidecar_ui_voice_at (int n) { return s_bVNames ? n & 7 : kVoiceOrder[n & 7]; }
int sidecar_ui_voice_pos (int v) { return s_bVNames ? v & 7 : kVoicePos[v & 7]; }
int sidecar_ui_box_names (void) { return s_bVNames; }
// a status's box taken: 1 when its word or its voices' names changed (the pages built with the old ones)
static int box_take (const sidecar_ui_status_t *s)
{
	const char *w = s->box && s->box[0] ? s->box : "Rytm";
	int own = 0, changed = strncmp (w, s_Box, sizeof s_Box - 1) != 0;
	for (int v = 0; v < SIDECAR_UI_TRACKS; v++) if (s->voice[v]) own = 1;
	if (own != s_bVNames) changed = 1;
	for (int v = 0; own && v < SIDECAR_UI_TRACKS; v++)
		if (strncmp (s->voice[v] ? s->voice[v] : "-", s_VName[v], sizeof s_VName[v] - 1)) changed = 1;
	if (!changed) return 0;
	lv_snprintf (s_Box, sizeof s_Box, "%s", w);
	for (int i = 0; i < (int) sizeof s_BoxUp; i++) s_BoxUp[i] = s_Box[i] >= 'a' && s_Box[i] <= 'z' ? s_Box[i] - 32 : s_Box[i];
	s_bVNames = own;
	for (int v = 0; v < SIDECAR_UI_TRACKS; v++) lv_snprintf (s_VName[v], sizeof s_VName[v], "%s", own && s->voice[v] ? s->voice[v] : "-");
	return 1;
}
static void voice_maps (void)
{
	for (int i = 0, k = 0; i < 8; i++)
	{
		s_VoiceMap[i] = sidecar_ui_voice (sidecar_ui_voice_at (i));
		if (i == 4) s_VoiceMap2[k++] = "\n";
		s_VoiceMap2[k++] = s_VoiceMap[i];
	}
	s_VoiceMap[8] = s_VoiceMap2[9] = "";
}
static int s_nVoice;					// the voice the machine and drone controls act on
static unsigned s_nFifo = 96;
static int s_nDim = 100;
static int s_Sel[SEG_N];				// the checked item of each segmented control, -2: not set yet

static int oled (void) { return s_nStyle == THEME_OLED; }
static void command (const char *c) { if (s_Cmd) s_Cmd (c, s_CmdParam); }
static void set_text (lv_obj_t *l, const char *t) { if (l) th_label_set (l, t); }
int sidecar_ui_scope_name (void)
{
	if (s_PageName && s_nPage == PG_SCOPE) set_text (s_PageName, sidecar_scope_spectrum () ? "SPECTRUM" : kPageName[PG_SCOPE]);
	return s_PageName != 0;
}

static lv_obj_t *label (lv_obj_t *parent, int x, int y, const lv_font_t *f, uint32_t color, const char *text)
{
	return th_label (parent, x, y, f, color, text);
}

static lv_obj_t *label_w (lv_obj_t *parent, int x, int y, int w, const lv_font_t *f, uint32_t color, const char *text)
{
	lv_obj_t *l = th_label (parent, x, y, f, color, text);
	lv_obj_set_width (l, w);
	lv_label_set_long_mode (l, LV_LABEL_LONG_MODE_CLIP);
	return l;
}

static void seg_set (int id, int idx)		// only a change reaches LVGL
{
	if (!s_Seg[id] || s_Sel[id] == idx) return;
	th_seg_set (s_Seg[id], idx);
	s_Sel[id] = idx;
}

static void seg_cb (lv_obj_t *m, int i, void *ud);
static lv_obj_t *seg (lv_obj_t *parent, int id, int x, int y, int w, int h, const char *const *map, int kind)
{
	lv_obj_t *m = th_seg (parent, x, y, w, h, map, kind, seg_cb, (void *) (intptr_t) id);
	s_Seg[id] = m;
	s_Sel[id] = -2;
	return m;
}

// ---- the touch test

static void tap_cb (lv_obj_t *o, int i, void *ud)
{
	(void) o; (void) i; (void) ud;
	char b[24];
	lv_snprintf (b, sizeof b, oled () ? "TAPS %u" : "taps: %u", ++s_nTaps);
	set_text (s_Taps2, b);
}

static void touch_view (int shown)		// HOME's touch test is the dot under the first finger (Settings > Display keeps the test)
{
	s_nTouchShown = shown;
	if (!shown) lv_obj_add_flag (s_Dot, LV_OBJ_FLAG_HIDDEN);
}

// ---- the touch calibration (Settings > Display > CALIBRATE; touch_cal.h): a cross at each of the 4 targets in turn, the
// raw values at each release taken; then "touchcal=X0,X1,Y0,Y1,SWAP" (stored in /.rytm/display.txt). Over everything
// (the top layer, clickable: no control below gets the touches). A release on the CANCEL box in the middle ends it.

static lv_obj_t *s_CalOv, *s_CalH, *s_CalV, *s_CalText, *s_CalCancel, *s_CalState;
static int s_nCalStep = -1, s_bCalDown, s_CalRaw[TOUCH_CAL_POINTS][2], s_nCalCal = -1;

static void cal_cancel_area (int *x, int *y, int *w, int *h)	// UI coordinates
{
	*w = LU (oled () ? 80 : 180); *h = LU (oled () ? 24 : 56);
	*x = (TH->w - *w) / 2; *y = (TH->h - *h) / 2 + (LU (oled () ? 30 : 70));
}

static void cal_show (const char *msg)
{
	int fx, fy, r = LU (oled () ? 12 : 24);
	touch_cal_target (s_nCalStep, &fx, &fy);
	int cx = TH->w * fx / 1000, cy = TH->h * fy / 1000;
	lv_obj_set_pos (s_CalH, cx - r, cy);
	lv_obj_set_pos (s_CalV, cx, cy - r);
	char b[96];
	lv_snprintf (b, sizeof b, oled () ? "%sTOUCH THE CROSS (%d OF 4)" : "%sTouch the cross (%d of 4)", msg, s_nCalStep + 1);
	set_text (s_CalText, b);
}

// ---- the web update's notice: over every page (docs/web-update.md), it takes the touches while it is up
static lv_obj_t *s_NoteOv, *s_Note1, *s_Note2;
static void notice_apply (const sidecar_ui_status_t *s)
{
	if (!s_nBuilt) return;
	if (!s->notice1[0])
	{
		if (s_NoteOv) lv_obj_add_flag (s_NoteOv, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	if (!s_NoteOv)
	{
		s_NoteOv = th_box (lv_layer_top (), 0, 0, TH->w, TH->h);
		lv_obj_set_style_bg_color (s_NoteOv, lv_color_hex (oled () ? 0x000000 : TH->bg), 0);
		lv_obj_set_style_bg_opa (s_NoteOv, LV_OPA_COVER, 0);
		lv_obj_add_flag (s_NoteOv, LV_OBJ_FLAG_CLICKABLE);		// the touches stop here
		int tw = TH->w - 2 * LU (20);
		s_Note1 = label_w (s_NoteOv, LU (20), TH->h / 2 - (oled () ? LU (30) : LU (60)), tw, oled () ? TH->f_body : TH->f_title, TH->ink, "-");
		lv_obj_set_style_text_align (s_Note1, LV_TEXT_ALIGN_CENTER, 0);
		s_Note2 = label_w (s_NoteOv, LU (20), TH->h / 2 - (oled () ? LU (6) : LU (10)), tw, oled () ? TH->f_micro : TH->f_small, TH->dim, "-");
		lv_obj_set_style_text_align (s_Note2, LV_TEXT_ALIGN_CENTER, 0);
	}
	set_text (s_Note1, s->notice1);
	set_text (s_Note2, s->notice2);
	lv_obj_remove_flag (s_NoteOv, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground (s_NoteOv);
}

// ---- a computer started its USB network after the boot (net=auto): "restart to use it?" (pi/engine/usbnet_cfg.h LatePrompt).
// mode 1 asks (RESTART / NOT NOW), mode 2 says the card's work did not settle so the unit did not restart (OK); 0 hides it. The
// answer is taken by the caller (sidecar_ui_latenet_take: 1 RESTART, 2 NOT NOW / OK); this page never reboots anything itself.
static lv_obj_t *s_LateOv, *s_LateT1, *s_LateT2, *s_LateYes, *s_LateNo;
static int s_nLateMode, s_nLateAns;
static void late_cb (lv_obj_t *o, int i, void *ud) { (void) o; (void) i; s_nLateAns = (int) (intptr_t) ud; }
static void late_geom (int *yx, int *nx, int *ky, int *kw, int *kh)
{
	*kw = LU (oled () ? 100 : 220), *kh = LU (oled () ? 28 : 60);
	*ky = TH->h / 2 + (oled () ? LU (20) : LU (50));
	*yx = TH->w / 2 - *kw - LU (oled () ? 8 : 16), *nx = TH->w / 2 + LU (oled () ? 8 : 16);
}
void sidecar_ui_latenet (int mode)
{
	if (mode == s_nLateMode && (mode == 0 || s_LateOv)) return;
	s_nLateMode = mode;
	if (mode == 0) { if (s_LateOv) lv_obj_add_flag (s_LateOv, LV_OBJ_FLAG_HIDDEN); s_nLateAns = 0; return; }
	if (!s_LateOv)
	{
		s_LateOv = th_box (lv_layer_top (), 0, 0, TH->w, TH->h);
		lv_obj_set_style_bg_color (s_LateOv, lv_color_hex (oled () ? 0x000000 : TH->bg), 0);
		lv_obj_set_style_bg_opa (s_LateOv, LV_OPA_COVER, 0);
		lv_obj_add_flag (s_LateOv, LV_OBJ_FLAG_CLICKABLE);		// the touches stop here
		int tw = TH->w - 2 * LU (20), yx, nx, ky, kw, kh;
		late_geom (&yx, &nx, &ky, &kw, &kh);
		s_LateT1 = label_w (s_LateOv, LU (20), TH->h / 2 - (oled () ? LU (40) : LU (80)), tw, oled () ? TH->f_body : TH->f_title, TH->ink, "-");
		lv_obj_set_style_text_align (s_LateT1, LV_TEXT_ALIGN_CENTER, 0);
		s_LateT2 = label_w (s_LateOv, LU (20), TH->h / 2 - (oled () ? LU (14) : LU (24)), tw, oled () ? TH->f_micro : TH->f_small, TH->dim, "-");
		lv_obj_set_style_text_align (s_LateT2, LV_TEXT_ALIGN_CENTER, 0);
		s_LateYes = th_key (s_LateOv, yx, ky, kw, kh, "RESTART", TH_KEY_DANGER, late_cb, (void *) (intptr_t) 1);
		s_LateNo = th_key (s_LateOv, nx, ky, kw, kh, "NOT NOW", TH_KEY, late_cb, (void *) (intptr_t) 2);
	}
	if (mode == 1)
	{
		set_text (s_LateT1, oled () ? "COMPUTER CONNECTED ON USB-C" : "Computer connected on USB-C");
		set_text (s_LateT2, oled () ? "RESTART TO USE IT? (THE SOUND STOPS FOR THE BOOT)" : "Restart to use it? The sound stops for the boot.");
		th_key_text (s_LateNo, "NOT NOW");
		lv_obj_remove_flag (s_LateYes, LV_OBJ_FLAG_HIDDEN);
	}
	else
	{
		set_text (s_LateT1, oled () ? "NOT RESTARTING" : "Not restarting");
		set_text (s_LateT2, oled () ? "THE CARD'S SAVES DID NOT FINISH IN TIME" : "The card's saves did not finish in time.");
		th_key_text (s_LateNo, "OK");
		lv_obj_add_flag (s_LateYes, LV_OBJ_FLAG_HIDDEN);
	}
	s_nLateAns = 0;
	lv_obj_remove_flag (s_LateOv, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground (s_LateOv);
}
int sidecar_ui_latenet_take (void) { int a = s_nLateAns; s_nLateAns = 0; return a; }
int sidecar_ui_latenet_hit (int what, int *x, int *y)		// tests: 0 RESTART's middle, 1 NOT NOW / OK's; 1: it is there
{
	if (!s_LateOv || lv_obj_has_flag (s_LateOv, LV_OBJ_FLAG_HIDDEN) || (what == 0 && s_nLateMode != 1)) return 0;
	int yx, nx, ky, kw, kh;
	late_geom (&yx, &nx, &ky, &kw, &kh);
	*x = (what ? nx : yx) + kw / 2, *y = ky + kh / 2;
	return 1;
}

static void cal_end (void)
{
	s_nCalStep = -1;
	s_bCalDown = 0;
	if (s_CalOv) lv_obj_delete (s_CalOv);
	s_CalOv = 0;
}

static void cal_cb (lv_obj_t *o, int i, void *ud)
{
	(void) o; (void) i; (void) ud;
	if (s_CalOv) return;
	lv_obj_t *top = lv_layer_top ();
	s_CalOv = th_box (top, 0, 0, TH->w, TH->h);
	lv_obj_set_style_bg_color (s_CalOv, lv_color_hex (oled () ? 0x000000 : TH->bg), 0);
	lv_obj_set_style_bg_opa (s_CalOv, LV_OPA_COVER, 0);
	lv_obj_add_flag (s_CalOv, LV_OBJ_FLAG_CLICKABLE);		// the touches stop here
	int r = LU (oled () ? 12 : 24), t = LU (oled () ? 1 : 2);
	s_CalH = th_box (s_CalOv, 0, 0, 2 * r + 1, t);
	s_CalV = th_box (s_CalOv, 0, 0, t, 2 * r + 1);
	lv_obj_set_style_bg_color (s_CalH, lv_color_hex (TH->ink), 0);
	lv_obj_set_style_bg_opa (s_CalH, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color (s_CalV, lv_color_hex (TH->ink), 0);
	lv_obj_set_style_bg_opa (s_CalV, LV_OPA_COVER, 0);
	const lv_font_t *f = oled () ? TH->f_body : TH->f_title;
	int tw = LU (oled () ? 260 : 620) + (TH->big && !oled () ? 60 : 0);
	s_CalText = label_w (s_CalOv, (TH->w - tw) / 2, TH->h / 2 - (oled () ? LU (30) : LU (60)), tw, f, TH->ink, "-");
	lv_obj_set_style_text_align (s_CalText, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_t *l = label_w (s_CalOv, (TH->w - tw) / 2, TH->h / 2 - (oled () ? LU (14) : LU (28)), tw, oled () ? TH->f_micro : TH->f_small,
			       TH->dim, oled () ? "PRECISELY, WITH A FINGERTIP OR A STYLUS" : "Precisely, with a fingertip or a stylus");
	lv_obj_set_style_text_align (l, LV_TEXT_ALIGN_CENTER, 0);
	int cx, cy, cw, ch;
	cal_cancel_area (&cx, &cy, &cw, &ch);
	s_CalCancel = th_key (s_CalOv, cx, cy, cw, ch, oled () ? "CANCEL" : "Cancel", TH_KEY, 0, 0);
	s_nCalStep = 0;
	s_bCalDown = 0;
	cal_show ("");
}

static void calreset_cb (lv_obj_t *o, int i, void *ud)
{
	(void) o; (void) i; (void) ud;
	command ("touchcal=off");
}

// a touch while calibrating (sidecar_ui_touch): 1 taken
static int cal_touch (int pressed, int raw_x, int raw_y, int x, int y)
{
	if (s_nCalStep < 0) return 0;
	if (pressed) { s_bCalDown = 1; s_CalRaw[s_nCalStep][0] = raw_x; s_CalRaw[s_nCalStep][1] = raw_y; return 1; }
	if (!s_bCalDown) return 1;
	s_bCalDown = 0;
	int ux = x, uy = y, cx, cy, cw, ch;
	sidecar_ui_to_ui (&ux, &uy);
	cal_cancel_area (&cx, &cy, &cw, &ch);
	if (ux >= cx && ux < cx + cw && uy >= cy && uy < cy + ch) { cal_end (); return 1; }
	s_CalRaw[s_nCalStep][0] = raw_x;				// the raw values at the release
	s_CalRaw[s_nCalStep][1] = raw_y;
	if (++s_nCalStep < TOUCH_CAL_POINTS) { cal_show (""); return 1; }
	touch_cal_t c;
	if (!touch_cal_compute ((const int (*)[2]) s_CalRaw, &c))
	{
		s_nCalStep = 0;
		cal_show (oled () ? "NO FIT. AGAIN: " : "The points did not fit. Again: ");
		return 1;
	}
	char b[80] = "touchcal=";
	touch_cal_format (&c, b + 9, (int) sizeof b - 9);
	cal_end ();
	command (b);
	return 1;
}

// ---- pages

static void stale_view (void);
static int pool_from_voice (void);
// the section a page belongs to (-1: none) and its pill in that section's row (-1: none: SEQ, PAT)
static int page_sec (int page)
{
	switch (page)
	{
	case PG_HOME: case PG_PROJECT: case PG_STATUS: case PG_PERFORM: return NAV_HOME;
	case PG_SEQ: return NAV_SEQ;
	case PG_RYTM: return NAV_PAT;
	case PG_VOICE: case PG_MACH: case PG_SCOPE: case PG_CHOP: case PG_SEDIT: case PG_INS: return NAV_VOICE;
	case PG_FX: case PG_MFX: case PG_MORPH: case PG_XY: case PG_LOOP: return NAV_FX;
	case PG_SONG: return NAV_SONG;
	case PG_REC: return NAV_REC;
	case PG_POOL: case PG_PRESET: return pool_from_voice () ? NAV_VOICE : NAV_SET;
	default: return NAV_SET;
	}
}
static int page_pill (int page, int sec)
{
	if (sec < 0 || !kSub[sec].n) return -1;
	if (sec == NAV_SONG) return sidecar_song_explain_shown ();
	if (sec == NAV_REC) return sidecar_rec_takes_shown ();
	if (page == PG_CHOP || page == PG_SEDIT || (sec == NAV_VOICE && (page == PG_POOL || page == PG_PRESET))) page = PG_MACH;
	else if (page == PG_PRESET) page = PG_POOL;
	for (int i = 0; i < kSub[sec].n; i++) if (kSub[sec].page[i] == page) return i;
	return -1;
}
// ---- pages the caller does not feed (the remote UI's app, docs/remote-ui.md): "NOT IN THE REMOTE YET" over the page, and the page's
// navigation key / pill greyed. All pages are fed by default (the Pi's own screen never calls sidecar_ui_page_enable).
static unsigned char s_PageOff[PG_N];
static lv_obj_t *s_NoFeed, *s_NoFeedName;
static void nofeed_view (void)
{
	const int off = s_nPage >= 0 && s_nPage < PG_N && s_PageOff[s_nPage];
	if (s_NoFeed)
	{
		if (off) { set_text (s_NoFeedName, kPageName[s_nPage]); lv_obj_remove_flag (s_NoFeed, LV_OBJ_FLAG_HIDDEN); }
		else lv_obj_add_flag (s_NoFeed, LV_OBJ_FLAG_HIDDEN);
	}
	for (int i = 0; i < NAV_N; i++)
	{
		int any = 0;
		if (kSub[i].n)
		{
			for (int j = 0; j < kSub[i].n; j++)
			{
				any |= !s_PageOff[kSub[i].page[j]];
				if (s_Seg[SEG_SUB + i]) th_seg_enable (s_Seg[SEG_SUB + i], j, !s_PageOff[kSub[i].page[j]]);
			}
		}
		else any = !s_PageOff[i == NAV_SEQ ? PG_SEQ : PG_RYTM];
		if (s_Nav[i]) th_key_enable (s_Nav[i], any);
	}
}

static void show_page (int page)
{
	s_nPage = page;
	int set = page == PG_SOUND || page == PG_FX || page == PG_ABOUT || page == PG_DISPLAY || page == PG_SERVICE || page == PG_MIDI || page == PG_OFFLOAD;	// (Send FX: FX's first page, in the settings' box)
	if (page) lv_obj_add_flag (s_Home, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag (s_Home, LV_OBJ_FLAG_HIDDEN);
	if (set) lv_obj_remove_flag (s_Pages, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag (s_Pages, LV_OBJ_FLAG_HIDDEN);
	if (s_SetTitle) th_titlebar_set (s_SetTitle, page == PG_FX ? "SEND FX" : "SETTINGS", "", 0);
	sidecar_seqed_show (page == PG_SEQ);
	sidecar_rytmpat_show (page == PG_RYTM);
	if (sidecar_wgview_pool_page_shown () != (page == PG_POOL)) sidecar_wgview_pool_page (page == PG_POOL);
	sidecar_wgview_show (page == PG_MACH || page == PG_POOL);
	sidecar_preset_show (page == PG_PRESET);
	sidecar_voice_show (page == PG_VOICE);
	sidecar_insfx_show (page == PG_INS);
	sidecar_mfx_show (page == PG_MFX);
	sidecar_morph_show (page == PG_MORPH);
	sidecar_xy_show (page == PG_XY);
	sidecar_xy_perform_show (page == PG_PERFORM);
	sidecar_loop_show (page == PG_LOOP);
	sidecar_xy_overview (page == PG_HOME);
	sidecar_song_show (page == PG_SONG);
	sidecar_rec_show (page == PG_REC);
	sidecar_scope_show (page == PG_SCOPE);
	sidecar_status_show (page == PG_STATUS);
	sidecar_project_show (page == PG_PROJECT);
	sidecar_chop_show (page == PG_CHOP);
	sidecar_sedit_show (page == PG_SEDIT);
	for (int i = 0; i < PG_N; i++)
	{
		if (!s_Pg[i]) continue;
		if (i == page) lv_obj_remove_flag (s_Pg[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag (s_Pg[i], LV_OBJ_FLAG_HIDDEN);
	}
	// the page's own key (UX review N1 / N2): a page reached from another lights that one (the machine view, SCOPE: VOICE; POOL:
	// SET, or VOICE when the machine view opened it); never SET for a page that is not a setting
	const int nav = page_sec (page), pill = page_pill (page, nav);
	if (pill >= 0) s_nSub[nav] = pill;
	s_nNavLit = nav;
	for (int i = 0; i < NAV_N; i++) if (s_Nav[i]) th_key_check (s_Nav[i], i == nav);
	for (int i = 0; i < NAV_N; i++)			// the section's row, its pill lit
	{
		lv_obj_t *r = s_Seg[SEG_SUB + i];
		if (!r) continue;
		if (i == nav && pill >= 0) { lv_obj_remove_flag (r, LV_OBJ_FLAG_HIDDEN); seg_set (SEG_SUB + i, pill); }
		else lv_obj_add_flag (r, LV_OBJ_FLAG_HIDDEN);
	}
	if (s_PageName) set_text (s_PageName, kPageName[page]);
	if (page == PG_SCOPE) sidecar_ui_scope_name ();
	if (s_Badge && oled ())	// OLED: over HOME's and the settings' title bars only (the other pages' title bars keep their right text)
	{
		if (page == PG_HOME || set) lv_obj_remove_flag (s_Badge, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag (s_Badge, LV_OBJ_FLAG_HIDDEN);
	}
	nofeed_view ();
	stale_view ();
}

static void stale_view (void)		// F2: the banner on a mirror page while the Rytm is away
{
	if (!s_Stale) return;
	int on = s_bHaveSt && !s_St.rytm && (s_nPage == PG_VOICE || s_nPage == PG_INS || s_nPage == PG_RYTM);
	if (on) lv_obj_remove_flag (s_Stale, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag (s_Stale, LV_OBJ_FLAG_HIDDEN);
}

static void voice_view (void)		// the machine and drone controls for s_nVoice, from the last state given
{
	const char *n = s_St.track[s_nVoice];
	int m = -1;
	if (n)
	{
		for (int k = 0; k < N_MACH; k++)
		{
			const char *a = n, *b = kMachMap[k];
			for (; *a && *b && (*a | 0x20) == (*b | 0x20); a++, b++) {}
			if (!*a && !*b) m = k;
		}
		if (m == 4 && s_Sel[SEG_MACH] == 5) m = 5;	// DSPS and GRAIN share a machine: keep the one picked
	}
	seg_set (SEG_MACH, m);
	seg_set (SEG_DRONE, s_St.drone == -1 ? 0 : s_St.drone == s_nVoice ? 1 : s_St.drone == 8 ? 2 : -1);
	char b[40];
	if (s_St.drone == -1) lv_snprintf (b, sizeof b, "Drone");
	else if (s_St.drone == 8) lv_snprintf (b, sizeof b, "Drone: all voices");
	else lv_snprintf (b, sizeof b, "Drone: voice %d", s_St.drone + 1);
	set_text (s_DroneInfo, b);
}

static void rebuild (void);
static void style_async (void *p) { sidecar_ui_style ((int) (intptr_t) p); }
static void contrast_async (void *p) { (void) p; rebuild (); }

// Settings > Offload: a switch sends the console's scmode= line with the other switch as it is - the one path the PROJECT page's
// keys, the web page's Settings > Project card and the console take (core/mod/scmode.h set): the engine decides. A change the
// engine refuses (FX OFFLOAD while the Rytm plays) or one the Rytm cannot follow (fx_why) says why at once; the switch shows
// the state the engine reads back. fx, smp: the switch tapped (0 / 1), the other -1
static lv_obj_t *badge_build (lv_obj_t *parent, int x, int y, int w, int h);	// (the header's FX badge: below, with the SIDECAR header)
static void offload_tap (int fx, int smp)
{
	static const char *const kWord[4] = {"off", "samples", "fx", "on"};
	const int O = oled ();
	if (fx < 0) fx = s_St.fx_offload > 0;
	if (smp < 0) smp = s_St.sample_offload > 0;
	char b[24];
	lv_snprintf (b, sizeof b, "scmode=%s", kWord[(smp ? 1 : 0) | (fx ? 2 : 0)]);
	command (b);
	const int fxchange = fx != (s_St.fx_offload > 0);
	// (a reason FX OFFLOAD cannot go on is the row s_OffWhy's own line, shown once: no second copy here)
	const char *msg = !s_bHaveSt ? "" : fxchange && !s_St.fx_stopped ? (O ? kOffloadStop : kOffloadStopText) : s_St.offload_locked ? (O ? kOffloadLocked : kOffloadLockedText)
			  : "";	// (no state read yet: no message)
	lv_snprintf (s_OffMsgText, sizeof s_OffMsgText, "%s", msg);
	set_text (s_OffMsg, s_OffMsgText);
}

static void sub_go (int sec, int i);
static void seg_cb (lv_obj_t *m, int i, void *ud)
{
	(void) m;
	int id = (int) (intptr_t) ud;
	s_Sel[id] = i;							// the control has checked it already
	char b[40];
	if (id >= SEG_SUB) { sub_go (id - SEG_SUB, i); return; }
	switch (id)
	{
	case SEG_NOTES:	command (i ? "notes=1" : "notes=0"); break;
	case SEG_OUT:	command (i ? "out=tracks" : "out=main"); break;
	case SEG_MAC:	command (i ? "mac=on" : "mac=off"); break;
	case SEG_VOICE:	s_nVoice = sidecar_ui_voice_at (i); s_Sel[SEG_MACH] = -2; th_seg_set (s_Seg[SEG_MACH], -1); voice_view (); break;
	case SEG_MACH:
		lv_snprintf (b, sizeof b, "notemach=%d:%s", s_nVoice, kMachCmd[i]);
		command (b);
		break;
	case SEG_CLOCK:
		lv_snprintf (b, sizeof b, "cpumhz=%d", kClockMHz[i]);
		command (b);
		break;
	case SEG_USB:	command (kUsbCmd[i ? 1 : 0]); break;	// stored, and USB-C replugs as that device
	case SEG_KEYS:	command (i ? "keys=channel" : "keys=selected"); break;	// stored (/.rytm/keys.txt), at once
	case SEG_KEYSMAC: command (i ? "keys=mac:on" : "keys=mac:off"); break;
	case SEG_FXOFF:	offload_tap (i, -1); break;
	case SEG_SMPOFF: offload_tap (-1, i); break;
	case SEG_SAVER:
		lv_snprintf (b, sizeof b, "screensaver=%d", kSaverMin[i]);
		command (b);
		break;
	case SEG_LOOK:
		sidecar_dot_look (i);
		command (i ? "uilook=stage" : "uilook=studio");
		lv_obj_invalidate (lv_screen_active ());
		break;
	case SEG_CONTRAST:
		command (kContrastCmd[i < 0 || i > 3 ? 0 : i]);
		sidecar_theme_contrast (i);
		lv_async_call (contrast_async, 0);			// rebuilt after this event (its key is deleted then), as a theme change
		return;
	case SEG_STYLE:
		command (kStyleCmd[i < 0 || i > 2 ? 0 : i]);
		lv_async_call (style_async, (void *) (intptr_t) i);	// rebuilt after this event (its key is deleted then)
		return;
	case SEG_DRONE:
		if (i == 0) command ("drone=off");
		else if (i == 2) command ("drone=all");
		else
		{
			lv_snprintf (b, sizeof b, "drone=%d", s_nVoice);
			command (b);
		}
		break;
	}
}

static void fifo_cb (lv_obj_t *o, int i, void *ud)
{
	(void) o; (void) i;
	int n = (int) s_nFifo + (int) (intptr_t) ud * 8;
	s_nFifo = (unsigned) (n < 24 ? 24 : n > 1024 ? 1024 : n);
	char b[24];
	lv_snprintf (b, sizeof b, "fifo=%u", s_nFifo);
	command (b);
	lv_snprintf (b, sizeof b, "%u frames", s_nFifo);
	set_text (s_FifoVal, b);
}

static void kill_cb (lv_obj_t *o, int i, void *ud) { (void) o; (void) i; (void) ud; command ("killfx"); }

static void keys_auto_cb (lv_obj_t *o, int i, void *ud)	// Settings > MIDI: the auto channel - / + (1..16)
{
	(void) o; (void) i;
	if (s_St.keys_auto < 1) return;					// not known yet (no keys on this build)
	int n = s_St.keys_auto + (int) (intptr_t) ud;
	if (n < 1 || n > 16) return;
	char b[24];
	lv_snprintf (b, sizeof b, "keys=auto:%d", n);
	command (b);
	s_St.keys_auto = s_nAutoLocal = n;				// shown now, and the next tap counts from it: a state read before
	s_AutoAt = lv_tick_get ();					// core 3 applied it does not take it back (review L3)
	lv_snprintf (b, sizeof b, "%d", n);
	set_text (s_KeysAuto, b);
}
static void show_page (int page);
// a pill (or a section's key: its remembered pill): the page, and for SONG's Setup and REC's Takes the view of it
static int pool_from_voice (void) { return s_nPoolFrom != PG_POOL && s_nPoolFrom != PG_PRESET && s_nPoolFrom != PG_HOME && page_sec (s_nPoolFrom) == NAV_VOICE; }
static void sub_go (int sec, int i)
{
	if (i < 0 || i >= kSub[sec].n) i = 0;
	const int page = kSub[sec].page[i];
	if (page == PG_POOL && s_nPage != PG_POOL && s_nPage != PG_PRESET) s_nPoolFrom = s_nPage;	// PRESET is POOL's own sub-page: keep where POOL came from
	if (sec == NAV_SONG) sidecar_song_explain (i == 1);
	if (sec == NAV_REC) sidecar_rec_takes (i == 1);
	if (page == PG_MACH) sidecar_wgview_want (-1);			// the Rytm's selected voice, as the VOICE page's source tap
	if (sec == NAV_VOICE && i == 0) command ("voicepick=-1");
	if (sec == NAV_VOICE && i == 0 && sidecar_sedit_open ()) { show_page (PG_SEDIT); return; }	// an edit open: Sound goes back to it
	show_page (page);
}
static void nav_cb (lv_obj_t *o, int i, void *ud)
{
	(void) o; (void) i;
	static const int kPage[NAV_N] = {PG_HOME, PG_SEQ, PG_RYTM};
	int n = (int) (intptr_t) ud;
	if (kSub[n].n) sub_go (n, s_nSub[n]); else show_page (kPage[n]);
}
static void track_cb (lv_obj_t *o, int i, void *ud)		// a voice on the home page: VOICE for its first track (UX review
{								// T3; GRANULAR / WAVETABLE: their machine view, as UP + T4 on the Rytm)
	(void) o; (void) i;
	static const int kFirstTrack[8] = {0, 4, 1, 5, 8, 6, 10, 2};	// voice -> its first Rytm track (BD BT SD LT CH MT CY RS)
	s_nVoice = (int) (intptr_t) ud;
	const char *n = s_St.track[s_nVoice];
	if (n && (!strcmp (n, "GRAN") || !strcmp (n, "WAVE")))
	{
		sidecar_wgview_want (s_nVoice);
		show_page (PG_MACH);
		return;
	}
	char b[24];
	lv_snprintf (b, sizeof b, "voicepick=%d", kFirstTrack[s_nVoice & 7]);
	command (b);
	show_page (PG_VOICE);
}

static void seq_cmd (const char *c, void *p) { (void) p; command (c); }
static void to_rytm (void) { show_page (PG_RYTM); }
static void to_seq (void) { show_page (PG_SEQ); }
static void song_cmd (const char *c) { command (c); }
static void rec_cmd (const char *c) { command (c); }
static void rec_hit_cb (lv_event_t *e) { if (lv_event_get_code (e) == LV_EVENT_CLICKED) show_page (PG_REC); }
static void rec_hit (lv_obj_t *parent, int x, int y, int w, int h)	// the home page's REC status: a tap opens REC
{
	lv_obj_t *o = th_box (parent, x, y, w, h);
	lv_obj_add_flag (o, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb (o, rec_hit_cb, LV_EVENT_CLICKED, 0);
}
static void status_hit_cb (lv_event_t *e) { if (lv_event_get_code (e) == LV_EVENT_CLICKED) show_page (PG_STATUS); }
static void status_hit (lv_obj_t *parent, int x, int y, int w, int h)	// the home page's engine numbers: a tap opens STATUS
{
	lv_obj_t *o = th_box (parent, x, y, w, h);
	lv_obj_add_flag (o, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb (o, status_hit_cb, LV_EVENT_CLICKED, 0);
}
static void project_cmd (const char *c) { command (c); }
static void project_hit_cb (lv_event_t *e) { if (lv_event_get_code (e) == LV_EVENT_CLICKED) show_page (PG_PROJECT); }
static void project_hit (lv_obj_t *parent, int x, int y, int w, int h)	// the home page's PROJECT panel: a tap opens PROJECT
{
	lv_obj_t *o = th_box (parent, x, y, w, h);
	lv_obj_add_flag (o, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb (o, project_hit_cb, LV_EVENT_CLICKED, 0);
}
// the POOL page: the machine view's ALL POOLS or Settings > Pool opens it, its DONE goes back to where it came from
static void pool_page (int open)
{
	if (open) { if (s_nPage != PG_POOL && s_nPage != PG_PRESET) s_nPoolFrom = s_nPage; show_page (PG_POOL); }
	else show_page (s_nPoolFrom == PG_POOL ? PG_HOME : s_nPoolFrom);
}
// the POOL page's JUNO / 6-OP tabs open the preset page (sidecar_preset.h); its SAMPLES / TABLES / INSTR tabs go back to the
// POOL page on that list, its DONE (-1) where the POOL page came from
static void preset_page (int kind)
{
	sidecar_preset_open (kind);
	show_page (PG_PRESET);
}
static void preset_back (int list)
{
	if (list < 0) { pool_page (0); return; }
	show_page (PG_POOL);
	sidecar_wgview_set_page_list (list);
}
// VOICE's own taps: its scope opens SCOPE (following the track), MULTISAMPLE's panel the instrument banks
static void voice_tap (int what)
{
	if (what == SIDECAR_VOICE_TAP_SCOPE) { sidecar_scope_open (); show_page (PG_SCOPE); return; }
	sidecar_wgview_want (-1);
	show_page (PG_MACH);
	sidecar_wgview_list (1);
}

static void bright_cb (lv_obj_t *o, int v, void *ud)
{
	(void) o; (void) ud;
	int pct = v & 0xFFFF;
	char b[24];
	sidecar_ui_dim (pct);						// live while dragging
	lv_snprintf (b, sizeof b, "%d %%", pct);
	set_text (s_BrightVal, b);
	if (v & TH_RELEASED)						// stored once, on release
	{
		lv_snprintf (b, sizeof b, "brightness=%d", pct);
		command (b);
	}
}

// ---- the OLED layout: 400x240 dots (512x300 on 1024x600), the navigation column at the right edge
// Everything is placed from the 400x240 layout plus what the screen adds (TH->dx, dy: 0, or 112 x 60 dots): panels and
// controls get wider and taller, the text keeps its size (docs/UI-THEMES.md "Sizes").

#define OW	(TH->w - LU (48))	// the content's width (352, 464, 580)
#define NAVX	(TH->w - LU (45))
#define UH	(TH->h)
#define TBH	LU (13)			// a title bar
#define VS(v)	((v) * (UH - LU (41)) / 199)	// a settings page's y and heights, stretched to its panel (199 or 259 dots)

// 0.5.1: a page's content below the sub-page row (the page's own title bar stays at the top): everything but its first child
// (the title bar) moves down by the row, and the page lays itself out for that much less (TH->pdy)
static void oled_under_row (lv_obj_t *pg)
{
	for (uint32_t i = 1; i < lv_obj_get_child_count (pg); i++)
	{
		lv_obj_t *c = lv_obj_get_child (pg, (int32_t) i);
		lv_obj_set_y (c, lv_obj_get_style_y (c, LV_PART_MAIN) + LU (25));
	}
}
#define OLED_UNDER(scr, create)	do { uint32_t n0_ = lv_obj_get_child_count (scr); create; oled_under_row (lv_obj_get_child (scr, (int32_t) n0_)); } while (0)
static void sub_build (lv_obj_t *scr)			// the rows of sub-pages: one a section, the one of the page shown is shown
{
	const int O = oled ();
	for (int sec = 0; sec < NAV_N; sec++)
	{
		const sub_t *t = &kSub[sec];
		if (!t->n) continue;
		int w = t->n * LU (O ? 60 : 130), full = O ? OW : th_page_w () - LU (24);
		lv_obj_t *m = seg (scr, SEG_SUB + sec, O ? 0 : LU (12), O ? LU (16) : LU (58), w > full ? full : w, O ? LU (22) : LU (44), t->map, TH_KEY);
		if (!O) th_seg_font (m, TH->f_body);
		lv_obj_add_flag (m, LV_OBJ_FLAG_HIDDEN);
	}
}

// ---- HOME (0.5.1): Overview and Perform, one builder each for all four themes (OLED in its dots, the others from px)
// Overview (boards T2, T12): Now, the Perform summary, the eight voices (a tap opens VOICE on it), one status line (800x480:
// Recorder | Health | Links) that from 1024x600 up is three cards. Perform: the XY pad with HOLD and SETUP on the sub-page row,
// the targets and two quick keys right of it. A field the UI has no data for is not drawn (docs/UI-THEMES.md "HOME").
static lv_obj_t *s_OvMeter[SIDECAR_UI_TRACKS], *s_OvPct[SIDECAR_UI_TRACKS], *s_OvPoly[SIDECAR_UI_TRACKS];
static lv_obj_t *s_OvXy, *s_OvFx[2], *s_OvRecDot, *s_HealthD, *s_HealthC, *s_OvLink[3], *s_PerfRec, *s_PerfKill, *s_PerfTitle;
static int s_bOvWide;				// the status line is three cards (1024x600 and up)
static int s_nTrouble[SIDECAR_UI_TRACKS];	// a voice tile shown as in trouble (muted)

static void page_cb (lv_obj_t *o, int i, void *ud) { (void) o; (void) i; show_page ((int) (intptr_t) ud); }
static void perform_setup (void) { sidecar_xy_setup (1); show_page (PG_XY); }
static void perf_rec_cb (lv_obj_t *o, int i, void *ud)	// a take running: stop it; else the REC page (its warnings, its channels)
{
	(void) o; (void) i; (void) ud;
	if (s_bHaveSt && s_St.rec == 2) command ("rec=stop"); else show_page (PG_REC);
}
static lv_obj_t *vline (lv_obj_t *p, int x, int y, int h)	// a divider of the status line
{
	lv_obj_t *l = th_box (p, x, y, 1, h);
	lv_obj_set_style_bg_color (l, lv_color_hex (oled () ? DOT_DOTTED : TH->win_edge), 0);
	lv_obj_set_style_bg_opa (l, LV_OPA_COVER, 0);
	return l;
}

static void home_overview (lv_obj_t *h)
{
	const int O = oled (), M = O ? 0 : LU (8), g = O ? LU (3) : LU (12), E = TH->dy;
	const int W = O ? OW : th_page_w (), cw = W - 2 * M, y0 = O ? LU (41) : LU (114);
	const int avail = TH->h - y0 - (O ? 0 : M), wide = E > 0;
	const lv_font_t *lab = O || THEME_BOXED (TH->id) ? TH->f_micro : TH->f_small, *val = TH->f_body;	// (SIDECAR, GRID: the guide's 11 px for supporting text)
	if (THEME_BOXED (TH->id)) { lab = TH->f_body; val = TH->f_title; }	// SIDECAR, GRID: HOME one step bigger: supporting text the body face, values the title face
	const uint32_t ink = O ? TH->ink : TH->win_ink, dim = O ? TH->dim : TH->win_dim;
	const int kind = O ? TH_PANEL_GROUP : TH_PANEL_WINDOW, pad = O ? LU (4) : LU (10), top = th_panel_top ();
	const int r1 = (O ? LU (66) : LU (110)) + E / 6, r3 = (O ? LU (47) : LU (72)) + (wide ? (O ? E / 3 : LU (40)) : 0), r2 = avail - r1 - r3 - 2 * g;
	s_bOvWide = wide;
	if (O)
	{
		s_Title = th_titlebar (h, 0, 0, OW, TBH);
		th_titlebar_set (s_Title, "SIDECAR EXPANDER", "", 0);
	}

	// NOW: the pattern, the transport, the project
	const int nw = (O ? LU (124) : LU (236)) + TH->dx / 4;
	lv_obj_t *np = th_panel (h, M, y0, nw, r1, O ? "NOW" : "Now", kind);
	s_NowPat = label (np, O ? LU (6) : LU (12), O ? LU (12) : THEME_BOXED (TH->id) ? LU (28) : LU (22), O ? TH->f_big : TH->f_pxh ? TH->f_pxh : TH->f_hero, ink, "-");
	const int tx = O ? LU (56) : LU (124);
	s_NowTr = label_w (np, tx, O ? LU (14) : LU (30), nw - tx - pad, val, dim, "-");
	label (np, O ? LU (6) : LU (12), r1 - (O ? LU (27) : LU (44)), lab, dim, O ? "PROJECT" : "Project");
	s_Project = label_w (np, O ? LU (6) : LU (12), r1 - (O ? LU (18) : LU (28)), nw - (O ? LU (10) : LU (24)), val, ink, "-");
	lv_label_set_long_mode (s_Project, LV_LABEL_LONG_MODE_DOTS);
	const int pjy = r1 - (O ? LU (29) : LU (48));		// the pattern and transport open STATUS, the project's lines PROJECT
	status_hit (np, 0, 0, nw, pjy);
	project_hit (np, 0, pjy, nw, r1 - pjy);

	// PERFORM: what the pad and the send FX are doing; a tap opens that page
	const int px = M + nw + g, pw = cw - nw - g, tg = O ? LU (3) : LU (8), ty = O ? LU (11) : THEME_BOXED (TH->id) ? top - LU (2) : LU (18), tw = (pw - 2 * pad - 2 * tg) / 3, th = r1 - ty - pad;
	lv_obj_t *pp = th_panel (h, px, y0, pw, r1, O ? "PERFORM" : "Perform", kind);
	static const char *const kTileCap[3] = {"XY PAD", "SEND FX 1", "SEND FX 2"};
	lv_obj_t **tile[3] = {&s_OvXy, &s_OvFx[0], &s_OvFx[1]};
	for (int i = 0; i < 3; i++)
	{
		*tile[i] = th_key (pp, pad + i * (tw + tg), ty, tw, th, "-", TH_KEY_PAD | TH_KEY_LEFT, page_cb, (void *) (intptr_t) (i ? PG_FX : PG_PERFORM));
		th_key_font (*tile[i], val);
		label (*tile[i], O ? LU (4) : LU (12), O ? LU (2) : LU (7), lab, dim, kTileCap[i]);	// (the key's text edge)
	}

	// VOICES: machine, load, trouble; a tap opens VOICE on it
	const int y1 = y0 + r1 + g;
	lv_obj_t *vp = th_panel (h, M, y1, cw, r2, O ? "VOICES" : "Voices", kind);
	const int vg = O ? LU (1) : LU (4), vpad = O ? LU (2) : LU (10), vw = (cw - 2 * vpad - 7 * vg) / 8, vt = O ? LU (11) : THEME_BOXED (TH->id) ? top - LU (2) : LU (18), vh = r2 - vt - vpad;
	const int mw = O ? LU (4) : LU (8), mx = vw - mw - LU (8), lh = lv_font_get_line_height (lab);
	for (int i = 0; i < SIDECAR_UI_TRACKS; i++)
	{
		s_Track[i] = th_key (vp, vpad + i * (vw + vg), vt, vw, vh, "-", TH_KEY_PAD | TH_KEY_LEFT, track_cb, (void *) (intptr_t) sidecar_ui_voice_at (i));
		th_key_font (s_Track[i], O ? TH->f_micro : val);
		if (O)	// a bar under the machine (a vertical one would sit on its name)
			s_OvMeter[i] = th_meter (s_Track[i], LU (3), vh - lh - LU (8), vw - LU (6), 4, 500, TH_METER_H, TH->ink);
		else
			s_OvMeter[i] = th_meter (s_Track[i], mx, LU (8), mw, vh - LU (16), 500, TH_METER_V, TH->accent);
		th_meter_set (s_OvMeter[i], -1);
		s_OvPct[i] = label_w (s_Track[i], O ? LU (3) : LU (12), vh - lh - (O ? LU (3) : LU (7)), O ? vw - LU (6) : mx - LU (14), lab, dim, "-");
		s_OvPoly[i] = label_w (s_Track[i], O ? LU (3) : LU (12), O ? LU (3) : LU (7), O ? vw - LU (6) : mx - LU (14), lab, dim, "");
	}

	// the status line
	const int y2 = y1 + r2 + g;
	memset (s_OvLink, 0, sizeof s_OvLink);
	s_HealthC = 0;
	const int dot = O ? LU (5) : LU (10);
	if (!wide)
	{
		lv_obj_t *sp = th_panel (h, M, y2, cw, r3, "", kind);
		const int c1 = cw * 31 / 100, c2 = cw * 67 / 100, ly = O ? LU (6) : LU (12), hy = r3 - (O ? LU (7) : LU (12)) - lv_font_get_line_height (lab);
		vline (sp, c1, ly, r3 - 2 * ly);
		vline (sp, c2, ly, r3 - 2 * ly);
		s_OvRecDot = th_box (sp, pad + (O ? 0 : LU (4)), r3 / 2 - dot / 2, dot, dot);
		s_NowRec = label_w (sp, pad + dot + (O ? LU (6) : LU (14)), r3 / 2 - lv_font_get_line_height (O ? val : TH->f_title) / 2, c1 - pad - dot - (O ? LU (8) : LU (22)), O ? val : TH->f_title, dim, "-");
		s_Health = label_w (sp, c1 + pad, ly, c2 - c1 - 2 * pad, val, ink, "-");
		s_HealthD = label_w (sp, c1 + pad, hy, c2 - c1 - 2 * pad, lab, dim, "");
		s_OvLink[0] = label_w (sp, c2 + pad, ly, cw - c2 - 2 * pad, val, ink, "-");
		s_OvLink[1] = label_w (sp, c2 + pad, hy, cw - c2 - 2 * pad, lab, dim, "");
		rec_hit (sp, 0, 0, c1, r3);
		status_hit (sp, c1, 0, cw - c1, r3);
	}
	else
	{
		const int a = (cw - 2 * g) * 30 / 100, b = (cw - 2 * g) * 32 / 100, c = cw - 2 * g - a - b, lh = lv_font_get_line_height (val) + (O ? LU (3) : LU (6));
		lv_obj_t *rp = th_panel (h, M, y2, a, r3, O ? "RECORDER" : "Recorder", kind);
		s_OvRecDot = th_box (rp, pad + (O ? 0 : LU (4)), top + (O ? 2 : lh / 2 - dot / 2 + 4), dot, dot);
		s_NowRec = label_w (rp, pad + dot + (O ? LU (6) : LU (14)), top + (O ? 0 : 4), a - 2 * pad - dot - LU (10), O ? val : TH->f_title, dim, "-");
		label_w (rp, pad, top + (O ? 1 : 4) + lh + (O ? LU (3) : LU (6)), a - 2 * pad, lab, dim, O ? "TAP: THE RECORDER" : "Tap: the recorder");
		rec_hit (rp, 0, 0, a, r3);
		lv_obj_t *hp = th_panel (h, M + a + g, y2, b, r3, O ? "HEALTH" : "Health", kind);
		s_Health = label_w (hp, pad, top + (O ? 0 : 2), b - 2 * pad, O ? val : TH->f_title, ink, "-");
		s_HealthD = label_w (hp, pad, top + (O ? 0 : 2) + lh + (O ? LU (2) : LU (6)), b - 2 * pad, lab, dim, "");
		s_HealthC = label_w (hp, pad, r3 - pad - lv_font_get_line_height (lab) - (O ? 0 : LU (4)), b - 2 * pad, lab, dim, "");
		status_hit (hp, 0, 0, b, r3);
		lv_obj_t *kp = th_panel (h, M + a + b + 2 * g, y2, c, r3, O ? "LINKS" : "Links", kind);
		static const char *const kLk[3] = {"Rytm", "USB-C", "Web"};
		const int lx = O ? LU (36) : LU (58);
		for (int i = 0; i < 3; i++)
		{
			label (kp, pad, top + (O ? 0 : 2) + i * lh, lab, dim, O ? (i == 0 ? "RYTM" : i == 1 ? "USB-C" : "WEB") : kLk[i]);
			s_OvLink[i] = label_w (kp, pad + lx, top + (O ? 0 : 2) + i * lh - (O ? 0 : 2), c - 2 * pad - lx, lab, ink, "-");
		}
		status_hit (kp, 0, 0, c, r3);
	}
	if (O) rec_hit (h, OW / 2, 0, OW / 2, LU (21));		// over the title bar's REC status
}

static void home_perform (lv_obj_t *pg)
{
	const int O = oled (), M = O ? 0 : LU (8), g = O ? LU (3) : LU (8);
	const int W = O ? OW : th_page_w (), cw = W - 2 * M, y0 = O ? LU (41) : LU (114), avail = TH->h - y0 - (O ? 0 : M);
	const int kh = O ? LU (22) : LU (44), pad = O ? LU (4) : LU (12), top = th_panel_top ();
	const int rw = (O ? LU (124) : LU (336)) + TH->dx / 3, padw = cw - rw - g, rx = M + padw + g;
	if (O)
	{
		s_PerfTitle = th_titlebar (pg, 0, 0, OW, TBH);
		th_titlebar_set (s_PerfTitle, "PERFORM", "", 0);
	}
	// HOLD and SETUP: at the right end of the sub-page row
	const int sw = O ? LU (52) : LU (92), hw = O ? LU (46) : LU (80), ky = O ? LU (16) : LU (58), kg = O ? LU (3) : LU (6);
	// the quick keys at the bottom of the right column, the targets above
	const int qh = top + kh + (O ? LU (5) : LU (14)), qy = y0 + avail - qh, tpH = avail - qh - g;
	const int kind = O ? TH_PANEL_GROUP : TH_PANEL_WINDOW;
	lv_obj_t *tp = th_panel (pg, rx, y0, rw, tpH, O ? "TARGETS" : "Targets", kind);
	lv_obj_t *qp = th_panel (pg, rx, qy, rw, qh, O ? "QUICK KEYS" : "Quick keys", kind);
	const int qw = (rw - 2 * pad - kg) / 2;
	lv_obj_t *k = s_PerfKill = th_key (qp, pad, top, qw, kh, O ? "KILL TAILS" : "Kill tails", TH_KEY_DANGER | (O ? TH_KEY_SMALL : 0), kill_cb, 0);
	th_key_led (k, LED_RED + 15);
	s_PerfRec = th_key (qp, pad + qw + kg, top, qw, kh, "REC", TH_KEY_DANGER | (O ? TH_KEY_SMALL : 0), perf_rec_cb, 0);
	sidecar_xy_perform_t geo = {{M, y0, padw, avail}, {W - M - sw - kg - hw, ky, hw, kh}, {W - M - sw, ky, sw, kh},
				    {pad, top + (O ? LU (2) : LU (4)), rw - 2 * pad, tpH - top - pad}, tp, perform_setup};
	sidecar_xy_perform_create (pg, &geo);
}

static void oled_nav (lv_obj_t *scr)
{
	const int p = UH / NAV_N;		// 30 or 37 dots a key (60 / 74 px: above the 42 px touch minimum)
	for (int i = 0; i < NAV_N; i++)
	{
		s_Nav[i] = th_key (scr, NAVX, i * p, LU (45), (i == NAV_N - 1 ? UH - i * p : p) - 1, kNavName[i], TH_KEY_NAV, nav_cb, (void *) (intptr_t) i);
		th_key_sub (s_Nav[i], nav_t (i));		// its UP + T trig, in the key's corner
	}
}

static void oled_sound (lv_obj_t *pg)
{
	const int lw = LU (172) + TH->dx / 2, rx = lw + LU (4), rw = OW - rx;	// 172 + 176, or 228 + 232
	lv_obj_t *l = th_panel (pg, 0, LU (41), lw, UH - LU (41), "ENGINE", TH_PANEL_GROUP);
	label (l, LU (6), VS (13), TH->f_micro, TH->dim, "MIDI NOTES");
	seg (l, SEG_NOTES, LU (4), VS (24), lw - LU (8), VS (22), kOnOff, TH_KEY);
	label (l, LU (6), VS (52), TH->f_micro, TH->dim, "OUTPUT");
	seg (l, SEG_OUT, LU (4), VS (63), lw - LU (8), VS (22), kOutMap, TH_KEY);
	label (l, LU (6), VS (91), TH->f_micro, TH->dim, "COMPUTER AUDIO (USB-C)");
	seg (l, SEG_MAC, LU (4), VS (102), lw - LU (8), VS (22), kOnOff, TH_KEY);
	label (l, LU (6), VS (130), TH->f_micro, TH->dim, "USB-C MODE");
	seg (l, SEG_USB, LU (4), VS (141), lw - LU (8), VS (22), kUsbMap2, TH_KEY);
	s_UsbInfo = label_w (l, LU (6), VS (168), lw - LU (12), TH->f_micro, TH->faint, "");
	lv_label_set_long_mode (s_UsbInfo, LV_LABEL_LONG_MODE_WRAP);

	lv_obj_t *r = th_panel (pg, rx, LU (41), rw, UH - LU (41), "MIDI NOTES IN", TH_PANEL_GROUP);
	seg (r, SEG_VOICE, LU (4), VS (13), rw - LU (8), VS (46), (voice_maps (), s_VoiceMap2), TH_KEY_TRIG);
	label (r, LU (6), VS (65), TH->f_micro, TH->dim, "MIDI-ONLY VOICE MACHINE");	// (T18: not the track's machine)
	seg (r, SEG_MACH, LU (4), VS (76), rw - LU (8), VS (46), kMachMap2, TH_KEY | TH_KEY_SMALL);
	label_w (r, LU (6), VS (130), rw - LU (12), TH->f_micro, TH->faint, "PLAYS MIDI NOTES SENT TO THE");
	label_w (r, LU (6), VS (130) + LU (11), rw - LU (12), TH->f_micro, TH->faint, "VOICE. A TRACK'S MACHINE IS");
	label_w (r, LU (6), VS (130) + LU (22), rw - LU (12), TH->f_micro, TH->faint, "THE RYTM'S SRC PAGE.");
	label_w (r, LU (6), VS (130) + LU (44), rw - LU (12), TH->f_micro, TH->faint, "FIFO, DRONE, CLOCK: SYSTEM");
	th_seg_set (s_Seg[SEG_VOICE], sidecar_ui_voice_pos (s_nVoice));
	s_Sel[SEG_VOICE] = sidecar_ui_voice_pos (s_nVoice);
}

// Settings > MIDI (0.5.0): the keyboards on the Pi (core/keys.h) and what is plugged in; MIDI learn's routes
static void oled_midi (lv_obj_t *pg)
{
	const int lw = LU (172) + TH->dx / 2, rx = lw + LU (4), rw = OW - rx;
	lv_obj_t *l = th_panel (pg, 0, LU (41), lw, UH - LU (41), "KEYBOARDS", TH_PANEL_GROUP);
	label (l, LU (6), VS (13), TH->f_micro, TH->dim, "NOTES PLAY");
	seg (l, SEG_KEYS, LU (4), VS (24), lw - LU (8), VS (22), kKeysMap2, TH_KEY);
	label (l, LU (6), VS (52), TH->f_micro, TH->dim, "AUTO CHANNEL (THE RYTM'S)");
	th_key (l, LU (4), VS (63), LU (36), VS (22), "-", TH_KEY, keys_auto_cb, (void *) (intptr_t) -1);
	s_KeysAuto = label_w (l, LU (42), VS (63) + (VS (22) - LU (9)) / 2, lw - LU (84), TH->f_body, TH->ink, "-");
	lv_obj_set_style_text_align (s_KeysAuto, LV_TEXT_ALIGN_CENTER, 0);
	th_key (l, lw - LU (40), VS (63), LU (36), VS (22), "+", TH_KEY, keys_auto_cb, (void *) (intptr_t) 1);
	label (l, LU (6), VS (91), TH->f_micro, TH->dim, "COMPUTER NOTES (USB-C)");
	seg (l, SEG_KEYSMAC, LU (4), VS (102), lw - LU (8), VS (22), kOnOff, TH_KEY);
	lv_obj_t *h = label_w (l, LU (6), VS (130), lw - LU (12), TH->f_micro, TH->faint,
			       "SELECTED: THE RYTM'S SELECTED TRACK. CHANNEL: CH 1-12 PLAY TRACKS 1-12, 13-16 GO TO THE RYTM. "
			       "STORED: /.RYTM/KEYS.TXT.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);

	lv_obj_t *r = th_panel (pg, rx, LU (41), rw, UH - LU (41), "IN NOW", TH_PANEL_GROUP);
	label (r, LU (6), VS (13), TH->f_micro, TH->dim, "USB-A");
	s_KeysIn = label_w (r, LU (6), VS (24), rw - LU (12), TH->f_body, TH->ink, "-");
	label (r, LU (6), VS (52), TH->f_micro, TH->dim, "LAST KEY");
	s_KeysLast = label_w (r, LU (6), VS (63), rw - LU (12), TH->f_body, TH->ink, "-");
	label (r, LU (6), VS (91), TH->f_micro, TH->dim, "MIDI LEARN");
	s_LearnInfo = label_w (r, LU (6), VS (102), rw - LU (12), TH->f_body, TH->ink, "-");
	h = label_w (r, LU (6), VS (130), rw - LU (12), TH->f_micro, TH->faint,
		     "CLEAR THE ROUTES ON THE RYTM: SIDECAR MENU > MIDI (STORED: /.RYTM/LEARN.TXT).");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);
}

static void oled_service (lv_obj_t *pg)		// UX review T18: the engineering controls, for testing
{
	lv_obj_t *p = th_panel (pg, 0, LU (41), OW, UH - LU (41), "SYSTEM", TH_PANEL_GROUP);
	const int w = OW - LU (12);
	label (p, LU (6), VS (13), TH->f_micro, TH->dim, "FIFO TARGET (THE OUTPUT'S BUFFER)");
	th_key (p, LU (4), VS (24), LU (36), VS (24), "-", TH_KEY, fifo_cb, (void *) (intptr_t) -1);
	s_FifoVal = label_w (p, LU (42), VS (24) + (VS (24) - LU (9)) / 2, LU (120), TH->f_body, TH->ink, "96 frames");
	lv_obj_set_style_text_align (s_FifoVal, LV_TEXT_ALIGN_CENTER, 0);
	th_key (p, LU (164), VS (24), LU (36), VS (24), "+", TH_KEY, fifo_cb, (void *) (intptr_t) 1);
	s_DroneInfo = label (p, LU (6), VS (63), TH->f_micro, TH->dim, "DRONE");
	seg (p, SEG_DRONE, LU (4), VS (74), w, VS (22), kDroneMap2, TH_KEY);
	label_w (p, LU (6), VS (104), w, TH->f_micro, TH->faint, "A DRONE: A STEADY TEST TONE ON THE VOICE PICKED ON SOUND.");
	label_w (p, LU (6), VS (104) + LU (11), w, TH->f_micro, TH->faint, "THE WEB PAGE (SIDECAR.LOCAL) SHOWS AND SETS THE SAME.");
	label (p, LU (6), VS (130), TH->f_micro, TH->dim, "CPU CLOCK");
	seg (p, SEG_CLOCK, LU (4), VS (141), w, VS (22), kClockMap, TH_KEY);
	label_w (p, LU (6), VS (169), w, TH->f_micro, TH->faint, "LOWER = COOLER, LESS HEADROOM (THE VOICE BUDGET FOLLOWS).");
	label_w (p, LU (6), VS (169) + LU (11), w, TH->f_micro, TH->faint, "THE CASE FAN IS THE CASE BOARD'S: THE PI DOES NOT SET IT.");
}

// Settings > Offload: FX OFFLOAD left (the switch, the engine in words, the Rytm's gate, why not, a refused change), SAMPLE
// OFFLOAD right (greyed until the Rytm's mod says S5; only with FX OFFLOAD on)
static void oled_offload (lv_obj_t *pg)
{
	const int lw = LU (172) + TH->dx / 2, rx = lw + LU (4), rw = OW - rx, w = lw - LU (12);
	lv_obj_t *l = th_panel (pg, 0, LU (41), lw, UH - LU (41), "FX OFFLOAD", TH_PANEL_GROUP);
	seg (l, SEG_FXOFF, LU (4), VS (13), lw - LU (8), VS (22), kOnOff, TH_KEY);
	s_OffEngine = label_w (l, LU (6), VS (43), w, TH->f_body, TH->ink, "-");
	s_OffGate = label_w (l, LU (6), VS (43) + LU (13), w, TH->f_micro, TH->dim, "");
	s_OffWhy = label_w (l, LU (6), VS (43) + LU (24), w, TH->f_micro, TH->ink, "");
	s_OffMsg = label_w (l, LU (6), VS (43) + LU (35), w, TH->f_micro, TH->ink, "");
	lv_obj_t *h = label_w (l, LU (6), VS (130), w, TH->f_micro, TH->faint,
			       "CHANGES ONLY WHILE THE RYTM IS STOPPED. THE PROJECT PAGE, THE WEB PAGE AND THE CONSOLE SET THE SAME.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);

	lv_obj_t *r = th_panel (pg, rx, LU (41), rw, UH - LU (41), "SAMPLE OFFLOAD", TH_PANEL_GROUP);
	seg (r, SEG_SMPOFF, LU (4), VS (13), rw - LU (8), VS (22), kOnOff, TH_KEY);
	s_OffSmpWhy = label_w (r, LU (6), VS (43), rw - LU (12), TH->f_micro, TH->ink, "");
	s_OffSmpOnly = label_w (r, LU (6), VS (43) + LU (11), rw - LU (12), TH->f_micro, TH->dim, "");
	s_OffSmpHint = label_w (r, LU (6), VS (130), rw - LU (12), TH->f_micro, TH->faint, "");	// (shown once the Rytm can take the samples)
	lv_label_set_long_mode (s_OffSmpHint, LV_LABEL_LONG_MODE_WRAP);
}

static void oled_fx (lv_obj_t *pg)
{
	const int dx = TH->dx, dy = TH->dy;
	lv_obj_t *p = th_panel (pg, 0, LU (41), OW, UH - LU (41), "SEND FX: THE KIT'S, READ ONLY", TH_PANEL_GROUP);
	for (int k = 0; k < 2; k++)
		s_FxName[k] = label_w (p, LU (6), LU (14) + k * LU (15), LU (140) + dx / 2, TH->f_body, k ? TH->ink : th_oled_secondary (127), "-");
	// 0.5.0: each FX's return filter, BASE / WID (the Rytm's SEND FX 1 / 2 knobs G / H), between the names and KILL TAILS
	for (int k = 0; k < 2; k++)
		for (int j = 0; j < 2; j++)
		{
			s_Bw[k][j] = th_meter (p, LU (148) + dx / 2 + (2 * k + j) * LU (29), LU (8), LU (28), LU (33), 127, TH_METER_KNOB, k ? TH->ink : th_oled_secondary (127));
			th_meter_label (s_Bw[k][j], j ? "WID" : "BASE");
		}
	s_Kill = th_key (p, LU (266) + dx, LU (14), LU (80), LU (24), "KILL TAILS", TH_KEY | TH_KEY_SMALL, kill_cb, 0);	// T19: a small service key (STOP STOP does it live)
	const int tp = (OW - LU (16)) / SIDECAR_UI_SENDS, bw = LU (7) + (tp - LU (28)) / 3;	// 28 / 37 dots a track, bars 7 / 10
	for (int t = 0; t < SIDECAR_UI_SENDS; t++)
	{
		int x = 9 + t * tp;
		for (int k = 0; k < 2; k++)
		{
			s_Bar[k][t] = th_meter (p, x + k * (bw + 2), LU (50), bw, LU (121) + dy, 127, TH_METER_V, k ? TH->ink : th_oled_secondary (127));
			th_meter_set (s_Bar[k][t], 0);
			label (p, x + k * (bw + 2) + (bw - LU (5)) / 2, LU (41), TH->f_micro, k ? TH->ink : th_oled_secondary (127), k ? "2" : "1");	// T19
		}
		label (p, x + bw - LU (5), LU (174) + dy, TH->f_micro, TH->dim, kSendName[t]);
	}
}

static void oled_about (lv_obj_t *pg)
{
	lv_obj_t *p = th_panel (pg, 0, LU (41), OW, UH - LU (41), "ABOUT", TH_PANEL_GROUP);
	const int rp = LU (22) + TH->dy / 8;
	for (int i = 0; i < 8; i++)
	{
		label (p, LU (6), LU (18) + i * rp, TH->f_micro, TH->dim, kAboutName[i]);
		s_About[i] = label_w (p, LU (75), LU (16) + i * rp, LU (271) + TH->dx, TH->f_body, TH->ink, "-");
	}
}

static void oled_display (lv_obj_t *pg)
{
	const int dx = TH->dx;
	lv_obj_t *p = th_panel (pg, 0, LU (41), OW, UH - LU (41), "DISPLAY", TH_PANEL_GROUP);
	label (p, LU (6), VS (13) + (VS (24) - LU (7)) / 2, TH->f_micro, TH->dim, "UI STYLE");
	seg (p, SEG_STYLE, LU (84), VS (13), LU (262) + dx, VS (24), kStyleMap, TH_KEY);
	label (p, LU (6), VS (43) + (VS (24) - LU (7)) / 2, TH->f_micro, TH->dim, "SCREENSAVER");
	seg (p, SEG_SAVER, LU (84), VS (43), LU (262) + dx, VS (24), kSaverMap, TH_KEY);
	label (p, LU (6), VS (73) + (VS (24) - LU (7)) / 2, TH->f_micro, TH->dim, "TOUCH TEST");	// (UX review T1: here, not on HOME)
	th_key (p, LU (84), VS (73), LU (60), VS (24), "TAP", TH_KEY, tap_cb, 0);
	s_Taps2 = label (p, LU (150), VS (73) + (VS (24) - LU (7)) / 2, TH->f_micro, TH->ink, "TAPS 0");
	s_Touch2 = label_w (p, LU (206), VS (73) + (VS (24) - LU (7)) / 2, LU (140) + dx, TH->f_micro, TH->dim, "NO TOUCH YET");
	label (p, LU (6), VS (106) + (VS (22) - LU (6)) / 2, TH->f_micro, TH->dim, "BRIGHTNESS");
	s_Bright = th_slider (p, LU (84), VS (106), LU (204) + dx, VS (22), 5, 100, bright_cb, 0);
	s_BrightVal = label (p, LU (297) + dx, VS (106) + (VS (22) - LU (12)) / 2, TH->f_body, TH->ink, "100 %");
	label (p, LU (6), VS (136) + (VS (24) - LU (7)) / 2, TH->f_micro, TH->dim, "LOOK");			// UX review L1
	seg (p, SEG_LOOK, LU (84), VS (136), LU (262) + dx, VS (24), kLookMap, TH_KEY);
	label (p, LU (6), VS (166) + (VS (22) - LU (7)) / 2, TH->f_micro, TH->dim, "TOUCH CAL");		// touch_cal.h
	th_key (p, LU (84), VS (166), LU (80), VS (22), "CALIBRATE", TH_KEY | TH_KEY_SMALL, cal_cb, 0);
	th_key (p, LU (170), VS (166), LU (50), VS (22), "RESET", TH_KEY | TH_KEY_SMALL, calreset_cb, 0);
	s_CalState = label_w (p, LU (228), VS (166) + (VS (22) - LU (7)) / 2, LU (118) + dx, TH->f_micro, TH->ink, "DEFAULT");
	label_w (p, LU (6), VS (190), LU (340) + dx, TH->f_micro, TH->faint, "STAGE: WHOLE DOTS. STORED ON THE CARD (/.RYTM/DISPLAY.TXT).");
}

static void oled_build (lv_obj_t *scr)
{
	s_Home = th_box (scr, 0, 0, OW, UH);
	s_Pages = th_box (scr, 0, 0, OW, UH);
	lv_obj_add_flag (s_Pages, LV_OBJ_FLAG_HIDDEN);
	s_SetTitle = th_titlebar (s_Pages, 0, 0, OW, TBH);
	th_titlebar_set (s_SetTitle, "SETTINGS", "", 0);
	for (int i = 0; i < PG_N; i++)
		if (i == PG_SOUND || i == PG_FX || i == PG_ABOUT || i == PG_DISPLAY || i == PG_SERVICE || i == PG_MIDI || i == PG_OFFLOAD)
		{
			s_Pg[i] = th_box (s_Pages, 0, 0, OW, UH);
			lv_obj_add_flag (s_Pg[i], LV_OBJ_FLAG_HIDDEN);
		}
	oled_sound (s_Pg[PG_SOUND]);
	oled_midi (s_Pg[PG_MIDI]);
	oled_fx (s_Pg[PG_FX]);
	oled_about (s_Pg[PG_ABOUT]);
	oled_display (s_Pg[PG_DISPLAY]);
	oled_service (s_Pg[PG_SERVICE]);
	oled_offload (s_Pg[PG_OFFLOAD]);
	s_Pg[PG_PERFORM] = th_box (scr, 0, 0, OW, UH);
	lv_obj_add_flag (s_Pg[PG_PERFORM], LV_OBJ_FLAG_HIDDEN);
	home_overview (s_Home);
	sidecar_seqed_create (scr, 0, seq_cmd, 0);
	sidecar_seqed_set_rytm_cb (to_rytm);
	sidecar_rytmpat_create (scr, 0, to_seq);
	OLED_UNDER (scr, sidecar_wgview_create (scr, 0));
	sidecar_wgview_set_command (command);
	sidecar_wgview_set_page (pool_page);
	sidecar_wgview_set_preset (preset_page);
	OLED_UNDER (scr, sidecar_preset_create (scr, 0));
	sidecar_preset_set_command (command);
	sidecar_preset_set_pool (preset_back);
	OLED_UNDER (scr, sidecar_voice_create (scr, 0));
	sidecar_voice_set_command (command);
	OLED_UNDER (scr, sidecar_insfx_create (scr, 0));
	sidecar_insfx_set_command (command);
	OLED_UNDER (scr, sidecar_mfx_create (scr, 0));
	sidecar_mfx_set_command (command);
	OLED_UNDER (scr, sidecar_morph_create (scr, 0));
	sidecar_morph_set_command (command);
	OLED_UNDER (scr, sidecar_xy_create (scr, 0));
	sidecar_xy_set_command (command);
	OLED_UNDER (scr, sidecar_loop_create (scr, 0));
	sidecar_loop_set_command (command);
	home_perform (s_Pg[PG_PERFORM]);
	OLED_UNDER (scr, sidecar_song_create (scr, 0, song_cmd));
	OLED_UNDER (scr, sidecar_rec_create (scr, 0, rec_cmd));
	OLED_UNDER (scr, sidecar_scope_create (scr, 0));
	OLED_UNDER (scr, sidecar_status_create (scr, 0));
	OLED_UNDER (scr, sidecar_project_create (scr, 0, project_cmd));
	OLED_UNDER (scr, sidecar_chop_create (scr, 0));
	sidecar_chop_set_command (command);
	OLED_UNDER (scr, sidecar_sedit_create (scr, 0));
	sidecar_sedit_set_command (command);
	sidecar_voice_set_tap (voice_tap);
	sub_build (scr);
	oled_nav (scr);
	s_Badge = badge_build (scr, (OW - LU (60)) / 2, 0, LU (60), TBH);	// (last: over the title bars)
}

// ---- the SIDECAR layout: 800x480 (1024x600: the same, wider and taller by TH->dx, dy = 128 x 120 px, the rail right of it),
// in the "UV night" look

#define CY(v)	((v) * (LU (358) + TH->dy) / 358)	// a settings page's y, stretched to its panel (358 or 478 px)
#define CH(v)	(LU (v) + TH->dy / 15)		// a control's height there (48 or 56)

static void sc_sound (lv_obj_t *pg)
{
	const lv_font_t *sm = TH->f_small;
	const int dx = TH->dx / 2, ph = LU (358) + TH->dy;
	lv_obj_t *l = th_panel (pg, LU (12), 0, LU (380) + dx, ph, "ENGINE", TH_PANEL_GROUP);
	label (l, LU (12), CY (30), sm, TH->dim, "MIDI notes");
	seg (l, SEG_NOTES, LU (12), CY (48), LU (354) + dx, CH (48), kOnOff, TH_KEY);
	label (l, LU (12), CY (100), sm, TH->dim, "Output");
	seg (l, SEG_OUT, LU (12), CY (118), LU (354) + dx, CH (48), kOutMap, TH_KEY);
	label (l, LU (12), CY (170), sm, TH->dim, "Computer audio (USB-C)");
	seg (l, SEG_MAC, LU (12), CY (188), LU (354) + dx, CH (48), kOnOff, TH_KEY);
	label (l, LU (12), CY (244), sm, TH->dim, "USB-C mode");
	seg (l, SEG_USB, LU (12), CY (262), LU (354) + dx, CH (48), kUsbMap, TH_KEY);
	s_UsbInfo = label_w (l, LU (12), CY (316), LU (354) + dx, TH->f_micro, TH->sub, "");
	lv_label_set_long_mode (s_UsbInfo, LV_LABEL_LONG_MODE_WRAP);

	lv_obj_t *r = th_panel (pg, LU (400) + dx, 0, LU (388) + dx, ph, "MIDI notes in", TH_PANEL_GROUP);
	label (r, LU (12), CY (30), sm, TH->dim, "Voice");
	seg (r, SEG_VOICE, LU (12), CY (48), LU (364) + dx, CH (48), (voice_maps (), s_VoiceMap), TH_KEY_TRIG);
	th_seg_gap (s_Seg[SEG_VOICE], 2);				// eight keys of 44 px
	th_seg_font (s_Seg[SEG_VOICE], TH->f_micro);	// "CH/OH" fits at 12
	label (r, LU (12), CY (100), sm, TH->dim, "MIDI-only voice machine");	// (T18: not the track's machine)
	seg (r, SEG_MACH, LU (12), CY (118), LU (364) + dx, CH (48), kMachMap, TH_KEY | TH_KEY_SMALL);
	lv_obj_t *h = label_w (r, LU (12), CY (180), LU (364) + dx, sm, TH->sub, "Plays the MIDI notes sent to the voice. A track's machine is the Rytm's SRC page.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);
	label (r, LU (12), CY (316), sm, TH->sub, "FIFO, the test drone, the CPU clock: System.");
	th_seg_set (s_Seg[SEG_VOICE], sidecar_ui_voice_pos (s_nVoice));
	s_Sel[SEG_VOICE] = sidecar_ui_voice_pos (s_nVoice);
}

static void sc_midi (lv_obj_t *pg)	// Settings > MIDI (0.5.0): the keyboards on the Pi (core/keys.h), MIDI learn's routes
{
	const lv_font_t *sm = TH->f_small;
	const int dx = TH->dx / 2, ph = LU (358) + TH->dy;
	lv_obj_t *l = th_panel (pg, LU (12), 0, LU (380) + dx, ph, "Keyboards", TH_PANEL_GROUP);
	label (l, LU (12), CY (30), sm, TH->dim, "Notes play");
	seg (l, SEG_KEYS, LU (12), CY (48), LU (354) + dx, CH (48), kKeysMap, TH_KEY);
	label (l, LU (12), CY (100), sm, TH->dim, "Auto channel (as set on the Rytm)");
	lv_obj_t *k = th_key (l, LU (12), CY (118), LU (90), CH (48), "-", TH_KEY, keys_auto_cb, (void *) (intptr_t) -1);
	th_key_font (k, TH->f_big);
	lv_obj_t *wv = th_panel (l, LU (110), CY (118), LU (156) + dx, CH (48), "", TH_PANEL_WINDOW);
	s_KeysAuto = label_w (wv, 0, LU (13) + (CH (48) - LU (48)) / 2, LU (156) + dx, TH->f_title, TH->win_ink, "-");
	lv_obj_set_style_text_align (s_KeysAuto, LV_TEXT_ALIGN_CENTER, 0);
	k = th_key (l, LU (274) + dx, CY (118), LU (90), CH (48), "+", TH_KEY, keys_auto_cb, (void *) (intptr_t) 1);
	th_key_font (k, TH->f_big);
	label (l, LU (12), CY (170), sm, TH->dim, "Computer notes (USB-C)");
	seg (l, SEG_KEYSMAC, LU (12), CY (188), LU (354) + dx, CH (48), kOnOff, TH_KEY);
	lv_obj_t *h = label_w (l, LU (12), CY (250), LU (354) + dx, sm, TH->sub, "Selected track: every keyboard plays the track "
			       "selected on the Rytm. By channel: channel 1-12 plays track 1-12, 13-16 go to the Rytm as they are. Stored in /.rytm/keys.txt.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);

	lv_obj_t *r = th_panel (pg, LU (400) + dx, 0, LU (388) + dx, ph, "In now", TH_PANEL_GROUP);
	label (r, LU (12), CY (30), sm, TH->dim, "USB-A");
	s_KeysIn = label_w (r, LU (12), CY (48), LU (364) + dx, TH->f_body, TH->ink, "-");
	lv_label_set_long_mode (s_KeysIn, LV_LABEL_LONG_MODE_DOTS);
	label (r, LU (12), CY (100), sm, TH->dim, "Last key");
	s_KeysLast = label_w (r, LU (12), CY (118), LU (364) + dx, TH->f_body, TH->ink, "-");
	lv_label_set_long_mode (s_KeysLast, LV_LABEL_LONG_MODE_DOTS);
	label (r, LU (12), CY (170), sm, TH->dim, "MIDI learn");
	s_LearnInfo = label_w (r, LU (12), CY (188), LU (364) + dx, TH->f_body, TH->ink, "-");
	h = label_w (r, LU (12), CY (250), LU (364) + dx, sm, TH->sub, "Clear the routes on the Rytm: SIDECAR MENU > MIDI. "
		     "Stored in /.rytm/learn.txt.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);
}

static void sc_service (lv_obj_t *pg)	// UX review T18: the engineering controls, for testing
{
	const lv_font_t *sm = TH->f_small;
	const int dx = TH->dx, ph = LU (358) + TH->dy;
	lv_obj_t *l = th_panel (pg, LU (12), 0, LU (776) + dx, ph, "System", TH_PANEL_GROUP);
	label (l, LU (12), CY (30), sm, TH->dim, "FIFO target (the output's buffer)");
	lv_obj_t *k = th_key (l, LU (12), CY (48), LU (96), CH (48), "-", TH_KEY, fifo_cb, (void *) (intptr_t) -1);
	th_key_font (k, TH->f_big);
	lv_obj_t *wv = th_panel (l, LU (116), CY (48), LU (146), CH (48), "", TH_PANEL_WINDOW);
	s_FifoVal = label_w (wv, 0, LU (13) + (CH (48) - LU (48)) / 2, LU (146), TH->f_title, TH->win_ink, "96 frames");
	lv_obj_set_style_text_align (s_FifoVal, LV_TEXT_ALIGN_CENTER, 0);
	k = th_key (l, LU (270), CY (48), LU (96), CH (48), "+", TH_KEY, fifo_cb, (void *) (intptr_t) 1);
	th_key_font (k, TH->f_big);
	s_DroneInfo = label (l, LU (12), CY (120), sm, TH->dim, "Drone");
	seg (l, SEG_DRONE, LU (12), CY (138), LU (364), CH (48), kDroneMap, TH_KEY);
	lv_obj_t *h = label_w (l, LU (12), CY (200), LU (750) + dx, sm, TH->sub, "A drone is a steady test tone on the voice picked on Sound. The web page (sidecar.local) shows and sets the same.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);
	label (l, LU (12), CY (248), sm, TH->dim, "CPU clock");
	seg (l, SEG_CLOCK, LU (12), CY (266), LU (364), CH (48), kClockMap, TH_KEY);
	h = label_w (l, LU (392) + dx, CY (266), LU (372), sm, TH->sub, "Lower: cooler, with less headroom for voices (the guard's budget follows). The case fan is the case board's own; the Pi does not control it.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);
}

static void sc_offload (lv_obj_t *pg)	// Settings > Offload (oled_offload's rows)
{
	const lv_font_t *sm = TH->f_small;
	const int dx = TH->dx / 2, ph = LU (358) + TH->dy, w = LU (354) + dx;
	lv_obj_t *l = th_panel (pg, LU (12), 0, LU (380) + dx, ph, "FX offload", TH_PANEL_GROUP);
	label_w (l, LU (12), CY (30), w, sm, TH->dim, "The Rytm's delay and reverb");
	seg (l, SEG_FXOFF, LU (12), CY (48), w, CH (48), kOnOff, TH_KEY);
	s_OffEngine = label_w (l, LU (12), CY (112), w, TH->f_title, TH->ink, "-");
	s_OffGate = label_w (l, LU (12), CY (148), w, sm, TH->dim, "");
	s_OffWhy = label_w (l, LU (12), CY (176), w, sm, TH->bad, "");
	s_OffMsg = label_w (l, LU (12), CY (204), w, sm, TH->bad, "");
	lv_obj_t *h = label_w (l, LU (12), CY (258), w, sm, TH->sub, "Changes only while the Rytm is stopped. The Rytm's PROJECT page, the web page and the console switch the same.");
	lv_label_set_long_mode (h, LV_LABEL_LONG_MODE_WRAP);

	lv_obj_t *r = th_panel (pg, LU (400) + dx, 0, LU (388) + dx, ph, "Sample offload", TH_PANEL_GROUP);
	s_OffSmpHint = label_w (r, LU (12), CY (30), LU (364) + dx, sm, TH->dim, "");
	seg (r, SEG_SMPOFF, LU (12), CY (48), LU (364) + dx, CH (48), kOnOff, TH_KEY);
	s_OffSmpWhy = label_w (r, LU (12), CY (112), LU (364) + dx, TH->f_body, TH->bad, "");
	s_OffSmpOnly = label_w (r, LU (12), CY (148), LU (364) + dx, sm, TH->dim, "");
}

static void sc_fx (lv_obj_t *pg)		// FX > Sends (board T4): the two FX cards, Kill tails, the send levels
{
	const int dx = TH->dx, dy = TH->dy, ph = LU (358) + dy, ch = LU (118) + dy / 6, gap = LU (8), g = THEME_BOXED (TH->id);
	const int kw = LU (200), cw = (LU (776) + dx - kw - 2 * gap) / 2, sx = LU (12);
	for (int k = 0; k < 2; k++)
	{
		lv_obj_t *c = th_panel (pg, sx + k * (cw + gap), 0, cw, ch, k ? "FX 2" : "FX 1", TH_PANEL_GROUP);
		s_FxName[k] = label_w (c, LU (12), LU (34), cw - LU (12) - 2 * LU (72) - LU (12), TH->f_big, k ? TH->bad : TH->accent, "-");
		s_FxRoute[k] = label_w (c, LU (12), LU (34) + TH->f_big->line_height + LU (10), LU (80), TH->f_small, TH->sub, "");
		for (int j = 0; j < 2; j++)	// 0.5.0: the return filter, BASE / WIDTH as dials (read only: the Rytm's SEND FX knobs G / H)
		{
			s_Bw[k][j] = th_meter (c, cw - LU (8) - (2 - j) * LU (72), LU (22), LU (68), ch - LU (30), 127, TH_METER_KNOB, k ? TH->bad : TH->accent_hi);
			th_meter_label (s_Bw[k][j], j ? "WIDTH" : "BASE");
		}
	}
	lv_obj_t *kc = th_panel (pg, sx + 2 * (cw + gap), 0, kw, ch, "", TH_PANEL_GROUP);
	s_Kill = th_key (kc, LU (8), LU (8), kw - LU (16), ch - LU (16), "Kill tails", TH_KEY_DANGER, kill_cb, 0);
	th_key_font (s_Kill, TH->f_title);
	th_key_led (s_Kill, LED_RED + 15);
	lv_obj_t *kh = label_w (kc, LU (16), ch - LU (46), kw - LU (32), TH->f_micro, TH->sub, "clears both FX, like the Rytm's double STOP");
	lv_label_set_long_mode (kh, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_align (kh, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_flag (kh, LV_OBJ_FLAG_EVENT_BUBBLE);
	const int py = ch + gap, pph = ph - py;
	lv_obj_t *p = th_panel (pg, sx, py, LU (776) + dx, pph, "Send levels, read only", TH_PANEL_GROUP);
	const int hy = pph - LU (26), wy = LU (26), wh = hy - wy - LU (4);
	lv_obj_t *w = th_panel (p, LU (8), wy, LU (760) + dx, wh, "", TH_PANEL_WINDOW);
	const int tp = LU (62) + dx / 12, bw = LU (22) + dx / 48, bt = LU (10), bh = wh - bt - LU (26);	// 62 / 80 px a track
	for (int t = 0; t < SIDECAR_UI_SENDS; t++)
	{
		int x = 10 + t * tp;
		for (int k = 0; k < 2; k++)
		{
			s_Bar[k][t] = th_meter (w, x + k * (bw + LU (4)), bt, bw, bh, 127, TH_METER_V, k ? TH->bad : TH->accent_hi);
			th_meter_set (s_Bar[k][t], 0);
		}
		label (w, x + bw - LU (16), bt + bh + LU (6), TH->f_body, TH->win_ink, kSendName[t]);
	}
	label_w (p, LU (12), hy, LU (740) + dx, g ? TH->f_micro : TH->f_small, TH->sub, TH->hc ? "Accent: FX 1, yellow: FX 2. The Rytm's kit sets the levels." : THEME_BOXED (TH->id) ? "Sage: FX 1, brick: FX 2. The Rytm's kit sets the levels." : "Lavender: FX 1, coral: FX 2. The Rytm's kit sets the levels.");
}

static void sc_about (lv_obj_t *pg)
{
	lv_obj_t *p = th_panel (pg, LU (12), 0, LU (776) + TH->dx, LU (358) + TH->dy, "About", TH_PANEL_WINDOW);
	const int rp = LU (36) + TH->dy / 8;
	for (int i = 0; i < 8; i++)
	{
		label (p, LU (16), LU (40) + i * rp, TH->f_small, TH->win_dim, kAboutName[i]);
		s_About[i] = label_w (p, LU (190), LU (38) + i * rp, LU (570) + TH->dx, TH->f_body, TH->win_ink, "-");
		lv_label_set_long_mode (s_About[i], LV_LABEL_LONG_MODE_DOTS);
	}
}

static void sc_display (lv_obj_t *pg)
{
	const lv_font_t *sm = TH->f_small;
	const int dx = TH->dx, d = (CH (48) - LU (48)) / 2;	// labels stay centred on their taller controls
	lv_obj_t *p = th_panel (pg, LU (12), 0, LU (776) + dx, LU (358) + TH->dy, "Display", TH_PANEL_GROUP);
	// (0.5.1: seven rows 48 px apart instead of 62, for the Contrast row; every control 44 px, the touch size)
	label (p, LU (16), CY (22) + LU (12) + d, sm, TH->ink, "UI style");
	seg (p, SEG_STYLE, LU (190), CY (22), LU (320), CH (44), kStyleMap, TH_KEY);
	label (p, LU (528), CY (22) + LU (6) + d, sm, TH->sub, "OLED dots, Sidecar night blue,");
	label (p, LU (528), CY (22) + LU (24) + d, sm, TH->sub, "Grid army green.");
	label (p, LU (16), CY (70) + LU (12) + d, sm, TH->ink, "Screensaver");
	seg (p, SEG_SAVER, LU (190), CY (70), LU (570) + dx, CH (44), kSaverMap, TH_KEY);
	label (p, LU (16), CY (118) + LU (12) + d, sm, TH->ink, "Touch test");			// (UX review T1: here, not on Home)
	lv_obj_t *tk = th_key (p, LU (190), CY (118), LU (110), CH (44), "TAP", TH_KEY_FUNC, tap_cb, 0);
	th_key_font (tk, TH->f_title);
	s_Taps2 = label (p, LU (316), CY (118) + LU (12) + d, sm, TH->ink, "taps: 0");
	s_Touch2 = label_w (p, LU (420), CY (118) + LU (12) + d, LU (340) + dx, sm, TH->sub, "no touch yet");
	label (p, LU (16), CY (166) + LU (10) + d, sm, TH->ink, "Brightness");
	label (p, LU (16), CY (166) + LU (28) + d, TH->f_micro, TH->sub, "(dims the picture)");
	s_Bright = th_slider (p, LU (190), CY (166), LU (460) + dx, CH (44), 5, 100, bright_cb, 0);
	s_BrightVal = label (p, LU (672) + dx, CY (166) + LU (12) + d, TH->f_body, TH->ink, "100 %");
	label (p, LU (16), CY (214) + LU (10) + d, sm, TH->ink, "OLED look");						// UX review L1
	seg (p, SEG_LOOK, LU (190), CY (214), LU (320), CH (44), kLookMap, TH_KEY);
	label (p, LU (528), CY (214) + LU (10) + d, sm, TH->sub, "Stage: whole dots, lighter greys.");
	label (p, LU (16), CY (262) + LU (10) + d, sm, TH->ink, "Contrast");						// 0.5.1: SIDECAR only
	seg (p, SEG_CONTRAST, LU (190), CY (262), LU (570) + dx, CH (44), kContrastMap, TH_KEY);
	if (TH->id != THEME_SIDECAR) th_seg_enable (s_Seg[SEG_CONTRAST], -1, 0);				// (the other themes keep their palette)
	label (p, LU (16), CY (310) + LU (10) + d, sm, TH->ink, "Touch");					// touch_cal.h
	th_key (p, LU (190), CY (310), LU (130), CH (44), "Calibrate", TH_KEY, cal_cb, 0);
	th_key (p, LU (330), CY (310), LU (80), CH (44), "Reset", TH_KEY, calreset_cb, 0);
	s_CalState = label_w (p, LU (424), CY (310) + LU (10) + d, LU (336) + dx, sm, TH->sub, "default (the device's range)");
}

// the header's FX badge (FX: SC / FX: RYTM, dimmed while the Rytm is asked; core/ui/fx_words.h): a tap opens Settings > Offload.
// OLED: over the middle of HOME's and the settings' title bars (show_page); SIDECAR, GRID: in the header band beside the Rytm's state
static void badge_cb (lv_obj_t *o, int i, void *ud) { (void) o; (void) i; (void) ud; show_page (PG_OFFLOAD); }
static lv_obj_t *badge_build (lv_obj_t *parent, int x, int y, int w, int h)
{
	lv_obj_t *k = th_key (parent, x, y, w, h, kFxBadgeNone, TH_KEY | TH_KEY_SMALL, badge_cb, 0);
	if (!oled ()) th_key_font (k, TH->f_small);
	s_BadgeText[0] = 0;
	return k;
}
static void badge_view (const sidecar_ui_status_t *s)
{
	const char *t = s->fx_engine < 0 ? kFxBadgeNone : s->fx_engine ? kFxBadgeSidecar : kFxBadgeRytm;
	const int dim = s->fx_engine < 0 || s->fx_gate == 2;
	if (!s_Badge) return;
	if (strcmp (t, s_BadgeText)) { lv_snprintf (s_BadgeText, sizeof s_BadgeText, "%s", t); th_key_text (s_Badge, t); }
	if (dim != s_bBadgeDim) { s_bBadgeDim = dim; lv_obj_set_style_opa (s_Badge, dim ? LV_OPA_50 : LV_OPA_COVER, 0); }
}

static void logo_draw (lv_event_t *e)
{
	lv_area_t c;
	lv_obj_get_coords (lv_event_get_target_obj (e), &c);
	th_paint_logo (lv_event_get_layer (e), &c, 0, 0, lv_area_get_width (&c));
}

static void sc_build (lv_obj_t *scr)
{
	const int W = th_page_w ();				// the rail (1024x600 and up) right of the pages
	s_Home = th_box (scr, 0, 0, W, TH->h);
	s_Pages = th_box (scr, 0, LU (110), W, TH->h - LU (110));		// the settings pages below the sub-page row
	lv_obj_add_flag (s_Pages, LV_OBJ_FLAG_HIDDEN);
	for (int i = 0; i < PG_N; i++)
		if (i == PG_SOUND || i == PG_FX || i == PG_ABOUT || i == PG_DISPLAY || i == PG_SERVICE || i == PG_MIDI || i == PG_OFFLOAD)
		{
			s_Pg[i] = th_box (s_Pages, 0, 0, W, TH->h - LU (110));
			lv_obj_add_flag (s_Pg[i], LV_OBJ_FLAG_HIDDEN);
		}
	s_Pg[PG_PERFORM] = th_box (scr, 0, 0, W, TH->h);		// HOME > Perform: its keys sit on the sub-page row
	lv_obj_add_flag (s_Pg[PG_PERFORM], LV_OBJ_FLAG_HIDDEN);

	// the header: the gradient band, the Docked logo, SIDECAR; from 1024x600 the page's name in the dot font and the Rytm's
	// state at the right (the T1..T8 keys are the rail), at 800x480 the state under SIDECAR and the keys a row of pills
	const int rail = TH->nav;
	lv_obj_t *bar = th_titlebar (scr, 0, 0, W, LU (52));
	th_titlebar_set (bar, "", "", 0);
	lv_obj_t *logo = th_box (bar, LU (14), (LU (52) - LU (40) * 40 / 46) / 2, LU (40), LU (40) * 40 / 46);
	lv_obj_add_event_cb (logo, logo_draw, LV_EVENT_DRAW_MAIN, 0);
	// (SIDECAR, GRID: the wordmark 18 px with 2 px tracking, the page's name in 18 px, not the hero face)
	const int gsq = THEME_BOXED (TH->id);
	const lv_font_t *fw = gsq ? TH->f_title : TH->f_small, *fp = gsq ? TH->f_title : TH->f_hero;
	const int ls = gsq ? 2 : LU (3);
	lv_obj_t *word = label (bar, LU (64), rail ? (LU (52) - fw->line_height) / 2 : LU (gsq ? 5 : 9), fw, gsq ? TH->ink : TH->dim, "SIDECAR");
	lv_obj_set_style_text_letter_space (word, ls, 0);
	if (rail)
	{
		s_PageName = label (bar, LU (64) + th_text_width (fw, "SIDECAR") + 7 * ls + LU (22), (LU (52) - fp->line_height) / 2 + 1,
				    fp, TH->ink, "");
		const int rw = LU (164), bw = LU (104), bx = W - LU (16) - rw - LU (10) - bw;	// the Rytm's state, the FX badge left of it
		s_Rytm = label_w (bar, W - LU (16) - rw, (LU (52) - TH->f_small->line_height) / 2, rw, TH->f_small, TH->win_dim, "");
		lv_obj_set_style_text_align (s_Rytm, LV_TEXT_ALIGN_RIGHT, 0);
		s_Badge = badge_build (bar, bx, LU (6), bw, LU (40));
		if (TH->f_pxs && TH->w >= 1024)		// a small Rytm-OLED strip in the header: pattern, tempo, transport, in the pixel face on black
		{
			const lv_font_t *f = TH->f_pxs;
			const int sw = th_text_width (f, "H16  888.8  PAUS") + 2 * LU (10), sh = f->line_height + LU (10);
			s_Strip = th_label (bar, bx - LU (14) - sw, (LU (52) - sh) / 2, f, TH->ink, "");
			lv_obj_set_style_bg_color (s_Strip, lv_color_hex (0x000000), 0);
			lv_obj_set_style_bg_opa (s_Strip, LV_OPA_COVER, 0);
			lv_obj_set_style_border_color (s_Strip, lv_color_hex (TH->win_edge), 0);
			lv_obj_set_style_border_width (s_Strip, TH->edge_w, 0);
			lv_obj_set_style_pad_hor (s_Strip, LU (10) - TH->edge_w, 0);
			lv_obj_set_style_pad_ver (s_Strip, (sh - f->line_height) / 2 - TH->edge_w, 0);
			lv_obj_set_width (s_Strip, sw);
			lv_label_set_long_mode (s_Strip, LV_LABEL_LONG_MODE_CLIP);
		}
		lv_obj_t *r = th_box (scr, W, 0, rail, TH->h);		// the rail: the Rytm's T1..T8, the page's key a light pill
		lv_obj_set_style_bg_color (r, lv_color_hex (TH->hc ? 0x000000 : THEME_BOXED (TH->id) ? TH->bg : 0x0D0A2A), 0);	// (the rail's own night blue, black in high contrast; its keys at 0: the border shifts the content by 1)
		lv_obj_set_style_bg_opa (r, LV_OPA_COVER, 0);
		lv_obj_set_style_border_color (r, lv_color_hex (TH->hc ? TH->accent : TH->win_edge), 0);
		lv_obj_set_style_border_width (r, TH->hc ? 3 : gsq ? 0 : TH->edge_w, 0);	// (SIDECAR, GRID: the keys' own left edge is the line)		// (high contrast: the accent line along the rail's inner edge)
		lv_obj_set_style_border_side (r, LV_BORDER_SIDE_LEFT, 0);
		const int p = (TH->h - LU (6)) / NAV_N;
		for (int i = 0; i < NAV_N; i++)
		{
			// (SIDECAR, GRID: a pixel taller, so the keys share their edge)
			s_Nav[i] = th_key (r, 0, LU (3) + i * p, rail - (TH->hc ? 3 : gsq ? 0 : TH->edge_w), p + (gsq && i < NAV_N - 1 ? 1 : 0), kNavName[i], TH_KEY_NAV, nav_cb, (void *) (intptr_t) i);
			th_key_sub (s_Nav[i], nav_t (i));
		}
	}
	else
	{
		s_PageName = 0;
		const int bx = LU (64) + th_text_width (fw, "SIDECAR") + 7 * ls + LU (14);	// the FX badge right of SIDECAR, before the keys
		s_Rytm = label_w (bar, LU (64), LU (30), bx - LU (66), TH->f_micro, TH->win_dim, "");	// under SIDECAR
		s_Badge = badge_build (bar, bx, LU (4), LU (296) - bx, LU (44));
		// the eight navigation keys (UX review N1): pills, the name and its UP + T trig
		const int nx0 = LU (300), nkw = (W - LU (12) - nx0 + LU (4)) / NAV_N;
		for (int i = 0; i < NAV_N; i++)
		{
			s_Nav[i] = th_key (bar, nx0 + i * nkw, 3, nkw - LU (4) + (gsq ? LU (4) + (i < NAV_N - 1) : 0), LU (46), kNavName[i], (i == NAV_SET ? TH_KEY_FUNC : TH_KEY) | TH_KEY_TAB, nav_cb, (void *) (intptr_t) i);
			th_key_font (s_Nav[i], TH->f_small);
			th_key_sub (s_Nav[i], nav_t (i));
		}
	}

	sidecar_seqed_create (scr, LU (52), seq_cmd, 0);
	sidecar_seqed_set_rytm_cb (to_rytm);
	sidecar_rytmpat_create (scr, LU (52), to_seq);
	sidecar_wgview_create (scr, LU (110));
	sidecar_wgview_set_command (command);
	sidecar_wgview_set_page (pool_page);
	sidecar_wgview_set_preset (preset_page);
	sidecar_preset_create (scr, LU (110));
	sidecar_preset_set_command (command);
	sidecar_preset_set_pool (preset_back);
	sidecar_voice_create (scr, LU (110));
	sidecar_voice_set_command (command);
	sidecar_insfx_create (scr, LU (110));
	sidecar_insfx_set_command (command);
	sidecar_mfx_create (scr, LU (110));
	sidecar_mfx_set_command (command);
	sidecar_morph_create (scr, LU (110));
	sidecar_morph_set_command (command);
	sidecar_xy_create (scr, LU (110));
	sidecar_xy_set_command (command);
	sidecar_loop_create (scr, LU (110));
	sidecar_loop_set_command (command);
	home_perform (s_Pg[PG_PERFORM]);
	sidecar_song_create (scr, LU (110), song_cmd);
	sidecar_rec_create (scr, LU (110), rec_cmd);
	sidecar_scope_create (scr, LU (110));
	sidecar_status_create (scr, LU (110));
	sidecar_project_create (scr, LU (110), project_cmd);
	sidecar_chop_create (scr, LU (110));
	sidecar_chop_set_command (command);
	sidecar_sedit_create (scr, LU (110));
	sidecar_sedit_set_command (command);
	sidecar_voice_set_tap (voice_tap);

	sub_build (scr);
	sc_sound (s_Pg[PG_SOUND]);
	sc_midi (s_Pg[PG_MIDI]);
	sc_fx (s_Pg[PG_FX]);
	sc_about (s_Pg[PG_ABOUT]);
	sc_display (s_Pg[PG_DISPLAY]);
	sc_service (s_Pg[PG_SERVICE]);
	sc_offload (s_Pg[PG_OFFLOAD]);
	home_overview (s_Home);
}

// ---- the supply warning's close key (s_PowerShut above): an x painted at the banner's right end, its touch target
// the size of the small keys (OLED: 30 x 22 dots, reaching below the 13-dot bar; SIDECAR: the 52 px bar's height)
static void power_x_draw (lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target_obj (e);
	lv_layer_t *l = lv_event_get_layer (e);
	lv_area_t c;
	lv_obj_get_coords (o, &c);
	const int bh = oled () ? TBH : lv_area_get_height (&c);			// the bar's height (the rest: touch only)
	const int n = oled () ? 9 : LU (18), t = oled () ? 1 : LU (3);		// the x's size and stroke
	const int x0 = lv_area_get_width (&c) - (oled () ? LU (7) : LU (20)) - n, y0 = (bh - n) / 2;
	const uint32_t ink = oled () ? 0x000000 : TH->bg;			// the banner's text colour
	for (int i = 0; i <= n - t; i++)
	{
		th_fill (l, &c, x0 + i, y0 + i, x0 + i + t - 1, y0 + i + t - 1, ink, LV_OPA_COVER, 0);
		th_fill (l, &c, x0 + n - t - i, y0 + i, x0 + n - 1 - i, y0 + i + t - 1, ink, LV_OPA_COVER, 0);
	}
}
static void power_x_cb (lv_event_t *e)
{
	if (lv_event_get_code (e) != LV_EVENT_CLICKED) return;
	lv_snprintf (s_PowerShut, sizeof s_PowerShut, "%s", s_Banner);	// the supply's text (the key shows only with it)
	lv_obj_add_flag (s_Power, LV_OBJ_FLAG_HIDDEN);
	lv_obj_add_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN);
	if (s_bHaveSt)						// at once: a temperature warning under it shows now
	{
		sidecar_ui_status_t st = s_St;
		sidecar_ui_status (&st);
	}
}
static void power_x_build (lv_obj_t *top)
{
	const int w = oled () ? LU (30) : LU (56), h = oled () ? LU (22) : LU (52);
	s_PowerX = th_box (top, (oled () ? OW : th_page_w ()) - w, 0, w, h);
	lv_obj_add_flag (s_PowerX, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb (s_PowerX, power_x_draw, LV_EVENT_DRAW_MAIN, 0);
	lv_obj_add_event_cb (s_PowerX, power_x_cb, LV_EVENT_CLICKED, 0);
	lv_obj_add_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN);
}

// ---- the link animation: a banner over the top of the screen when the Rytm's link comes up or drops (not on a page
// change or a rebuild: only a change of s->rytm). The Rytm's own CONNECTED splash is the model (core/ui/remote.cpp:
// a 150 ms ease-out slide, a short hold): the banner opens as a curtain from the left (CONN_IN), the word slides in
// from the right and a row of dots / LEDs sweeps across (up: lit left to right, down: put out right to left), then the
// curtain leaves to the right (CONN_OUT), uncovering the normal indicator last. One object on the top layer, never
// clickable, redrawn at 25 fps while it runs (its own small area, no page redraw); hidden otherwise.
enum { CONN_TICK = 40, CONN_IN = 260, CONN_OUT = 280, CONN_UP_MS = 1400, CONN_DOWN_MS = 1100 };
static lv_obj_t *s_Conn;
static lv_timer_t *s_ConnTimer;
static int s_nLink = -1;				// the link as last seen (-1: no status yet); survives a rebuild
static int s_ConnUp, s_ConnDur;
static uint32_t s_ConnT0;

static int conn_h (void) { return LU (oled () ? 26 : 52); }
static int conn_w (void) { return th_page_w (); }
static int ease_out (int t, int T) { if (t <= 0) return 0; if (t >= T) return 256; int r = T - t; return 256 - r * r * 256 / (T * T); }
static int ease_in (int t, int T) { if (t <= 0) return 0; if (t >= T) return 256; return t * t * 256 / (T * T); }

static void conn_draw_body (lv_event_t *e);
static void conn_draw (lv_event_t *e)		// (the word slides in past its edge on purpose: not a text-fit failure)
{
	th_fit_fn keep = th_fit_report;
	th_fit_report = 0;
	conn_draw_body (e);
	th_fit_report = keep;
}
static void conn_draw_body (lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target_obj (e);
	lv_layer_t *l = lv_event_get_layer (e);
	lv_area_t c;
	lv_obj_get_coords (o, &c);
	const int w = lv_area_get_width (&c), h = lv_area_get_height (&c), t = (int) (lv_tick_get () - s_ConnT0), up = s_ConnUp;
	const int vx1 = t < CONN_IN ? w * ease_out (t, CONN_IN) / 256 : w;			// the curtain's visible part [vx0, vx1)
	const int vx0 = t > s_ConnDur - CONN_OUT ? w * ease_in (t - (s_ConnDur - CONN_OUT), CONN_OUT) / 256 : 0;
	if (vx1 <= vx0) return;
	lv_area_t keep = l->_clip_area, vis = {c.x1 + vx0, c.y1, c.x1 + vx1 - 1, c.y2};
	if (!lv_area_intersect (&l->_clip_area, &keep, &vis)) { l->_clip_area = keep; return; }
	const int od = oled ();
	char cw[48];
	lv_snprintf (cw, sizeof cw, "%s %s", s_BoxUp, up ? "CONNECTED" : "DISCONNECTED");
	const char *word = od ? (up ? "CONNECTED" : "DISCONNECTED") : cw;
	const lv_font_t *f = od ? TH->f_big : TH->f_title;
	const int tw = th_text_width (f, word);
	int tx = od ? (w - tw) / 2 : w - 24 - tw;
	tx += (w - tx) * (256 - ease_out (t - 100, 380)) / 256;				// in from the right edge, easing out
	if (od)
	{
		const uint32_t hi = up ? TH->accent_hi : TH->ink, lo = up ? TH->accent : TH->dim;
		th_fill (l, &c, 0, 0, w - 1, h - 1, TH->bg, LV_OPA_COVER, 0);
		th_fill (l, &c, 0, h - 1, w - 1, h - 1, DOT_DOTTED, LV_OPA_COVER, 0);
		th_text (l, &c, tx, 1, tw + LU (4), f, th_mix (hi, lo, t < 400 ? 0 : t > 700 ? 256 : (t - 400) * 256 / 300), LV_TEXT_ALIGN_LEFT, word);
		// the sweep: 2x2 dots every 4 dots along the bottom, a bright head with a trail
		const int n = (w - LU (8)) / 4, p = n * ease_out (t - 120, 760) / 256 - 1;
		for (int i = 0; i < n; i++)
		{
			uint32_t col;
			if (up) col = i > p ? 0x1E1E1E : th_mix (hi, lo, p - i < 6 ? (p - i) * 42 : 256);
			else col = n - 1 - i > p ? TH->dim : 0x1E1E1E;
			th_fill (l, &c, LU (4) + 4 * i, h - LU (5), LU (5) + 4 * i, h - LU (4), col, LV_OPA_COVER, 0);
		}
		if (t < CONN_IN) th_fill (l, &c, vx1 - 2, 0, vx1 - 1, h - 1, hi, LV_OPA_COVER, 0);
		else if (vx0 > 0) th_fill (l, &c, vx0, 0, vx0 + 1, h - 1, TH->dim, LV_OPA_COVER, 0);
	}
	else
	{
		const uint32_t lit = th_led (up ? LED_OK : LED_REC);
		const int n = LU (16), step = LU (22), x0 = LU (22), p = n * ease_out (t - 120, 760) / 256 - 1, cy = h / 2 - 1;
		th_fill (l, &c, 0, 0, w - 1, h - 1, TH->win, LV_OPA_COVER, 0);
		th_fill (l, &c, 0, h - 3, w - 1, h - 1, TH->win_edge, LV_OPA_COVER, 0);
		for (int i = 0; i < n; i++)
		{
			const int cx = x0 + i * step, on = up ? i <= p : n - 1 - i > p;
			if (on && up && p < n - 1 && p - i < 3)			// the glow around the head
				th_fill (l, &c, cx - LU (9), cy - LU (9), cx + LU (9), cy + LU (9), th_mix (TH->win, lit, 150 - (p - i) * 45), LV_OPA_COVER, LV_RADIUS_CIRCLE);
			th_fill (l, &c, cx - LU (5), cy - LU (5), cx + LU (5), cy + LU (5), on ? lit : TH->win_edge, LV_OPA_COVER, LV_RADIUS_CIRCLE);
		}
		th_text (l, &c, tx, (h - 3 - f->line_height) / 2, tw + LU (8), f, TH->win_ink, LV_TEXT_ALIGN_LEFT, word);
		if (t < CONN_IN) th_fill (l, &c, vx1 - 3, 0, vx1 - 1, h - 1, lit, LV_OPA_COVER, 0);
		else if (vx0 > 0) th_fill (l, &c, vx0, 0, vx0 + 2, h - 1, TH->win_dim, LV_OPA_COVER, 0);
	}
	l->_clip_area = keep;
}

static void conn_tick (lv_timer_t *tm)
{
	if (!s_Conn || (int) (lv_tick_get () - s_ConnT0) >= s_ConnDur)
	{
		if (s_Conn) lv_obj_add_flag (s_Conn, LV_OBJ_FLAG_HIDDEN);
		lv_timer_delete (tm);
		s_ConnTimer = 0;
		return;
	}
	lv_obj_invalidate (s_Conn);
}

static void conn_start (int up)
{
	if (!s_Conn || !s_nBuilt) return;
	s_ConnUp = up;
	s_ConnDur = up ? CONN_UP_MS : CONN_DOWN_MS;
	s_ConnT0 = lv_tick_get ();
	lv_obj_remove_flag (s_Conn, LV_OBJ_FLAG_HIDDEN);
	lv_obj_invalidate (s_Conn);
	if (!s_ConnTimer) s_ConnTimer = lv_timer_create (conn_tick, CONN_TICK, 0);
}

static void conn_build (lv_obj_t *top)
{
	if (s_ConnTimer) lv_timer_delete (s_ConnTimer);		// (a rebuild: the old object went with the top layer)
	s_ConnTimer = 0;
	s_Conn = th_box (top, 0, 0, conn_w (), conn_h ());
	lv_obj_remove_flag (s_Conn, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_flag (s_Conn, LV_OBJ_FLAG_HIDDEN);
	lv_obj_add_event_cb (s_Conn, conn_draw, LV_EVENT_DRAW_MAIN, 0);
}

// ---- building, the theme switch

static void dim_layer (void);

static void build (void)
{
	lv_obj_t *scr = lv_screen_active ();
	memset (s_Seg, 0, sizeof s_Seg);
	memset (s_Pg, 0, sizeof s_Pg);
	memset (s_Nav, 0, sizeof s_Nav);
	s_Strip = 0;
	s_Title = s_Rytm = s_SetTitle = s_Taps2 = s_Touch2 = s_Map = s_Stale = s_PageName = 0;
	s_NoFeed = s_NoFeedName = 0;
	s_OffEngine = s_OffGate = s_OffWhy = s_OffMsg = s_OffSmpWhy = s_OffSmpOnly = s_OffSmpHint = s_Badge = 0;
	s_bBadgeDim = 0;
	s_CalOv = s_CalState = 0;					// (the top layer was cleaned)
	s_nCalStep = -1;
	s_nCalCal = -1;
	s_Blocks = s_Underruns = s_NowPat = s_NowTr = s_NowRec = s_Health = s_Project = 0;
	s_OvXy = s_OvFx[0] = s_OvFx[1] = s_OvRecDot = s_HealthD = s_HealthC = s_PerfRec = s_PerfKill = s_PerfTitle = 0;
	memset (s_OvMeter, 0, sizeof s_OvMeter);
	memset (s_OvPct, 0, sizeof s_OvPct);
	memset (s_OvPoly, 0, sizeof s_OvPoly);
	memset (s_OvLink, 0, sizeof s_OvLink);
	memset (s_nTrouble, 0, sizeof s_nTrouble);
	s_FxRoute[0] = s_FxRoute[1] = 0;
	memset (s_Load, 0, sizeof s_Load);
	memset (s_USlot, 0, sizeof s_USlot);
	if (s_UTimer) { lv_timer_delete (s_UTimer); s_UTimer = 0; }
	lv_obj_set_style_bg_color (scr, lv_color_hex (TH->bg), 0);
	lv_obj_set_style_bg_opa (scr, LV_OPA_COVER, 0);
	lv_obj_set_style_text_color (scr, lv_color_hex (TH->ink), 0);
	lv_obj_set_style_text_font (scr, TH->f_body, 0);
	lv_obj_remove_flag (scr, LV_OBJ_FLAG_SCROLLABLE);
	if (oled ()) oled_build (scr); else sc_build (scr);

	// the dot under the finger (top layer, never clickable), the power warning's banner, the dimming layer
	lv_obj_t *top = lv_layer_top ();
	{	// the panel for a page the caller does not feed: over the content, never the navigation (under the finger's dot)
		const int y0 = oled () ? 0 : LU (52), w = oled () ? NAVX : th_page_w (), h = TH->h - y0;
		const lv_font_t *ft = oled () ? TH->f_body : TH->f_title;
		s_NoFeed = th_box (top, 0, y0, w, h);
		lv_obj_add_flag (s_NoFeed, LV_OBJ_FLAG_CLICKABLE);			// (the page under it does not get the touch)
		lv_obj_set_style_bg_color (s_NoFeed, lv_color_hex (TH->bg), 0);
		lv_obj_set_style_bg_opa (s_NoFeed, LV_OPA_COVER, 0);
		lv_obj_t *l1 = label_w (s_NoFeed, 0, h / 2 - ft->line_height * 2, w, ft, TH->ink, "NOT IN THE REMOTE YET");
		s_NoFeedName = label_w (s_NoFeed, 0, h / 2, w, ft, TH->accent, "");
		lv_obj_t *l3 = label_w (s_NoFeed, 0, h / 2 + ft->line_height * 2, w, TH->f_micro, TH->dim, "USE THE SIDECAR SCREEN FOR THIS PAGE");
		lv_obj_set_style_text_align (l1, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_text_align (s_NoFeedName, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_text_align (l3, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_add_flag (s_NoFeed, LV_OBJ_FLAG_HIDDEN);
	}
	s_Dot = th_box (top, 0, 0, oled () ? LU (11) : LU (16), oled () ? LU (11) : LU (16));
	lv_obj_set_style_radius (s_Dot, oled () ? 0 : LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_border_color (s_Dot, lv_color_hex (oled () ? TH->ink : TH->accent), 0);
	lv_obj_set_style_border_width (s_Dot, oled () ? 1 : 2, 0);
	lv_obj_add_flag (s_Dot, LV_OBJ_FLAG_HIDDEN);
	s_Power = th_titlebar (top, 0, 0, oled () ? OW : th_page_w (), oled () ? TBH : LU (52));
	lv_obj_add_flag (s_Power, LV_OBJ_FLAG_HIDDEN);
	power_x_build (top);
	conn_build (top);					// under the dimming layer
	// F2: VOICE, INSERT FX and PAT mirror the Rytm: while it is not connected they say they show the last they had
	char sb[64];
	lv_snprintf (sb, sizeof sb, oled () ? "NO %s: SHOWING LAST" : "%s not connected: showing the last", oled () ? s_BoxUp : s_Box);
	s_Stale = th_label (top, oled () ? OW - LU (172) : th_page_w () - (TH->big ? 350 : 330), oled () ? 1 : LU (56), TH->big && !oled () ? TH->f_small : TH->f_body, TH->bad, sb);
	th_label_color (s_Stale, TH->bad);
	lv_obj_add_flag (s_Stale, LV_OBJ_FLAG_HIDDEN);
	{	// N3: the UP map (every UP + key: the device's table), shown while UP is held alone on the Rytm
		static char c1[400], c2[400];
		const lv_font_t *f = oled () ? TH->f_body : TH->f_title;
		uint32_t ink = oled () ? TH->ink : TH->win_ink;
		map_cols (!oled (), c1, c2, sizeof c1);
		s_Map = th_label (top, oled () ? LU (60) : LU (150), oled () ? LU (30) : LU (60), f, ink, c1);
		lv_point_t w1, w2, wt;
		lv_text_get_size (&w1, strchr (c1, '\n') + 1, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);	// the left column
		lv_text_get_size (&wt, c1, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		lv_text_get_size (&w2, c2, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		int x2 = w1.x + (LU (oled () ? 14 : 28));
		th_label (s_Map, x2, 0, f, ink, c2);
		lv_obj_set_width (s_Map, (x2 + w2.x > wt.x ? x2 + w2.x : wt.x) + 2 * (oled () ? LU (8) : LU (18)) + LU (4));
		lv_obj_set_style_bg_color (s_Map, lv_color_hex (oled () ? 0x000000 : TH->win), 0);
		lv_obj_set_style_bg_opa (s_Map, LV_OPA_COVER, 0);
		lv_obj_set_style_border_color (s_Map, lv_color_hex (oled () ? TH->ink : TH->accent), 0);
		lv_obj_set_style_border_width (s_Map, oled () ? 1 : 2, 0);
		lv_obj_set_style_pad_all (s_Map, LU (oled () ? 8 : 18), 0);
		if (!s_nMap) lv_obj_add_flag (s_Map, LV_OBJ_FLAG_HIDDEN);
	}
	s_Dim = 0;
	dim_layer ();
	s_nBuilt = 1;
	s_nRytm = -1;
	s_nTouchSeen = -1;
	for (int i = 0; i < SEG_N; i++) if (s_Seg[i]) s_Sel[i] = -2;
	if (s_bHaveSt)
	{
		sidecar_ui_status_t st = s_St;
		sidecar_ui_status (&st);
	}
	char b[24];
	lv_snprintf (b, sizeof b, oled () ? "TAPS %u" : "taps: %u", s_nTaps);
	set_text (s_Taps2, b);
	touch_view (s_nTouchShown);
	seg_set (SEG_STYLE, s_nStyle);
	seg_set (SEG_LOOK, sidecar_dot_get_look ());
	seg_set (SEG_CONTRAST, sidecar_theme_get_contrast ());
	if (s_Seg[SEG_VOICE]) { th_seg_set (s_Seg[SEG_VOICE], sidecar_ui_voice_pos (s_nVoice)); s_Sel[SEG_VOICE] = sidecar_ui_voice_pos (s_nVoice); }
	show_page (s_nPage);
}

void sidecar_ui_create (void)
{
	lv_display_t *d = lv_display_get_default ();
	if (!s_PhysW)
	{
		s_PhysW = (int) lv_display_get_horizontal_resolution (d);
		s_PhysH = (int) lv_display_get_vertical_resolution (d);
	}
	sidecar_theme_screen (s_PhysW, s_PhysH);		// 1024x600, 1280x720: their layouts
	sidecar_theme_set (s_nStyle);
	int uw = s_PhysW / TH->dot, uh = s_PhysH / TH->dot;	// OLED: dots (TH->dot physical pixels each)
	lv_display_set_resolution (d, uw < TH->w ? uw : TH->w, uh < TH->h ? uh : TH->h);	// never past a smaller screen
	build ();
}

// the redraw after a switch, in bands: one band each lv_timer_handler call (each core 0 Update draws about a quarter or a
// sixth of the screen, never all of it at once), a wipe from the top
static int s_nWipe, s_nWipeBands;
static void rebuild (void);
static void wipe_cb (lv_timer_t *t)
{
	lv_display_t *d = lv_display_get_default ();
	int h = (int) lv_display_get_vertical_resolution (d), w = (int) lv_display_get_horizontal_resolution (d);
	lv_area_t a = {0, s_nWipe * h / s_nWipeBands, w - 1, (s_nWipe + 1) * h / s_nWipeBands - 1};
	lv_obj_invalidate_area (lv_screen_active (), &a);
	if (++s_nWipe >= s_nWipeBands) lv_timer_delete (t);
}

void sidecar_ui_style (int style)
{
	style = style == THEME_SIDECAR || style == THEME_GRID ? style : THEME_OLED;
	if (style == s_nStyle && s_nBuilt) return;
	s_nStyle = style;
	if (!s_nBuilt) return;					// sidecar_ui_create builds it
	rebuild ();
}

// the pages built again in the theme set (a new theme, or a box with other names)
static void rebuild (void)
{
	// the old objects go first (seqed / rytmpat keep their models: their create re-reads them); nothing is drawn
	// while the pages are rebuilt, then the screen is redrawn band by band (wipe_cb)
	lv_display_t *d = lv_display_get_default ();
	lv_display_enable_invalidation (d, false);
	s_LateOv = s_LateT1 = s_LateT2 = s_LateYes = s_LateNo = 0;	// (the late-computer prompt too: on the top layer, made again on demand)
	s_NoteOv = s_Note1 = s_Note2 = 0;	// (the notice is on the top layer: cleaned with it, made again on demand)
	lv_obj_clean (lv_layer_top ());
	lv_obj_clean (lv_screen_active ());
	sidecar_ui_create ();
	lv_obj_update_layout (lv_screen_active ());		// the new objects' places, still without invalidating
	lv_obj_update_layout (lv_layer_top ());
	lv_display_enable_invalidation (d, true);
	s_nWipe = 0;
	s_nWipeBands = oled () ? 4 : 6;
	lv_timer_create (wipe_cb, 0, 0);
}

int sidecar_ui_get_style (void) { return s_nStyle; }
int sidecar_ui_dot (void) { return TH->dot; }

void sidecar_ui_origin (int *x, int *y)
{
	int x0 = (s_PhysW - TH->w * TH->dot) / 2, y0 = (s_PhysH - TH->h * TH->dot) / 2;	// 0 on 800x480 and 1024x600
	*x = x0 > 0 ? x0 : 0;
	*y = y0 > 0 ? y0 : 0;
}

void sidecar_ui_to_ui (int *x, int *y)
{
	int ox, oy, d = TH->dot;
	sidecar_ui_origin (&ox, &oy);
	lv_display_t *dd = lv_display_get_default ();
	int w = (int) lv_display_get_horizontal_resolution (dd), h = (int) lv_display_get_vertical_resolution (dd);
	int ux = (*x - ox) / d, uy = (*y - oy) / d;
	*x = ux < 0 ? 0 : ux >= w ? w - 1 : ux;
	*y = uy < 0 ? 0 : uy >= h ? h - 1 : uy;
}

int sidecar_ui_bright (void)
{
	if (!oled ()) return 256;
	return 256 - (100 - s_nDim) * 256 * 70 / (95 * 100);	// as the black layer: 5 % still about 30 % bright
}

static void dim_layer (void)
{
	if (oled ())						// the dot expansion dims (sidecar_ui_bright): a redraw
	{
		lv_obj_invalidate (lv_screen_active ());
		return;
	}
	if (!s_Dim)
	{
		s_Dim = lv_obj_create (lv_layer_top ());		// over everything, never takes a touch
		lv_obj_remove_style_all (s_Dim);
		lv_obj_set_size (s_Dim, LV_PCT (100), LV_PCT (100));
		lv_obj_set_style_bg_color (s_Dim, lv_color_hex (0x000000), 0);
		lv_obj_remove_flag (s_Dim, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_flag (s_Dim, LV_OBJ_FLAG_IGNORE_LAYOUT);
	}
	// the darkest setting (5 %) still leaves the picture readable: the black layer is at most 70 % opaque, so the
	// brightness slider can always be found again
	lv_obj_set_style_bg_opa (s_Dim, (lv_opa_t) ((100 - s_nDim) * 255 * 70 / (95 * 100)), 0);
	if (s_nDim >= 100) lv_obj_add_flag (s_Dim, LV_OBJ_FLAG_HIDDEN);
	else lv_obj_remove_flag (s_Dim, LV_OBJ_FLAG_HIDDEN);
}

void sidecar_ui_dim (int percent)
{
	if (percent < 5) percent = 5;
	if (percent > 100) percent = 100;
	if (percent == s_nDim) return;
	s_nDim = percent;
	if (s_nBuilt) dim_layer ();
}

// ---- the state

static void fmt_rec (char *b, int cap, const sidecar_ui_status_t *s, const char *off)
{
	if (s->rec == 2) lv_snprintf (b, cap, "REC %u:%02u:%02u", s->rec_secs / 3600, s->rec_secs / 60 % 60, s->rec_secs % 60);
	else lv_snprintf (b, cap, "%s", s->rec == 1 ? (oled () ? "ARMED" : "REC armed") : off);
}

// HOME > Overview: the Perform summary, the recorder, the one thing wrong, the links (everything from the status the UI is given)
static void home_lines (const sidecar_ui_status_t *s, int power)
{
	const int O = oled ();
	const uint32_t ink = O ? TH->ink : TH->win_ink, dim = O ? TH->dim : TH->win_dim;
	char b[80], p[6][48];
	int np = 0;
	// what is wrong, first the engine's, then the voices', then the user machines'
	if (s->underruns) lv_snprintf (p[np++], sizeof p[0], O ? "%u UNDERRUNS" : "%u underruns", s->underruns);
	if (power) lv_snprintf (p[np++], sizeof p[0], "%s", O ? "POWER TOO WEAK" : "power too weak");
	int hi = -1, hc = -1;
	for (int c = 0; c < SIDECAR_UI_CORES; c++) if (s->load[c] > hi) hi = s->load[c], hc = c;
	if (hi >= 85) lv_snprintf (p[np++], sizeof p[0], O ? "CORE %d AT %d%%" : "core %d at %d %%", hc, hi);
	if (s->temp_warn) lv_snprintf (p[np++], sizeof p[0], O ? "SOC %dC TOO HOT" : "SoC %d \xC2\xB0" "C too hot", s->temp_c);
	if (s->lfo_full) lv_snprintf (p[np++], sizeof p[0], O ? "%s LINK FULL" : "%s link full", O ? s_BoxUp : s_Box);
	for (int i = 0; i < SIDECAR_UI_TRACKS && np < 6; i++)
		if (s->vmuted[sidecar_ui_voice_at (i)]) lv_snprintf (p[np++], sizeof p[0], O ? "%s MUTED BY THE GUARD" : "%s muted by the guard", sidecar_ui_voice (sidecar_ui_voice_at (i)));
	for (int i = 0; i < 5 && np < 6; i++)
		if (s_UState[i] >= 2 && s_UState[i] <= 5) lv_snprintf (p[np++], sizeof p[0], "U%d: %s", i + 1, s_UText[i]);
	char cpu[64];
	if (hi >= 0 && s->temp_c > 0) lv_snprintf (cpu, sizeof cpu, O ? "CPU %d%%  %dC  %u UNDERRUNS" : "CPU %d %% - %d \xC2\xB0" "C - %u underruns", hi, s->temp_c, s->underruns);
	else if (hi >= 0) lv_snprintf (cpu, sizeof cpu, O ? "CPU %d%%  %u UNDERRUNS" : "CPU %d %% - %u underruns", hi, s->underruns);
	else lv_snprintf (cpu, sizeof cpu, "%s", "");
	if (np == 0) lv_snprintf (b, sizeof b, "%s", O ? "ALL FINE" : "All fine");
	else if (np == 1) lv_snprintf (b, sizeof b, "%s", O ? "1 THING TO LOOK AT" : "1 thing to look at");
	else lv_snprintf (b, sizeof b, O ? "%d THINGS TO LOOK AT" : "%d things to look at", np);
	set_text (s_Health, b);
	if (s_Health) th_label_color (s_Health, np ? TH->bad : O ? TH->ink : TH->ok);
	// UX phase 1 item 1d: all fine, the line under it says who plays the Rytm's delay and reverb (the CPU stays on STATUS)
	const char *fx = s->fx_engine < 0 ? 0 : s->fx_engine ? (O ? kFxEngineSidecar : kFxEngineSidecarText) : (O ? kFxEngineRytm : kFxEngineRytmText);
	set_text (s_HealthD, np ? p[0] : fx ? fx : s_bOvWide ? "" : cpu);
	set_text (s_HealthC, np ? cpu : "");
	// the recorder
	fmt_rec (b, sizeof b, s, O ? "OFF" : "off");
	set_text (s_NowRec, b);
	if (s_NowRec) th_label_color (s_NowRec, s->rec == 2 ? TH->bad : s->rec == 1 ? ink : dim);
	if (s_OvRecDot)
	{
		lv_obj_set_style_bg_color (s_OvRecDot, lv_color_hex (s->rec == 2 ? TH->bad : s->rec == 1 ? ink : O ? TH->dim : TH->faint), 0);
		lv_obj_set_style_bg_opa (s_OvRecDot, LV_OPA_COVER, 0);
		lv_obj_set_style_radius (s_OvRecDot, O || THEME_BOXED (TH->id) ? 0 : LV_RADIUS_CIRCLE, 0);
	}
	// the links
	const char *host = s->host[0] ? s->host : "sidecar.local";
	char gad[32];
	if (s->gadget[0]) lv_snprintf (gad, sizeof gad, "%s", s->gadget); else lv_snprintf (gad, sizeof gad, "%s", O ? "NONE" : "none");
	if (s_bOvWide)
	{
		lv_snprintf (b, sizeof b, s->rytm ? (s->blocks ? (O ? "CONNECTED, OVERBRIDGE" : "connected, Overbridge") : (O ? "CONNECTED" : "connected")) : (O ? "NOT CONNECTED" : "not connected"));
		set_text (s_OvLink[0], b);
		if (s_OvLink[0]) th_label_color (s_OvLink[0], s->rytm ? ink : TH->bad);
		lv_snprintf (b, sizeof b, s->mac > 0 ? (O ? "%s, AUDIO ON" : "%s, computer audio on") : "%s", gad);
		set_text (s_OvLink[1], b);
		if (O) lv_snprintf (b, sizeof b, "%s", s->ip[0] ? s->ip : "NOT UP");
		else lv_snprintf (b, sizeof b, "%s - %s", host, s->ip[0] ? s->ip : "not up");
		set_text (s_OvLink[2], b);
	}
	else
	{
		set_text (s_OvLink[0], host);
		if (O) lv_snprintf (b, sizeof b, "%s", s->ip[0] ? s->ip : "NOT UP");
		else lv_snprintf (b, sizeof b, "%s%s%s%s", s->ip[0] ? s->ip : "not up", s->gadget[0] ? " - USB-C " : "", s->gadget[0] ? gad : "", "");
		set_text (s_OvLink[1], b);
	}
	// the Perform summary: the pad's HOLD and its first targets (while the engine's view is wanted: sidecar_xy_wanted), the send FX
	char xn[16], yn[16], t2[40];
	sidecar_xy_axes (xn, yn, sizeof xn);
	if (xn[0] || yn[0]) lv_snprintf (t2, sizeof t2, "%s%s%s%s%s", xn[0] ? "X " : "", xn, xn[0] && yn[0] ? "  " : "", yn[0] ? "Y " : "", yn);
	else lv_snprintf (t2, sizeof t2, "%s", O ? "NO TARGETS" : "no targets");
	if (s_OvXy)
	{
		th_key_text (s_OvXy, sidecar_xy_hold_shown () ? (O ? "HOLD ON" : "Hold on") : (O ? "HOLD OFF" : "Hold off"));
		char t3[40];
		const lv_font_t *tf = O ? TH->f_micro : TH->f_small;
		const int tfw = lv_obj_get_width (s_OvXy) - (O ? LU (10) : LU (22));
		if (th_text_width (tf, t2) > tfw && xn[0]) lv_snprintf (t2, sizeof t2, "X %s", xn);		// both do not fit: X's
		th_fit_middle (t3, sizeof t3, tf, t2, tfw);
		th_key_sub (s_OvXy, t3);
	}
	for (int k = 0; k < 2; k++)
	{
		if (!s_OvFx[k]) continue;
		int off = !s->fx_type[k][0] || !strcmp (s->fx_type[k], "OFF");
		th_key_text (s_OvFx[k], s->fx_type[k][0] ? s->fx_type[k] : "-");
		th_key_sub (s_OvFx[k], off ? "" : s->fx_post[k] ? (O ? "POST" : "post") : (O ? "PRE" : "pre"));
	}
	if (s_PerfRec) th_key_text (s_PerfRec, s->rec == 2 ? (O ? "STOP REC" : "Stop rec") : "REC");
}

// HOME's U1..U5 as the last status gave them: the text, the state (rmp_slot_state: 0 empty 1 ready 2..5 a problem
// 6 loading) and when an error began; a timer moves the loading dots and blinks a new error (L2: 1 Hz for 3 s)
static void uslot_tick (lv_timer_t *t);
static void uslot_paint (void)
{
	int moving = 0;
	uint32_t now = lv_tick_get ();
	for (int i = 0; i < 5; i++)
	{
		if (!s_USlot[i]) continue;
		int st = s_UState[i], err = st >= 2 && st <= 5;
		char b[32];
		uint32_t ink = oled () ? TH->ink : TH->win_ink, dim = oled () ? TH->dim : TH->win_dim;
		if (st == 6)
		{
			static const char *const kDots[4] = {"", ".", "..", "..."};
			lv_snprintf (b, sizeof b, "%s%s", s_UText[i], kDots[now / 300 % 4]);
			moving = 1;
		}
		else lv_snprintf (b, sizeof b, "%s", s_UText[i]);
		set_text (s_USlot[i], b);
		int on = err && (now - s_UErrT0[i] >= 3000 || now / 500 % 2 == 0);	// blinking at first, then steady
		if (err && now - s_UErrT0[i] < 3000) moving = 1;
		if (oled ())
		{
			th_label_color (s_USlot[i], on ? 0x000000 : err ? TH->ink : st == 1 ? ink : dim);
			lv_obj_set_style_bg_color (s_USlot[i], lv_color_hex (TH->accent_hi), 0);
			lv_obj_set_style_bg_opa (s_USlot[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
		}
		else th_label_color (s_USlot[i], err ? TH->bad : st == 1 ? ink : dim);	// SIDECAR: coral
	}
	if (moving && !s_UTimer) s_UTimer = lv_timer_create (uslot_tick, 150, 0);
	else if (!moving && s_UTimer) { lv_timer_delete (s_UTimer); s_UTimer = 0; }
}
static void uslot_tick (lv_timer_t *t) { (void) t; uslot_paint (); }

// the lit pill follows the page's own view (SONG's how-to closed by its CANCEL, REC's TAKES)
static void sub_sync (void)
{
	const int sec = s_nNavLit;
	if (sec < 0 || !s_Seg[SEG_SUB + sec]) return;
	const int p = page_pill (s_nPage, sec);
	if (p >= 0) { s_nSub[sec] = p; seg_set (SEG_SUB + sec, p); }
}

// Settings > Offload and the header's badge from the engine's state (only a change reaches LVGL: set_text, seg_set)
static void offload_view (const sidecar_ui_status_t *s)
{
	const int O = oled (), known = s->fx_offload >= 0;
	badge_view (s);
	seg_set (SEG_FXOFF, known ? s->fx_offload : -1);
	th_seg_enable (s_Seg[SEG_FXOFF], -1, known);
	set_text (s_OffEngine, s->fx_engine > 0 ? (O ? kFxEngineSidecar : kFxEngineSidecarText) : (O ? kFxEngineRytm : kFxEngineRytmText));
	const char *g = s->fx_gate < 0 ? (O ? kFxGateNoLink : kFxGateNoLinkText) : s->fx_gate == 1 ? (O ? kFxGateClosed : kFxGateClosedText)
			: s->fx_gate == 2 ? (O ? kFxGateAsking : kFxGateAskingText) : (O ? kFxGateOpen : kFxGateOpenText);
	set_text (s_OffGate, g);
	set_text (s_OffWhy, s->fx_why == 1 ? (O ? kFxNeedsBuild : kFxNeedsBuildText) : s->fx_why == 2 ? (O ? kFxNeedsStockfx : kFxNeedsStockfxText)
			    : s->fx_why == 3 ? (O ? kFxNeedsUsb : kFxNeedsUsbText) : "");
	// a message goes with its cause: STOP FIRST once stopped, LOCKED once unlocked, a reason once it is gone
	{
		const int stop = !strcmp (s_OffMsgText, kOffloadStop) || !strcmp (s_OffMsgText, kOffloadStopText), lock = !strcmp (s_OffMsgText, kOffloadLocked) || !strcmp (s_OffMsgText, kOffloadLockedText);
		if (s_OffMsgText[0] && (stop ? s->fx_stopped : lock ? !s->offload_locked : !s->fx_why)) s_OffMsgText[0] = 0;
	}
	set_text (s_OffMsg, s_OffMsgText);
	// SAMPLE OFFLOAD: the Rytm's mod must say S5, and FX OFFLOAD must be on (s5-plan Q7)
	s_bSmpOn = s->sample_cap && s->fx_offload > 0;
	seg_set (SEG_SMPOFF, s->sample_offload > 0);
	th_seg_enable (s_Seg[SEG_SMPOFF], -1, s_bSmpOn);
	set_text (s_OffSmpWhy, s->sample_cap ? "" : (O ? kSampleNotYet : kSampleNotYetText));
	set_text (s_OffSmpHint, s->sample_cap ? (O ? "THE SIDECAR PLAYS THE PROJECT'S SAMPLES." : "The project's samples") : "");
	set_text (s_OffSmpOnly, s->sample_cap ? (O ? kSampleOnlyFx : kSampleOnlyFxText) : "");	// (no mod says it in 0.6.0: only "not available yet")
}

void sidecar_ui_status (const sidecar_ui_status_t *s)
{
	sub_sync ();
	char b[80];
	const int cin = s->ui_contrast >= 0 && s->ui_contrast <= 3 ? s->ui_contrast : s->ui_contrast >= 0 ? 0 : -1;	// (what sidecar_theme_contrast keeps of it)
	const int cchg = cin >= 0 && cin != sidecar_theme_get_contrast ();	// the stored high contrast (SIDECAR only)
	if (cchg) sidecar_theme_contrast (s->ui_contrast);		// (before any rebuild below: its build reads it)
	if (box_take (s) && s_nBuilt)					// another box: its words on every page, built anew
	{
		s_St = *s;
		s_bHaveSt = 1;
		rebuild ();						// its build applies s
		return;
	}
	if (s->ui_style >= 0 && s->ui_style != s_nStyleSeen)		// a change of the stored setting, not our own tap
	{
		s_nStyleSeen = s->ui_style;
		if (s->ui_style != s_nStyle)
		{
			s_St = *s;
			s_bHaveSt = 1;
			sidecar_ui_style (s->ui_style);			// its build applies s
			return;
		}
	}
	if (cchg && s_nStyle == THEME_SIDECAR)				// (the other themes keep the value and ignore it)
	{
		s_St = *s;
		s_bHaveSt = 1;
		rebuild ();						// its build applies s
		return;
	}
	if (s->ui_look >= 0 && s->ui_look != sidecar_dot_get_look ())		// the stored look (L1)
	{
		sidecar_dot_look (s->ui_look);
		seg_set (SEG_LOOK, s->ui_look);
		if (oled ()) lv_obj_invalidate (lv_screen_active ());
	}
	int power = s->note && strncmp (s->note, "POWER", 5) == 0;	// the supply warning (power_state.h)
	int shut = power && strcmp (s->note, s_PowerShut) == 0;		// its close key took this text away (this boot)
	if (oled ())
	{
		{
			fmt_rec (b, sizeof b, s, "");
			char r[48];
			lv_snprintf (r, sizeof r, "%s%s%s%s", b, b[0] ? "  " : "", s->rytm ? "" : "NO ", s_BoxUp);
			th_titlebar_set (s_Title, "SIDECAR EXPANDER", r, 0);
			// REC: a white LED blinking with the take's seconds (OLED has no red); else the Rytm: teal, or none
			int blink = s->rec == 2 && (s->rec_secs & 1) == 0;
			th_titlebar_led (s_Title, s->rec == 2 ? (blink ? LED_PLAY : 0) : s->rytm ? LED_OK : 0);
			th_key_led (s_Nav[NAV_REC], s->rec == 2 && blink ? LED_PLAY : 0);
		}
	}
	else if (s->rytm != s_nRytm)
	{
		lv_snprintf (b, sizeof b, s->rytm ? "%s connected" : "No %s link", s_Box);
		set_text (s_Rytm, b);
		th_label_color (s_Rytm, s->rytm ? TH->accent : TH->bad);
	}
	s_nRytm = s->rytm;
	notice_apply (s);
	if (s_nLink >= 0 && (s->rytm != 0) != s_nLink) conn_start (s->rytm != 0);	// a transition, not the first status
	s_nLink = s->rytm != 0;
	if (power && !shut)
	{
		lv_snprintf (b, sizeof b, "%s", s->note);
		th_titlebar_set (s_Power, b, "", 1);
		lv_snprintf (s_Banner, sizeof s_Banner, "%s", b);
		lv_obj_remove_flag (s_Power, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN);
	}
	else if (s->temp_warn)		// the temperature warning (pi/engine/thermal.h): the same banner; the supply's warning wins
	{
		int low = s->cpu_mhz > 0 && s->cpu_mhz <= 1000;		// the clock is as low as it goes: the case fan is the other lever
		if (s->clock_low_mhz > 0)	// Circle's throttle already lowered the clock (socmaxtemp 78): say so
		{
			if (oled ()) lv_snprintf (b, sizeof b, "SOC %dC - CLOCK LOWERED TO %d MHZ", s->temp_c, s->clock_low_mhz);
			else lv_snprintf (b, sizeof b, "SoC %d \xC2\xB0" "C - clock lowered to %d MHz.", s->temp_c, s->clock_low_mhz);
		}
		else if (oled ()) lv_snprintf (b, sizeof b, low ? "SOC %dC TOO HOT: CHECK THE CASE FAN" : "SOC %dC TOO HOT: SET > SYSTEM > CLOCK", s->temp_c);
		else lv_snprintf (b, sizeof b, low ? "SoC %d \xC2\xB0" "C - too hot. Check the case fan." : "SoC %d \xC2\xB0" "C - too hot. Set > System > clock.", s->temp_c);
		th_titlebar_set (s_Power, b, "", 1);
		lv_snprintf (s_Banner, sizeof s_Banner, "%s", b);
		lv_obj_remove_flag (s_Power, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN);
	}
	else if (s->lfo_full)		// 0.5.0 LFO FINAL: the Rytm link full - the LFOs on it update slower (no x: it goes by itself)
	{
		lv_snprintf (b, sizeof b, "%s", oled () ? "RYTM LINK FULL: LFOS UPDATE SLOWER" : "RYTM LINK FULL: LFOs update slower");
		th_titlebar_set (s_Power, b, "", 1);
		lv_snprintf (s_Banner, sizeof s_Banner, "%s", b);
		lv_obj_remove_flag (s_Power, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN);
	}
	else
	{
		lv_obj_add_flag (s_Power, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN);
	}
	{	// HOME > Overview's Now: the pattern and the transport (the recorder, the health and the links: after the user slots below)
		uint32_t dim = oled () ? TH->dim : TH->win_dim;
		if (s->pattern >= 0) lv_snprintf (b, sizeof b, "%c%02d", 'A' + s->pattern / 16 % 8, s->pattern % 16 + 1);
		else lv_snprintf (b, sizeof b, "-");
		set_text (s_NowPat, b);
		if (s_Strip)		// the header strip: pattern, tempo, transport (the Rytm's top line; "---" what is not known)
		{
			char sb[40], tp[8] = "---";
			if (s->bpm10 > 0 && s->bpm10 < 10000) lv_snprintf (tp, sizeof tp, "%d.%d", s->bpm10 / 10, s->bpm10 % 10);
			lv_snprintf (sb, sizeof sb, "%s  %s  %s", s->pattern >= 0 ? b : "---", tp, !s->rytm ? "----" : s->rec == 2 ? "REC" : s->transport == 1 ? "PLAY" : s->transport == 2 ? "PAUS" : "STOP");
			set_text (s_Strip, sb);
		}
		char nb[32];
		lv_snprintf (nb, sizeof nb, oled () ? "NO %s" : "no %s", oled () ? s_BoxUp : s_Box);
		set_text (s_NowTr, !s->rytm ? nb : s->transport == 1 ? (oled () ? "PLAYING" : "playing")
				    : s->transport == 2 ? (oled () ? "PAUSED" : "paused") : (oled () ? "STOPPED" : "stopped"));
		if (s_NowTr) th_label_color (s_NowTr, s->transport == 1 ? (oled () ? 0xFFFFFF : TH->ok) : dim);
	}
	lv_snprintf (b, sizeof b, "%u", s->blocks);
	set_text (s_Blocks, b);
	lv_snprintf (b, sizeof b, "%u", s->underruns);
	set_text (s_Underruns, b);
	if (s_Underruns) th_label_color (s_Underruns, s->underruns ? TH->bad : oled () ? TH->ink : TH->win_ink);
	for (int c = 0; c < SIDECAR_UI_CORES; c++)
	{
		if (!s_Load[c]) continue;
		int l = s->load[c];
		if (l < 0) lv_snprintf (b, sizeof b, oled () ? "C%d -" : "core %d  -", c);
		else lv_snprintf (b, sizeof b, oled () ? "C%d %d" : "core %d  %d%%", c, l);
		th_meter_label (s_Load[c], b);
		th_meter_set (s_Load[c], l < 0 ? -1 : l > 100 ? 100 : l);
	}
	for (int i = 0; i < SIDECAR_UI_TRACKS; i++)		// HOME's voice tiles: the machine, the render load, trouble
	{
		const int vi = sidecar_ui_voice_at (i), l = s->vload[vi], muted = s->vmuted[vi];
		const char *n = s->track[vi] && s->track[vi][0] ? s->track[vi] : "-";
		th_key_text (s_Track[i], sidecar_ui_voice (vi));
		th_key_sub (s_Track[i], n);
		th_meter_set (s_OvMeter[i], l < 0 ? -1 : l > 500 ? 500 : l);
		if (muted) lv_snprintf (b, sizeof b, "%s", oled () ? "MUTED" : "muted");
		else if (l < 0) lv_snprintf (b, sizeof b, "-");
		else if (l < 100) lv_snprintf (b, sizeof b, "%d.%d%%", l / 10, l % 10);
		else lv_snprintf (b, sizeof b, "%d%%", (l + 5) / 10);
		set_text (s_OvPoly[i], s->poly >> vi & 1 ? (oled () ? "POLY" : "poly") : "");		// S1: a poly track
		set_text (s_OvPct[i], b);
		if (s_OvPct[i]) th_label_color (s_OvPct[i], muted ? TH->bad : oled () ? TH->dim : TH->win_dim);
		if (s_Track[i] && s_nTrouble[i] != muted + 1)
		{
			s_nTrouble[i] = muted + 1;
			th_key_kind (s_Track[i], (muted ? TH_KEY_DANGER : TH_KEY_PAD) | TH_KEY_LEFT);
		}
	}
	for (int i = 0; i < 5; i++)
	{
		// UX review T2 / L2: an error is inverted with its reason spelled out ("!" no longer a glyph that reads as I),
		// blinking 3 s then steady; loading is dim with a moving ellipsis (uslot_paint)
		int st = s->uslot_state[i];
		const char *t = s->uslot[i][0] ? s->uslot[i] : "-";
		char b[24];
		if (st >= 2 && st <= 5)
		{
			// the core's "!TAG NAME" (rmp_why_name: the Rytm's 4-letter tag, 4 of the name) with the tag spelled
			// out; just the word when the name does not fit too
			static const char *const kWhy[6] = {"", "", "MISSING", "BAD", "NO ROOM", "MUTED"};
			static const char *const kTag[6][2] = {{"ROOM", "NO ROOM"}, {"CRSH", "CRASHED"}, {"TIME", "TOO SLOW"},
							      {"MISS", "MISSING"}, {"BAD", "BAD"}, {"SAFE", "SAFE MODE"}};
			if (*t == '!') t++;
			const char *sp = strchr (t, ' '), *word = kWhy[st], *name = t;
			if (sp)
				for (int k = 0; k < 6; k++)
					if ((int) strlen (kTag[k][0]) == sp - t && !strncmp (t, kTag[k][0], (size_t) (sp - t))) word = kTag[k][1], name = sp + 1;
			lv_snprintf (b, sizeof b, "%s %s", word, name);
			if (s_USlot[i] && th_text_width (lv_obj_get_style_text_font (s_USlot[i], 0), b) > (int) lv_obj_get_style_width (s_USlot[i], 0))
				lv_snprintf (b, sizeof b, "%s", word);		// (label_w: a plain width)
		}
		else
		{
			lv_snprintf (b, sizeof b, "%s", t);
			int n = (int) strlen (b);
			if (st == 6 && n >= 3 && !strcmp (b + n - 3, "...")) b[n - 3] = 0;	// (the dots move: uslot_paint)
		}
		if (strcmp (b, s_UText[i]) || st != s_UState[i])
		{
			if (st >= 2 && st <= 5 && !(s_UState[i] >= 2 && s_UState[i] <= 5)) s_UErrT0[i] = lv_tick_get ();
			lv_snprintf (s_UText[i], sizeof s_UText[i], "%s", b);
			s_UState[i] = st;
		}
	}
	uslot_paint ();

	if (s->touch_cal != s_nCalCal && s_CalState)
	{
		s_nCalCal = s->touch_cal;
		set_text (s_CalState, s->touch_cal ? (oled () ? "CALIBRATED" : "calibrated") : (oled () ? "DEFAULT" : "default (the device's range)"));
	}
	if (s->touch_hidden != s_nTouchSeen)				// a change of the stored setting, not our own tap
	{
		s_nTouchSeen = s->touch_hidden;
		touch_view (!s->touch_hidden);
	}
	set_text (s_Project, s->project[0] ? s->project : "-");
	home_lines (s, power);

	// the settings pages: only what changed reaches LVGL (and a hidden page costs no drawing)
	s_St = *s;
	s_bHaveSt = 1;
	stale_view ();
	if (s->fifo)							// set every time: a rebuild starts from "96 frames"
	{
		s_nFifo = s->fifo;
		lv_snprintf (b, sizeof b, "%u frames", s_nFifo);
		set_text (s_FifoVal, b);
	}
	seg_set (SEG_NOTES, s->notes ? 1 : 0);
	seg_set (SEG_OUT, s->out_tracks ? 1 : 0);
	seg_set (SEG_MAC, s->mac < 0 ? -1 : s->mac ? 1 : 0);
	th_seg_enable (s_Seg[SEG_MAC], -1, s->mac >= 0);
	voice_view ();
	for (int k = 0; k < 2; k++)
	{
		const char *t = s->fx_type[k][0] ? s->fx_type[k] : "-";
		const char *pp = s->fx_type[k][0] && strcmp (s->fx_type[k], "OFF") ? (s->fx_post[k] ? "  POST" : "  PRE") : "";
		if (oled ()) lv_snprintf (b, sizeof b, "FX %d  %s%s", k + 1, t, pp);
		else lv_snprintf (b, sizeof b, "%s", t);			// (the card says which FX)
		set_text (s_FxName[k], b);
		if (s_FxRoute[k]) set_text (s_FxRoute[k], pp + (pp[0] ? 2 : 0));
		for (int t2 = 0; t2 < SIDECAR_UI_SENDS; t2++) th_meter_set (s_Bar[k][t2], s->send[k][t2]);
		for (int j = 0; j < 2; j++)
			if (s_Bw[k][j])
			{
				th_meter_set (s_Bw[k][j], s->fx_bw[k][j]);
				lv_snprintf (b, sizeof b, "%d", s->fx_bw[k][j]);
				th_meter_value (s_Bw[k][j], b);
			}
	}
	lv_snprintf (b, sizeof b, "http://%s/", s->host[0] ? s->host : "sidecar.local");
	set_text (s_About[0], b);
	set_text (s_About[1], s->host[0] ? s->host : "(mDNS not up yet)");
	set_text (s_About[2], s->ip);
	set_text (s_About[3], s->web ? (oled () ? "on (cmdline web=0: off)" : "on (cmdline web=0 turns it off; not switchable here)")
				    : "off (cmdline web=1)");
	set_text (s_About[4], s->link);
	set_text (s_About[5], s->gadget);
	set_text (s_About[6], s->build);
	lv_snprintf (b, sizeof b, "%s, LVGL %d.%d.%d", s->circle, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
	set_text (s_About[7], b);
	if (s->screensaver >= 0)
	{
		int k = -1;
		for (int i = 0; i < 4; i++) if (kSaverMin[i] == s->screensaver) k = i;
		seg_set (SEG_SAVER, k);
	}
	if (s->cpu_mhz > 0)
	{
		int k = -1;
		for (int i = 0; i < 3; i++) if (kClockMHz[i] == s->cpu_mhz) k = i;
		seg_set (SEG_CLOCK, k);
	}
	{	// the USB-C mode (Settings > Sound): the mode set; a mode this unit cannot run is greyed; what USB-C is now, and
		// OVERBRIDGE's warning wherever it can be picked, set or not (docs/usb-mirror.md "What the filters cover")
		const int ok = s->usb_modes != 0, ob = s->usb_mode == 1, O = oled ();
		const char *box = O ? sidecar_ui_box_up () : sidecar_ui_box ();
		char u[200];
		seg_set (SEG_USB, ok && s->usb_mode >= 0 ? s->usb_mode : -1);
		th_seg_enable (s_Seg[SEG_USB], 0, ok && (s->usb_modes & 1));
		th_seg_enable (s_Seg[SEG_USB], 1, ok && (s->usb_modes & 2));
		if (!ok) lv_snprintf (u, sizeof u, "%s", O ? "NOT HERE: USB-C IS CMDLINE GADGET=" : "Not here: USB-C is cmdline.txt's gadget= (MIDI only or off).");
		else if (ob && !(s->usb_modes & 2)) lv_snprintf (u, sizeof u, "%s", O ? "NOT IN THIS BUILD: CLASS RUNS." : "Overbridge is not in this build: class compliant runs.");
		else if (s->usb_shown == 1) lv_snprintf (u, sizeof u, O ? "NOW: THE %s ITSELF." : "Now: the %s itself.", box);
		else if (s->usb_shown == 2) lv_snprintf (u, sizeof u, "%s", O ? "NOW: REPLUGGING..." : "Now: replugging...");
		else if (ob) lv_snprintf (u, sizeof u, O ? "NOW: SIDECAR DEVICE (NO %s YET)." : "Now: the Sidecar device (no %s read yet).", box);
		else lv_snprintf (u, sizeof u, "%s", O ? "NOW: SIDECAR AUDIO + MIDI." : "Now: the Sidecar's audio and MIDI.");
		if (ok && (s->usb_modes & 2))	// set, or before it is picked (the review's L3)
		{
			size_t n = strlen (u);
			if (ob) lv_snprintf (u + n, sizeof u - n, "%s", O ? "\nITS REQUESTS PASS UNFILTERED:\nOS UPDATES CAN REACH IT."
									  : " Its requests pass unfiltered: an OS update from the computer can reach it.");
			else lv_snprintf (u + n, sizeof u - n, "%s", O ? "\nOVERBRIDGE IS UNFILTERED:\nOS UPDATES CAN REACH THE BOX."
									 : " Overbridge: the box's requests unfiltered, OS updates can reach it.");
		}
		set_text (s_UsbInfo, u);
	}
	{	// Settings > MIDI: the keyboards' route, auto channel, computer notes; what is plugged in, the last key, learn
		const int ok = s->keys_auto >= 1, O = oled ();
		if (s_nAutoLocal && (s->keys_auto == s_nAutoLocal || lv_tick_elaps (s_AutoAt) > 1000)) s_nAutoLocal = 0;
		if (s_nAutoLocal) s_St.keys_auto = s_nAutoLocal;	// (a - / + tap on its way to the engine)
		seg_set (SEG_KEYS, ok ? (s->keys_mode ? 1 : 0) : -1);
		seg_set (SEG_KEYSMAC, ok ? (s->keys_mac ? 1 : 0) : -1);
		th_seg_enable (s_Seg[SEG_KEYS], -1, ok);
		th_seg_enable (s_Seg[SEG_KEYSMAC], -1, ok);
		lv_snprintf (b, sizeof b, "%d", s_St.keys_auto);
		set_text (s_KeysAuto, ok ? b : "-");
		set_text (s_KeysIn, s->keys_in[0] ? s->keys_in : (O ? "NONE" : "none"));
		set_text (s_KeysLast, s->keys_last[0] ? s->keys_last : "-");
		if (s->learn_routes < 0) lv_snprintf (b, sizeof b, "%s", O ? "LOCKED (A NEWER FILE)" : "locked (a newer build's file)");
		else if (!s->learn_routes) lv_snprintf (b, sizeof b, "%s", O ? "NO ROUTES" : "no routes");
		else lv_snprintf (b, sizeof b, O ? "%d ROUTE%s" : "%d route%s", s->learn_routes, s->learn_routes == 1 ? "" : "s");
		set_text (s_LearnInfo, b);
	}
	offload_view (s);
	if (s->brightness >= 5 && !th_slider_dragging (s_Bright))
	{
		th_slider_set (s_Bright, s->brightness);
		lv_snprintf (b, sizeof b, "%d %%", s->brightness);
		set_text (s_BrightVal, b);
		sidecar_ui_dim (s->brightness);
	}
}

void sidecar_ui_set_command (sidecar_ui_command_t fn, void *param)
{
	s_Cmd = fn;
	s_CmdParam = param;
}

const char *sidecar_ui_banner (void)
{
	return s_Power && !lv_obj_has_flag (s_Power, LV_OBJ_FLAG_HIDDEN) ? s_Banner : 0;
}
int sidecar_ui_banner_close (int *x, int *y)
{
	if (!s_PowerX || lv_obj_has_flag (s_PowerX, LV_OBJ_FLAG_HIDDEN)) return 0;
	lv_area_t a;
	lv_obj_get_coords (s_PowerX, &a);
	if (x) *x = (a.x1 + a.x2) / 2;
	if (y) *y = (a.y1 + a.y2) / 2;
	return 1;
}
void sidecar_ui_banner_reopen (void) { s_PowerShut[0] = 0; }
int sidecar_ui_page (void) { return s_nPage; }
int sidecar_ui_nav_lit (void) { return s_nNavLit; }
const char *sidecar_ui_nav_page (int i) { return i >= 0 && i < NAV_N ? kNavPage[i] : 0; }
const char *sidecar_ui_nav_key (int i) { return i >= 0 && i < NAV_N ? nav_t (i) : 0; }
void sidecar_ui_combo_map (int on)
{
	on = !!on;
	if (on == s_nMap || !s_Map) { s_nMap = on; return; }
	s_nMap = on;
	if (on) lv_obj_remove_flag (s_Map, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag (s_Map, LV_OBJ_FLAG_HIDDEN);
}
int sidecar_ui_combo_map_shown (void) { return s_Map && !lv_obj_has_flag (s_Map, LV_OBJ_FLAG_HIDDEN); }
// HOME > Overview's parts, the middle of each (UI coordinates; the host's taps): 0..7 the voice tiles in their order, 8 Now, 9 the XY tile,
// 10 / 11 the send FX tiles, 12 the recorder, 13 health, 14 links, 15 Perform's REC key
void *sidecar_ui_home_obj (int what)
{
	return what >= 0 && what < 8 ? s_Track[what] : what == 8 ? s_NowPat : what == 9 ? s_OvXy : what == 10 || what == 11 ? s_OvFx[what - 10]
	       : what == 12 ? s_NowRec : what == 13 ? s_Health : what == 14 ? s_OvLink[0] : what == 15 ? s_PerfRec : what == 16 ? s_PerfKill : what == 17 ? s_Rytm : 0;
}
int sidecar_ui_home_hit (int what, int *x, int *y)
{
	lv_obj_t *o = (lv_obj_t *) sidecar_ui_home_obj (what);
	if (!o) return 0;
	lv_area_t c;
	lv_obj_get_coords (o, &c);
	*x = (c.x1 + c.x2) / 2, *y = (c.y1 + c.y2) / 2;
	return 1;
}
unsigned sidecar_ui_taps (void) { return s_nTaps; }
int sidecar_ui_offload_hit (int what, int *x, int *y)
{
	lv_obj_t *o = what == 3 ? s_Badge : s_Seg[what < 2 ? SEG_FXOFF : SEG_SMPOFF] ? th_seg_item (s_Seg[what < 2 ? SEG_FXOFF : SEG_SMPOFF], what == 1 ? 0 : 1) : 0;
	if (!o) return 0;
	lv_area_t c;
	lv_obj_get_coords (o, &c);
	*x = (c.x1 + c.x2) / 2, *y = (c.y1 + c.y2) / 2;
	return 1;
}
const char *sidecar_ui_offload_msg (void) { return s_OffMsgText; }
const char *sidecar_ui_badge (int *dimmed) { if (dimmed) *dimmed = s_bBadgeDim; return s_BadgeText; }
int sidecar_ui_offload_sample_enabled (void) { return s_bSmpOn; }
int sidecar_ui_badge_shown (void) { return s_Badge && !lv_obj_has_flag (s_Badge, LV_OBJ_FLAG_HIDDEN); }
int sidecar_ui_touch_test_shown (void) { return s_nTouchShown; }
void sidecar_ui_touch_cal_start (void) { cal_cb (0, 0, 0); }
int sidecar_ui_touch_cal_step (void) { return s_nCalStep; }

void sidecar_ui_show (int page)
{
	show_page (page < 0 || page >= PG_N ? PG_HOME : page);
}

int sidecar_ui_nofeed_shown (void) { return s_NoFeed && !lv_obj_has_flag (s_NoFeed, LV_OBJ_FLAG_HIDDEN); }
int sidecar_ui_nav_enabled (int i) { return i >= 0 && i < NAV_N && s_Nav[i] && !lv_obj_has_state (s_Nav[i], LV_STATE_DISABLED); }

int sidecar_ui_page_count (void)	{ return PG_N; }

void sidecar_ui_page_enable (int page, int on)
{
	if (page < 0 || page >= PG_N || s_PageOff[page] == !on) return;
	s_PageOff[page] = !on;
	if (s_nBuilt) nofeed_view ();
}

void sidecar_ui_touch2 (int down, int first_down, int x, int y)
{
	const int xy = sidecar_xy_shown ();
	sidecar_xy_touch2 (down, x, y);				// the XY page: its keys while the pad drags (else it notes a finger down elsewhere)
	if (!xy) sidecar_seqed_touch2 (down && first_down, x, y);	// the SEQ page's pinch (with the first finger down)
	else if (!down) sidecar_seqed_touch2 (0, x, y);		// a lift always reaches the pinch (review L3)
}

void sidecar_ui_touch (int pressed, int raw_x, int raw_y, int x, int y)
{
	char b[48];
	lv_snprintf (b, sizeof b, "%d,%d > %d,%d%s", raw_x, raw_y, x, y, pressed ? "" : (oled () ? " UP" : " (up)"));
	set_text (s_Touch2, b);
	if (cal_touch (pressed, raw_x, raw_y, x, y)) return;
	// UX review T1: HOME's touch test goes once a tap was seen (the first one, at its release): stored as hidden; it
	// stays on Settings > Display
	if (pressed) s_bTouchDown = 1;
	else if (s_bTouchDown && s_nTouchShown)
	{
		s_bTouchDown = 0;
		touch_view (0);
		command ("touchtest=0");
	}
	if (pressed && s_nTouchShown)
	{
		int ux = x, uy = y, r = oled () ? 5 : 8;
		sidecar_ui_to_ui (&ux, &uy);
		lv_obj_set_pos (s_Dot, ux - r, uy - r);
		lv_obj_remove_flag (s_Dot, LV_OBJ_FLAG_HIDDEN);
	}
	else lv_obj_add_flag (s_Dot, LV_OBJ_FLAG_HIDDEN);
}
