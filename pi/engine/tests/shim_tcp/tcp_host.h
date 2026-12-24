// pi/engine/tests/shim_tcp/tcp_host.h - what tcp_stubs.cpp shares with test_tcp_closewait.cpp
#pragma once
#include <vector>

namespace tcphost {
struct Sent { std::vector<unsigned char> bytes; };   // one TCP segment the connection sent (header and data)
extern std::vector<Sent> sent;
extern unsigned ticks;
void fire_timers (void);          // runs every kernel timer that is still running (as if its time had passed)
void fire_timer (unsigned type);  // the same for the timers of one TTCPTimer kind (the kernel timer's parameter)
unsigned live_timers (unsigned type);   // how many timers of that kind are running
void advance (unsigned dt);       // moves the clock on by dt ticks and runs the timers that fall due
void reset (void);                // clears the segments, the timers and the clock (a new connection starts clean)
}
