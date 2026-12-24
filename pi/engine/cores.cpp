// pi/engine/cores.cpp - see cores.h. The block handshake: core 3 bumps s_nGen and signals (sev); cores 1 and 2
// render their halves of s_Block and publish s_nDone; core 3 waits (in wfe, with a 20 ms limit), then pushes the
// block into the output stage. Nothing else touches the engine core while a block renders.
#include "cores.h"
#include "crumb.h"	// the crash breadcrumb: each core's heartbeat and section (2026-10-29)

#include <circle/logger.h>
#include <circle/sysconfig.h>	// (KERNEL_STACK_SIZE, EXCEPTION_STACK_SIZE: the stacks' places, memorymap.h)
#include <circle/memorymap.h>
#include <circle/synchronize.h>
#include <circle/util.h>

#include "bridge.h"
#include "guard.h"
#include "idlewait.h"
#include "midi_in.h"
#include "lagdiag.h"	// the Rytm report stream timing (RxDiag; core 3 writes, core 0 prints)
#include "stackwatch.h"	// rc2 hang: the refill's bound, the watch on core 3's stack, core 0's IRQ stack mark
#include "notes.h"
#include "paircode_pi.h"
#include "osc_pi.h"
#include "usbc_pi.h"
#include "xypad_pi.h"
#include "sendfx_pi.h"
#include "masterfx_pi.h"
#include "rec_pi.h"
#include "shared.h"
#include "user/lists.h"
#include "user/um.h"
#if SIDECAR_SEQED
#include "seqed_pi.h"
#endif

static const char From[] = "cores";

static inline u64 Ticks (void)
{
	u64 t;
	asm volatile ("isb; mrs %0, cntpct_el0" : "=r" (t) :: "memory");
	return t;
}
static inline u64 TickRate (void)
{
	u64 f;
	asm volatile ("mrs %0, cntfrq_el0" : "=r" (f));
	return f;
}

static s16 s_Block[bridge::kBlock][bridge::kVoices];
static s16 s_BlockR[bridge::kBlock][bridge::kVoices];	// the voices' R (core/fx/out.h: PRE / POST voices in stereo)
static s32 s_Stock[bridge::kBlock][bridge::kVoices];	// the stock-layer voices' plane (core/stock/stock_voice.h; zeros when idle)
static u8 s_St[bridge::kVoices];			// a voice's pair is a real stereo pair this block
static volatile u32 s_nGen;
static volatile u32 s_nDone[3];
static u64 s_Mach[3][bridge::kMachines];
static_assert (sizeof CEngineCores::TStats::nMach / sizeof (u64) == bridge::kMachines, "nMach is bridge::kMachines");
static u64 s_VoiceTicks[bridge::kVoices];		// touch2: per voice (each voice renders on one core only)
static volatile u64 s_nBusy[4];
static volatile u64 s_nSleep[4];			// ticks in a wfe, per core, and how many wfe returned (TakeStats: the last second)
static volatile unsigned s_nWakes[4];
static volatile boolean s_bIdleWfe = TRUE;		// idlewfe=0: core 3's render wait spins and core 0's loop sleeps as before
static volatile unsigned s_nBlocks, s_nMaxBlock, s_nMaxPass, s_nFifoMin = ~0u, s_nFifoMax, s_nMidiBytes, s_nNotes;
static volatile unsigned s_nNoteChans;	// bit c: a note-on on MIDI channel c+1 this second
static u64 s_nLastTake;
static unsigned s_nTarget = 96;
static volatile boolean s_bTargetFixed = FALSE;	// a fifo= set it: the link's default does not
static boolean s_bNotes = TRUE;
static boolean s_bReportLog = FALSE;
static int s_nDrone = -1;			// -1 off, 0..7 one voice, 8 all
static unsigned s_nSplit = 4;			// voices 0..s_nSplit-1 on core 1, the rest on core 2
static volatile u32 s_nBenchTurn = 4;		// the core whose bench runs now (4: none, every core done)
static CEngineCores::TBench s_Bench[4][CEngineCores::BenchMachines];
static u64 s_nDroneAt;

// rc2 hang (2026-12-16, notes/reports/rc2-hang-2051.md, stackwatch.h). Core 3's stack runs down from its top (Circle's
// memorymap64.h: core n's kernel stack ends at MEM_KERNEL_STACK + n * KERNEL_STACK_SIZE); core 0's IRQ stack lies just
// above it, [MEM_EXCEPTION_STACK - EXCEPTION_STACK_SIZE, MEM_EXCEPTION_STACK), so an IRQ stack that overflows writes
// into core 3's stack top, where the control loop's frame is.
static const uintptr_t kCore3StackTop = MEM_KERNEL_STACK + 3 * KERNEL_STACK_SIZE;
static const uintptr_t kIrq0StackLow = MEM_EXCEPTION_STACK - EXCEPTION_STACK_SIZE;
static_assert (kIrq0StackLow == kCore3StackTop, "core 0's IRQ stack borders core 3's stack top");
static stackwatch::Watch s_Watch;			// core 3's: its loop frame record and its callers' frames
static const volatile u64 *s_pRunFrame;		// Run's frame on core 3 (Control's caller): the watch's second region
static uintptr_t s_nCtlFrame;			// Control's frame address: where a dump starts
static volatile unsigned s_nWatchHits, s_nRunaways, s_nLevelMismatch;
static_assert (stackwatch::kMaxFill * bridge::kBlock > Output::kFifo, "the refill's bound: more than the FIFO holds");
// the watch's first region: Control's frame record and the callee-saved registers its prologue stores above it (x19..x28:
// never restored, Control does not return; rc2's FIFO pointers sat right above them, at sp+0x70/0x78)
static const unsigned kCtlFrameWords = 12;
static const uintptr_t kDumpMax = 0x300;		// a dump: Control's frame (0x240 in rc2) and its callers' up to the top
static const char *const WatchSection[] = {"MIDI in", "keys", "commands", "tick", "refill", "idle", "between passes"};

// core 3: the words from nFrom to its stack's top in the log, 4 a line (a hit or a runaway: at most twice each)
static void DumpCore3Stack (uintptr_t nFrom) __attribute__ ((noinline, cold));
static void DumpCore3Stack (uintptr_t nFrom)
{
	nFrom &= ~(uintptr_t) 31;
	if (nFrom < kCore3StackTop - KERNEL_STACK_SIZE || nFrom >= kCore3StackTop) return;
	if (kCore3StackTop - nFrom > kDumpMax) nFrom = kCore3StackTop - kDumpMax;
	for (uintptr_t a = nFrom; a < kCore3StackTop; a += 32)
	{
		char Line[96];
		stackwatch::fmt_words (Line, sizeof Line, a, (const volatile u64 *) a, 4);
		CLogger::Get ()->Write (From, LogNotice, "stackwatch: %s", Line);
	}
}

