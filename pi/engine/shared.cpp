// pi/engine/shared.cpp - see shared.h.
#include "shared.h"

Output g_Output;
peakfan::Fan g_PeakFan;
Spsc<uint8_t, 8192> g_MidiIn;
Spsc<uint8_t, kMidiOutBytes> g_MidiOut;
RecordReader<Spsc<uint8_t, kMidiOutBytes>> g_ToHost (&g_MidiOut);
Spsc<TCmd, 16> g_Cmds;
Spsc<uint32_t, 1024> g_KeysIn;
Spsc<uint32_t, 512> g_KeysToRytm;
char g_KeyNames[5][24];
Spsc<uint32_t, 256> g_AsampMidi;
volatile bool g_bRytmGone = false;
volatile bool g_bRytmResync = false;
unsigned g_nToHostFull = 0;
volatile bool g_bRytmOff = true;	// (until core 0's first pass: no false link edge at boot, remote_link_state)
volatile bool g_bComputerMidi;
volatile bool g_bComputerHostUp;
