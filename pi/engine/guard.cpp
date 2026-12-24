// pi/engine/guard.cpp - see guard.h.
#include "guard.h"

#include <circle/bcm2835.h>
#include <circle/memio.h>
#include <circle/sysconfig.h>
#include <circle/memorymap.h>		// MEM_KERNEL_START
#include <circle/memory.h>		// CMemorySystem::GetMemSize: the dump's stack bound
#include <circle/multicore.h>
#include <circle/synchronize.h>

#include "bridge.h"
#include "crumb.h"
#include "ob_usb.h"
#include "panic_out.h"

CGuard g_Guard;

static inline u64 Ticks (void)
{
	u64 t;
	asm volatile ("isb; mrs %0, cntpct_el0" : "=r" (t) :: "memory");
	return t;
}

static inline u64 TicksPerUs (void)
{
	u64 f;
	asm volatile ("mrs %0, cntfrq_el0" : "=r" (f));
	return f / 1000000;			// 54 on the Pi 4
}

static void Spin (unsigned nUs)
{
	u64 t0 = Ticks (), n = nUs * TicksPerUs ();
	while (Ticks () - t0 < n) {}
}

void CGuard::Enter (unsigned nCore, unsigned nVoice)
{
	m_nCurrent[nCore] = nVoice;
	m_bArmed[nCore] = TRUE;
	if (m_nFaultTest == nVoice + 1)
	{
		m_nFaultTest = 0;
		*(volatile u32 *) 0xFFFFFFFFF000ull = 1;	// beyond every mapping: a data abort here
	}
	if (m_nOverBlocks && m_nOverVoice == nVoice)
	{
		m_nOverBlocks--;
		Spin (300);
	}
	if (m_nHangTest == nVoice + 1)
	{
		m_nHangTest = 0;
		Spin (30000);					// 30 ms: the control core's 20 ms limit is fatal
	}
}

void CGuard::LogNews (CLogger *pLogger)
{
	unsigned nPerUs = (unsigned) TicksPerUs ();
	u32 f = TakeFreed ();	// first: a voice freed and muted again in the same second ends on its mute
	for (unsigned v = 0; v < Voices; v++)
		if ((f >> v) & 1) pLogger->Write ("guard", LogNotice, "voice %u unmuted: its machine changed (now %s)", v, bridge::machine_name (v));
	u32 n = TakeNews ();
	for (unsigned v = 0; v < Voices; v++)
	{
		if (!((n >> v) & 1)) continue;
		pLogger->Write ("guard", LogWarning, "voice %u !%s muted: %s (longest render %u us, budget %u us)", v,
				bridge::machine_name (v), m_pWhy[v], m_nMaxTicks[v] / nPerUs, m_nBudget / nPerUs);
	}
	for (unsigned c = 2; c <= 3; c++)	// Plugin API 3: a guarded plugin call that faulted (once each)
	{
		if (m_nCtlLastPC[c])
		{
			pLogger->Write ("guard", LogWarning, "core %u: a plugin call faulted at PC 0x%lx, resumed %s (%u in all)", c,
					(unsigned long) m_nCtlLastPC[c], m_bCtlResumedOK[c] ? "at task level (EL1t)" : "NOT at task level",
					m_nCtlFaults);
			m_nCtlLastPC[c] = 0;
		}
	}
	for (unsigned c = 1; c <= 2; c++)
	{
		if (m_nFaultPC[c])
		{
			pLogger->Write ("guard", LogWarning, "core %u faulted at PC 0x%lx (fault %u on this core), resumed %s", c,
					(unsigned long) m_nFaultPC[c], m_nFaults[c],
					m_bResumedOK[c] ? "at task level (EL1t)" : "NOT at task level");
			m_nFaultPC[c] = 0;
		}
	}
}