static void WatchHit (unsigned nSection, const stackwatch::Hit &h) __attribute__ ((noinline, cold));
static void WatchHit (unsigned nSection, const stackwatch::Hit &h)
{
	unsigned n = ++s_nWatchHits;
	if (n <= 4)
		CLogger::Get ()->Write (From, LogError, "stackwatch: core 3's stack written in section %s: %s word %u at 0x%lx was 0x%016lx, now 0x%016lx; core 0's IRQ stack used max %u of %u B",
					WatchSection[nSection < 7 ? nSection : 6], h.region == 0 ? "the control loop's frame record," : "its callers' frames,",
					h.index, (unsigned long) h.addr, (unsigned long) h.was, (unsigned long) h.now,
					CEngineCores::IrqStackUsed (), (unsigned) EXCEPTION_STACK_SIZE);
	if (n <= 2) DumpCore3Stack (s_nCtlFrame - 0x40);
	s_Watch.rearm ();		// the next change is news again
}

void CEngineCores::PaintIrqStack (void)
{
	EnterCritical (FIQ_LEVEL);	// core 0 at task level runs on its kernel stack: with IRQ and FIQ off nothing is on this one
	stackwatch::paint ((volatile u64 *) kIrq0StackLow, (EXCEPTION_STACK_SIZE - 256) / 8);	// (the top 256 bytes left)
	LeaveCritical ();
}

unsigned CEngineCores::IrqStackUsed (void)
{
	const unsigned n = (EXCEPTION_STACK_SIZE - 256) / 8;
	unsigned nUsed = stackwatch::used_bytes ((const volatile u64 *) kIrq0StackLow, n);
	return nUsed ? nUsed + 256 : 0;			// (0: never painted, or never deeper than the top 256 bytes)
}

unsigned CEngineCores::WatchHits (void) { return s_nWatchHits; }
unsigned CEngineCores::FillRunaways (void) { return s_nRunaways; }
unsigned CEngineCores::LevelMismatches (void) { return s_nLevelMismatch; }

// The microsecond clock for lagdiag.h (the generic timer / its ticks a microsecond; 54 MHz on the Pi 4 and 5)
static inline u64 TicksToUs (u64 t)
{
	u64 nPerUs = TickRate () / 1000000;
	return t / (nPerUs != 0 ? nPerUs : 1);
}
static lagdiag::RxDiag s_Rx;		// the Rytm's reports and SysEx timing: core 3 (FromRytm, the pass) writes, CEngineCores::TakeRxLine reads

// The SysEx messages that took core 3 over 1 ms, the last kSlowSx: {command byte, the byte after it, length, us}. The
// pattern-switch gap (~41 ms in the midi section, 2026-10-26) is one of these; /status "slowSx" names it.
static volatile unsigned s_SlowSx[CEngineCores::kSlowSx][4], s_nSlowSx;
unsigned CEngineCores::SlowSysex (TSlowSx *p)
{
	unsigned n = s_nSlowSx, k = n < kSlowSx ? n : kSlowSx;
	for (unsigned i = 0; i < k; i++)
	{
		const volatile unsigned *r = s_SlowSx[(n - k + i) % kSlowSx];
		p[i].cmd = r[0], p[i].arg = r[1], p[i].len = r[2], p[i].us = r[3];
	}
	return k;
}

static void ToCore (const u8 *pData, int nLength)
{
	if (s_bReportLog && nLength >= 23 && (pData[4] == 0x04 || pData[4] == 0x03))
	{
		const u8 *p = pData + (pData[4] == 0x04 ? 8 : 6);
		CLogger::Get ()->Write (From, LogNotice, "report %02x voice %u flags %02x P1..P4 %u %u %u %u", pData[4],
					pData[5] & 7, pData[5] & 0x78, p[0], p[2], p[4], p[6]);
	}
	u64 t0 = Ticks ();
	bridge::sysex (pData, nLength);
	unsigned nUs = (unsigned) ((Ticks () - t0) * 1000000 / TickRate ());
	if (nUs > 1000)
	{
		volatile unsigned *r = s_SlowSx[s_nSlowSx % CEngineCores::kSlowSx];
		r[0] = nLength > 4 ? pData[4] : 0, r[1] = nLength > 5 ? pData[5] : 0, r[2] = (unsigned) nLength, r[3] = nUs;
		s_nSlowSx++;
	}
}
static core::NoteAdapter s_Notes (ToCore);
// A Rytm running the mods (any F0 7D 52 54 from it) reports its voices itself (0021's 03 / 04, 0026's 33): the note
// adapter (a stock Rytm's notes on channels 1..8 as PLAITS reports) then steps aside, or each MIDI note the Rytm
// sends out over USB turned the voice it just set to JUNO / DSP SAMPLE / ... back into the adapter's PLAITS (the
// sound, and the voice pages' waveform / GRAIN view, which read the voice's state).
static volatile boolean s_bModded = FALSE;
static void FromRytm (const u8 *pData, int nLength)
{
	if (nLength >= 5 && pData[1] == 0x7D && pData[2] == 0x52 && pData[3] == 0x54) s_bModded = TRUE;
	s_Rx.on_sysex (TicksToUs (Ticks ()), pData, nLength);	// the arrival, before the handling below takes its time
	ToCore (pData, nLength);
}
static void OnChannel (u8 s, u8 a, u8 b)
{
	if ((s & 0xF0) == 0x90 && b) { s_nNotes++; s_nNoteChans |= 1u << (s & 0x0F); }
	osc_pi::Midi (s, a, b);			// OSC OUT: a Rytm track's note as a trig, while the early trig report is not there
	bridge::lfo_midi (s, a, b);		// the LFOs: a Rytm track's trig (an FX target's TRIG, core/lfo.h)
	bridge::poly_midi (s, a, b);		// poly FM: the pads' notes, live chords (core/poly.h)
	if (s_bNotes && !s_bModded) s_Notes.Channel (s, a, b);	// (it bumps tailsend / stopstop itself)
	else if ((s & 0xF0) == 0xB0 && a == 120)	// a modded Rytm's STOP STOP: the notes end (every running arp too), the send FX hear it as well
	{
		bridge::all_notes_off ();
		sendfx_pi::AllSoundOff ();
	}
	if (s_bModded && (s & 0xF0) == 0x90 && b) sendfx_pi::NoteSeen ();	// a modded Rytm's note: the stock pair's tails end (NoteAdapter does it otherwise)
}
// The Rytm's realtime bytes: the recorder's and STUTTER's (rec_pi::Transport), and MIDI's on USB-A (core/midim/midim.h)
static void OnRealtime (uint8_t s, uint16_t spp)
{
	rec_pi::Transport (s, spp);
	bridge::midim_realtime (s);
}
static MidiIn s_Midi (FromRytm, OnChannel, OnRealtime);
// The Pi's own keyboards' notes for the Rytm (core/keys.h: an analog track's, a forwarded one's): one USB MIDI event
// packet each into g_KeysToRytm (core 0's transport sends them between whole messages); a full queue drops it
static volatile unsigned s_nKeysLost;
static void KeysToRytm (u8 s, u8 a, u8 b)
{
	u32 w = (u32) (s >> 4) | (u32) s << 8 | (u32) a << 16 | (u32) b << 24;
	if (!g_KeysToRytm.push (w)) s_nKeysLost++;
}
// The auto-sampler's MIDI outputs for an external synth (core/samp/autosamp.h AMidiOut; port 0 kPortUsb the computer,
// 1 kPortDev a USB-A device; kPortRytm is the core's own to_rytm): one packet each into g_AsampMidi for core 0's loop;
// n 0 asks whether the output is there (DEV: the core checks a device is plugged in)
static volatile unsigned s_nAsampLost;
static bool AsampMidiOut (int nPort, const uint8_t *m, int n)
{
	if (nPort != 0 && nPort != 1) return FALSE;
	if (n == 0) return nPort == 0 ? g_bComputerHostUp : TRUE;	// the computer: only once it has configured the port (no cable, or the GeeekPi case: never)
	if (n != 3 || m[0] < 0x80 || m[0] >= 0xF0) return FALSE;
	u32 w = (u32) ((nPort + 1) << 4 | m[0] >> 4) | (u32) m[0] << 8 | (u32) m[1] << 16 | (u32) m[2] << 24;
	if (!g_AsampMidi.push (w)) { s_nAsampLost++; return FALSE; }
	return TRUE;
}
// The MIDI machine's USB destinations (core/midim/midim.h: 2 the computer, 3 every USB-A device; DIN is the core's own to_rytm):
// one packet each into g_AsampMidi (kernel.cpp's AsampMidiSend, core 0): a channel message or a realtime byte
static bool MidimOut (int nDest, const uint8_t *m, int n)
{
	if (nDest != 2 && nDest != 3) return FALSE;
	if (nDest == 2 && !g_bComputerMidi) return FALSE;
	if (n < 1 || n > 3 || m[0] < 0x80) return FALSE;
	bool bOff = (m[0] & 0xF0) == 0x80 || ((m[0] & 0xF0) == 0x90 && n == 3 && m[2] == 0);
	unsigned nFill = g_AsampMidi.size ();
	if (!bOff && nFill >= ((m[0] & 0xF0) == 0x90 ? 192u : 128u)) { s_nAsampLost++; return FALSE; }	// the rest of the queue is the note-offs'
	u32 nCin = m[0] >= 0xF8 ? 0x0F : m[0] >> 4;
	u32 w = (u32) ((nDest == 2 ? 1 : 3) << 4) | nCin | (u32) m[0] << 8 | (n > 1 ? (u32) m[1] << 16 : 0) | (n > 2 ? (u32) m[2] << 24 : 0);
	if (!g_AsampMidi.push (w)) { s_nAsampLost++; return FALSE; }
	return TRUE;
}
static void KeysIn (u32 w)
{
	int src = (int) (w >> 24);
	u8 s = (u8) (w >> 16), a = (u8) (w >> 8), b = (u8) w;
	if (s == 0xF4) bridge::keys_source (src, a != 0, src < 5 ? g_KeyNames[src] : "");
	else bridge::keys_midi (src, s, a, b);
}	// PLAY/STOP: an armed recorder; clock / SPP: STUTTER's grid

