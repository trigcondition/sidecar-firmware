// pi/engine/tests/test_usb_unplug.cpp - a USB MIDI device unplugged 2000 times on Circle's own code: the root port, the device, its
// slot, endpoints and rings, the MIDI host driver, the CUSBRequest pool, with pi/engine/build.sh's USB patches in its order
// (circle-usbrequest-live.patch and circle-midi-unplug.patch the last), as the Pi 4 (VL805) and as the Pi 5 (RP1). Only what is
// below them is fake: the controller (shim_usb/ and the FakeXHC here: it follows the TRBs, answers EP0 and does the commands) and
// the interrupts, which run where the test puts them: while the driver waits for Disable Slot, and right after the slot is gone.
// What it shows: the slot is disabled and freed before the driver is deleted, so no completion reaches it; the 10 ms retry timer
// that fires in between submits nothing (it was an assert, a silent halt); no request, timer, ring, buffer or name is left.
// The driver of the box's audio (ob_usb.cpp) has the same test on a fake Circle: test_ob_usb.cpp.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <sanitizer/allocator_interface.h>
#include <circle/devicenameservice.h>
#include <circle/logger.h>
#include <circle/usb/usbdevicefactory.h>
#include <circle/usb/usbmidihost.h>
#include <circle/usb/usbstandardhub.h>
#include <circle/usb/xhcidevice.h>

static const char *g_what = "";
static int g_round;
extern "C" void usb_assert_failed (const char *e, const char *f, unsigned n)
{
	fprintf (stderr, "test_usb_unplug: %s, unplug %d: assert (%s) at %s:%u: the Pi halts\n", g_what, g_round, e, f, n);
	exit (1);
}
#define CHECK(c) do { if (!(c)) { fprintf (stderr, "%s:%d: CHECK failed: %s (%s, unplug %d)\n", __FILE__, __LINE__, #c, g_what, g_round); exit (1); } } while (0)
void CLogger::WriteV (const char *s, TLogSeverity v, const char *f, va_list a)
{
	if (v != LogPanic) return;
	char b[256];
	vsnprintf (b, sizeof b, f, a);
	fprintf (stderr, "test_usb_unplug: %s, unplug %d: PANIC %s: %s\n", g_what, g_round, s, b);
	exit (1);
}
void CLogger::Write (const char *s, TLogSeverity v, const char *f, ...) { va_list a; va_start (a, f); WriteV (s, v, f, a); va_end (a); }

// the device: USB MIDI alone (interface 1, bulk OUT 1 and IN 1), as the Rytm's (its Overbridge driver is test_ob_usb.cpp's)
static const u8 kDev[18] = {18, 1, 0, 2, 0, 0, 0, 64, 0x35, 0x19, 0x48, 0x0b, 0, 1, 0, 0, 0, 1};
static const u8 kCfg[] = {
	9, 2, 0x3D, 0, 2, 1, 0, 0xC0, 0,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	9, 4, 1, 0, 2, 1, 3, 0, 0,
	6, 0x24, 2, 1, 1, 0,
	9, 5, 1, 2, 0, 2, 0, 0, 0, 5, 0x25, 1, 1, 1,
	9, 5, 0x81, 2, 0, 2, 0, 0, 0, 5, 0x25, 1, 1, 3};
static_assert (sizeof kCfg == 0x3D);

class CXHCIEventManager		// (the slot manager's friend)
{
public:
	static void Event (CXHCISlotManager *p, u8 uchCode, u32 nLeft, u8 uchSlot, u8 uchEP) { p->TransferEvent (uchCode, nLeft, uchSlot, uchEP); }
};

struct FakeXHC
{
	struct TEp { TXHCITRB *pDeq; u32 nCycle; };
	std::map<unsigned, TEp> Ep;		// slot << 8 | endpoint ID
	std::set<unsigned> Slots;
	CXHCIDevice *pHost = 0;
	boolean bConnected = FALSE, bBusy = FALSE;
	unsigned nSlot = 0;
	int nAnswers = -1;			// the control transfers it still answers (-1: all): gone while it is enumerated
	std::function<void ()> OnDisable, OnSlotGone;