// A fault while a render core renders a voice: back to that core's loop (cores.cpp's Worker, which mutes the voice
// and renders the block's other voices). The exception came from EL1t (Circle's tasks run on SP_EL0) and runs here
// in EL1h on the core's exception stack (SP_EL1), with DAIF masked. A longjmp from here would leave the core in EL1h
// with its interrupts masked and its exception stack in use; instead this returns from the exception (eret) into
// ResumeWorker, in the interrupted context's mode and DAIF (SPSR), with SP_EL1 back at its top as Circle's stub
// found it (pFrame->sp_el1). ResumeWorker then longjmps on SP_EL0, as an ordinary task-level function.
static void __attribute__ ((noinline, noreturn)) ResumeWorker (void)
{
	__builtin_longjmp (g_Guard.JumpBuffer (CMultiCoreSupport::ThisCore ()), 1);
}

// Plugin API 3: a fault inside a guarded plugin call on core 3 comes back here, at task level, as ResumeWorker does.
static void __attribute__ ((noinline, noreturn)) ResumeControl (void)
{
	GUARD_LONGJMP (g_Guard.ControlJumpBuffer (CMultiCoreSupport::ThisCore ()));
}

int CGuard::ControlCall (void (*pFunc) (void *), void *pParam, u64 *pPC)
{
	const unsigned c = CMultiCoreSupport::ThisCore ();
	int r = ControlCallOn (c, pFunc, pParam, pPC);
	if (r)		// the evidence the hardware check wants: back at task level, on SP_EL0, as the render guard's resume
	{
		u64 nSPSel;
		asm volatile ("mrs %0, spsel" : "=r" (nSPSel));
		m_bCtlResumedOK[c & 3] = CurrentExecutionLevel () == TASK_LEVEL && nSPSel == 0;
		m_nCtlLastPC[c & 3] = *pPC;
	}
	return r;
}

// The console UART (CKernel's m_Serial: Circle's device SERIAL_DEVICE_DEFAULT, pi/engine/Makefile), its registers as
// Circle's lib/serial.cpp has them: s_BaseAddress (Pi 4 device 0: ARM_IO_BASE + 0x201000; Pi 5 devices 0..5: RP1's UARTs
// at 0x1F00030000 + 0x4000 each, device 10 the BCM2712's debug UART), DR at +0x00, FR at +0x18 with TXFF bit 5.
volatile boolean g_bSerialPolled = FALSE;

namespace {
struct TPolledUart
{
	uintptr base;
	bool dead;
	bool txff (void) const	{ return (read32 (base + 0x18) & (1u << 5)) != 0; }
	void put (char c)	{ write32 (base + 0x00, (u8) c); }
};

uintptr ConsoleUartBase (void)
{
#if RASPPI >= 5
	return SERIAL_DEVICE_DEFAULT == 10 ? ARM_IO_BASE + 0x1001000 : 0x1F00030000UL + 0x4000UL * SERIAL_DEVICE_DEFAULT;
#else
	return ARM_IO_BASE + 0x201000;		// (the Pi 4 engine's console: CSerialDevice's default device 0, PL011 UART0)
#endif
}
}

void PanicSerialWrite (const char *pText, unsigned long nCount)
{
	static TPolledUart s_Uart = {0, false};		// (dead stays: a wedged port is not tried again)
	// one core's text at a time (the other cores still log until the panic halts them); the wait is bounded, so a core
	// stopped while it held the flag does not stop the dump
	static volatile int s_nBusy = 0;
	for (unsigned i = 0; i < 20000000 && __atomic_exchange_n (&s_nBusy, 1, __ATOMIC_ACQUIRE); i++) {}
	if (s_Uart.base == 0) s_Uart.base = ConsoleUartBase ();
	panic_out::write (s_Uart, pText, nCount, 2000000);	// a character takes ~11 us at 921600 baud: the limit is far past it
	__atomic_store_n (&s_nBusy, 0, __ATOMIC_RELEASE);
}