static volatile CEngineCores::TStall s_Stall;
static const char * volatile s_pStallStep;
CEngineCores::TStall CEngineCores::Stall (void)
{
	TStall s;
	for (unsigned i = 0; i < sizeof s / sizeof (unsigned); i++) ((unsigned *) &s)[i] = ((volatile unsigned *) &s_Stall)[i];
	return s;
}

const char *CEngineCores::StallStep (void) { const char *p = s_pStallStep; return p ? p : ""; }

static volatile unsigned s_Gaps[CEngineCores::kGaps][10], s_nGaps;
static const char * volatile s_GapStep[CEngineCores::kGaps];
static volatile boolean s_bPoll;
boolean CEngineCores::WaitPolled (void) { return s_bPoll; }
unsigned CEngineCores::Gaps (TGap *p)
{
	unsigned n = s_nGaps, k = n < kGaps ? n : kGaps;
	for (unsigned i = 0; i < k; i++)
	{
		const volatile unsigned *g = s_Gaps[(n - k + i) % kGaps];
		p[i].gap_us = g[0], p[i].at_frames = g[1], p[i].wfe_us = g[2], p[i].kctl = g[3], p[i].daif = g[4];
		p[i].sec = g[5], p[i].sec_us = g[6];
		const char *pStep = s_GapStep[(n - k + i) % kGaps];
		p[i].step = pStep ? pStep : "", p[i].step_us = g[7], p[i].step_sum = g[8], p[i].here_us = g[9];
	}
	return k;
}

// One wfe, counted. Every caller has just checked what it waits for: an event set after that check makes this return at
// once, so the check and this wfe cannot lose a wake-up (tests/test_idlewait.cpp, the model). A core's first and last
// readings of the counter cost about 10 ns against a 250 us block.
static inline void Wfe (unsigned nCore)
{
	u64 t = Ticks ();
	asm volatile ("wfe");
	s_nSleep[nCore] += Ticks () - t;
	s_nWakes[nCore]++;
}
// Core 0's: not Wfe (0), which the event left by the network's spin lock ends at once (idlewait::nap)
void CEngineCores::Sleep (void)
{
	u64 t = Ticks ();
	idlewait::nap ([] { asm volatile ("sevl"); }, [] { asm volatile ("wfe"); });
	s_nSleep[0] += Ticks () - t;
	s_nWakes[0]++;
}
void CEngineCores::SetIdleWfe (boolean bOn) { s_bIdleWfe = bOn; }
boolean CEngineCores::IdleWfe (void) { return s_bIdleWfe; }

// The generic timer's event stream on the calling core: an event every 2^13 counter ticks (152 us at 54 MHz, both boards),
// so a wfe never sleeps longer than that
void CEngineCores::EventStream (void)
{
	u64 nKctl;
	asm volatile ("mrs %0, cntkctl_el1" : "=r" (nKctl));
	nKctl = (nKctl & ~(u64) 0xF0) | (12 << 4) | (1 << 2);	// EVNTI 12 (an event as bit 12 rises: every 8192 ticks), EVNTEN
	asm volatile ("msr cntkctl_el1, %0; isb" : : "r" (nKctl));
}

static unsigned ClampTarget (unsigned n) { return n < 24 ? 24 : n > 1024 ? 1024 : n; }

boolean CEngineCores::NotesOn (void)	{ return s_bNotes; }
int CEngineCores::DroneVoice (void)		{ return s_nDrone; }

