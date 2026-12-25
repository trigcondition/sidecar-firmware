// pi/engine/tests/shim_tcp/udp_host.h - what udp_stubs.cpp shares with test_udp_unreach.cpp
#pragma once
#include <deque>
#include <vector>
class CNetConfig;
class CTransportLayer;
namespace udphost {
extern std::vector<std::vector<unsigned char>> out;   // Ethernet frames sent
extern std::deque<std::vector<unsigned char>> in;     // Ethernet frames to receive
extern unsigned ticks, lines;                         // the clock; log lines written
extern CNetConfig *config;
extern CTransportLayer *transport;
void advance (unsigned dt);                           // moves the clock on and runs the timers that fall due
}  // namespace udphost
