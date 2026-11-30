// Project Cereb -- the board's CAN bus: the chip's TWAI controller and the board's transceiver
// (CEREB_HAS_CAN boards; carrier v2: an SN65HVD230 on PIN_CAN_TX/PIN_CAN_RX). Classic CAN 2.0A/B,
// up to 8 data bytes; no CAN FD (docs/roadmap.md, CAN bus support).
//
// One controller, so one bus: a namespace, not a class. On a board without CAN, begin() returns
// false and nothing else touches a pin.
//
// Pins: GPIO2 (CAN_TX on the v2 carrier) is a strapping pin held high by R10, which is also the
// transceiver's recessive level. Nothing drives it until begin(), and end() hands it back to the
// pull-up, so the bus is never pulled dominant outside a running driver.
#pragma once

#include <Arduino.h>

#include "can_frame.h"

enum class CanMode : uint8_t {
  kNormal,      // takes part in the bus: transmits, receives, acknowledges
  kListenOnly,  // receives only and never drives the bus, not even an ACK: safe on a live bus
  kSelfTest,    // transmits without needing an ACK and can receive its own frames, so the board
                // alone checks the controller, the pins and the transceiver
};

struct CanStats {
  const char *state = "stopped";  // "stopped", "running", "bus-off", "recovering"
  uint32_t tx_frames = 0;         // queued for transmission since begin()
  uint32_t rx_frames = 0;         // handed to the caller since begin()
  uint32_t tx_failed = 0;
  uint32_t rx_missed = 0;         // lost because the RX queue was full
  uint32_t rx_overrun = 0;        // lost in the controller's own RX FIFO
  uint32_t arb_lost = 0;
  uint32_t bus_errors = 0;
  uint32_t bus_off_count = 0;     // times the controller went bus-off (each one recovered by poll())
  uint32_t tx_error_counter = 0;  // the controller's TEC/REC right now
  uint32_t rx_error_counter = 0;
};

namespace can_bus {

// Starts the driver at `bitrate` (can_bitrate.h's supported list). False if the board has no
// CAN, the rate isn't supported or the driver fails to start; the pins are left alone then.
bool begin(uint32_t bitrate, CanMode mode);
// Stops the driver and returns the pins to their pull resistors (CAN_TX recessive).
void end();
bool running();

// Queues `frame` for transmission, waiting up to timeout_ms for room. self_receive: the frame
// also comes back through receive() (self-test).
bool send(const CanFrame &frame, uint32_t timeout_ms, bool self_receive = false);
// Takes the next received frame, waiting up to timeout_ms.
bool receive(CanFrame &frame, uint32_t timeout_ms);

// Call often while running: when the controller goes bus-off it starts recovery, and restarts the
// bus once recovery completes.
void poll();

CanStats stats();

}  // namespace can_bus