void CEngineCores::Configure (unsigned nFifoTarget, boolean bNotes)
{
	s_nTarget = ClampTarget (nFifoTarget);
	g_Output.SetFifoTarget (s_nTarget);
	s_bNotes = bNotes;
	if (s_nLastTake == 0) s_nLastTake = Ticks ();	// the first stats line's interval: from the boot's Configure
}

unsigned CEngineCores::FifoTarget (void) { return s_nTarget; }


// core 0 (UseLink): a single aligned word, read by core 3 each pass
void CEngineCores::LinkFifoTarget (unsigned n)
{
	if (!s_bTargetFixed) s_nTarget = ClampTarget (n), g_Output.SetFifoTarget (s_nTarget);
}

void CEngineCores::FixFifoTarget (void) { s_bTargetFixed = TRUE; }

void CEngineCores::SetSplit (unsigned n) { s_nSplit = n < 1 ? 1 : n > 7 ? 7 : n; }

// wt gr: WAVETABLE (3 unison oscillators, SYNC) and GRANULAR (the built-in PAD, ~9 grains at once): notes.cpp's defaults;
// livein: LIVE IN on a synthetic AUDIO IN (bridge::bench feeds it), the gate on; chop: CHOP's 8 slice players (VOICES' most)
// on a synthetic break in RAM, looped, MORPH half way (bridge::bench sets them up); stock: a stock-layer voice
// (core/stock/stock_voice.h) looping a synthetic sample at an irrational rate, its plane rendered
const char *const CEngineCores::BenchMachine[BenchMachines] = {"plaits", "juno", "fm", "daisy", "dsps", "wt", "gr", "livein", "chop", "md", "stock"};

void CEngineCores::BenchCore (unsigned nCore)
{
	for (unsigned m = 0; m < BenchMachines; m++)
	{
		s_Bench[nCore][m].nTicks = bridge::bench (BenchMachine[m], &s_Bench[nCore][m].nWorst,
						       &s_Bench[nCore][m].nPeak, &s_Bench[nCore][m].nHash);
	}
}

void CEngineCores::BenchStart (boolean bOn)
{
	__atomic_store_n (&s_nBenchTurn, bOn ? 1 : 4, __ATOMIC_RELEASE);
}

boolean CEngineCores::BenchWait (unsigned nMs)
{
	u64 t0 = Ticks (), nLimit = TickRate () / 1000 * nMs;
	while (__atomic_load_n (&s_nBenchTurn, __ATOMIC_ACQUIRE) != 4)
	{
		if (Ticks () - t0 > nLimit) return FALSE;
	}
	return TRUE;
}

unsigned CEngineCores::BenchTurn (void) { return __atomic_load_n (&s_nBenchTurn, __ATOMIC_ACQUIRE); }

const CEngineCores::TBench &CEngineCores::BenchResult (unsigned nCore, unsigned nMachine)
{
	return s_Bench[nCore & 3][nMachine % BenchMachines];
}

void CEngineCores::Run (unsigned nCore)
{
	// the boot bench: cores 1, 2, 3 in turn (core 0 benched before they started), then each core's loop
	while (__atomic_load_n (&s_nBenchTurn, __ATOMIC_ACQUIRE) < nCore) asm volatile ("wfe");
	if (__atomic_load_n (&s_nBenchTurn, __ATOMIC_ACQUIRE) == nCore)
	{
		BenchCore (nCore);
		__atomic_store_n (&s_nBenchTurn, nCore + 1, __ATOMIC_RELEASE);
		asm volatile ("dsb sy; sev");
	}
	if (nCore == 1 || nCore == 2) Worker (nCore);
	else if (nCore == 3)
	{
		s_pRunFrame = (const volatile u64 *) __builtin_frame_address (0);	// this frame and its callers': fixed from here on
		Control ();
	}
	// core 0: the kernel's own loop
}

void CEngineCores::Worker (unsigned nCore)
{
	const unsigned v0 = nCore == 1 ? 0 : s_nSplit, v1 = nCore == 1 ? s_nSplit : bridge::kVoices;
	// static: they survive the guard's longjmp
	static volatile u32 s_nSeen[3];		// the last block generation this core finished
	static volatile u32 s_nGenNow[3];	// the one it renders
	static volatile unsigned s_nResume[3];	// after a fault: the voice to go on with (0: none)
	static volatile u64 s_nT0[3];		// the block's start, for the busy time
	CLogger::Get ()->Write (From, LogNotice, "core %u up: renders voices %u-%u", nCore, v0, v1 - 1);
	if (__builtin_setjmp (g_Guard.JumpBuffer (nCore)))
	{
		// a fault in a voice's render (guard.cpp returned from the exception into here, at task level): that
		// voice is muted and silent in this block; the block's voices before it keep what they rendered, the
		// ones after it render below
		const int vc = (int) g_Guard.CurrentVoice (nCore);
		unsigned v = g_Guard.Recover (nCore, bridge::machine_name (vc), bridge::machine_gen (vc));
		um::render_fault ((int) v);	// (a user machine's slot muted, and the slots sharing its image: core 3)
		for (unsigned s = 0; s < bridge::kBlock; s++) s_Block[s][v] = s_BlockR[s][v] = 0, s_Stock[s][v] = 0;
		u64 nSPSel;
		asm volatile ("mrs %0, spsel" : "=r" (nSPSel));
		g_Guard.NoteResumed (nCore, CurrentExecutionLevel () == TASK_LEVEL && nSPSel == 0);
		s_nResume[nCore] = v + 1;
	}
	for (;;)
	{
		u32 nGen;
		unsigned vFirst;
		if (s_nResume[nCore])
		{
			nGen = s_nGenNow[nCore];
			vFirst = s_nResume[nCore];
			s_nResume[nCore] = 0;
			crumb::BeatEnter (nCore, 200);	// (back in the block a recovered fault left)
		}
		else
		{
			crumb::Enter (201);
			while ((nGen = __atomic_load_n (&s_nGen, __ATOMIC_ACQUIRE)) == s_nSeen[nCore]) Wfe (nCore);
			crumb::BeatEnter (nCore, 200);
			s_nGenNow[nCore] = nGen;
			s_nT0[nCore] = Ticks ();
			vFirst = v0;
		}
		for (unsigned v = vFirst; v < v1; v++)
		{
			const void *pMach = bridge::machine_name ((int) v);	// the guard's machine key: a static name,
			const u32 nMGen = bridge::machine_gen ((int) v);	// and a user plugin's slot and load
			if (g_Guard.Muted (v) && !g_Guard.Fresh (v, pMach, nMGen))
			{
				for (unsigned s = 0; s < bridge::kBlock; s++) s_Block[s][v] = s_BlockR[s][v] = 0, s_Stock[s][v] = 0;
				continue;
			}
			u64 t0 = Ticks ();
			g_Guard.Enter (nCore, v);
			bridge::render (s_Block, v, v + 1, s_Mach[nCore], s_BlockR, s_St, s_Stock);
			u64 dt = Ticks () - t0;
			g_Guard.Leave (nCore, v, (u32) dt, pMach, nMGen);
			s_VoiceTicks[v] += dt;
		}
		const u64 nBlockTicks = Ticks () - s_nT0[nCore];
		g_Guard.CoreDone (nCore, (u32) nBlockTicks);	// overloaded? (the guard counts a voice's overs only then)
		s_nBusy[nCore] += nBlockTicks;
		s_nSeen[nCore] = nGen;
		__atomic_store_n (&s_nDone[nCore], nGen, __ATOMIC_RELEASE);
		asm volatile ("dsb sy; sev");
		if (nCore == 2) sendfx_pi::Render ();	// the send FX, after the block (sendfx_pi.h)
		if (nCore == 2) masterfx_pi::Render ();	// the master chain, after the send FX (masterfx_pi.h)
	}
}

