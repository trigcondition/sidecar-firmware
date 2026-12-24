/* core/ui/fx_words.h - the words for who plays the Rytm's delay and reverb (UX phase 1 item 1, proposal 2.5): the one table
 * of the Rytm screen's PROJECT page (its notice and offload view), the engine pop-up and STATUS line (remote.cpp) and the
 * touchscreen's HOME (pi/ui/sidecar_ui.c). The meet-up's wording question (Q4) flips only this table and its web twin
 * (web-next/src/lib/fxwords.ts). The console word (scmode=, fx=) and the project file's FXOFFLOAD line stay: saved
 * projects and scripts read them. Plain C, so the Pi's UI reads it too. Each line fits the Rytm's 25-character rows. */
#ifndef CORE_UI_FX_WORDS_H
#define CORE_UI_FX_WORDS_H

#define SC_FXW_NAME "FX ENGINE"		/* the switch's name */
#define SC_FXW_SIDECAR "SIDECAR"	/* the Sidecar plays the Rytm's delay and reverb (FX OFFLOAD on, the Rytm's FX stopped) */
#define SC_FXW_RYTM "RYTM"		/* the Rytm plays them itself (stock FX) */

static const char kFxEngineSidecar[] = SC_FXW_NAME ": " SC_FXW_SIDECAR;	/* "FX ENGINE: SIDECAR" */
static const char kFxEngineRytm[] = SC_FXW_NAME ": " SC_FXW_RYTM;		/* "FX ENGINE: RYTM" */
static const char kFxEngineStop[] = SC_FXW_NAME ": STOP FIRST";		/* a change refused while the Rytm plays */
static const char kFxEngineKept[] = SC_FXW_NAME ": " SC_FXW_SIDECAR " KEPT";	/* the notice answered YES */
static const char kFxEngineRytmSaved[] = SC_FXW_NAME ": " SC_FXW_RYTM " SAVED";	/* the notice answered NO */
/* the touchscreen's themes that write in sentence case (pi/ui/sidecar_ui.c; the web app's words, web-next/src/lib/fxwords.ts) */
static const char kFxEngineSidecarText[] = "FX engine: Sidecar";
static const char kFxEngineRytmText[] = "FX engine: Rytm";
/* the second line of the pop-up at an engine change and of the notice: what the choice gives */
static const char kFxEngineSidecarGives[] = "LFO 2 RUNS";
static const char kFxEngineRytmGives[] = "LFO 2 IS OFF";
/* the notice's footer: YES keeps the Sidecar, NO gives the Rytm its FX back */
static const char kFxEngineNoticeKeys[] = "YES: KEEP  NO: " SC_FXW_RYTM;

/* why FX OFFLOAD cannot go on (mod::fx_switch_refusal; scmode::UiView why): the PROJECT page's offload view, the touchscreen's
 * OFFLOAD tab (sentence case: its SIDECAR themes) */
static const char kFxNeedsBuild[] = "NEEDS A NEWER RYTM BUILD";
static const char kFxNeedsStockfx[] = "NEEDS STOCKFX=1";
static const char kFxNeedsUsb[] = "NEEDS USB: NOT MIRROR";
static const char kFxNeedsBuildText[] = "Needs a newer Rytm build.";
static const char kFxNeedsStockfxText[] = "Needs stockfx=1 (cmdline.txt).";
static const char kFxNeedsUsbText[] = "Needs USB-C class compliant, not Overbridge.";
/* the Rytm's own FX (scmode::UiView gate): stopped for the Sidecar, playing, being asked; no Rytm */
static const char kFxGateClosed[] = "GATE CLOSED";
static const char kFxGateOpen[] = "GATE OPEN";
static const char kFxGateAsking[] = "ASKING THE RYTM";
static const char kFxGateNoLink[] = "NO RYTM LINK";
static const char kFxGateClosedText[] = "Gate closed: the Rytm's FX are stopped.";
static const char kFxGateOpenText[] = "Gate open: the Rytm plays its FX.";
static const char kFxGateAskingText[] = "Asking the Rytm...";
static const char kFxGateNoLinkText[] = "No Rytm link.";
/* the touchscreen tab's refusal of a change while the Rytm plays: says what to do (the Rytm screen keeps kFxEngineStop) */
static const char kOffloadStop[] = "STOP THE RYTM FIRST";
static const char kOffloadStopText[] = "Stop the Rytm first.";
/* the project's mode file is a newer build's (scmode::locked): a change is not saved */
static const char kOffloadLocked[] = "LOCKED: NOT SAVED";
static const char kOffloadLockedText[] = "Locked: a newer build's file, not saved.";
/* the touchscreen's header badge (a tap opens Settings > Offload) */
static const char kFxBadgeSidecar[] = "FX: SC";
static const char kFxBadgeRytm[] = "FX: RYTM";
static const char kFxBadgeNone[] = "FX: -";
/* SAMPLE OFFLOAD on the OFFLOAD tab and the PROJECT page: no Rytm mod a user can install says the sample capability (caps3
 * bit 1) in 0.6.0, so the row is greyed and says "not available yet" (never "needs a newer Rytm mod": there is none to get).
 * It runs only with the FX engine on the Sidecar (s5-plan Q7) */
static const char kSampleNotYet[] = "NOT AVAILABLE YET";
static const char kSampleNotYetText[] = "Not available yet.";
static const char kSampleOnlyFx[] = "ONLY WITH " SC_FXW_NAME ": " SC_FXW_SIDECAR;
static const char kSampleOnlyFxText[] = "Only with FX engine: Sidecar.";

#endif
