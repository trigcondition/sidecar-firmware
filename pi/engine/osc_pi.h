// pi/engine/osc_pi.h - OSC OUT on the Pi (docs/osc-out.md): Circle's side of osc_engine.h. One UDP task on core 0 (like CUsbDhcpd and the remote UI's
// service): it listens on the `in` port (default 9001), hands each datagram to the engine with the peer decided by the INTERFACE the stack runs on
// (osc_cfg.h peer_for: the USB-C network is the trusted cable, Wi-Fi and Ethernet need the pairing code), and every pass pumps the engine, which sends
// from the same socket. Events come from core 3 over a ring (Midi, the sequencer's trig hook: drop and count, never block); levels are tapped on core 0
// in the Overbridge IN completion (InBlock) and read by the task. Off by default; nothing here runs on the audio cores.
#ifndef _pi_engine_osc_pi_h
#define _pi_engine_osc_pi_h

#include <circle/net/netsubsystem.h>
#include <circle/string.h>
#include <circle/types.h>

namespace osc_pi {

// Once, after the network is up and usbnet_pi::Use () has run (kernel.cpp InitNet): the settings (/.rytm/osc.txt, cmdline.txt's osc= and oscin=), the engine,
// the sequencer's trig hook and the task. pOsc / pOscIn: cmdline values (0 absent). A cmdline osc= is not written to the card.
void Start (CNetSubSystem *pNet, const char *pOsc, const char *pOscIn, const char *pVersion);

// The console's / the web's `osc` command (core 0, Core0Command). TRUE when it was one. The settings are applied at once and kept in /.rytm/osc.txt.
boolean Command (const char *pCmd);

// /status's ",\"osc\":{...}" (core 0)
void Status (CString *pOut);

// Core 3: the Rytm said hello (a connect, a restart): the state dump again to the target (and the trig source back to the MIDI notes)
void RytmHello (void);

// Core 3: a channel message from the Rytm (OnChannel): note-ons and note-offs are the MIDI trig source while the early trig report is not there
// (the engine finds the track from the channel). A cheap test and one push; nothing when OSC is off or nobody listens.
void Midi (u8 s, u8 a, u8 b);

// Core 0, the Overbridge IN completion: true while the levels are wanted (OSC on and somebody listening). The block's largest |sample| of IN 0..9 (MAIN L R,
// the stems 2..9), full scale 2^31, then InBlock follows them (fast attack, slow release).
boolean LevelsWanted (void);
void InBlock (const u32 Peak[10]);

}	// namespace osc_pi

#endif