void CEngineCores::RenderBlock (void)
{
	bridge::seq_block ();			// the sequencer's notes due in this block (core/seq/seq.h)
	u32 nGen = s_nGen + 1;
	__atomic_store_n (&s_nGen, nGen, __ATOMIC_RELEASE);
	asm volatile ("dsb sy; sev");
	u64 t0 = Ticks (), nLimit = TickRate () / 50;		// 20 ms
	// wfe: each worker signals (sev) after publishing s_nDone, so the wake is the time a core takes to leave wfe (well under
	// 1 us: clock gating, no retention state is enabled), and core 3's event stream bounds it at 152 us if a sev were ever
	// missed, which also keeps the 20 ms limit below alive. An event another core's sev spends here (a FIFO pull) costs
	// nothing: this path always passes again without sleeping (bWorked), and the FIFO's level is read again first.
	const boolean bDone = idlewait::wait ([&] { return __atomic_load_n (&s_nDone[1], __ATOMIC_ACQUIRE) == nGen
							   && __atomic_load_n (&s_nDone[2], __ATOMIC_ACQUIRE) == nGen; },
					      [&] { return Ticks () - t0 > nLimit; }, [] { Wfe (3); }, s_bIdleWfe);
	if (!bDone)
	{
		g_Guard.Fatal ("a render core did not finish its block in 20 ms");
		for (;;) asm volatile ("wfe");		// core 0 stops the stream and reboots
	}
	unsigned nUs = (unsigned) ((Ticks () - t0) * 1000000 / TickRate ());
	if (nUs > s_nMaxBlock) s_nMaxBlock = nUs;
	u8 nSt = 0;
	for (unsigned v = 0; v < bridge::kVoices; v++) nSt |= s_St[v] ? 1u << v : 0;
	g_Output.Push (s_Block, bridge::kBlock, s_BlockR, nSt, s_Stock);
	s_nBlocks++;
}

// The refill: blocks while the FIFO has room below the target. Its own function (noinline): the FIFO's indices are read
// through addresses this frame makes, not ones spilled into Control's frame for its life (the rc2 hang: those were
// overwritten, read "0" for a full FIFO and the loop never ended). Bounded: more blocks than the FIFO holds = a wrong view.
unsigned CEngineCores::FillFifo (unsigned nLoopLevel)
{
	const unsigned nFresh = g_Output.Level ();	// before any push: only the consumer moved it since Control's read
	if (stackwatch::level_mismatch (nLoopLevel, nFresh) && ++s_nLevelMismatch <= 4)
		CLogger::Get ()->Write (From, LogError, "control: the loop read the FIFO's level as %u, a fresh read says %u: its frame's FIFO addresses overwritten? core 0's IRQ stack used max %u B",
					nLoopLevel, nFresh, IrqStackUsed ());
	bool bRunaway = false;
	unsigned n = stackwatch::fill ([] { return (unsigned) g_Output.Level (); }, [this] { RenderBlock (); }, s_nTarget,
				       bridge::kBlock, stackwatch::kMaxFill, &bRunaway);
	if (bRunaway)
	{
		unsigned k = ++s_nRunaways;
		if (k <= 4)
			CLogger::Get ()->Write (From, LogError, "control: the refill stopped at %u blocks in one pass, the FIFO holds %u (target %u): its level read wrong; core 0's IRQ stack used max %u B",
						n, g_Output.Level (), s_nTarget, IrqStackUsed ());
		if (k <= 2) DumpCore3Stack ((uintptr_t) __builtin_frame_address (0));
	}
	return n;
}

// The engine's own notes for tests (:drone=V or all): every 0.5 s a note-off and a note-on (note 48 + 2v) on the
// voice(s), through the note adapter (each voice's machine as :notemach set it).
static void Drone (void)
{
	u64 now = Ticks ();
	if (s_nDrone < 0 || now - s_nDroneAt < TickRate () / 2) return;
	s_nDroneAt = now;
	for (int v = 0; v < 8; v++)
	{
		if (s_nDrone != 8 && s_nDrone != v) continue;
		s_Notes.Channel (0x80 | v, 48 + 2 * v, 0);
		s_Notes.Channel (0x90 | v, 48 + 2 * v, 100);
	}
}

