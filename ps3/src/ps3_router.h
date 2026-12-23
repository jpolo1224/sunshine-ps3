// The way in from the internet: asks the router to let a UDP port through (UPnP), and what the public address is.
#pragma once
#include <cstdint>

struct Router {
    uint32_t address;       // of the router's device description, host order; 0: none answered
    unsigned port;
    char control[256];      // where its commands go
    char service[96];       // the service that takes them
    uint32_t outside;       // its own address on the outside, 0 unknown
    unsigned opened;        // the port it lets through, 0 none
};
// Tries `port` and the next three. gateway: asked directly too, for networks that do not pass on the question to everyone
bool router_open(Router* r, uint32_t self, uint32_t gateway, unsigned port);
void router_close(Router* r);
uint32_t public_address(void);  // as a STUN server sees it, 0 unknown
extern "C" void port_log(const char* fmt, ...);
