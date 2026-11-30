// Project Cereb -- wired CAN mode (docs/roadmap.md, CAN bus support, phase 1): the USB serial
// port speaks slcan (slcan.h) and every frame goes straight to and from the board's CAN bus
// (can_bus.h). On Linux, `slcand` turns the port into a SocketCAN interface; python-can's `slcan`
// interface opens it directly on any OS.
//
// The channel starts closed. The host picks the bit rate (Sn; the saved can_bitrate until then)
// and opens it (O, or L for listen-only); C closes it and hands the pins back to their pulls.
// Frames received while the host isn't reading are dropped whole, never half-written, and
// counted.
//
// One Cereb-only command on top of Lawicel's: "?" replies "?{json}" + CR with the bridge's
// counters (open, bitrate, frames each way, every drop). Kernel slcan and python-can ignore
// lines that aren't frames, so it can't confuse them; the hardware tests use it.
#pragma once

#include <cstdint>

namespace slcan_bridge {

void begin(uint32_t default_bitrate);
// Call every loop() tick: serial in, CAN frames out, bus-off recovery.
void loop();
// millis() of the last frame either way (the LED's activity signal).
uint32_t lastActivityMs();

}  // namespace slcan_bridge