void CEngineCores::Control (void)
{
	// the Rytm's SIDECAR MENU > WEB UI (core/ui/page_menu.cpp): paircode_pi's, which only asks core 0 (Poll)
	bridge::webui_init (paircode_pi::WebOn, paircode_pi::MenuWeb, paircode_pi::MenuGate, paircode_pi::MenuDevices,
			    paircode_pi::MenuNewCode, paircode_pi::MenuForget);
	bridge::usb_init (usbc_pi::Mode, usbc_pi::Modes, usbc_pi::Shown, usbc_pi::Ask, nullptr);	// SIDECAR MENU > USB-C: asks core 0
	// The generic timer's event stream on this core, so the wfe below never sleeps longer than 152 us. A sev from core 0 (a pull from the FIFO) can be
	// consumed by a wfe inside this core's own work (a spinlock: the logger, the card), and the next sev may be
	// a poll of core 0 away (1.2..3.3 ms measured on the TCP link): the FIFO then stayed empty and the link sent
	// silence (docs/pi-engine.md "FIFO target").
	EventStream ();
	bridge::keys_set_forward (KeysToRytm);
	bridge::asamp_set_midi_out (AsampMidiOut);
	bridge::midim_set_out (MidimOut);
	CLogger::Get ()->Write (From, LogNotice, "core 3 up: control (fifo target %u frames, MIDI notes %s)", s_nTarget,
				s_bNotes ? "on" : "off");
	{	// the stack watch (stackwatch.h): this loop's frame record (never read again: Control does not return) and the
		// frames above it up to the stack's top (Run's and Circle's, all waiting in a call): none of it changes from here
		s_nCtlFrame = (uintptr_t) __builtin_frame_address (0);
		const uintptr_t nRun = (uintptr_t) s_pRunFrame;
		const unsigned nAbove = nRun > s_nCtlFrame && nRun < kCore3StackTop ? (unsigned) ((kCore3StackTop - nRun) / 8) : 0;
		s_Watch.arm ((const volatile u64 *) s_nCtlFrame, kCtlFrameWords, s_pRunFrame, nAbove);
		if (nAbove == 0)
			CLogger::Get ()->Write (From, LogWarning, "core 3: stack watch without its callers' frames (Run's frame 0x%lx, this one 0x%lx)",
						(unsigned long) nRun, (unsigned long) s_nCtlFrame);
		CLogger::Get ()->Write (From, LogNotice, "core 3: stack watch on (frame 0x%lx, %u words above it to 0x%lx); core 0's IRQ stack used max %u B so far",
					(unsigned long) s_nCtlFrame, nAbove, (unsigned long) kCore3StackTop, IrqStackUsed ());
	}
	u64 nPrevT0 = 0, nPrevWfe = 0;
	unsigned nSec[6] = {}, nStreams = 0;
	struct { const char *pName; unsigned nUs, nSum, nHere; } Slow[2] = {};	// the pass's tick and idle sections: their slowest step
	for (;;)
	{
		u64 t0 = Ticks ();
		crumb::Beat (3);
		crumb::Enter (100);
		stackwatch::Hit Hit;
		if (s_Watch.check (&Hit)) WatchHit (6, Hit);	// between passes: the wfe (another core or an IRQ wrote it)
		{	// the gap since the last pass began, blamed on that pass's sections (small: it ran; all zero: the core was away)
			if (g_Output.Streams () != nStreams)	// a new stream: the record starts over
			{
				nStreams = g_Output.Streams ();
				for (unsigned i = 0; i < sizeof s_Stall / sizeof (unsigned); i++) ((volatile unsigned *) &s_Stall)[i] = 0;
				s_nGaps = 0;
				s_pStallStep = 0;
			}
			unsigned nGap = nPrevT0 ? (unsigned) ((t0 - nPrevT0) * 1000000 / TickRate ()) : 0;
			unsigned nLong = 0;			// the section that took the pass's time
			for (unsigned i = 1; i < 6; i++) if (nSec[i] > nSec[nLong]) nLong = i;
			const auto &S = Slow[nLong == 3 ? 0 : 1];
			const boolean bNamed = nLong == 3 || nLong == 5;
			if (nGap > 2000)
			{
				s_Stall.gaps_over_2ms++;
				u64 nKc, nDaif;
				asm volatile ("mrs %0, cntkctl_el1" : "=r" (nKc));
				asm volatile ("mrs %0, daif" : "=r" (nDaif));
				volatile unsigned *g = s_Gaps[s_nGaps % kGaps];
				g[0] = nGap, g[1] = g_Output.Diagnostics ().since_reset, g[2] = (unsigned) (nPrevWfe * 1000000 / TickRate ());
				g[3] = (unsigned) nKc, g[4] = (unsigned) nDaif;
				g[5] = nLong, g[6] = nSec[nLong];
				g[7] = bNamed ? S.nUs : 0, g[8] = bNamed ? S.nSum : 0, g[9] = bNamed ? S.nHere : 0;
				s_GapStep[s_nGaps % kGaps] = bNamed ? S.pName : "";
				s_nGaps++;
			}
			if (nGap > s_Stall.gap_us)
			{
				s_Stall.gap_us = nGap, s_Stall.at_frames = g_Output.Diagnostics ().since_reset;
				for (unsigned i = 0; i < 6; i++) s_Stall.sec_us[i] = nSec[i];	// the pass that just ended: the gap is its time
				s_Stall.step_us = bNamed ? S.nUs : 0, s_Stall.step_sum = bNamed ? S.nSum : 0, s_Stall.here_us = bNamed ? S.nHere : 0;
				s_pStallStep = bNamed ? S.pName : "";
			}
			nPrevT0 = t0;
			for (unsigned i = 0; i < 6; i++) nSec[i] = 0;
		}
		u64 tS = t0;
		auto Mark = [&] (unsigned i)
		{
			u64 t = Ticks (); nSec[i] = (unsigned) ((t - tS) * 1000000 / TickRate ()); tS = t; crumb::Enter (101 + i);
			if (s_Watch.check (&Hit)) WatchHit (i, Hit);	// the section that just ran (or an IRQ meanwhile)
		};
		boolean bWorked = FALSE;
		u8 b;
		while (g_MidiIn.pop (&b))
		{
			bridge::rytm_byte (b);	// the Rytm pattern dump's reader first (core/seq/rytm_dump.h): its answer outgrows MidiIn
			s_Midi.Feed (b);
			s_nMidiBytes++;
			bWorked = TRUE;
		}
		Mark (0);
		s_Rx.tick (TicksToUs (Ticks ()));	// a second of the report stream ends here too (now: the messages above were stamped after t0)
		u32 nKey;
		while (g_KeysIn.pop (&nKey))
		{
			KeysIn (nKey);
			bWorked = TRUE;
		}
		Mark (1);
		TCmd Cmd;
		while (g_Cmds.pop (&Cmd))
		{
			bridge::cmd_source (Cmd.web);	// (LFO 2's row change log: "(web)" or "(console)")
			Command (Cmd.text);
			bridge::cmd_source (false);
			bWorked = TRUE;
		}
		Mark (2);
		Drone ();
		if (g_bRytmGone) { g_bRytmGone = false; bridge::rytm_gone (); s_Rx.forget (); }
		bridge::rytm_link (!g_bRytmOff);
		if (g_bRytmResync) { g_bRytmResync = false; bridge::rytm_resync (); }
		bridge::tick ();
		// the pairing code on the Rytm's screen when it was asked for (paircode_pi.h): the remote UI is this
		// core's, and TakeShow only reads the code, which never changes after the boot
		char PairLine[24];
		static unsigned s_nPairGen = 0;		// the SIDECAR page's PAIR line: once Init decided it, again at a NEW CODE
		if (paircode_pi::StatusLine (PairLine, sizeof PairLine, &s_nPairGen))
		{
			bridge::pair_code (PairLine);
			memset (PairLine, 0, sizeof PairLine);
		}
		static uint32_t s_nHellos = 0;			// a new hello (a connect): the code on the Rytm again
		if (bridge::rytm_hellos () != s_nHellos)
		{
			s_nHellos = bridge::rytm_hellos ();
			paircode_pi::RytmHello ();
			osc_pi::RytmHello ();			// OSC OUT: the dump again, the MIDI source back
		}
		if (paircode_pi::TakeHide ()) bridge::pair_popup_end ();	// a device paired: off the Rytm's screen
		if (paircode_pi::TakeShow (PairLine, sizeof PairLine))
		{
			if (bridge::pair_popup (PairLine)) paircode_pi::ShowDone ();
			else if (bridge::rytm_greeted ()) paircode_pi::ShowFailed ();	// it would not: retried, then said
			// else no Rytm yet: it stays owed (a try a second, none counted) until the Rytm's hello
		}
		Mark (3);			// the tick section ends here: Drone, bridge::tick and the pair popup
		{	// its slowest step, named in the log past 2 ms (as the idle section's below)
			Slow[0].pName = bridge::idle_slowest (&Slow[0].nUs, &Slow[0].nSum, &Slow[0].nHere);
			if (nSec[3] > 2000)
				CLogger::Get ()->Write (From, LogWarning, "control: tick section %u us, its slowest step %s (%u us), named steps %u us, card here %u us",
							nSec[3], Slow[0].pName, Slow[0].nUs, Slow[0].nSum, Slow[0].nHere);
		}
		unsigned nLevel = g_Output.Level ();
		if (nLevel < s_nFifoMin) s_nFifoMin = nLevel;
		if (nLevel > s_nFifoMax) s_nFifoMax = nLevel;
		if (FillFifo (nLevel)) bWorked = TRUE;	// (its own frame: the FIFO's level read fresh, rc2 hang)
		Mark (4);
		if (bridge::idle_prepare () || bridge::idle_save ()) bWorked = TRUE;
		else
		{
			bridge::idle_stream ();
			u64 tU = Ticks ();
			if (um::idle ()) bWorked = TRUE;	// the user machines: one bounded step (an 8 KB read at most)
			u64 tL = Ticks ();
			lists::idle ();			// the pool / lists JSON for the web page, when it changed (<= 4 a second)
			u64 tE = Ticks ();
			(void) tU;	// (um: timed inside, by branch)
			bridge::idle_note ("lists", (unsigned) ((tE - tL) * 1000000 / TickRate ()));
		}
		Mark (5);
		{	// 7z: an idle section past 2 ms (the FIFO's refill waits that long): its slowest step, named in the log
			Slow[1].pName = bridge::idle_slowest (&Slow[1].nUs, &Slow[1].nSum, &Slow[1].nHere);
			if (nSec[5] > 2000)
				CLogger::Get ()->Write (From, LogWarning, "control: idle section %u us, its slowest step %s (%u us), named steps %u us, card here %u us",
							nSec[5], Slow[1].pName, Slow[1].nUs, Slow[1].nSum, Slow[1].nHere);
		}
		if (bWorked)
		{
			u64 dt = Ticks () - t0;
			s_nBusy[3] += dt;
			unsigned nUs = (unsigned) (dt * 1000000 / TickRate ());	// the longest pass: the FIFO's refill waits that long
			if (nUs > s_nMaxPass) s_nMaxPass = nUs;
		}
		else
		{
			u64 tW = Ticks ();
			if (s_bPoll) for (u64 u = tW; Ticks () - u < TickRate () / 20000;) {}	// 50 us spin: no wfe
			else Wfe (3);			// woken by the OUT fill, a MIDI byte or a command (sev)
			nPrevWfe = Ticks () - tW;
		}
	}
}