	void Context (unsigned nSlotID, TXHCIInputContext *p)
	{
		for (unsigned i = 1; i <= XHCI_MAX_ENDPOINTS; i++)
			if (p->Control.AddContextFlags & 1u << i)
				Ep[nSlotID << 8 | i] = {(TXHCITRB *) (uintptr) (p->Device.Endpoint[i - 1].TRDequeuePointer & ~15ul), 1};
	}
	TXHCITRB *Next (TEp &e)			// the next TRB the driver queued, 0 none
	{
		for (;;)
		{
			TXHCITRB *p = e.pDeq;
			if ((p->Control & XHCI_TRB_CONTROL_C) != e.nCycle) return 0;
			if ((p->Control & XHCI_TRB_CONTROL_TRB_TYPE__MASK) >> XHCI_TRB_CONTROL_TRB_TYPE__SHIFT != XHCI_TRB_TYPE_LINK)
			{
				e.pDeq++;
				return p;
			}
			if (p->Control & XHCI_LINK_TRB_CONTROL_TC) e.nCycle ^= 1;
			e.pDeq = (TXHCITRB *) (uintptr) p->Parameter;
		}
	}
	void Event (unsigned nSlotID, unsigned nEP, u8 uchCode, u32 nLeft) { CXHCIEventManager::Event (pHost->GetSlotManager (), uchCode, nLeft, nSlotID, nEP); }
	void Pump (void)			// EP0: what the driver waits for in Transfer
	{
		if (bBusy || nSlot == 0) return;
		bBusy = TRUE;
		TEp &e = Ep[nSlot << 8 | 1];
		while (TXHCITRB *p = Next (e))
		{
			CHECK ((p->Control & XHCI_TRB_CONTROL_TRB_TYPE__MASK) >> XHCI_TRB_CONTROL_TRB_TYPE__SHIFT == XHCI_TRB_TYPE_SETUP_STAGE);
			u8 Req = p->Parameter1 >> 8, Type = p->Parameter1 >> 24;
			unsigned nLen = p->Parameter2 >> 16;
			if (nLen != 0)
			{
				p = Next (e);
				CHECK (Req == GET_DESCRIPTOR && (Type == DESCRIPTOR_DEVICE || Type == DESCRIPTOR_CONFIGURATION));
				memcpy ((void *) (uintptr) p->Parameter, Type == DESCRIPTOR_DEVICE ? kDev : kCfg, nLen);
			}
			CHECK (Next (e));	// the status stage
			boolean bOK = nAnswers != 0;
			if (nAnswers > 0) nAnswers--;
			Event (nSlot, 1, bOK ? 1 : 4, 0);
		}
		bBusy = FALSE;
	}
	boolean Complete (unsigned nEP, u8 uchCode, const u8 *pData = 0, unsigned n = 0)	// the oldest transfer of an endpoint; FALSE: none
	{
		TXHCITRB *p = Next (Ep[nSlot << 8 | nEP]);
		if (p == 0) return FALSE;
		if (n) memcpy ((void *) (uintptr) p->Parameter, pData, n);
		Event (nSlot, nEP, uchCode, (p->Status & 0x1FFFF) - n);
		return TRUE;
	}
} X;
static const unsigned kIn = 3, kOut = 2;	// endpoint IDs

unsigned CTimer::GetTicks (void) { X.Pump (); static unsigned n; return n++ / 64; }
u32 CXHCIMMIOSpace::pt_read32 (unsigned, u32)
{
	return X.bConnected ? XHCI_REG_OP_PORTS_PORTSC_CCS | XHCI_REG_OP_PORTS_PORTSC_PED | 3 << XHCI_REG_OP_PORTS_PORTSC_PORT_SPEED__SHIFT : 0;
}
void CXHCIMMIOSpace::db_write32 (unsigned nSlot, u32) { CHECK (X.Slots.count (nSlot)); }
int CXHCICommandManager::EnableSlot (u8 *p) { *p = X.nSlot = X.nSlot % 7 + 1; X.Slots.insert (*p); return 1; }
int CXHCICommandManager::DisableSlot (u8 n)
{
	if (X.OnDisable) X.OnDisable ();	// the interrupts while DoCommand waits: this slot's last events come before the command's
	X.Slots.erase (n);
	return 1;
}
int CXHCICommandManager::AddressDevice (u8 n, TXHCIInputContext *p, boolean) { X.Context (n, p); return 1; }
int CXHCICommandManager::ConfigureEndpoint (u8 n, TXHCIInputContext *p, boolean) { X.Context (n, p); return 1; }
void *CXHCIDevice::AllocateSharedMem (size_t nSize, size_t nAlign, size_t)
{
	void *p = aligned_alloc (nAlign, (nSize + nAlign - 1) / nAlign * nAlign);
	memset (p, 0, nSize);
	m_nShared++;
	return p;
}
void CXHCIDevice::FreeSharedMem (void *p)
{
	if (p == 0) return;
	if (X.OnSlotGone && X.Slots.empty ()) { auto f = X.OnSlotGone; X.OnSlotGone = nullptr; f (); }	// (~CXHCIUSBDevice's first: the slot is gone, the functions are not)
	free (p);
	m_nShared--;
}
CUSBFunction *CUSBDeviceFactory::GetDevice (CUSBFunction *pParent, CString *pName)
{
	CUSBFunction *p = pName->Compare ("int1-3-0") == 0 ? new CUSBMIDIHostDevice (pParent) : 0;
	delete pName;
	return p;
}
void RytmXHCITransferEventHook (unsigned, unsigned, unsigned, unsigned, unsigned) {}	// ob_usb.cpp's
void CUSBStandardHub::HandlePortStatusChange (void) {}		// no hub here
boolean CUSBStandardHub::RemoveDeviceAt (unsigned) { return FALSE; }
const TUSBHubInfo *CUSBStandardHub::GetHubInfo (void) const { return 0; }