// The dump's first lines, polled and with no allocation (no CString, no logger lock): Circle's own dump allocates and
// goes through the interrupt-driven serial ring, which left the rc2 tester with "stack[1] is ..." alone. Also into the
// breadcrumb's log (crumb.h: the next boot's "prev|" lines and /.rytm/prevboot.txt), without the tee's lock: the faulting
// core may hold it, another core's line may interleave.
static void DumpFirst (unsigned nCore, unsigned nException, const TAbortFrame *pFrame)
{
	static const char *const Name[] = {"Unexpected exception", "Synchronous exception", "System error"};	// exception.h's order
	u64 sp = (pFrame->spsr_el1 & 0x0F) == 0x05 ? pFrame->sp_el1 : pFrame->sp_el0;	// EL1h: SP_EL1 (as Circle's Throw)
	char Line[256];
	size_t n = panic_out::summary (Line, sizeof Line, nCore, nException < 3 ? Name[nException] : "?", pFrame->esr_el1,
				       pFrame->elr_el1, pFrame->far_el1, sp, pFrame->x30, pFrame->spsr_el1);
	PanicSerialWrite (Line, n);
	crumb::Log (Line, n);
	// its words read only when the 64 lie in RAM (a bad SP would fault again in here); the top 512 bytes left out
	const u64 nRamEnd = CMemorySystem::Get ()->GetMemSize ();
	if (!panic_out::stack_readable (sp, 64, MEM_KERNEL_START, nRamEnd > 512 ? nRamEnd - 512 : 0)) return;
	extern unsigned char _etext;
	panic_out::stack_lines ((const u64 *) sp, 64, MEM_KERNEL_START, (u64) (uintptr) &_etext,
				[] (const char *p, size_t k) { PanicSerialWrite (p, k); crumb::Log (p, k); });
}

void CEngineExceptionHandler::Throw (unsigned nException, TAbortFrame *pFrame)
{
	unsigned nCore = CMultiCoreSupport::ThisCore ();
	if ((nCore == 2 || nCore == 3) && g_Guard.ControlArmed (nCore))
	{
		// a user plugin's guarded call faulted (API 3's guard): back into ControlCall, the slot muted by its caller
		g_Guard.NoteControlFault (nCore, pFrame->elr_el1);
		u64 nSPSR = pFrame->spsr_el1, nStack = pFrame->sp_el1;		// read before the frame is dropped
		asm volatile ("msr elr_el1, %0\n"
			      "msr spsr_el1, %1\n"
			      "mov sp, %2\n"
			      "eret"
			      :: "r" ((u64) &ResumeControl), "r" (nSPSR), "r" (nStack) : "memory");
		__builtin_unreachable ();
	}
	if ((nCore == 1 || nCore == 2) && g_Guard.Armed (nCore))
	{
		g_Guard.NoteFault (nCore, pFrame->elr_el1);
		u64 nSPSR = pFrame->spsr_el1, nStack = pFrame->sp_el1;		// read before the frame is dropped
		asm volatile ("msr elr_el1, %0\n"
			      "msr spsr_el1, %1\n"
			      "mov sp, %2\n"
			      "eret"
			      :: "r" ((u64) &ResumeWorker), "r" (nSPSR), "r" (nStack) : "memory");
		__builtin_unreachable ();
	}
	// a second exception on this core while its first is handled (a fault in the dump itself): the first's record and
	// lines stay; this one goes straight on to Circle's dump
	static volatile boolean s_bInThrow[CORES];
	const boolean bNested = s_bInThrow[nCore];
	s_bInThrow[nCore] = TRUE;
	if (!bNested)
	{
		// the breadcrumb (crumb.h): which core, why, where - kept over the reboot
		crumb::Fault (nCore, (u32) pFrame->esr_el1, pFrame->elr_el1, pFrame->far_el1, "an exception outside a voice's render");
		g_Guard.Fatal ("an exception outside a voice's render");
		if (nCore == 0) g_bSerialPolled = TRUE;	// from here every core's log lines: polled (panic_out.h says why)
		DumpFirst (nCore, nException, pFrame);	// the line that matters first, with no allocation
	}
	if (nCore != 0)
	{
		for (;;) asm volatile ("wfe");		// core 0 stops the stream and reboots
	}
	CObUsb::EmergencyStop ();			// core 0 itself: no more URBs; the watchdog reboots after the panic
	CExceptionHandler::Throw (nException, pFrame);	// Circle's dump (its stack lines, the panic line) after ours
}