// The console's commands (console.cpp: ':' lines), run here so the engine core is touched by one core only.
void CEngineCores::Command (const char *p)
{
	CLogger *L = CLogger::Get ();
	if (strncmp (p, "notemach=", 9) == 0 && p[9] >= '0' && p[9] <= '7' && p[10] == ':')
	{
		int v = p[9] - '0';
		if (s_Notes.SetMachine (v, p + 11)) L->Write (From, LogNotice, "notes: voice %d plays %s", v, p + 11);
		else L->Write (From, LogWarning, "notes: no machine \"%s\" (plaits juno daisy dsps fm md)", p + 11);
	}
	else if (strncmp (p, "drone=", 6) == 0)
	{
		s_nDrone = strcmp (p + 6, "all") == 0 ? 8 : strcmp (p + 6, "off") == 0 ? -1 : atoi (p + 6);
		if (s_nDrone > 8) s_nDrone = -1;
		L->Write (From, LogNotice, "drone %s", p + 6);
	}
	else if (strncmp (p, "notes=", 6) == 0)
	{
		s_bNotes = p[6] == '1';
		L->Write (From, LogNotice, "MIDI notes %s%s", s_bNotes ? "on" : "off", s_bNotes && s_bModded ? " (idle: the Rytm runs the mods and reports its voices)" : "");
	}
	else if (strcmp (p, "out=main") == 0 || strcmp (p, "out=tracks") == 0)	// (out=Vn:...: the OUT route, core/fx/out.h)
	{
		g_Output.SetMode (strcmp (p + 4, "tracks") == 0 ? Output::kTracks : Output::kMain);
		L->Write (From, LogNotice, "output: %s", g_Output.GetMode () == Output::kTracks ? "tracks" : "main");
	}
	else if (strncmp (p, "fifo=", 5) == 0)
	{
		Configure (atoi (p + 5), s_bNotes);
		s_bTargetFixed = TRUE;		// kept across link switches
		L->Write (From, LogNotice, "fifo target %u frames", s_nTarget);
	}
	else if (strncmp (p, "ctlwait=", 8) == 0)
	{
		s_bPoll = strcmp (p + 8, "poll") == 0;
		L->Write (From, LogNotice, "control loop waits by %s", s_bPoll ? "polling" : "wfe");
	}
	else if (strncmp (p, "idlewfe=", 8) == 0)	// the cmdline's idlewfe=, live: an A/B for the heat
	{
		s_bIdleWfe = p[8] != '0';
		L->Write (From, LogNotice, "idle wfe %s", s_bIdleWfe ? "on" : "off");
	}
	else if (strcmp (p, "unmute") == 0)
	{
		g_Guard.Unmute ();
		L->Write (From, LogNotice, "guard: every voice unmuted");
	}
	else if (strncmp (p, "faulttest=", 10) == 0)
	{
		g_Guard.ArmFault (atoi (p + 10) & 7);
		L->Write (From, LogNotice, "guard: voice %d faults on its next render", atoi (p + 10) & 7);
	}
	else if (strncmp (p, "overtest=", 9) == 0)
	{
		g_Guard.ArmOverrun (atoi (p + 9) & 7, CGuard::kOverBlocks + 20);
		L->Write (From, LogNotice, "guard: voice %d runs 300 us long for %u blocks", atoi (p + 9) & 7, CGuard::kOverBlocks + 20);
	}
	else if (strncmp (p, "hangtest=", 9) == 0)
	{
		g_Guard.ArmHang (atoi (p + 9) & 7);
		L->Write (From, LogNotice, "guard: voice %d runs 30 ms long once (fatal: clean stop, reboot)", atoi (p + 9) & 7);
	}
	else if (strncmp (p, "pool=", 5) == 0 || strncmp (p, "juno=", 5) == 0 || strncmp (p, "fm=", 3) == 0 || strncmp (p, "preset=", 7) == 0)
	{
		char Out[160];		// the pool and the JUNO / FM lists (core/user/lists.h)
		lists::command (p, Out, sizeof Out);
		L->Write (From, LogNotice, "%s", Out);
	}
	else if (strncmp (p, "reportlog=", 10) == 0)
	{
		s_bReportLog = p[10] == '1';
		L->Write (From, LogNotice, "report log %s", s_bReportLog ? "on" : "off");
	}
	else if (char Fx[120]; bridge::fxin_command (p, Fx, sizeof Fx))	// fxin, fxin=1|0|?: IN L/R source (core/host_link.h)
	{
		L->Write (From, LogNotice, "%s", Fx);
	}
	else if (static char Lo[1400]; bridge::lfo_command (p, Lo, sizeof Lo))	// lfo, lfo=N:KEY:VALUE: the LFOs (core/lfo.h; 26 entries of ~40 bytes)
	{
		L->Write (From, LogNotice, "%s", Lo);
	}
	else if (char Mo[400]; bridge::mod_command (p, Mo, sizeof Mo))	// mod, mod=stats: the modulation layer (core/mod/mod.h)
	{
		L->Write (From, LogNotice, "%s", Mo);
	}
	else if (char Sc[400]; bridge::scene_command (p, Sc, sizeof Sc))	// scene, scene=...: the morph scenes (core/mod/scene.h)
	{
		if (!xypad_pi::Quiet (p)) L->Write (From, LogNotice, "%s", Sc);	// (scene=fader: a drag's lines)
	}
	else if (char Lp[400]; bridge::loop_command (p, Lp, sizeof Lp))	// loop, loop=...: the master looper (core/loop/loop.h)
	{
		L->Write (From, LogNotice, "%s", Lp);
	}
	else if (char Xy[400]; bridge::xy_command (p, Xy, sizeof Xy))	// xy, xy=...: the XY pad (core/mod/xypad.h)
	{
		if (Xy[0]) L->Write (From, LogNotice, "%s", Xy);	// (xy=pos / xy=up answer nothing: a drag's 30 lines a second)
	}
	else if (static char Le[1600]; bridge::learn_command (p, Le, sizeof Le))	// (32 routes' listing)	// learn, learn=...: MIDI learn (core/mod/learn.h)
	{
		L->Write (From, LogNotice, "%s", Le);
	}
	else if (sendfx_pi::Command (p))		// sendfx, sendfxout=, sendlvl=, sendknob= (sendfx_pi.h)
	{
	}
	else if (masterfx_pi::Command (p))		// mfx=stats (masterfx_pi.h)
	{
	}
	else if (strncmp (p, "um", 2) == 0 && (p[2] == 0 || p[2] == '='))	// the user machines (core/user/um.h)
	{
		char Out[120];
		if (um::command (p, Out, sizeof Out)) L->Write (From, LogNotice, "um: %s", Out);
		else L->Write (From, LogWarning, "unknown command \"%s\" (um, um=rescan, um=assign:S:ID, um=clear:S, um=save:S:NAME, um=presets)", p);
	}
	else if (bridge::rui_command (p))		// rui, rui=on|off: the remote UI (core/ui/remote.h)
	{
	}
	else if (char Sd[200]; strncmp (p, "sdtest", 6) == 0
		 && bridge::sdtest_command (p, [] { unsigned n; return rec_pi::UiState (&n) == 2; } (), Sd, sizeof Sd))	// the SD card test (core/msamp/sdtest.h)
	{
		L->Write (From, LogNotice, "%s", Sd);
	}
	else if (char Sa[480]; (strncmp (p, "samp", 4) == 0 || strncmp (p, "asamp", 5) == 0) && bridge::samp_command (p, Sa, sizeof Sa))
	{
		L->Write (From, LogNotice, "%s", Sa);	// SAMPLING, the AUTO-SAMPLER (core/samp)
	}
	else if (char Po[480]; bridge::poly_command (p, Po, sizeof Po))	// poly: poly FM's notes and live chords (core/poly.h)
	{
		if (!xypad_pi::Quiet (p)) L->Write (From, LogNotice, "%s", Po);	// (a touch drag's value lines answer too: 30 a second, not logged)
	}
#if SIDECAR_SEQED
	else if (char Sq[160]; seqed_pi::Command (p, Sq, sizeof Sq))	// seqed=...: the display's pattern edits (docs/TOUCH-EDITOR.md)
	{
		L->Write (From, LogNotice, "%s", Sq);
	}
#endif
	else
	{
		L->Write (From, LogWarning, "unknown command \"%s\"", p);
	}
}