static unsigned g_nPackets, g_nRemoved;
static void Packet (unsigned, u8 *, unsigned, unsigned, void *) { g_nPackets++; }
static void Removed (CDevice *, void *) { g_nRemoved++; }

int main (int argc, char **argv)	// a word: only the cases with it in their name
{
	new CDeviceNameService;
	INIT_PROTECTED_CLASS_ALLOCATOR (CUSBRequest, XHCI_CONFIG_MAX_REQUESTS, IRQ_LEVEL);
#if RASPPI == 5
	INIT_PROTECTED_CLASS_ALLOCATOR (CUSBRequest, XHCI_CONFIG_MAX_REQUESTS, IRQ_LEVEL);	// two controllers
#endif
	CXHCIDevice Host;
	X.pHost = &Host;
	CXHCIRootPort Port (1, &Host);
	CTimer *T = CTimer::Get ();
	static const u8 Note[4] = {0x09, 0x90, 60, 100};

	auto midi = [] { return (CUSBMIDIDevice *) CDeviceNameService::Get ()->GetDevice ("umidi1", FALSE); };
	auto run = [&] (const char *pWhat, auto body)
	{
		if (argc > 1 && strstr (pWhat, argv[1]) == 0) return;
		g_what = pWhat;
		unsigned nLive = CUSBRequest::GetLiveCount ();
		int nShared = Host.m_nShared;
		size_t nHeap = 0;
		for (int k = -20; k < 2000; k++)
		{
			g_round = k;
			if (k == 0) nHeap = __sanitizer_get_current_allocated_bytes ();
			X.bConnected = TRUE;
			X.nAnswers = -1;
			body (k + 20);
			unsigned nOld = X.nSlot;
			X.bConnected = FALSE;
			Port.HandlePortStatusChange ();
			X.OnDisable = X.OnSlotGone = nullptr;
			CHECK (X.Slots.empty () && midi () == 0);
			X.Event (nOld, kIn, 4, 0);	// a late event of the freed slot: dropped by the slot manager
			X.Ep.clear ();
			T->FireAll ();			// no timer may be left to reach the deleted driver
		}
		long nLeft = (long) __sanitizer_get_current_allocated_bytes () - (long) nHeap;
		printf ("  2000 unplugs, %s: %d requests left, %ld B of heap, %d of shared memory\n", pWhat, (int) (CUSBRequest::GetLiveCount () - nLive), nLeft,
			Host.m_nShared - nShared);
		CHECK (CUSBRequest::GetLiveCount () == nLive && nLeft == 0 && Host.m_nShared == nShared && T->T.empty ());
	};
	auto up = [&]
	{
		CHECK (Port.ReScanDevices () && midi () != 0);
		midi ()->RegisterRemovedHandler (Removed, 0);
		midi ()->RegisterPacketHandler (Packet, 0);
		for (int i = 0; i < 3; i++) { CHECK (X.Complete (kIn, 13, Note, 4)); T->FireAll (); }	// a short packet, then the next request
	};

	run ("MIDI IN waiting", [&] (int) { up (); });
	run ("a MIDI OUT on its way", [&] (int k)
	{
		up ();
		CHECK (midi ()->SendEventPacketsAsync (Note, 4));
		if (k & 1) CHECK (X.Complete (kOut, 1) && midi ()->SendEventPacketsAsync (Note, 4));
	});
	run ("MIDI IN failed, its retry timer running", [&] (int k)
	{
		up ();
		CHECK (X.Complete (kIn, 4));
		if (k & 1) T->FireAll ();		// tried again: that request is in flight
	});
	run ("both fail while Disable Slot is waited for", [&] (int)
	{
		up ();
		CHECK (midi ()->SendEventPacketsAsync (Note, 4));
		X.OnDisable = [&] { CHECK (X.Complete (kIn, 4) && X.Complete (kOut, 4)); };
	});
	run ("the retry timer fires with the slot gone, the driver not yet", [&] (int k)
	{
		up ();
		if (k & 1) CHECK (X.Complete (kIn, 4));
		else X.OnDisable = [&] { CHECK (X.Complete (kIn, 4)); };
		X.OnSlotGone = [&] { CHECK (T->T.size () == 1); T->FireAll (); };
	});
	run ("gone while it is enumerated", [&] (int k)
	{
		X.nAnswers = k % 6;			// it needs 5 answers: two for each descriptor, one for the configuration
		CHECK (Port.ReScanDevices () == (k % 6 == 5));
	});
	CHECK (argc > 1 || g_nPackets == 5 * 2020 * 3); CHECK (argc > 1 || g_nRemoved == 5 * 2020);
	printf ("test_usb_unplug (RASPPI=%d): ok\n", RASPPI);
	return 0;
}
