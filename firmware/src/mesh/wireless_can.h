// Project Cereb -- wireless CAN (docs/wireless-can.md): a wireless node's CAN bus, reached from
// the PC through the Hub. The PC side (cereb-wireless-bridge) speaks slcan to the PC's programs
// and sends the frames here in batches (MSG_HUB_CAN_FRAMES); this sends the bus's frames back the
// same way. MSG_HUB_CAN_CONTROL opens and closes the channel and reads the counters.
//
// - The channel starts closed; the PC opens it. It stays open when the Hub goes quiet: closing it
//   would leave the arm alone on the bus with nobody acknowledging its frames. Frames from the bus
//   are dropped (counted) until the Hub is back.
// - Frames from the bus go out 1 ms after the first one of a batch (kCanBatchWindowUs), or when
//   the batch is full. Batches the radio can't take are queued briefly; older than
//   kCanMaxQueueAgeMs, or with the queue full, the oldest go first (counted): late feedback is
//   stale.
// - Nothing is resent above ESP-NOW's own MAC retries, and nothing is ever generated here: the
//   node forwards what the PC sends and nothing else.
#pragma once

#include <cstdint>

class HubClient;

namespace wireless_can {

void begin(HubClient *hub, uint32_t default_bitrate);
// Call every loop() tick, after HubClient::update().
void loop();
// millis() of the last frame either way (the LED's activity signal).
uint32_t lastActivityMs();
// One line of counters for the status output.
void printStatus();

}  // namespace wireless_can