// Core 0, once a second: the report stream's last whole second as its log line, 0 when no report came (lagdiag.h RxDiag)
unsigned CEngineCores::TakeRxLine (char *pOut, unsigned nMax)
{
	lagdiag::RxDiag::Second x;
	if (!s_Rx.take (&x)) return 0;
	return lagdiag::fmt_rx (pOut, nMax, x);
}

void CEngineCores::TakeStats (TStats *s)
{
	u64 now = Ticks ();
	s->nTicks = now > s_nLastTake ? now - s_nLastTake : 1;
	s_nLastTake = now;
	for (int c = 0; c < 4; c++)
	{
		s->nBusy[c] = s_nBusy[c];
		s_nBusy[c] = 0;
	}
	for (int k = 0; k < bridge::kMachines; k++)
	{
		s->nMach[k] = s_Mach[1][k] + s_Mach[2][k];
		s_Mach[1][k] = s_Mach[2][k] = 0;
	}
	for (int v = 0; v < bridge::kVoices; v++)		// (a block's worth may straddle the take: drawing only)
	{
		s->nVoice[v] = s_VoiceTicks[v];
		s_VoiceTicks[v] = 0;
	}
	for (int c = 0; c < 4; c++)
	{
		s->nSleep[c] = s_nSleep[c];
		s_nSleep[c] = 0;
		s->nWakes[c] = s_nWakes[c];
		s_nWakes[c] = 0;
	}
	s->nBlocks = s_nBlocks; s_nBlocks = 0;
	s->nMaxBlockUs = s_nMaxBlock; s_nMaxBlock = 0;
	s->nMaxPassUs = s_nMaxPass; s_nMaxPass = 0;
	if (s_nFifoMin == ~0u)		// no control-loop pass this second: the level now
	{
		s->nFifoMin = s->nFifoMax = g_Output.Level ();
	}
	else
	{
		s->nFifoMin = s_nFifoMin;
		s->nFifoMax = s_nFifoMax;
	}
	s_nFifoMin = ~0u; s_nFifoMax = 0;
	s->nMidiBytes = s_nMidiBytes; s_nMidiBytes = 0;
	s->nSysEx = s_Midi.SysExCount ();
	s->nNotes = s_nNotes; s_nNotes = 0;
	s->nNoteChans = s_nNoteChans; s_nNoteChans = 0;
}
